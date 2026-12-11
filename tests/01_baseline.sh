#!/bin/sh
# 基线：模块未加载，内核自己的 OOM killer 接管
set -u
TESTS_DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
. "$TESTS_DIR/lib.sh"
need_root; check_limit; compile_tools; unload; cleanup_hogs
dmesg --clear 2>/dev/null || true
timeout 35 "$BUILD/hog" -r 300 -n baseline-hog >/dev/null 2>&1
echo "HOG_EXIT=$?"
echo "期望：dmesg 出现 Out of memory: Killed process（内核 OOM）"
show
unload; cleanup_hogs
