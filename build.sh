#!/bin/sh
# 在 WSL 内运行：编译内核模块
# 用法：sh build.sh
set -eu

PROJ=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
KROOT=${SKOOM_KROOT:-/home/twd/skoom-kernel}
KDIR=$(find "$KROOT" -maxdepth 1 -type d -name 'WSL2-Linux-Kernel-*' | head -n 1)

if [ -z "$KDIR" ]; then
    echo "找不到内核源码树，先运行 prepare_tree.sh" >&2
    exit 1
fi
if [ ! -f "$KDIR/.config" ]; then
    echo "内核树未配置，先运行 prepare_tree.sh" >&2
    exit 1
fi

# 注意：源码树 Module.symvers 缺失（未全量编 modules），modpost 的未定义符号
# 只能降级为警告；运行内核会自行解析这些导出符号，实测可正常 insmod。
rm -f "$PROJ/src"/*.o "$PROJ/src"/*.ko "$PROJ/src"/Module.symvers \
      "$PROJ/src"/modules.order "$PROJ/src"/.*.cmd

mkdir -p "$PROJ/build"
make -C "$KDIR" M="$PROJ/src" KBUILD_MODPOST_WARN=1 modules
cp "$PROJ/src/superkiller_oom.ko" "$PROJ/src/dstate_stuck.ko" "$PROJ/build/"
echo "产物：$PROJ/build/superkiller_oom.ko 与 $PROJ/build/dstate_stuck.ko"
modinfo "$PROJ/build/superkiller_oom.ko" | grep -E 'vermagic|license'
