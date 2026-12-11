#!/bin/sh
# 无合格受害者：常规候选全被 RSS 门槛过滤，按启动时间兜底杀最新进程
set -u
TESTS_DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
. "$TESTS_DIR/lib.sh"
need_root; check_limit; compile_tools
load threshold_mb=0 sync_kill=1 kill_min_rss_mb=1048576
dmesg --clear 2>/dev/null || true
timeout 35 "$BUILD/hog" -r 300 -n fb-hog >/dev/null 2>&1
echo "HOG_EXIT=$?"
echo "期望：SKOOM KILL ... reason=newest-fallback"
show
cleanup_hogs; unload
