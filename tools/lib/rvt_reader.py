"""Decode columnar RVT1 and RVT2 simulator traces from a gzip stream."""

import gzip
import struct
import zlib

BLOCK_CYCLES = 4096
STAGE_START = 11
STAGE_FIELDS = 14
STAGES = ('IF', 'ID', 'EX', 'MEM', 'WB')
STATES = (None, 'advance', 'waiting', 'held', 'flushed', 'retired', 'trap')
CSRS = (
    'mstatus', 'sstatus', 'mie', 'mip', 'sie', 'sip', 'mideleg', 'medeleg', 'satp',
    'mtvec', 'mepc', 'mcause', 'mtval', 'mscratch', 'stvec', 'sepc', 'scause', 'stval',
    'sscratch', 'mcounteren', 'scounteren',
)
CSR_START = STAGE_START + len(STAGES) * STAGE_FIELDS
FIELDS = CSR_START + len(CSRS)
PREDICTION_MODES = ('none', 'static', '1bit', '2bit')
FLOW_KINDS = {0x63: 'branch', 0x6f: 'jal', 0x67: 'jalr'}
EX_RESOLVED = 1 << 14
EX_TAKEN = 1 << 15
EX_MISS = 1 << 16
IF_FLOW = 1 << 21
WB_BRANCH = 1 << 18
WB_MISS = 1 << 19
WB_TAKEN = 1 << 20
WORD_MASK = (1 << 64) - 1


def read_exact(read, size):
    data = read(size)
    if len(data) != size:
        raise ValueError('truncated RVT block')
    return data


def read_varint(read):
    word = 0
    for shift in range(0, 64, 7):
        part = read_exact(read, 1)[0]
        if shift == 63 and part > 1:
            raise ValueError('RVT integer exceeds 64 bits')
        word |= (part & 127) << shift
        if part < 128:
            return word
    raise ValueError('unterminated RVT integer')


