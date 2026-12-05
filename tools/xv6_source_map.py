#!/usr/bin/env python3
"""Build user source replay bundles from the ELF files in an xv6 disk image."""

import argparse
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import tempfile

from source_map import build_bundle


BLOCK_SIZE = 1024
DIRECT_BLOCKS = 12
INODE = struct.Struct('<4HI13I')
DIRENT = struct.Struct('<H14s')


def user_images(image):
    def block(number):
        start = number * BLOCK_SIZE
        if number < 1 or start + BLOCK_SIZE > len(image):
            raise ValueError('xv6 文件系统块超出磁盘范围')
        return image[start:start + BLOCK_SIZE]

    magic, size, _, inode_count, _, _, inode_start, _ = struct.unpack_from('<8I', block(1))
    if magic != 0x10203040 or size * BLOCK_SIZE > len(image):
        raise ValueError('需要与预置 xv6 版本兼容的磁盘镜像')
    per_block = BLOCK_SIZE // INODE.size

    def inode(number, kind):
        if not 0 < number < inode_count:
            raise ValueError('xv6 inode 编号超出范围')
        offset = (number % per_block) * INODE.size
        actual_kind, _, _, _, length, *blocks = INODE.unpack_from(block(inode_start + number // per_block), offset)
        if actual_kind != kind:
            return b''
        count = (length + BLOCK_SIZE - 1) // BLOCK_SIZE
        addresses = blocks[:min(count, DIRECT_BLOCKS)]
        if count > DIRECT_BLOCKS:
            indirect = count - DIRECT_BLOCKS
            if indirect > BLOCK_SIZE // 4:
                raise ValueError('xv6 inode 超出支持的文件大小')
            addresses.extend(struct.unpack_from('<' + 'I' * indirect, block(blocks[DIRECT_BLOCKS])))
        return b''.join(block(address) for address in addresses)[:length]

    directory = inode(1, 1)
    if not directory or len(directory) % DIRENT.size:
        raise ValueError('xv6 根目录格式无效')
    for number, raw_name in DIRENT.iter_unpack(directory):
        name = raw_name.rstrip(b'\0')
        if not number or name in (b'', b'.', b'..') or b'/' in name or b'\0' in name:
            continue
        data = inode(number, 2)
        if data.startswith(b'\x7fELF'):
            yield name.decode('utf-8'), data


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('disk', type=Path, help='录制时使用的 xv6 磁盘镜像')
    parser.add_argument('--source-root', type=Path, required=True, help='同次构建的 xv6 源码目录')
    parser.add_argument('-o', '--output', type=Path, required=True, help='用户态 .rvs 文件的输出目录')
    parser.add_argument('--addr2line', default=shutil.which('riscv64-unknown-elf-addr2line') or 'addr2line')
    args = parser.parse_args()

    try:
        args.output.mkdir(parents=True, exist_ok=True)
        with tempfile.TemporaryDirectory() as directory:
            staging = Path(directory)
            root = staging / 'source'
            images = staging / 'elf'
            images.mkdir()
            for name in ('user', 'kernel'):
                shutil.copytree(args.source_root / name, root / name)
            stubs = root / 'user/usys.S'
            if not stubs.exists():
                stubs.write_bytes(subprocess.check_output(['perl', str(root / 'user/usys.pl')]))

            count = 0
            failed = False
            for name, data in user_images(args.disk.read_bytes()):
                elf = images / name
                elf.write_bytes(data)
                output = args.output / (name + '.rvs')
                try:
                    manifest = build_bundle(elf, output, root, None, [], args.addr2line)
                except ValueError as error:
                    print(f'{name} · {error}', file=sys.stderr)
                    failed = True
                    continue
                files = manifest['files']
                included = sum(offset is not None for _, offset, _ in files)
                print(f'{output} · {included}/{len(files)} 个源码文件')
                count += 1
            if not count:
                raise ValueError('镜像的根目录没有可生成源码包的用户 ELF')
            return 2 if failed else 0
    except (OSError, ValueError, subprocess.CalledProcessError) as error:
        print(error, file=sys.stderr)
        return 2


if __name__ == '__main__':
    sys.exit(main())
