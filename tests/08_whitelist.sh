#!/bin/sh
# 白名单保护：兜底跳过白名单中的进程
set -u
TESTS_DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
. "$TESTS_DIR/lib.sh"
need_root; check_limit; compile_tools
load threshold_mb=0 sync_kill=1 kill_min_rss_mb=1048576
echo "wl-hog,systemd,systemd-journal,sshd" > /sys/module/superkiller_oom/parameters/whitelist
dmesg --clear 2>/dev/null || true
timeout 35 "$BUILD/hog" -r 300 -n wl-hog >/dev/null 2>&1
echo "HOG_EXIT=$?"
echo "期望：SKOOM KILL 的目标不是 wl-hog；随后可出现 circuit breaker"
show
cleanup_hogs; unload
