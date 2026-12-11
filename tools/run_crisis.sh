#!/bin/sh
# 在 WSL 内运行：制造内存危机，验证 SuperKillerOOM 接管
# 前置条件：WSL 已限制内存（.wslconfig memory=2048MB），模块已 insmod
#   big:  256MB/s 增长到 900MB 后驻留 —— 期望成为"内存最大"被杀
#   fast: 96MB/s 持续无限增长        —— 期望成为"增长最快"被杀
set -u

PROJ=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
mkdir -p "$PROJ/build"
gcc -O2 -o "$PROJ/build/hog" "$PROJ/tools/hog.c" || exit 1
HOG="$PROJ/build/hog"

dmesg --clear 2>/dev/null || true
: > /tmp/skoom-big.log
: > /tmp/skoom-fast.log

"$HOG" -r 256 -m 900 -n hog-big   >>/tmp/skoom-big.log  2>&1 &
BIG=$!
"$HOG" -r 96 -n hog-fast           >>/tmp/skoom-fast.log 2>&1 &
FAST=$!
echo "big_pid=$BIG fast_pid=$FAST"
echo "观察：dmesg -w  或  cat /proc/superkiller_oom"
echo "结束后清理：kill -9 $BIG $FAST 2>/dev/null || true"
