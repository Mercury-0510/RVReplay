#!/usr/bin/env python3
"""RV32/RV64IMA 指令、CSR、原子操作及特权事件的 Spike 差分验证。

被测模拟器与 Spike 执行同一个 ELF，逐条比较 PC、机器码、特权级、寄存器
与内存结果、异常与中断。参考轨迹固定截断在 test_done 处，且截断点只由
Spike 自己的日志决定——不从被测轨迹推导，否则被测提前停机会被误判为通过。
"""
import argparse
import json
from pathlib import Path
import re
import shutil
import struct
import subprocess
import sys

from lib.rvt_reader import read_frames

ROOT = Path(__file__).resolve().parents[1]
HEADER = re.compile(r'^core\s+(\d+):\s+([0-3])\s+(0x[0-9a-fA-F]+)\s+\((0x[0-9a-fA-F]+)\)(.*)$')
REG = re.compile(r'\s*x\s*(\d+)\s+(0x[0-9a-fA-F]+)')
MEM = re.compile(r'\s*mem\s+(0x[0-9a-fA-F]+)(?:\s+(0x[0-9a-fA-F]+))?')
FIELDS = ('pc', 'insn', 'priv', 'wen', 'rd', 'wdata', 'mem_addr', 'mem_wmask', 'mem_wdata', 'trap', 'cause', 'tval')
CSR = re.compile(r'\s*c(\d+)_([a-zA-Z0-9_]+)\s+(0x[0-9a-fA-F]+)')
EXEC = re.compile(r'^core\s+0:\s+(0x[0-9a-fA-F]+)\s+\((0x[0-9a-fA-F]+)\).+$')
TRAP = re.compile(r'^core\s+0:\s+exception (trap_[a-z_]+|interrupt #\d+), epc (0x[0-9a-fA-F]+)$')
TVAL = re.compile(r'^core\s+0:\s+tval (0x[0-9a-fA-F]+)$')
LABEL = re.compile(r'^core\s+0:\s+>>>>\s+.+$')
TRAP_CAUSES = {'trap_instruction_address_misaligned': 0, 'trap_instruction_access_fault': 1,
               'trap_illegal_instruction': 2, 'trap_breakpoint': 3,
               'trap_load_address_misaligned': 4, 'trap_load_access_fault': 5,
               'trap_store_address_misaligned': 6, 'trap_store_access_fault': 7,
               'trap_user_ecall': 8, 'trap_supervisor_ecall': 9, 'trap_machine_ecall': 11,
               'trap_instruction_page_fault': 12, 'trap_load_page_fault': 13,
               'trap_store_page_fault': 15}
# Spike 的五条复位 ROM 指令不属于客户程序；严格检查其 PC 序列后排除。
RESET_PCS = [0x1000, 0x1004, 0x1008, 0x100c, 0x1010]

# Little-endian ELF symbol layouts.
ELF_MAGIC = b'\x7fELF'
SHT_SYMTAB = 2
STT_SECTION = 3
SHN_UNDEF = 0

# 缺 test_done 说明镜像没重建过；缺 tohost/fromhost 则 Spike 的 HTIF 无法握手。
REQUIRED_SYMBOLS = ('test_done', 'tohost', 'fromhost')


def event_record(pc, insn=0, priv=3, kind='commit', cause=0):
    return dict(type=kind, pc=pc, insn=insn, priv=priv, wen=0, rd=0, wdata=0,
                mem_addr=0, mem_wmask=0, mem_wdata=0, trap=kind != 'commit',
                cause=cause, tval=0)


