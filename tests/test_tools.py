"""轨迹回放、反汇编和模拟器命令行回归。"""

import gzip
import struct
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
SIM = Path(sys.argv.pop(1)).resolve() if len(sys.argv) > 1 else ROOT / 'build/sim'
XLEN = int(sys.argv.pop(1)) if len(sys.argv) > 1 else 64
sys.path.insert(0, str(ROOT / 'tools'))
import spike_compare as spike
from disasm import disassemble
from trace_codec import read_frames


class ToolsTest(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.directory = Path(self.temp.name)

    def cli(self, tool, *args, code=0):
        result = subprocess.run([sys.executable, str(ROOT/'tools'/tool), *map(str,args)],
                                capture_output=True, text=True)
        self.assertEqual(result.returncode, code, result.stdout + result.stderr)
        return result

    def test_disassemble_raw_image(self):
        image = self.directory / 'raw.bin'
        image.write_bytes(struct.pack('<II', 0x00000013, 0x00500093))
        result = self.cli('disasm.py', image, '--xlen', '32', '--base', '0x90000000')
        self.assertEqual(result.stdout.splitlines(), [
            '0x90000000  00000013  addi x0, x0, 0',
            '0x90000004  00500093  addi x1, x0, 5',
        ])

    def test_disassemble_elf(self):
        result = self.cli('disasm.py', SIM_ELF)
        self.assertEqual(result.stdout.splitlines()[0],
                         f'0x{0x80000000:0{XLEN // 4}x}  00000217  auipc x4, 0x0')
        malformed = self.directory / 'bad.elf'
        malformed.write_bytes(b'\x7fELF')
        self.cli('disasm.py', malformed, code=2)

    def test_read_events_keeps_cycle_order(self):
        trace = self.directory / 'trace.rvt'
        modes = bytearray(26)
        # Event flags, WB state and WB exception, each in XOR mode.
        modes[2], modes[16], modes[17] = 1, 1 << 6, 1 << 4
        columns = bytes([0, 128, 32, 128, 32, 0, 5, 3, 0, 0, 3])
        payload = b'RVT1' + bytes([XLEN, 3, 0]) + modes + columns + b'\0\0'
        trace.write_bytes(gzip.compress(payload))
        self.assertEqual([event['type'] for event in spike.read_events(trace)],
                         ['commit', 'interrupt', 'trap'])
        trace.write_bytes(trace.read_bytes()[:-4])
        with self.assertRaisesRegex(ValueError, 'invalid RVT trace'):
            spike.read_events(trace)

    def test_rv32_disassembly(self):
        self.assertEqual(disassemble(0x02011093, xlen=32), '.word 0x02011093')
        self.assertEqual(disassemble(0x0020b1af, xlen=32), '.word 0x0020b1af')
        self.assertEqual(disassemble(0x0080006f, 0xfffffffc, 32), 'jal x0, 0x0000000000000004')

    def test_disassembly(self):
        vectors = {
            0x01000093: 'addi x1, x0, 16',
            0xfff10093: 'addi x1, x2, -1',
            0xabcde1b7: 'lui x3, 0xabcde',
            0x00001197: 'auipc x3, 0x1',
            0xffc12083: 'lw x1, -4(x2)',
            0xfe112e23: 'sw x1, -4(x2)',
            0x0080006f: 'jal x0, 0x0000000080000008',
            0xffdff06f: 'jal x0, 0x000000007ffffffc',
            0xfe021ae3: 'bne x4, x0, 0x000000007ffffff4',
            0xffc100e7: 'jalr x1, -4(x2)',
            0x41f15093: 'srai x1, x2, 31',
            0x0620a1af: 'amoadd.w.aqrl x3, x2, (x1)',
            0x1400a22f: 'lr.w.aq x4, (x1)',
            0x1a40a2af: 'sc.w.rl x5, x4, (x1)',
            0x0ff0000f: 'fence iorw, iorw',
            0x0310000f: 'fence rw, w',
            0x8330000f: 'fence.tso',
            0x0100000f: 'pause',
            0x73: 'ecall', 0x100073: 'ebreak',
            0x30200073: 'mret', 0x10500073: 'wfi', 0x300160f3: 'csrrsi x1, 0x300, 2',
            0x12000073: 'sfence.vma x0, x0',
            0x12208073: 'sfence.vma x1, x2',
            0x120000f3: '.word 0x120000f3',
            0xffffffff: '.word 0xffffffff',
            0x1010a22f: '.word 0x1010a22f',  # LR rs2 非零
            0x02011093: 'slli x1, x2, 32',  # RV64 的移位量允许 32
            0x0020b1af: 'amoadd.d x3, x2, (x1)',  # RV64 AMO.D
        }
        for word, expected in vectors.items():
            with self.subTest(word=hex(word)):
                self.assertEqual(disassemble(word, 0x80000000), expected)
        self.assertEqual(disassemble(0x0080006f, 0xfffffffffffffffc), 'jal x0, 0x0000000000000004')
        for f3, name in enumerate(('mul', 'mulh', 'mulhsu', 'mulhu', 'div', 'divu', 'rem', 'remu')):
            self.assertEqual(disassemble(0x022081b3 | f3 << 12), f'{name} x3, x1, x2')
        ops = {0:'amoadd', 1:'amoswap', 3:'sc', 4:'amoxor', 8:'amoor',
               12:'amoand', 16:'amomin', 20:'amomax', 24:'amominu', 28:'amomaxu'}
        for f5, name in ops.items():
            for order, suffix in enumerate(('', '.rl', '.aq', '.aqrl')):
                self.assertEqual(disassemble(f5 << 27 | order << 25 | 0x0020a1af),
                                 f'{name}.w{suffix} x3, x2, (x1)')



ELF = ROOT / 'programs/testcode/prebuilt/rv64/diff_smoke.elf'


class ElfSymbolTests(unittest.TestCase):
    def test_rv32_symbols(self):
        symbols = spike.read_symbols(ROOT / 'programs/testcode/prebuilt/rv32/diff_smoke.elf')
        self.assertEqual(symbols['test_done'], 0x8000007c)

    def test_symbols_match_the_linked_image(self):
        symbols = spike.read_symbols(ELF)
        self.assertEqual(symbols['_start'], 0x80000000)
        self.assertEqual(symbols['test_done'], 0x8000007c)
        self.assertEqual(symbols['tohost'], 0x80001000)
        self.assertEqual(symbols['fromhost'], 0x80001008)

    def test_section_symbols_are_not_addresses(self):
        # STT_SECTION 的名字按约定索引 .shstrtab，用 .symtab 链接的字符串表去解
        # 会得到别的符号的名字——必须跳过，而不是留下一个错地址。
        symbols = spike.read_symbols(ELF)
        for name in ('.text', '.tohost', '.riscv.attributes'):
            self.assertNotIn(name, symbols)

    def test_malformed_images_are_rejected(self):
        image = ELF.read_bytes()
        cases = [b'', b'\x7fELF', image[:20], image[:80],
                 image[:4] + b'\x01' + image[5:]]
        with tempfile.TemporaryDirectory() as tmp:
            for index, payload in enumerate(cases):
                path = Path(tmp) / f'bad{index}.elf'
                path.write_bytes(payload)
                with self.assertRaises(ValueError):
                    spike.read_symbols(path)


class SpikeTraceTests(unittest.TestCase):
    def read_log(self, body, stop=0x80000100, xlen=64):
        reset = ''.join(f'core 0: 3 {pc:#x} (0x00000013)\n' for pc in spike.RESET_PCS)
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / 'spike.log'
            path.write_text(reset + body)
            return spike.read_spike(path, stop, xlen)

    def test_reg_spacing_and_x0(self):
        self.assertEqual(spike.parse_commit(0x80000000, 0xff300093, ' x1  0xfffffff3')['wdata'], 0xfffffff3)
        self.assertEqual(spike.parse_commit(0x80000000, 0x00100013, '')['wen'], 0)

    def test_store_width_and_load_address(self):
        store = spike.parse_commit(0x80000004, 0x40120223, ' mem 0x80000404 0xf3')
        self.assertEqual((store['mem_wmask'], store['mem_wdata']), (1, 243))
        load = spike.parse_commit(0x80000008, 0x40424383, ' x7  0x000000f3 mem 0x80000404')
        self.assertEqual((load['wdata'], load['mem_addr']), (243, 0x80000404))

    def test_missing_or_unsupported_fields_rejected(self):
        for insn, body in [(0xff300093, ''), (0x40120223, ''),
                           (0x40120223, ' mem 0x80000404 0xfffffff3'),
                           (0xff300093, ' x1 0xfffffff3 c768_mstatus 0x0')]:
            with self.assertRaises(ValueError):
                spike.parse_commit(0x80000000, insn, body)

    def test_comparator_detects_wrong_data_address_and_count(self):
        ref = spike.parse_commit(0x80000000, 0x40424383, ' x7 0x000000f3 mem 0x80000404')
        spike.compare([ref], [dict(ref)])
        for field in ('wdata', 'pc', 'insn', 'mem_addr'):
            wrong = dict(ref)
            wrong[field] ^= 1
            with self.assertRaises(ValueError):
                spike.compare([ref], [wrong])
        with self.assertRaises(ValueError):
            spike.compare([ref], [])
        with self.assertRaises(ValueError):
            spike.compare([], [])

    def test_csr_commit_and_readback(self):
        event = spike.parse_commit(0x80000000, 0x34029373,
                                   'x6 0x12 c832_mscratch 0x34')
        self.assertEqual((event['rd'], event['wdata']), (6, 0x12))
        self.assertEqual(event['csr_writes'], {0x340: 0x34})
        read = spike.parse_commit(0x80000004, 0x34002373, 'x6 0x34')
        self.assertEqual(read['wdata'], 0x34)
        with self.assertRaises(ValueError):
            spike.parse_commit(0, 0x34029373, 'x6 0x0 c832_mscratch 0x1 c832_mscratch 0x2')

    def test_atomic_memory_effects(self):
        amo = spike.parse_commit(0, 0x0020a1af,
                                 'x3 0xfffffffffffffffe mem 0x80001000 mem 0x80001000 0x1')
        self.assertEqual((amo['mem_addr'], amo['mem_wmask'], amo['mem_wdata']),
                         (0x80001000, 15, 1))
        for field in ('wdata', 'mem_addr', 'mem_wmask', 'mem_wdata'):
            wrong = dict(amo)
            wrong[field] ^= 1
            with self.assertRaises(ValueError):
                spike.compare([amo], [wrong])
        lr = spike.parse_commit(0, 0x1000a1af, 'x3 0x1 mem 0x80001000')
        self.assertEqual((lr['mem_addr'], lr['mem_wmask']), (0x80001000, 0))
        success = spike.parse_commit(0, 0x1820a1af, 'x3 0x0 mem 0x80001000 0x2')
        failure = spike.parse_commit(0, 0x1820a1af, 'x3 0x1')
        self.assertEqual((success['mem_wmask'], failure['mem_wmask']), (15, 0))
        for body in ('x3 0x1 mem 0x80001000',  # missing AMO write
                     'x3 0x1 mem 0x80001000 mem 0x80001004 0x2',
                     'x3 0x1 mem 0x80001000 mem 0x80001000 mem 0x80001000 0x2'):
            with self.assertRaises(ValueError):
                spike.parse_commit(0, 0x0020a1af, body)
        for body in ('x3 0x0', 'x3 0x1 mem 0x80001000 0x2'):
            with self.assertRaises(ValueError):
                spike.parse_commit(0, 0x1820a1af, body)

    def test_privilege_at_traps_immediately_after_returns(self):
        events = self.read_log(
            'core 0: 3 0x80000000 (0x30029073) c768_mstatus 0x800\n'
            'core 0: 3 0x80000004 (0x30200073) c768_mstatus 0x80\n'
            'core 0: 0x80000040 (0x00000073) ecall\n'
            'core 0: exception trap_supervisor_ecall, epc 0x80000040\n'
            'core 0: 3 0x80000080 (0x34202373) x6 0x9\n'
            'core 0: 3 0x80000084 (0x30200073) c768_mstatus 0x80\n'
            'core 0: 1 0x80000044 (0x10200073) c768_mstatus 0x20\n'
            'core 0: 0x80000060 (0x00000073) ecall\n'
            'core 0: exception trap_user_ecall, epc 0x80000060\n'
            'core 0: 1 0x80000100 (0x00000013)\n')
        traps = [e for e in events if e['trap']]
        self.assertEqual([(e['priv'], e['cause']) for e in traps], [(1, 9), (0, 8)])

    def test_interrupt_cause_and_boundary(self):
        for xlen in (32, 64):
            events = self.read_log(
                'core 0: 3 0x80000000 (0x00000013)\n'
                'core 0: exception interrupt #7, epc 0x80000004\n'
                'core 0: 3 0x80000100 (0x00000013)\n', xlen=xlen)
            event = events[1]
            self.assertEqual((event['type'], event['pc'], event['insn'], event['cause']),
                             ('interrupt', 0x80000004, 0, (1 << (xlen - 1)) | 7))
            for field in ('cause', 'tval', 'priv', 'pc'):
                wrong = dict(event)
                wrong[field] ^= 1 if field != 'priv' else 2
                with self.assertRaises(ValueError):
                    spike.compare([event], [wrong])
            with self.assertRaises(ValueError):
                spike.compare(events, events[:1] + events[2:])

    def test_malformed_traps_and_stop_are_rejected(self):
        valid = ('core 0: 0x80000000 (0x00100073) ebreak\n'
                 'core 0: exception trap_breakpoint, epc 0x80000000\n'
                 'core 0: tval 0x80000000\n'
                 'core 0: 3 0x80000100 (0x00000013)\n')
        event = self.read_log(valid)[0]
        self.assertEqual((event['cause'], event['tval']), (3, 0x80000000))
        invalid = [valid.replace('trap_breakpoint', 'trap_unknown'),
                   valid.replace('epc 0x80000000', 'epc 0x80000004'),
                   valid.replace('core 0: 0x80000000 (0x00100073) ebreak\n', ''),
                   valid.replace('tval 0x80000000', 'tval 0x0\ncore 0: tval 0x0'),
                   valid.replace('core 0: 3 0x80000100', 'core 1: 3 0x80000100'),
                   valid.replace('0x80000100', '0x80000104'),
                   valid + 'core 0: 3 0x80000100 (0x00000013)\n']
        for log in invalid:
            with self.assertRaises(ValueError):
                self.read_log(log)
        for field in ('wen', 'mem_wmask'):
            wrong = dict(event, **{field: 1})
            with self.assertRaises(ValueError):
                spike.canonical(wrong)



SIM_ELF = ROOT / ('programs/testcode/prebuilt/rv32/diff_smoke.elf' if XLEN==32 else 'programs/testcode/prebuilt/rv64/diff_smoke.elf')


class SimulatorTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.directory = Path(self.temp.name)
        self.trace_enabled = 'tracing disabled' not in subprocess.run(
            [SIM, '--help'], capture_output=True, text=True, timeout=10).stdout

    def run_sim(self, image, *options, code=0):
        result = subprocess.run([str(SIM), str(image), *map(str, options)],
                                input='', capture_output=True, text=True, timeout=10)
        self.assertEqual(result.returncode, code, result.stderr)
        return result

    def raw(self, words):
        image = self.directory / 'program.bin'
        image.write_bytes(struct.pack('<' + 'I' * len(words), *words))
        return image

    def commits(self, words, code=0):
        if not self.trace_enabled:
            self.skipTest('ENABLE_TRACE=OFF')
        output = self.directory / 'trace.rvt'
        self.run_sim(self.raw(words), '--trace', output,
                     code=code)
        return spike.read_events(output)

    def test_prebuilt_and_stop_symbol(self):
        symbol = self.run_sim(SIM_ELF, '--stop-pc', '_start')
        numeric = self.run_sim(SIM_ELF, '--stop-pc', '0x80000000')
        self.assertEqual(symbol.stderr, numeric.stderr)
        self.assertIn('retired=1 status=complete', symbol.stderr)
        self.assertIn('retired=33 status=complete',
                      self.run_sim(SIM_ELF, '--stop-pc', 'test_done').stderr)
        self.assertIn('status=timeout', self.run_sim(SIM_ELF, '--max-cycles', 3, code=3).stderr)

    def test_uart_echo(self):
        image = ROOT / f'programs/testcode/prebuilt/rv{XLEN}/uart16550_echo.elf'
        result = subprocess.run([str(SIM), str(image), '--stop-pc', 'test_done'],
                                input='Hi\x00!\nignored', capture_output=True, text=True, timeout=10)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(result.stdout, 'Hi\x00!\n')
        self.assertIn('status=complete', result.stderr)
        self.assertEqual(self.run_sim(image, '--stop-pc', 'test_done',
                                      '--max-cycles', 1000, code=3).stdout, '')

    def test_disk_options_and_aliases(self):
        disk = self.directory / 'fs.img'
        disk.write_bytes(bytes(4096))
        result = self.run_sim(SIM_ELF, '--disk', disk, '--stop-pc', 'test_done')
        self.assertIn('disk_reads=0 disk_writes=0 disk_errors=0', result.stderr)
        self.assertIn('status=complete', self.run_sim(
            SIM_ELF, '--disk', disk, '--disk-readonly', '--stop-pc', 'test_done').stderr)
        self.assertIn('requires --disk', self.run_sim(SIM_ELF, '--disk-readonly', code=2).stderr)
        self.assertIn('cannot open disk', self.run_sim(
            SIM_ELF, '--disk', self.directory / 'absent', code=2).stderr)
        original = disk.read_bytes()
        for hardlink in (False, True):
            alias = self.directory / ('hardlink' if hardlink else 'symlink')
            if hardlink:
                alias.hardlink_to(disk)
            else:
                alias.symlink_to(disk)
            self.assertIn('trace output must differ', self.run_sim(
                SIM_ELF, '--disk', disk, '--trace', alias, code=2).stderr)
            self.assertEqual(disk.read_bytes(), original)
        self.assertIn('disk must differ', self.run_sim(SIM_ELF, '--disk', SIM_ELF, code=2).stderr)
        disk.write_bytes(b'bad')
        self.assertIn('cannot open disk', self.run_sim(SIM_ELF, '--disk', disk, code=2).stderr)

    def test_controlled_interrupt_exit(self):
        import signal
        import select
        image = self.raw([0x100000b7, 0x02100113, 0x00208023, 0x0000006f])
        for number in (signal.SIGINT, signal.SIGTERM):
            process = subprocess.Popen([str(SIM), str(image), '--max-cycles', '1000000000',
                                        '--throttle', '1000'], stdin=subprocess.PIPE,
                                       stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
            try:
                # Guest output proves startup and handler installation, without a timing sleep.
                self.assertTrue(select.select([process.stdout], [], [], 10)[0])
                self.assertEqual(process.stdout.read(1), '!')
                process.send_signal(number)
                output, errors = process.communicate(timeout=10)
                self.assertEqual(process.returncode, 128 + number, errors)
                self.assertEqual(output, '')
                self.assertIn('status=interrupted', errors)
            finally:
                if process.poll() is None:
                    process.kill()
                process.communicate(timeout=10)

    def test_extended_differential_programs(self):
        for name in ('csr', 'atomic', 'traps', 'privilege', 'interrupt'):
            with self.subTest(program=name):
                image = ROOT / f'programs/testcode/prebuilt/rv{XLEN}/diff_{name}.elf'
                output = self.directory / f'{name}.rvt'
                options = ['--trace', output] if self.trace_enabled else []
                result = self.run_sim(image, '--stop-pc', 'test_done', *options)
                self.assertIn('status=complete', result.stderr)
                if not self.trace_enabled:
                    continue
                events = spike.read_events(output)
                self.assertEqual((events[-1]['rd'], int(events[-1]['wdata'], 0)), (31, 1))
                self.assertEqual(sum(e['type'] == 'trap' for e in events),
                                 {'traps': 5, 'privilege': 3}.get(name, 0))
                self.assertEqual(sum(e['type'] == 'interrupt' for e in events), int(name == 'interrupt'))
                self.assertEqual({e['priv'] for e in events}, {0, 1, 3} if name == 'privilege' else {3})
                retired = 0
                for event in events:
                    retired += event['type'] == 'commit'
                    self.assertEqual(event['seq'], retired)
                if name == 'atomic':
                    atomics = [e for e in events if int(e['insn'], 0) & 0x7f == 0x2f]
                    self.assertEqual(sum(bool(e['mem_wmask']) for e in atomics), 20 if XLEN == 64 else 10)
                    sc = [e for e in atomics if int(e['insn'], 0) >> 27 == 3]
                    self.assertEqual([int(e['wdata'], 0) for e in sc], [0, 1] * (2 if XLEN == 64 else 1))
                if name == 'privilege':
                    self.assertTrue(any(
                        e['type'] == 'commit' and e['priv'] != frame['priv']
                        for frame in read_frames(output) for e in frame['events']
                    ))
                if name == 'interrupt':
                    interrupt = next(e for e in events if e['type'] == 'interrupt')
                    self.assertEqual(interrupt['cause'], (1 << (XLEN - 1)) | 7)
                    self.assertEqual((int(interrupt['insn'], 0), interrupt['wen'], interrupt['mem_wmask']), (0, 0, 0))
                    self.assertEqual(int(interrupt['cause_hex'], 16), interrupt['cause'])
                    frames = read_frames(output)
                    entry = next(frame for frame in frames if interrupt in frame['events'])
                    self.assertEqual(entry['control']['flush'], 'WB')
                    status = entry['control']['csr']
                    self.assertEqual(int(status['mcause'], 16), interrupt['cause'])
                    self.assertEqual(int(status['mepc'], 16), int(interrupt['pc'], 16))
                    self.assertTrue(int(status['mip'], 16) & (1 << 7))
                    self.assertTrue(int(entry['control']['irq_lines'], 16) & (1 << 7))

    def test_sv39_program(self):
        if XLEN != 64:
            self.skipTest('Sv39 requires RV64')
        image = ROOT / 'programs/testcode/prebuilt/rv64/diff_sv39.elf'
        output = self.directory / 'sv39.rvt'
        options = ['--trace', output] if self.trace_enabled else []
        result = self.run_sim(image, '--stop-pc', 'test_done', *options)
        self.assertIn('priv=1 satp=0x8', result.stderr)
        if self.trace_enabled:
            events = spike.read_events(output)
            self.assertEqual([(e['priv'], e['cause']) for e in events if e['trap']], [(0, 8), (1, 13)])
            self.assertTrue(any(e['priv'] == 0 and int(e['pc'], 0) == 0x40000000 for e in events))
            self.assertEqual((events[-1]['rd'], int(events[-1]['wdata'], 0)), (31, 1))

    def test_kernel_interrupt_program(self):
        image = ROOT / f'programs/testcode/prebuilt/rv{XLEN}/kernel_interrupt.elf'
        output = self.directory / 'kernel-interrupt.rvt'
        options = ['--trace', str(output)] if self.trace_enabled else []
        result = subprocess.run([str(SIM), str(image), '--stop-pc', 'test_done',
                                 '--max-cycles', '100000', *options],
                                input='Hi\n', capture_output=True, text=True, timeout=10)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(result.stdout, 'Hi\n')
        self.assertIn('priv=1 satp=0x0', result.stderr)
        if self.trace_enabled:
            events = spike.read_events(output)
            self.assertFalse(any(e['type'] == 'trap' for e in events))
            interrupts = [e for e in events if e['type'] == 'interrupt']
            counts = {code: sum(e['cause'] == (1 << (XLEN - 1)) | code for e in interrupts)
                      for code in (1, 7, 9)}
            self.assertGreaterEqual(counts[1], 4)
            self.assertEqual(counts[1], counts[7])
            self.assertEqual(counts[9], 3)
            for rd in (20, 21):
                self.assertTrue(any(e['wen'] and e['rd'] == rd and int(e['wdata'], 0) > 0
                                    for e in events))
            self.assertEqual((events[-1]['rd'], int(events[-1]['wdata'], 0)), (31, 1))

    def test_16550_commit_order(self):
        # A fault must squash younger byte-wide THR/RHR accesses.
        for access in (0x00024103, 0x00120023):
            result = self.run_sim(self.raw([0x10000237, 0x00002083, access]), code=1)
            self.assertIn('device_reads=0 device_writes=0', result.stderr)
            self.assertEqual(result.stdout, '')
        # A taken branch must squash its younger THR write.
        result = self.run_sim(self.raw([0x10000237, 0x02a00093, 0x00120023,
                                       0x00524103, 0x00000463, 0x00120023, 0x13]))
        self.assertEqual(result.stdout, '*')
        self.assertIn('device_reads=1 device_writes=1', result.stderr)

    def test_symbol_errors_and_high_address(self):
        self.assertIn('symbol not found', self.run_sim(SIM_ELF, '--stop-pc', 'absent', code=2).stderr)
        image = self.raw([0x00000197])
        self.assertIn('no symbol table', self.run_sim(image, '--stop-pc', 'finish', code=2).stderr)
        self.assertIn('retired=1 status=complete' if XLEN==64 else 'invalid --base', self.run_sim(image,
            '--base', '0x1234567800000000', '--stop-pc', '0x1234567800000000', code=0 if XLEN==64 else 2).stderr)

    def test_trace_alias_and_disabled_option(self):
        image = self.raw([0x00100013])
        original = image.read_bytes()
        alias = self.directory / 'alias.rvt'
        alias.symlink_to(image)
        self.assertIn('must differ', self.run_sim(image, '--trace', alias, code=2).stderr)
        self.assertEqual(image.read_bytes(), original)
        if not self.trace_enabled:
            output = self.directory / 'never.rvt'
            self.assertIn('ENABLE_TRACE=ON', self.run_sim(image, '--trace', output, code=2).stderr)
            self.assertFalse(output.exists())

    def test_cycle_trace(self):
        if not self.trace_enabled:
            self.skipTest('ENABLE_TRACE=OFF')
        cycles = self.directory / 'cycles.rvt'
        result = self.run_sim(SIM_ELF, '--stop-pc', 'test_done', '--trace', cycles)
        frames = list(read_frames(cycles))
        self.assertIn(f'clock={len(frames)} retired=33', result.stderr)
        self.assertEqual([frame['cycle'] for frame in frames], list(range(1, len(frames) + 1)))
        self.assertEqual(frames[0]['xlen'], XLEN)

        stalls = [frame for frame in frames if (frame['stages']['ID'] or {}).get('state') == 'waiting']
        self.assertTrue(stalls)
        self.assertTrue(all(frame['stages']['IF'] is None for frame in stalls))
        self.assertTrue(all(frame['control']['stall'] == 'ID' for frame in stalls))
        for frame in frames:
            if (frame['stages']['EX'] or {}).get('state') == 'waiting':
                self.assertIsNone(frame['stages']['IF'])
                self.assertGreater(frame['stages']['EX']['ex_cycles_left'], 0)
                self.assertEqual(frame['control']['stall'], 'EX')
        branch = next(frame for frame in frames if frame['redirect'] == 'EX')
        self.assertEqual(branch['control']['flush'], 'EX')
        self.assertEqual(branch['stages']['ID']['state'], 'flushed')
        self.assertEqual(frames[branch['cycle']]['stages']['IF']['pc'], branch['next_pc'])

        events = spike.read_events(cycles)
        self.assertEqual(len(events), 33)
        for frame in frames:
            if frame['events']:
                self.assertEqual(frame['stages']['WB']['state'], 'retired')
                self.assertEqual(frame['retired'], frame['events'][0]['seq'])

    def test_trace_block_boundary(self):
        if not self.trace_enabled:
            self.skipTest('ENABLE_TRACE=OFF')
        output = self.directory / 'blocks.rvt'
        result = self.run_sim(self.raw([0x0000006f]), '--max-cycles', 4101, '--trace', output, code=3)
        frames = list(read_frames(output))
        self.assertEqual([frame['cycle'] for frame in frames], list(range(1, 4102)))
        self.assertIn(f"clock=4101 retired={frames[-1]['retired']}", result.stderr)
        events = [event for frame in frames[4095:] for event in frame['events']]
        self.assertTrue(events)
        self.assertTrue(all(int(event['pc'], 0) == 0x80000000 for event in events))

    def test_commit_fields_and_zero_register(self):
        words = [0x00500093, 0x00700113, 0x002081b3, 0x00100013]
        events = self.commits(words)
        self.assertEqual(len(events), 4)
        for i, event in enumerate(events):
            self.assertEqual(event['type'], 'commit')
            self.assertEqual(event['seq'], i + 1)
            self.assertEqual(int(event['pc'], 0), 0x80000000 + i * 4)
            self.assertEqual(int(event['insn'], 0), words[i])
            self.assertFalse(event['trap'])
            self.assertEqual(event['cause'], 0)
            self.assertEqual(int(event['tval'], 0), 0)
        self.assertEqual([int(e['wdata'], 0) for e in events], [5, 7, 12, 0])
        self.assertEqual([(e['wen'], e['rd']) for e in events], [(1,1), (1,2), (1,3), (0,0)])

    def test_store_trace_masks(self):
        def store(f, offset):
            return (offset >> 5) << 25 | 1 << 20 | 4 << 15 | f << 12 | (offset & 31) << 7 | 0x23
        events = self.commits([0x00000217, 0xfff00093] +
                              [store(f, offset) for f, offset in enumerate((256,258,260,264) if XLEN==64 else (256,258,260))])
        self.assertEqual(int(events[0]['mem_addr'], 0), 0)
        self.assertEqual(events[0]['mem_wmask'], 0)
        for event, offset, mask, data in zip(events[2:], (256,258,260,264),
            (1,3,15,255), (255,65535,0xffffffff,0xffffffffffffffff)):
            self.assertEqual(int(event['mem_addr'], 0), 0x80000000 + offset)
            self.assertEqual(event['mem_wmask'], mask)
            self.assertEqual(int(event['mem_wdata'], 0), data)
            self.assertEqual(event['wen'], 0)
            self.assertEqual(int(event['wdata'], 0), 0)

    def test_signed_load_trace_width(self):
        events = self.commits([0x00000217,0xfff00093,0x10122023,0x10022183])
        self.assertEqual(int(events[-1]['wdata'],0), (1<<XLEN)-1)

    def test_fault_and_branch_trace(self):
        events = self.commits([0x00500093, 0xffffffff, 0x00700113], code=1)
        self.assertEqual(len(events), 2)
        event = events[-1]
        self.assertEqual((event['type'], event['trap'], event['cause'], event['seq']),
                         ('trap', True, 2, 1))
        self.assertEqual(int(event['tval'], 0), 0xffffffff)
        self.assertEqual((event['wen'], event['mem_wmask']), (0,0))
        events = self.commits([0x00000463, 0xffffffff, 0x00500093])
        self.assertEqual([int(e['pc'], 0) for e in events], [0x80000000, 0x80000008])

    def test_mmio_commit_order(self):
        if not self.trace_enabled:
            self.skipTest('ENABLE_TRACE=OFF')
        output = self.directory / 'trace.rvt'
        # Faulting load prevents younger UART reads and writes from taking effect.
        for access in (0x00024103, 0x00020023):
            result = self.run_sim(self.raw([0x10000237, 0x00002083, access]),
                                  '--trace', output, code=1)
            self.assertIn('device_reads=0 device_writes=0', result.stderr)
            events = spike.read_events(output)
            self.assertEqual(events[-1]['type'], 'trap')
        words = [0x10000237, 0x02a00093, 0x00120023, 0x00524103,
                 0x00000463, 0x00020023, 0x00000013]
        result = self.run_sim(self.raw(words), '--trace', output)
        self.assertIn('device_reads=1 device_writes=1', result.stderr)
        self.assertEqual(result.stdout, '*')
        events = spike.read_events(output)
        self.assertEqual(int(events[3]['wdata'], 0), 0x60)
        self.assertNotIn(0x80000014, [int(e['pc'], 0) for e in events])


if __name__ == '__main__':
    unittest.main()
