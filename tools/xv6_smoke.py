#!/usr/bin/env python3
"""Boot the pinned xv6 kernel on a disk copy and validate shell commands."""

import argparse
import json
import math
import os
from pathlib import Path
import re
import selectors
import shutil
import signal
import subprocess
import time


class Console:
    def __init__(self, process, log, timeout):
        self.process, self.log, self.timeout = process, log, timeout
        self.pending = bytearray()
        self.selector = selectors.DefaultSelector()
        self.selector.register(process.stdout, selectors.EVENT_READ)

    def prompt(self):
        deadline = time.monotonic() + self.timeout
        while True:
            match = re.search(rb'(?:^|\n)\$ ', self.pending)
            if match:
                result = bytes(self.pending[:match.end()]).decode('utf-8', errors='replace')
                del self.pending[:match.end()]
                return result.replace('\r', '')
            remaining = deadline - time.monotonic()
            if remaining <= 0:
                raise RuntimeError('timed out waiting for xv6 shell prompt')
            if not self.selector.select(min(remaining, 1)):
                continue
            data = os.read(self.process.stdout.fileno(), 65536)
            if not data:
                raise RuntimeError(f'simulator exited before shell prompt (code {self.process.poll()})')
            self.log.write(data)
            self.log.flush()
            self.pending.extend(data)

    def command(self, command):
        self.process.stdin.write((command + '\n').encode())
        self.process.stdin.flush()
        return self.prompt()

    def close(self):
        self.selector.close()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--sim', type=Path, default=Path('build/sim'))
    parser.add_argument('--kernel', type=Path, default=Path('out/xv6/kernel/kernel'))
    parser.add_argument('--disk', type=Path, default=Path('out/xv6/fs.img'))
    parser.add_argument('--out', type=Path, default=Path('out/xv6-run'))
    parser.add_argument('--usertest', action='append', default=[],
                        help='run a named usertests case after the shell checks; repeatable')
    parser.add_argument('--timeout', type=float, default=1200,
                        help='wall-clock timeout per prompt, in seconds')
    parser.add_argument('--max-cycles', type=int, default=20000000000)
    args = parser.parse_args()
    if not math.isfinite(args.timeout) or args.timeout <= 0 or args.max_cycles <= 0:
        parser.error('timeout and max-cycles must be positive')
    for path in (args.sim, args.kernel, args.disk):
        if not path.is_file():
            parser.error(f'file not found: {path}')
    for name in args.usertest:
        if not re.fullmatch(r'[a-zA-Z0-9_]+', name):
            parser.error(f'invalid usertest name: {name}')
    disk_copy = args.out / 'fs.img'
    if disk_copy.resolve() == args.disk.resolve() or (
            disk_copy.exists() and disk_copy.samefile(args.disk)):
        parser.error('output disk must differ from the source disk')
    try:
        args.out.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(args.disk, disk_copy)
    except OSError as error:
        parser.error(str(error))
    command = [str(args.sim.resolve()), str(args.kernel.resolve()), '--disk', str(disk_copy),
               '--ram-size', '134217728', '--max-cycles', str(args.max_cycles), '--stop-pc', 'panic']
    summary = {'command': command, 'checks': [], 'passed': False}
    started = time.monotonic()
    process = None
    console = None
    with (args.out / 'console.log').open('wb') as output, (args.out / 'result.log').open('wb') as errors:
        try:
            process = subprocess.Popen(command, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                       stderr=errors)
            console = Console(process, output, args.timeout)
            boot = console.prompt()
            if 'init: starting sh' not in boot:
                raise RuntimeError('shell prompt appeared without init startup message')
            print('PASS: boot reached xv6 shell', flush=True)
            checks = [('echo stage6', '\nstage6\n'), ('ls', 'README'), ('cat README', 'xv6'),
                      ('echo disk-ok > stage6.txt', None), ('cat stage6.txt', '\ndisk-ok\n')]
            checks += [(f'usertests {name}', 'ALL TESTS PASSED') for name in args.usertest]
            for cmd, expected in checks:
                response = console.command(cmd)
                if expected and expected not in response:
                    raise RuntimeError(f'{cmd}: expected {expected!r}; got {response!r}')
                if cmd.startswith('usertests ') and f'test {cmd.split()[1]}:' not in response:
                    raise RuntimeError(f'{cmd}: named test did not run')
                if 'FAILED' in response or 'panic:' in response:
                    raise RuntimeError(f'{cmd}: guest reported failure')
                summary['checks'].append({'command': cmd, 'output': response})
                print(f'PASS: {cmd}', flush=True)
            summary['passed'] = True
        except (OSError, RuntimeError, subprocess.SubprocessError) as error:
            summary['error'] = str(error)
            print(f'FAIL: {error}', flush=True)
        except KeyboardInterrupt:
            summary['error'] = 'interrupted by user'
            print('FAIL: interrupted by user', flush=True)
        finally:
            if console:
                console.close()
            if process:
                if process.poll() is None:
                    process.send_signal(signal.SIGINT)
                try:
                    code = process.wait(timeout=10)
                except subprocess.TimeoutExpired:
                    process.kill()
                    code = process.wait()
                # Drain the final short console tail after the controlled stop.
                output.write(process.stdout.read())
                process.stdout.close()
                process.stdin.close()
                summary['returncode'] = code
                if summary['passed'] and code != 128 + signal.SIGINT:
                    summary['passed'] = False
                    summary['error'] = f'unexpected shutdown code: {code}'
    summary['elapsed_seconds'] = round(time.monotonic() - started, 3)
    (args.out / 'summary.json').write_text(json.dumps(summary, indent=2, ensure_ascii=False) + '\n')
    print(f'Artifacts: {args.out.resolve()}', flush=True)
    return 0 if summary['passed'] else 1


if __name__ == '__main__':
    raise SystemExit(main())