def parse_commit(pc, insn, body, priv=3):
    """Parse integer/CSR/AMO commits, rejecting unknown or inconsistent fields."""
    if not 0 <= insn <= 0xffffffff or insn & 3 != 3:
        raise ValueError('expected a 32-bit instruction')
    if priv not in (0, 1, 3):
        raise ValueError('expected U, S or M privilege')
    event = event_record(pc, insn, priv)
    opcode, f3, atomic_op = insn & 0x7f, (insn >> 12) & 7, insn >> 27
    reg_seen, reads, writes, csrs = False, [], [], {}
    body = body.strip()
    while body:
        match = REG.match(body)
        if match:
            if reg_seen:
                raise ValueError('multiple register writes are unsupported')
            reg_seen = True
            rd, value = int(match[1]), int(match[2], 16)
            if not 0 <= rd < 32 or value > 0xffffffffffffffff:
                raise ValueError('invalid register write')
            if rd:
                event.update(wen=1, rd=rd, wdata=value)
        else:
            match = MEM.match(body)
            if match:
                address = int(match[1], 16)
                if address > 0xffffffffffffffff:
                    raise ValueError('invalid address')
                if match[2] is None:
                    reads.append(address)
                else:
                    writes.append((address, int(match[2], 16)))
            else:
                match = CSR.match(body)
                if match:
                    if opcode != 0x73 or not (f3 in (1, 2, 3, 5, 6, 7) or insn in (0x30200073, 0x10200073)):
                        raise ValueError('CSR metadata on a non-CSR instruction')
                    address, value = int(match[1]), int(match[3], 16)
                    if address > 0xfff or address in csrs or value > 0xffffffffffffffff:
                        raise ValueError('invalid/duplicate CSR metadata')
                    csrs[address] = value
                else:
                    raise ValueError(f'unsupported Spike commit fields: {body!r}')
        body = body[match.end():].strip()
    if len(reads) > 1 or len(writes) > 1:
        raise ValueError('duplicate memory access')
    expected_read = opcode == 3 or (opcode == 0x2f and atomic_op != 3)
    expected_write = opcode == 0x23 or (opcode == 0x2f and atomic_op != 2 and
                                      (atomic_op != 3 or not event['wen'] or event['wdata'] == 0))
    # SC with rd=x0 reports success only through its memory write.
    if opcode == 0x2f and atomic_op == 3 and not event['wen']:
        expected_write = bool(writes)
    if bool(reads) != expected_read or bool(writes) != expected_write:
        raise ValueError('missing/unexpected memory access')
    if reads:
        event['mem_addr'] = reads[0]
    if writes:
        address, value = writes[0]
        if f3 > 3 or (opcode == 0x2f and f3 not in (2, 3)):
            raise ValueError('invalid memory write width')
        width = 1 << f3
        if value >= 1 << (width * 8) or (reads and reads[0] != address):
            raise ValueError('invalid memory write data/address')
        event.update(mem_addr=address, mem_wmask=(1 << width) - 1, mem_wdata=value)
    writes_rd = opcode in (0x37, 0x17, 0x6f, 0x67, 3, 0x13, 0x33, 0x1b, 0x3b, 0x2f) or (
        opcode == 0x73 and f3 in (1, 2, 3, 5, 6, 7))
    rd = (insn >> 7) & 31
    if event['wen'] != int(writes_rd and rd != 0) or (event['wen'] and event['rd'] != rd):
        raise ValueError('missing/unexpected destination register')
    if csrs:
        event['csr_writes'] = csrs
    return event


def read_symbols(path):
    """解析 ELF32/ELF64 静态符号表，返回 {符号名: 地址}。

    只认小端 ELF 的 .symtab。未定义符号（st_shndx == SHN_UNDEF）没有
    地址可言，空名条目也不是符号，两者都跳过。
    """
    data = Path(path).read_bytes()
    if len(data) < 52 or data[:4] != ELF_MAGIC:
        raise ValueError(f'{path}: not an ELF file')
    if data[4] not in (1,2) or data[5] != 1:
        raise ValueError(f'{path}: expected a 32/64-bit little-endian ELF')
    wide = data[4] == 2
    header_size, section_size, symbol_size = (64,64,24) if wide else (52,40,16)
    if len(data) < header_size:
        raise ValueError(f'{path}: truncated ELF header')
    shoff, = struct.unpack_from('<Q' if wide else '<I', data, 40 if wide else 32)
    shentsize, shnum = struct.unpack_from('<HH', data, 58 if wide else 46)
    if not shoff or not shnum or shentsize < section_size:
        raise ValueError(f'{path}: no section header table')
    if shoff + shnum * shentsize > len(data):
        raise ValueError(f'{path}: truncated section header table')
    symbols = {}
    for index in range(shnum):
        header = struct.unpack_from('<IIQQQQIIQQ' if wide else '<10I', data, shoff + index * shentsize)
        if header[1] != SHT_SYMTAB:
            continue
        offset, size, link, entsize = header[4], header[5], header[6], header[9]
        if entsize != symbol_size:
            raise ValueError(f'{path}: symbol entry size {entsize}, expected {symbol_size}')
        if link >= shnum:
            raise ValueError(f'{path}: symbol table has no string table')
        if offset + size > len(data):
            raise ValueError(f'{path}: truncated symbol table')
        strtab, strsize = struct.unpack_from('<QQ' if wide else '<II', data, shoff + link * shentsize + (24 if wide else 16))
        if strtab + strsize > len(data):
            raise ValueError(f'{path}: truncated string table')
        for entry in range(offset, offset + size, symbol_size):
            if wide:
                name, info, _, shndx, value, _ = struct.unpack_from('<IBBHQQ', data, entry)
            else:
                name, value, _, info, _, shndx = struct.unpack_from('<IIIBBH', data, entry)
            # STT_SECTION 的 st_name 按约定索引 .shstrtab 而不是本表链接的字符串
            # 表，拿这个表去解会得到别的符号的名字，直接跳过。
            if not name or shndx == SHN_UNDEF or info & 0xf == STT_SECTION:
                continue
            if name >= strsize:
                raise ValueError(f'{path}: symbol name offset {name} outside string table')
            end = data.find(b'\0', strtab + name, strtab + strsize)
            if end < 0:
                raise ValueError(f'{path}: unterminated symbol name')
            symbols[data[strtab + name:end].decode()] = value
    if not symbols:
        raise ValueError(f'{path}: no .symtab symbols (stripped image?)')
    return symbols


