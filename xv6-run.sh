#!/usr/bin/env bash
set -euo pipefail

cd -- "$(dirname -- "${BASH_SOURCE[0]}")"
bundle=programs/xv6/prebuilt
mkdir -p out/xv6-run
run_dir=$(mktemp -d out/xv6-run/session.XXXXXX)
cp "$bundle/fs.img" "$run_dir/fs.img"
printf 'xv6 disk: %s\n' "$run_dir/fs.img" >&2
exec ./build/sim "$bundle/kernel.elf" --disk "$run_dir/fs.img" \
    --ram-size 134217728 --max-cycles 20000000000
