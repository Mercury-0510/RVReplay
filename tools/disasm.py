#!/usr/bin/env python3
"""反汇编 RV32IMA/RV64IMA ELF 或小端裸镜像。"""

import argparse
import json
from pathlib import Path
import struct
import sys


def load_instructions():
    # A JSON table inside a classic script can also load from file:// in the viewer.
    source = (Path(__file__).parent / 'lib' / 'riscv_disasm.js').read_text(encoding='utf-8')
    table, _ = json.JSONDecoder().raw_decode(source.split('const instructionTable = ', 1)[1])
    by_opcode = {}
    for name, mask, match, operands, width in table:
        match = int(match, 16)
        by_opcode.setdefault(match & 0x7f, []).append((name, int(mask, 16), match, operands, width))
    return by_opcode


INSTRUCTIONS = load_instructions()
DEFAULT_BASE = 0x80000000


def read_program(path, xlen, base):
    """按地址返回 ELF 可执行段或裸镜像中的指令字。"""
    data = memoryview(path.read_bytes())
    if data[:4] == b'\x7fELF':
        ranges = executable_ranges(data, xlen)
    else:
        if len(data) % 4 or base % 4 or base + len(data) > 1 << xlen:
            raise ValueError(f'{path}: 裸镜像的指令范围无效')
        ranges = [(base, 0, len(data))]
    if not any(size >= 4 for _, _, size in ranges):
        raise ValueError(f'{path}: 镜像没有可反汇编的指令')
    for address, offset, size in ranges:
        # The simulator fetches aligned 32-bit instructions.
        skip = (-address) % 4
        length = max(0, (size - skip) // 4) * 4
        for index, (word,) in enumerate(struct.iter_unpack('<I', data[offset + skip:offset + skip + length])):
            yield address + skip + 4 * index, word


def executable_ranges(data, xlen, *, allow_shared=False):
    wide = xlen == 64
    header = struct.Struct('<16sHHIQQQIHHHHHH' if wide else '<16sHHIIIIIHHHHHH')
    segment = struct.Struct('<IIQQQQQQ' if wide else '<8I')
    if len(data) < header.size or data[4] != (2 if wide else 1) or data[5] != 1:
        raise ValueError('ELF 头无效，或位宽与轨迹不匹配')
    _, kind, machine, _, _, phoff, _, _, _, phentsize, phnum, *_ = header.unpack_from(data)
    if (kind != 2 and not (allow_shared and kind == 3)) or machine != 243:
        raise ValueError('需要 RISC-V ELF 可执行镜像')
    if phentsize != segment.size or phoff + phentsize * phnum > len(data):
        raise ValueError('ELF 程序头表无效')
    ranges = []
    for index in range(phnum):
        fields = segment.unpack_from(data, phoff + index * phentsize)
        if wide:
            kind, flags, offset, address, _, size, _, _ = fields
        else:
            kind, offset, address, _, size, _, flags, _ = fields
        if kind != 1 or not flags & 1 or size == 0:
            continue
        if offset + size > len(data) or address + size > 1 << xlen:
            raise ValueError('ELF 可执行段超出文件或地址范围')
        ranges.append((address, offset, size))
    return ranges


def signed(value, bits):
    sign = 1 << (bits - 1)
    return (value ^ sign) - sign


def operand_values(word, pc, xlen):
    def target(offset, bits):
        return f'0x{(pc + signed(offset, bits)) & ((1 << xlen) - 1):016x}'

    def fence_mask(value):
        return ''.join(letter for bit, letter in ((8, 'i'), (4, 'o'), (2, 'r'), (1, 'w'))
                       if value & bit) or '0'

    source = (word >> 15) & 31
    branch = ((word >> 31) << 12 | ((word >> 7) & 1) << 11 |
              ((word >> 25) & 63) << 5 | ((word >> 8) & 15) << 1)
    jump = ((word >> 31) << 20 | ((word >> 12) & 255) << 12 |
            ((word >> 20) & 1) << 11 | ((word >> 21) & 1023) << 1)
    return {
        'rd': f'x{(word >> 7) & 31}',
        'rs1': f'x{source}',
        'rs2': f'x{(word >> 20) & 31}',
        'imm': signed(word >> 20, 12),
        'upper': f'0x{word >> 12:x}',
        'store': signed((word >> 25) << 5 | ((word >> 7) & 31), 12),
        'branch': target(branch, 13),
        'jump': target(jump, 21),
        'shift': (word >> 20) & (xlen - 1),
        'shiftw': (word >> 20) & 31,
        'aqrl': ('', '.rl', '.aq', '.aqrl')[(word >> 25) & 3],
        'predecessor': fence_mask((word >> 24) & 15),
        'successor': fence_mask((word >> 20) & 15),
        'csr': f'0x{word >> 20:03x}',
        'zimm': source,
    }


def disassemble(word, pc=0, xlen=64):
    if xlen not in (32, 64):
        raise ValueError('xlen must be 32 or 64')
    for name, mask, match, operands, width in INSTRUCTIONS.get(word & 0x7f, ()):
        if (width == 0 or width == xlen) and word & mask == match:
            if not operands:
                return name
            fields = operand_values(word, pc, xlen)
            return name.format_map(fields) + ' ' + operands.format_map(fields)
    return f'.word 0x{word:08x}'


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('image', type=Path, help='ELF 或裸镜像路径')
    parser.add_argument('--xlen', type=int, choices=(32, 64), help='裸镜像位宽，默认 64')
    parser.add_argument('--base', type=lambda value: int(value, 0), help='裸镜像地址，默认 0x80000000')
    args = parser.parse_args()
    try:
        with args.image.open('rb') as stream:
            ident = stream.read(5)
        xlen = args.xlen or 64
        if ident.startswith(b'\x7fELF'):
            if len(ident) != 5 or ident[4] not in (1, 2):
                raise ValueError('ELF 类别无效')
            if args.base is not None:
                raise ValueError('--base 用于裸镜像')
            xlen = args.xlen or (32 if ident[4] == 1 else 64)
        base = args.base if args.base is not None else DEFAULT_BASE
        if base < 0:
            raise ValueError('装载地址必须为非负数')
        for pc, word in read_program(args.image, xlen, base):
            print(f'0x{pc:0{xlen // 4}x}  {word:08x}  {disassemble(word, pc, xlen)}')
        return 0
    except (OSError, ValueError) as error:
        print(error, file=sys.stderr)
        return 2


if __name__ == '__main__':
    sys.exit(main())
