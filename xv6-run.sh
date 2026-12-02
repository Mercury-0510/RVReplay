#!/usr/bin/env bash
set -euo pipefail

cd -- "$(dirname -- "${BASH_SOURCE[0]}")"
mkdir -p out/xv6-run
cp out/xv6/fs.img out/xv6-run/fs.img
exec ./build/sim out/xv6/kernel/kernel --disk out/xv6-run/fs.img \
    --ram-size 134217728 --max-cycles 20000000000
