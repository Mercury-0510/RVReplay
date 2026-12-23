#!/bin/sh
set -eu

repo_dir=$(CDPATH= cd "$(dirname "$0")/../.." && pwd -P)
default_source="$repo_dir/out/sources/xv6"
xv6_dir="$default_source"
output_dir="$repo_dir/out/sources/xv6-user"
tool_prefix=${TOOLPREFIX:-riscv64-unknown-elf-}
disk=
source_set=0
with_initcode=1

usage() {
    cat <<'USAGE'
用法: prepare-user-sources.sh [DISK] [选项]

生成 xv6 用户态源码包：磁盘镜像中的用户程序，以及内核内嵌的 initcode。

  DISK                    录制时使用的 xv6 磁盘镜像
  --disk FILE             同上
  --source-root DIR       与镜像对应的 xv6 源码目录（默认 out/sources/xv6）
  --output DIR            输出目录（默认 out/sources/xv6-user）
  --tool-prefix PREFIX    交叉工具链前缀（默认 $TOOLPREFIX 或 riscv64-unknown-elf-）
  --no-initcode           跳过构建和打包 initcode
  -h, --help              显示本说明

默认镜像按 out/xv6/run/fs.img、源码目录 fs.img、programs/xv6/prebuilt/fs.img
的顺序查找。指定 --source-root 时不会自动检出或修改该源码目录；首次使用建议
先执行 ./programs/xv6/prepare-source.sh。
USAGE
}

while [ $# -gt 0 ]; do
    case "$1" in
        --disk)
            [ $# -ge 2 ] || { printf '--disk 需要参数\n' >&2; exit 2; }
            disk=$2
            shift 2
            ;;
        --source-root)
            [ $# -ge 2 ] || { printf '--source-root 需要参数\n' >&2; exit 2; }
            xv6_dir=$2
            source_set=1
            shift 2
            ;;
        --output)
            [ $# -ge 2 ] || { printf '--output 需要参数\n' >&2; exit 2; }
            output_dir=$2
            shift 2
            ;;
        --tool-prefix)
            [ $# -ge 2 ] || { printf '--tool-prefix 需要参数\n' >&2; exit 2; }
            tool_prefix=$2
            shift 2
            ;;
        --no-initcode)
            with_initcode=0
            shift
            ;;
        -h|--help)
            usage
            exit 0
            ;;
        -*)
            printf '未知选项：%s\n' "$1" >&2
            usage >&2
            exit 2
            ;;
        *)
            if [ -n "$disk" ]; then
                printf '只能指定一个磁盘镜像：%s\n' "$1" >&2
                exit 2
            fi
            disk=$1
            shift
            ;;
    esac
done

if [ "$source_set" -eq 1 ]; then
    if [ ! -d "$xv6_dir" ]; then
        printf '找不到 xv6 源码目录：%s\n' "$xv6_dir" >&2
        exit 2
    fi
    xv6_dir=$(CDPATH= cd "$xv6_dir" && pwd -P)
    if [ "$xv6_dir" = "$default_source" ]; then
        "$repo_dir/programs/xv6/prepare-source.sh"
    fi
else
    "$repo_dir/programs/xv6/prepare-source.sh"
fi

if [ -z "$disk" ]; then
    if [ "$source_set" -eq 1 ] && [ -f "$xv6_dir/fs.img" ]; then
        disk="$xv6_dir/fs.img"
    elif [ -f "$repo_dir/out/xv6/run/fs.img" ]; then
        disk="$repo_dir/out/xv6/run/fs.img"
    else
        disk="$repo_dir/programs/xv6/prebuilt/fs.img"
    fi
fi
if [ ! -f "$disk" ]; then
    printf '找不到 xv6 磁盘镜像：%s\n' "$disk" >&2
    exit 2
fi

if [ "$with_initcode" -eq 1 ]; then
    if [ ! -f "$xv6_dir/Makefile" ] || [ ! -f "$xv6_dir/user/initcode.S" ]; then
        printf '源码目录不含 xv6 Makefile 或 user/initcode.S；可加 --no-initcode 跳过 initcode。\n' >&2
        exit 2
    fi
    if ! make -C "$xv6_dir" TOOLPREFIX="$tool_prefix" user/initcode; then
        printf '无法构建 user/initcode.out；需要支持 RISC-V 的 GCC 和 binutils，或用 --no-initcode 跳过。\n' >&2
        exit 1
    fi
fi

python3 "$repo_dir/tools/xv6_source_map.py" "$disk" \
    --source-root "$xv6_dir" \
    --addr2line "${tool_prefix}addr2line" \
    -o "$output_dir"

if [ "$with_initcode" -eq 1 ]; then
    python3 "$repo_dir/tools/source_map.py" "$xv6_dir/user/initcode.out" \
        --source-root "$xv6_dir" \
        --addr2line "${tool_prefix}addr2line" \
        -o "$output_dir/initcode.rvs"
    printf '用户态源码包位于 %s（含 initcode.rvs）\n' "$output_dir"
else
    printf '用户态源码包位于 %s（未生成 initcode.rvs）\n' "$output_dir"
fi