def read_spike(path, stop, xlen=64):
    """Merge Spike disassembly, commit and trap lines, stopping independently at test_done."""
    if xlen not in (32, 64):
        raise ValueError('expected XLEN 32 or 64')
    events, reset, pending = [], [], None
    current_priv, csr_state, last_trap, trap_origin = 3, {}, None, None
    tval_seen = False
    for line_no, line in enumerate(path.read_text().splitlines(), 1):
        line = line.strip()
        if not line:
            continue
        match = HEADER.fullmatch(line)
        if match:
            hart, priv, pc, insn, body = match.groups()
            if int(hart) != 0:
                raise ValueError('expected hart 0')
            pc, insn, priv = int(pc, 16), int(insn, 16), int(priv)
            if pending is not None and pending != (pc, insn):
                raise ValueError('disassembly/commit PC or instruction mismatch')
            pending, last_trap = None, None
            if len(reset) < len(RESET_PCS):
                if pc != RESET_PCS[len(reset)] or priv != 3:
                    raise ValueError('Spike reset ROM changed; expected exactly five known boot PCs')
                reset.append(pc)
                continue
            event = parse_commit(pc, insn, body, priv)
            if trap_origin is not None:
                status = csr_state.get(0x300, 0)
                if priv == 3:
                    status = (status & ~0x1800) | (trap_origin << 11)
                elif priv == 1:
                    status = (status & ~0x100) | (int(trap_origin == 1) << 8)
                else:
                    raise ValueError('trap handler entered U mode')
                csr_state[0x300], trap_origin = status, None
            old_status = csr_state.get(0x300, 0)
            csr_state.update(event.pop('csr_writes', {}))
            current_priv = ((old_status >> 11) & 3 if insn == 0x30200073 else
                            (old_status >> 8) & 1 if insn == 0x10200073 else priv)
            events.append(event)
            continue
        match = EXEC.fullmatch(line)
        if match:
            if pending is not None:
                raise ValueError('instruction without commit/trap')
            pending = tuple(int(value, 16) for value in match.groups())
            last_trap = None
            continue
        match = TRAP.fullmatch(line)
        if match:
            name, pc = match[1], int(match[2], 16)
            if len(reset) != len(RESET_PCS):
                raise ValueError('trap in Spike reset ROM')
            if name.startswith('interrupt #'):
                code = int(name.split('#')[1])
                if pending is not None or code >= xlen - 1:
                    raise ValueError('invalid interrupt boundary/cause')
                event = event_record(pc, priv=current_priv, kind='interrupt',
                                     cause=(1 << (xlen - 1)) | code)
            else:
                if name not in TRAP_CAUSES or pending is None or pending[0] != pc:
                    raise ValueError('unknown trap or missing faulting instruction')
                event = event_record(pc, pending[1], current_priv, 'trap', TRAP_CAUSES[name])
            events.append(event)
            last_trap, pending, trap_origin = event, None, current_priv
            tval_seen = False
            continue
        match = TVAL.fullmatch(line)
        if match:
            if last_trap is None or tval_seen:
                raise ValueError('unexpected/duplicate trap value')
            last_trap['tval'] = int(match[1], 16)
            tval_seen = True
            continue
        if LABEL.fullmatch(line):
            continue
        raise ValueError(f'{path}:{line_no}: unrecognized Spike log line: {line}')
    if len(reset) != len(RESET_PCS) or pending is not None:
        raise ValueError('incomplete Spike instruction log')
    hits = [i for i, e in enumerate(events) if e['type'] == 'commit' and e['pc'] == stop]
    if len(hits) != 1:
        raise ValueError(f'expected exactly one commit at stop PC {stop:#x}, found {len(hits)}')
    return events[:hits[0] + 1]