def read_block(read, count, field_count=FIELDS):
    modes = read_exact(read, (field_count + 3) // 4)
    if field_count % 4 and modes[-1] >> (2 * (field_count % 4)):
        raise ValueError('reserved RVT column bits are set')
    zero = (0,) * count
    columns = []
    for field in range(field_count):
        mode = (modes[field // 4] >> (2 * (field % 4))) & 3
        if mode == 0:
            columns.append(zero)
            continue
        if mode == 3:
            raise ValueError('invalid RVT column mode')
        column = []
        previous = 0
        for _ in range(count):
            word = read_varint(read)
            if mode == 1:
                previous ^= word
            else:
                previous = (previous + ((word >> 1) ^ -(word & 1))) & WORD_MASK
            column.append(previous)
        columns.append(column)
    return zip(*columns)


def memory_instruction(insn):
    return (insn & 0x7f) in (0x03, 0x23, 0x2f)


def decode_stage(fields, index, word_hex):
    state, pc, insn, cause, tval, rs1, rs2, imm, rd, csr, result, left, va, pa = fields
    if not state:
        return None
    stage = dict(pc=word_hex(pc), insn=f'0x{insn:08x}', state=STATES[state])
    if cause:
        stage.update(cause=cause - 1, tval=word_hex(tval))
    elif (index == 1 and state == 1) or (index == 2 and state in (1, 2)):
        stage.update(rs1_value=word_hex(rs1), rs2_value=word_hex(rs2), imm=word_hex(imm))
        if rd:
            stage['rd'] = rd
        if insn & 0x7f == 0x73 and insn >> 12 & 7:
            stage['csr_addr'] = f'0x{csr:03x}'
        if index == 2:
            stage.update(result=word_hex(result), ex_cycles_left=left)
    elif ((index == 3 and state in (1, 2)) or index == 4) and memory_instruction(insn):
        stage.update(va=word_hex(va), pa=word_hex(pa))
    return stage


def flow_kind(stage):
    kind = FLOW_KINDS.get(int(stage['insn'], 0) & 0x7f) if stage else None
    if not kind:
        raise ValueError('invalid RVT control-flow instruction')
    return kind


def decode_branch(row, word_hex, stages, flags, event, prediction):
    dynamic = prediction in ('1bit', '2bit')
    fetch = resolve = retire = None
    if flags & IF_FLOW:
        kind = flow_kind(stages['IF'])
        fetch = dict(kind=kind, pc=stages['IF']['pc'], predicted=word_hex(row[1]),
                     counter=(flags >> 17) & 3 if dynamic and kind == 'branch' else None)
    if flags & EX_RESOLVED:
        kind = flow_kind(stages['EX'])
        predicted, actual = map(word_hex, row[FIELDS:FIELDS + 2])
        resolve = dict(kind=kind, pc=stages['EX']['pc'], predicted=predicted, actual=actual,
                       taken=bool(flags & EX_TAKEN), miss=predicted != actual,
                       counter=(flags >> 19) & 3 if dynamic and kind == 'branch' else None)
    if event & WB_BRANCH:
        if flow_kind(stages['WB']) != 'branch' or stages['WB']['state'] != 'retired':
            raise ValueError('invalid RVT retired branch')
        retire = dict(pc=stages['WB']['pc'], miss=bool(event & WB_MISS), taken=bool(event & WB_TAKEN))
        retire['from'] = (event >> 21) & 3 if dynamic else None
        retire['to'] = (event >> 23) & 3 if dynamic else None
    return dict(fetch=fetch, resolve=resolve, retire=retire)


def decode_frame(row, xlen, cycle, retired, prediction=None):
    pc, next_pc, flags, time, irq_lines, tlb, reservation, width, event, wdata, store = row[:STAGE_START]
    branch_trace = prediction is not None
    if flags >> (22 if branch_trace else 14) or event >> (25 if branch_trace else 18):
        raise ValueError('reserved RVT frame bits are set')
    if ((flags & EX_MISS and not flags & EX_RESOLVED) or
            (event >> 18 and not event & WB_BRANCH)):
        raise ValueError('invalid RVT branch event')

    mask = (1 << xlen) - 1

    def word_hex(value):
        return f'0x{value & mask:0{xlen // 4}x}'

    stages = {}
    for index, name in enumerate(STAGES):
        start = STAGE_START + index * STAGE_FIELDS
        stages[name] = decode_stage(row[start:start + STAGE_FIELDS], index, word_hex)
    wb_state, wb_pc, wb_insn, wb_cause, wb_tval, *_, wb_va, _ = row[CSR_START - STAGE_FIELDS:CSR_START]
    retire = wb_state == 5
    retired += retire
    priv = flags & 3
    rd = event & 31
    mem_width = (event >> 5) & 15
    irq = (event >> 9) & 127

    def event_record(kind, priv, pc, insn=0, rd=0, wdata=0, addr=0, mem_mask=0, data=0, cause=0, tval=0):
        trap = kind != 'commit'
        result = dict(type=kind, seq=retired, priv=priv, pc=f'0x{pc:016x}', insn=f'0x{insn:08x}',
                      wen=int(bool(rd)), rd=rd, wdata=f'0x{wdata:016x}', mem_addr=f'0x{addr:016x}',
                      mem_wmask=mem_mask, mem_wdata=f'0x{data:016x}', trap=trap, cause=cause,
                      tval=f'0x{tval:016x}')
        if trap:
            result['cause_hex'] = word_hex(cause)
        return result

    events = []
    if retire:
        events.append(event_record('commit', priv, wb_pc, wb_insn, rd, wdata,
                                   wb_va, (1 << mem_width) - 1, store))
    elif wb_state:
        events.append(event_record('trap', priv, wb_pc, wb_insn, addr=wb_va,
                                   cause=wb_cause - 1, tval=wb_tval))
    if irq:
        events.append(event_record('interrupt', (event >> 16) & 3, pc,
                                   cause=(1 << (xlen - 1)) | (irq - 1)))

    control = dict(
        stall=(None, 'ID', 'EX', 'MEM', 'IRQ')[(flags >> 6) & 7],
        flush=(None, 'ID', 'EX', 'MEM', 'WB')[(flags >> 9) & 7],
        time=f'0x{time:016x}', irq_lines=word_hex(irq_lines),
        csr={name: word_hex(value) for name, value in zip(CSRS, row[CSR_START:FIELDS]) if value},
    )
    if xlen == 64:
        control['tlb_generation'] = f'0x{tlb:016x}'
    if width:
        control['reservation'] = dict(pa=word_hex(reservation), width=width)
    frame = dict(cycle=cycle, xlen=xlen, pc=word_hex(pc), next_pc=word_hex(next_pc),
                 retired=retired, priv=(flags >> 12) & 3, redirect=(None, 'EX', 'control')[(flags >> 2) & 3],
                 halted=bool(flags & 16), irq_draining=bool(flags & 32),
                 stages=stages, events=events, control=control)
    if branch_trace:
        frame['branch_prediction'] = prediction
        if flags & (IF_FLOW | EX_RESOLVED) or event & WB_BRANCH:
            frame['branch'] = decode_branch(row, word_hex, stages, flags, event, prediction)
    return frame


def read_frames(path):
    """Yield one decoded frame at a time with a bounded decompression buffer."""
    cycle = retired = 0
    try:
        with gzip.open(path, 'rb') as input_file:
            read = input_file.read
            header = read_exact(read, 5)
            xlen = header[4]
            version = header[:4]
            if version not in (b'RVT1', b'RVT2') or xlen not in (32, 64):
                raise ValueError('invalid RVT header')
            prediction = None
            field_count = FIELDS
            if version == b'RVT2':
                mode = read_exact(read, 1)[0]
                if mode >= len(PREDICTION_MODES):
                    raise ValueError('invalid RVT branch prediction mode')
                prediction = PREDICTION_MODES[mode]
                field_count += 2
            while True:
                count, = struct.unpack('<H', read_exact(read, 2))
                if count == 0:
                    if read(1):
                        raise ValueError('trailing data after RVT terminator')
                    break
                if count > BLOCK_CYCLES:
                    raise ValueError('invalid RVT block length')
                for row in read_block(read, count, field_count):
                    cycle += 1
                    frame = decode_frame(row, xlen, cycle, retired, prediction)
                    retired = frame['retired']
                    yield frame
    except (ValueError, IndexError, EOFError, OSError, zlib.error) as error:
        raise ValueError(f'{path}: invalid RVT trace near cycle {cycle + 1} ({error})') from error
