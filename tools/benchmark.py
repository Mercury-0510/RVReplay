#!/usr/bin/env python3
"""Measure RV64 replay workloads and verify identical UART, counters and RVT2 data."""

import argparse
import gzip
import hashlib
from pathlib import Path
import resource
import statistics
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
XV6 = ROOT / 'programs/xv6/prebuilt'
WORKLOADS = {
    'donut': [ROOT / 'programs/testcode/prebuilt/rv64/donut.elf'],
    'xv6': [XV6 / 'kernel.elf', '--ram-size', '134217728',
            '--disk', XV6 / 'fs.img', '--disk-readonly'],
}


def cpu_time():
    usage = resource.getrusage(resource.RUSAGE_CHILDREN)
    return usage.ru_utime + usage.ru_stime


def trace_digest(path):
    digest = hashlib.sha256()
    with gzip.open(path, 'rb') as stream:
        for chunk in iter(lambda: stream.read(1024 * 1024), b''):
            digest.update(chunk)
    return digest.digest()


def run(sim, program, cycles, trace):
    command = [sim, *program, '--max-cycles', str(cycles)]
    if trace:
        command += ['--trace', trace]
    start = cpu_time()
    result = subprocess.run(list(map(str, command)), stdin=subprocess.DEVNULL,
                            stdout=subprocess.PIPE, stderr=subprocess.PIPE)
    elapsed = cpu_time() - start
    status = result.stderr.decode().strip()
    if result.returncode != 3 or not status.startswith(f'clock={cycles} '):
        raise RuntimeError(f'{sim} failed to reach the cycle limit\n{status}')
    return elapsed, (result.stdout, status, trace_digest(trace) if trace else None)


def benchmark(name, cycles, trace, args):
    simulators = [args.sim] if not args.baseline else [args.baseline, args.sim]
    times = [[] for _ in simulators]
    expected = None
    for iteration in range(args.repeat):
        # Reverse the order each round to reduce sensitivity to machine load.
        order = range(len(simulators))
        for index in (reversed(order) if iteration % 2 else order):
            elapsed, observed = run(simulators[index], WORKLOADS[name], cycles, trace)
            if expected is None:
                expected = observed
            elif observed != expected:
                fields = ('UART', 'statistics', 'RVT')
                differences = [k for k, a, b in zip(fields, expected, observed) if a != b]
                raise RuntimeError(f'{name} mismatch in {", ".join(differences)}')
            times[index].append(elapsed)

    medians = [statistics.median(samples) for samples in times]
    mode = 'trace' if trace else 'run'
    costs = ' -> '.join(f'{value:.4f} s' for value in medians)
    speedup = f'  {medians[0] / medians[-1]:.2f}x' if args.baseline else ''
    print(f'{name:5} {mode:5} {cycles:>10,} cycles  {costs}  '
          f'{cycles / medians[-1] / 1e6:.2f} Mcycles/s{speedup}', flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--sim', type=Path, default=ROOT / 'build/simulator')
    parser.add_argument('--baseline', type=Path, help='reference simulator built with the same options')
    parser.add_argument('--cycles', type=int, default=10000000, help='cycles without recording')
    parser.add_argument('--trace-cycles', type=int, default=500000, help='use 0 to skip recording')
    parser.add_argument('--repeat', type=int, default=5)
    args = parser.parse_args()
    if args.repeat < 1 or args.cycles < 1 or args.trace_cycles < 0:
        parser.error('cycles and repeat must be positive and trace-cycles must be nonnegative')
    print(f'Median process CPU time over {args.repeat} runs. Includes startup and guest I/O.')
    with tempfile.TemporaryDirectory() as directory:
        for name in WORKLOADS:
            benchmark(name, args.cycles, None, args)
            if args.trace_cycles:
                benchmark(name, args.trace_cycles, Path(directory) / 'trace.rvt', args)


if __name__ == '__main__':
    main()
