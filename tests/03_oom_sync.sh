#!/bin/sh
# 纯 OOM 通知路径（阈值关闭），notifier 内同步 SIGKILL
set -u
TESTS_DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
. "$TESTS_DIR/lib.sh"
need_root; check_limit; compile_tools
load threshold_mb=0 sync_kill=1
dmesg --clear 2>/dev/null || true
timeout 35 "$BUILD/hog" -r 300 -n sync-hog >/dev/null 2>&1
echo "HOG_EXIT=$?"
echo "期望：SKOOM KILL ... trigger=oom；oom_events 个位数"
show
cleanup_hogs; unload
