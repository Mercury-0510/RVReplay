#!/usr/bin/env python3
"""将模拟器阶段日志转换为 CSV；仅使用 Python 标准库。"""
import argparse
import csv
import re
import sys
from pathlib import Path

STAGES = ('IF', 'ID', 'EX', 'MEM', 'WB')
PATTERN = re.compile(r'cycle=(\d+)\s+(IF|ID|EX|MEM|WB)\s+pc=0x([0-9a-fA-F]+)\s+insn=0x([0-9a-fA-F]+)')
SUMMARY = re.compile(r'clock = \d+, retired = \d+')
FIELDS = ('cycle', 'stage', 'pc', 'insn')


def read_trace(path):
    """返回按 cycle、stage 排序的事件；拒绝坏行和重复的阶段事件。"""
    path = Path(path)
    rows = []
    with path.open(encoding='utf-8') as stream:
        for number, line in enumerate(stream, 1):
            line = line.strip()
            if not line or SUMMARY.fullmatch(line):
                continue
            match = PATTERN.fullmatch(line)
            if not match:
                raise ValueError(f'{path}:{number}: 无法识别的轨迹行: {line}')
            cycle, stage, pc, insn = match.groups()
            rows.append(dict(cycle=int(cycle), stage=stage,
                             pc=int(pc, 16), insn=int(insn, 16)))
    seen = set()
    for event in rows:
        if event['cycle'] < 1:
            raise ValueError(f'{path}: 周期必须从 1 开始')
        if event['pc'] > 0xffffffffffffffff or event['insn'] > 0xffffffff:
            raise ValueError(f'{path}: PC 超出 64 位或机器码超出 32 位')
        key = event['cycle'], event['stage']
        if key in seen:
            raise ValueError(f'{path}: 同一拍同一阶段出现重复事件')
        seen.add(key)
    if not rows:
        raise ValueError(f'{path}: 没有阶段事件，请用 --stage-trace 运行模拟器'
                         f'（构建需 ENABLE_TRACE=ON）')
    return sorted(rows, key=lambda e: (e['cycle'], STAGES.index(e['stage'])))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('input', help='--stage-trace 生成的原始日志')
    parser.add_argument('-o', '--output', required=True, help='输出 CSV 文件')
    args = parser.parse_args()
    try:
        events = read_trace(args.input)
        output = Path(args.output)
        if output.suffix.lower() != '.csv':
            raise ValueError('输出扩展名必须是 .csv')
        output.parent.mkdir(parents=True, exist_ok=True)
        with output.open('w', encoding='utf-8', newline='') as stream:
            writer = csv.DictWriter(stream, fieldnames=FIELDS)
            writer.writeheader()
            for event in events:
                writer.writerow(dict(event, pc=f"0x{event['pc']:016x}", insn=f"0x{event['insn']:08x}"))
        print(f'导出 {len(events)} 个阶段事件 → {args.output}')
        return 0
    except (OSError, ValueError) as error:
        print(error, file=sys.stderr)
        return 2


if __name__ == '__main__':
    sys.exit(main())
