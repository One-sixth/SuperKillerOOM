#!/bin/sh
# 在 WSL 内运行：用当前运行中内核的配置准备完整内核构建树
# 只需在首次构建或内核升级后执行
set -eu

KROOT=${SKOOM_KROOT:-/home/twd/skoom-kernel}
KDIR=$(find "$KROOT" -maxdepth 1 -type d -name 'WSL2-Linux-Kernel-*' | head -n 1)

if [ -z "$KDIR" ]; then
    echo "找不到内核源码树，先下载 WSL2-Linux-Kernel 源码到 $KROOT" >&2
    exit 1
fi

cd "$KDIR"
zcat /proc/config.gz > .config
# 保留与运行内核完全一致的 LOCALVERSION，否则 vermagic 不匹配无法 insmod
make olddefconfig
make -j"$(nproc)" modules_prepare
echo "内核树准备完成：$KDIR"