def read_events(path):
    """Read architectural events in cycle order from an RVT trace."""
    return [event for frame in read_frames(path) for event in frame['events']]


def canonical(e):
    if e.get('type') not in ('commit', 'trap', 'interrupt'):
        raise ValueError('unknown event type')
    result = {'type': e['type']}
    for key in FIELDS:
        if key not in e:
            raise ValueError(f'missing required field: {key}')
        value = e[key]
        result[key] = int(value, 0) if isinstance(value, str) else int(value)
    if result['priv'] not in (0, 1, 3) or result['trap'] != int(e['type'] != 'commit'):
        raise ValueError('invalid privilege/trap flag')
    if result['trap'] and (result['wen'] or result['mem_wmask']):
        raise ValueError('trap event has register/memory side effects')
    if not result['wen']:
        result['rd'] = result['wdata'] = 0
    if not result['mem_wmask']:
        result['mem_wdata'] = 0
    opcode = result['insn'] & 0x7f
    if result['trap'] or opcode not in (3, 0x23, 0x2f) or (
        opcode == 0x2f and result['insn'] >> 27 == 3 and not result['mem_wmask']):
        result['mem_addr'] = 0
    return result


def compare(reference, dut):
    if not reference or len(reference) != len(dut):
        raise ValueError(f'event_count: reference={len(reference)}, DUT={len(dut)}')
    for index, (ref, actual) in enumerate(zip(reference, dut), 1):
        a, b = canonical(ref), canonical(actual)
        differences = {k: {'reference': a[k], 'dut': b[k]} for k in ('type', *FIELDS) if a[k] != b[k]}
        if differences:
            raise ValueError(f'event #{index}, PC={a["pc"]:#010x}: {differences}')


def run(argv, **kwargs):
    """运行外部命令；失败时连 stderr 一起抛出，否则调用方只看到退出码。"""
    command = [str(x) for x in argv]
    proc = subprocess.run(command, timeout=60, **kwargs)
    if proc.returncode != 0:
        detail = proc.stderr.decode(errors='replace').strip() if proc.stderr else ''
        raise ValueError(f'{" ".join(command)} exited {proc.returncode}'
                         + (f'\n{detail}' if detail else ''))
    return proc


