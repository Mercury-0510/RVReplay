#!/usr/bin/env python3
"""Build a local source replay bundle from a RISC-V ELF with DWARF."""

import argparse
import hashlib
import json
from pathlib import Path
import re
import shutil
import struct
import subprocess
import sys
import tempfile

from disasm import executable_ranges


ADDRESS = re.compile(r'^0x[0-9a-fA-F]+$')
LOCATION = re.compile(r'^(.+):(\d+)(?: \(discriminator \d+\))?$')


def is_relative_to(path, other):
    """Path.is_relative_to 的兼容实现（Python 3.9+ 的内置方法）。"""
    try:
        path.relative_to(other)
    except ValueError:
        return False
    return True


def resolve_lines(tool, elf, segments):
    """Ask addr2line once for every aligned instruction address."""
    addresses = ''.join(f'{pc:x}\n' for start, code in segments
                        for pc in range(start, start + len(code), 4))
    result = subprocess.run([tool, '-a', '-f', '-i', '-e', str(elf.resolve())],
                            input=addresses, encoding='utf-8', errors='replace',
                            stdout=subprocess.PIPE, stderr=subprocess.PIPE, check=True)
    pc = None
    stack = []
    function = None
    for text in result.stdout.splitlines():
        if ADDRESS.fullmatch(text):
            if pc is not None and stack:
                yield pc, stack
            pc, stack, function = int(text, 16), [], None
        elif function is None:
            function = text
        else:
            match = LOCATION.fullmatch(text)
            if match and match[1] != '??' and int(match[2]):
                stack.append((match[1], int(match[2]), function if function != '??' else ''))
            function = None
    if pc is not None and stack:
        yield pc, stack


def source_file(path, root, prefix):
    original = Path(path)
    if prefix is not None and is_relative_to(original, prefix):
        original = original.relative_to(prefix)
    parts = original.parts[1:] if original.is_absolute() else original.parts
    if root:
        # Prefer the longest suffix within the selected tree for remapped build paths.
        for index in range(len(parts)):
            candidate = (root / Path(*parts[index:])).resolve()
            if is_relative_to(candidate, root) and candidate.is_file():
                return candidate.relative_to(root).as_posix(), candidate
    display = original.name if original.is_absolute() else original.as_posix()
    return display, None


def parse_alias(value):
    try:
        runtime, link, size = (int(field, 0) for field in value.split(':'))
    except ValueError as error:
        raise argparse.ArgumentTypeError('使用 RUNTIME:ELF_PC:SIZE，地址和长度可用 0x 前缀') from error
    if min(runtime, link) < 0 or size <= 0 or (runtime | link | size) & 3:
        raise argparse.ArgumentTypeError('别名地址和长度需按 4 字节对齐，长度为正')
    return runtime, link, size


def build_bundle(elf, output, root, prefix, aliases, addr2line):
    data = elf.read_bytes()
    if data[:4] != b'\x7fELF' or len(data) < 5 or data[4] not in (1, 2):
        raise ValueError('需要带调试信息的 RISC-V ELF')
    xlen = 32 if data[4] == 1 else 64
    segments = []
    for address, offset, size in sorted(executable_ranges(data, xlen, allow_shared=True)):
        start = (address + 3) & ~3
        length = (address + size - start) & ~3
        if length > 0:
            code_start = offset + start - address
            if segments and segments[-1][0] + len(segments[-1][1]) > start:
                raise ValueError('ELF 可执行段地址重叠')
            segments.append((start, data[code_start:code_start + length]))
    if not segments:
        raise ValueError('ELF 没有可执行指令')

    manifest = {'image': elf.name, 'xlen': xlen, 'sha256': hashlib.sha256(data).hexdigest(),
                'segments': [], 'ranges': [], 'files': [], 'aliases': []}
    payload = bytearray()
    for start, code in segments:
        manifest['segments'].append([hex(start), len(payload), len(code)])
        payload.extend(code)

    last_end = 0
    for runtime, link, size in sorted(aliases):
        if runtime < last_end or runtime + size > 1 << xlen:
            raise ValueError('运行时别名地址重叠或超出位宽')
        if not any(start <= link and link + size <= start + len(code) for start, code in segments):
            raise ValueError('别名目标必须位于 ELF 可执行段内')
        manifest['aliases'].append([hex(runtime), hex(runtime + size), hex(link)])
        last_end = runtime + size

    files = {}
    for pc, stack in resolve_lines(addr2line, elf, segments):
        frames = []
        for path, line, function in stack:
            if path not in files:
                name, source = source_file(path, root, prefix)
                files[path] = len(manifest['files'])
                content = source.read_bytes() if source else b''
                manifest['files'].append([name, len(payload) if source else None, len(content)])
                payload.extend(content)
            frames.append([files[path], line, function])
        ranges = manifest['ranges']
        if ranges and ranges[-1][1] == hex(pc) and ranges[-1][2] == frames:
            ranges[-1][1] = hex(pc + 4)
        else:
            ranges.append([hex(pc), hex(pc + 4), frames])
    if not manifest['ranges']:
        raise ValueError('ELF 未提供可用的 DWARF 行号。请用 -g 重新构建并保留调试信息。')

    # The manifest is small and source files stay individually seekable in the browser.
    header = json.dumps(manifest, ensure_ascii=False, separators=(',', ':')).encode()
    if output.resolve() == elf.resolve():
        raise ValueError('输出路径必须与输入 ELF 不同')
    with tempfile.TemporaryDirectory(dir=output.parent) as staging:
        staged = Path(staging) / output.name
        with staged.open('wb') as stream:
            stream.write(struct.pack('<4sI', b'RVS1', len(header)))
            stream.write(header)
            stream.write(payload)
        staged.replace(output)
    return manifest


def main():
    parser = argparse.ArgumentParser(description='从带 DWARF 的 ELF 生成源码回放包')
    parser.add_argument('elf', type=Path)
    parser.add_argument('-o', '--output', type=Path, required=True, help='输出 .rvs 文件')
    parser.add_argument('--source-root', type=Path, help='同次构建的源码目录')
    parser.add_argument('--source-prefix', type=Path, help='移除 DWARF 路径中的构建机目录前缀')
    parser.add_argument('--alias', action='append', default=[], type=parse_alias,
                        metavar='RUNTIME:ELF_PC:SIZE', help='添加运行时虚拟别名')
    parser.add_argument('--addr2line', help='指定 GNU addr2line 可执行文件')
    args = parser.parse_args()
    try:
        root = args.source_root.resolve(strict=True) if args.source_root else None
        if root and not root.is_dir():
            raise ValueError('源码路径必须是目录')
        tool = args.addr2line or shutil.which('riscv64-unknown-elf-addr2line') or 'addr2line'
        manifest = build_bundle(args.elf, args.output, root, args.source_prefix, args.alias, tool)
    except subprocess.CalledProcessError as error:
        print(error.stderr.strip() or str(error), file=sys.stderr)
        return 2
    except (OSError, ValueError) as error:
        print(error, file=sys.stderr)
        return 2
    included = sum(offset is not None for _, offset, _ in manifest['files'])
    print(f"{args.output} · {len(manifest['ranges'])} 个地址区间 · {included}/{len(manifest['files'])} 个源码文件")
    return 0


if __name__ == '__main__':
    sys.exit(main())
