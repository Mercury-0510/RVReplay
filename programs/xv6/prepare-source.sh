#!/bin/sh
set -eu

repo_dir=$(CDPATH= cd "$(dirname "$0")/../.." && pwd -P)
xv6_dir="$repo_dir/out/sources/xv6"
xv6_commit=5a1a4d45a44cfba61c0343a2d99c73c3c1790457
xv6_patch="$repo_dir/programs/xv6/rv64ima.patch"

mkdir -p "$repo_dir/out/sources"
if [ ! -e "$xv6_dir" ]; then
    git clone https://github.com/mit-pdos/xv6-riscv.git "$xv6_dir"
    git -C "$xv6_dir" checkout --detach "$xv6_commit"
fi

if [ ! -e "$xv6_dir/.git" ] ||
   [ "$(git -C "$xv6_dir" rev-parse HEAD)" != "$xv6_commit" ]; then
    printf '请检查 %s 是否为配套的 xv6 版本 %s。\n' "$xv6_dir" "$xv6_commit" >&2
    exit 1
fi

if git -C "$xv6_dir" apply --reverse --check "$xv6_patch" 2>/dev/null; then
    printf 'xv6 补丁已应用，复用已有源码。\n'
else
    git -C "$xv6_dir" apply "$xv6_patch"
fi
printf 'xv6 源码位于 %s\n' "$xv6_dir"
