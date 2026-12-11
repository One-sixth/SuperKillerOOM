#!/bin/sh
# CUDA 驱动通讯进程：持续 cuMemsetD8 制造 ioctl，验证强杀与显存释放
set -u
TESTS_DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
. "$TESTS_DIR/lib.sh"
need_root; check_limit; compile_tools
[ -x "$BUILD/cuda_hog" ] || { echo "cuda_hog 编译失败（需要 WSL libcuda.so）" >&2; exit 1; }
load threshold_mb=0 sync_kill=1
dmesg --clear 2>/dev/null || true
echo "GPU before:"; nvidia-smi --query-gpu=memory.used --format=csv,noheader
timeout 30 "$BUILD/cuda_hog" -v 1024 -m 1200 >/dev/null 2>&1
echo "HOG_EXIT=$?"
echo "GPU after:"; nvidia-smi --query-gpu=memory.used --format=csv,noheader
echo "期望：SKOOM KILL cuda-hog ... sigret=0，显存回落"
show
cleanup_hogs; unload
