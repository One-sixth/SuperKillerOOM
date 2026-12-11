#!/bin/sh
# 运行时切 dry_run=1：模块只打印，内核 OOM 必须接管
set -u
TESTS_DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
. "$TESTS_DIR/lib.sh"
need_root; check_limit; compile_tools
load threshold_mb=0 sync_kill=1
echo 1 > /sys/module/superkiller_oom/parameters/dry_run
dmesg --clear 2>/dev/null || true
timeout 35 "$BUILD/hog" -r 300 -n dryhog >/dev/null 2>&1
echo "HOG_EXIT=$?"
echo "期望：SKOOM dry-run 决策 + 内核 Out of memory: Killed process（无短路）"
show
cleanup_hogs; unload