def run_case(sim, spike, elf, out, dut_file):
    if not elf.is_file():
        raise ValueError(f'image missing: {elf}; run `make -C programs/testcode`')
    # 符号一次性取全：Spike 靠 tohost 握手退出，靠 test_done 定位截断点。
    symbols = read_symbols(elf)
    missing = [name for name in REQUIRED_SYMBOLS if name not in symbols]
    if missing:
        raise ValueError(f'{elf} lacks {", ".join(missing)}; run `make -C programs/testcode`')
    stop = symbols['test_done']
    out.mkdir(parents=True, exist_ok=True)
    dut_file.parent.mkdir(parents=True, exist_ok=True)
    raw = out / 'spike-commit.log'
    console = out / 'spike-console.log'
    for stale in (dut_file, raw, console):  # 残留产物会让失败的下一次运行被误读
        try:
            stale.unlink()
        except FileNotFoundError:
            pass

    # 模拟器按符号停机，差分从逐拍轨迹提取架构事件。
    # stderr 收下来是为了失败时能报出原因；模拟器的 clock/retired 汇总行也在
    # stderr 上，所以成功时同样转发出去。
    proc = run([sim, elf, '--trace', dut_file, '--stop-pc', 'test_done'],
               stderr=subprocess.PIPE)
    sys.stderr.write(proc.stderr.decode(errors='replace'))
    dut = read_events(dut_file)

    # 不限制指令数：程序写完 tohost 后 Spike 自己退出，退出码 0 即成功信号。
    # 复位 ROM 用了 csrr a0, mhartid，所以 ISA 串必须带 Zicsr。
    xlen = 64 if elf.read_bytes()[4] == 2 else 32
    argv = [spike, f'--isa=RV{xlen}IMA_Zicsr', '-m0x80000000:0x100000',
            '-l', '--log-commits', f'--log={raw}', elf]
    with console.open('w') as log:
        proc = subprocess.run([str(x) for x in argv], stdin=subprocess.DEVNULL,
                              stdout=log, stderr=subprocess.STDOUT, timeout=60)
    output = console.read_text()
    # 这一条几乎总是意味着装了个没开 commitlog 的 Spike，提示直接给出修法。
    if 'enable-commitlog' in output:
        raise ValueError('Spike was built without commit logging; '
                         'rebuild with ./configure --enable-commitlog')
    if proc.returncode != 0:
        raise ValueError(f'Spike exited {proc.returncode}, expected 0 (the tohost '
                         f'handshake); console tail:\n{output[-600:]}')

    reference = read_spike(raw, stop, xlen)
    (out / 'reference-commit.json').write_text(json.dumps(reference, separators=(',', ':')) + '\n')
    compare(reference, dut)
    # 负向检查用同一个比较器：翻掉第一条真正写寄存器的提交，必须被检出。
    wrong = [dict(e) for e in dut]
    index = next((i for i, e in enumerate(wrong) if canonical(e)['wen']), None)
    if index is None:
        wrong[0]['pc'] = hex(int(wrong[0]['pc'], 0) ^ 4)
    else:
        wrong[index]['wdata'] = hex(int(wrong[index]['wdata'], 0) ^ 1)
    try:
        compare(reference, wrong)
    except ValueError:
        pass
    else:
        raise ValueError('negative test did not detect wrong writeback')
    (out / 'run.json').write_text(json.dumps(dict(reference='Spike', command=[str(x) for x in argv],
        sim=str(sim), events=len(dut), commits=sum(e['type'] == 'commit' for e in dut),
        traps=sum(e['type'] == 'trap' for e in dut),
        interrupts=sum(e['type'] == 'interrupt' for e in dut), result='PASS'), indent=2) + '\n')
    print(f'SPIKE DIFFTEST PASS: {elf.stem}: {len(dut)} architectural events matched')
    print('Compared PC, instruction, privilege, register/memory results and trap cause/tval; negative check PASS')
    print(f'Artifacts: {out}')
    print(f'Trace: {dut_file}')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--sim', type=Path, default=ROOT / 'build/simulator',
                        help='被测模拟器，默认 build/simulator；需要 ENABLE_TRACE=ON')
    parser.add_argument('--spike', default=shutil.which('spike'),
                        help='Spike 路径，默认从 PATH 查找')
    selection = parser.add_mutually_exclusive_group()
    selection.add_argument('--elf', type=Path, help='指定测试 ELF，默认使用与模拟器位宽匹配的 riscv_tests.elf')
    selection.add_argument('--suite', action='store_true', help='运行完整差分测试 ELF（默认）')
    parser.add_argument('--out', type=Path,
                        help='全部产物的自定义根目录。默认日志在 out/spike，轨迹在 out/traces/spike')
    args = parser.parse_args()
    if not args.spike:
        parser.error('spike not found in PATH; see tools/README.md')
    sim, spike = args.sim.resolve(), Path(args.spike).resolve()
    custom_out = args.out.resolve() if args.out is not None else None
    out = custom_out or ROOT / 'out/spike'
    traces = custom_out or ROOT / 'out/traces/spike'
    for executable in (sim, spike):
        if not executable.is_file():
            parser.error(f'executable missing: {executable}; see tools/README.md')
    help_text = run([sim, '--help'], stdout=subprocess.PIPE,
                    stderr=subprocess.PIPE).stdout.decode()
    architecture = re.match(r'RV(32|64)IMA simulator', help_text)
    if not architecture or 'tracing disabled' in help_text:
        parser.error('expected a riscv-sim build with ENABLE_TRACE=ON')
    xlen = int(architecture[1])
    directory = ROOT / f'programs/testcode/prebuilt/rv{xlen}'
    elf = args.elf.resolve() if args.elf else directory / 'riscv_tests.elf'
    case = Path(f'rv{xlen}') / elf.stem
    run_case(sim, spike, elf, out / case, traces / case / 'dut.rvt')
    if args.suite:
        print(f'SPIKE SUITE PASS: RV{xlen}')


if __name__ == '__main__':
    try:
        main()
    except (OSError, ValueError, subprocess.SubprocessError) as exc:
        print(f'FAIL: {exc}', file=sys.stderr)
        sys.exit(1)
