#!/bin/sh
# D 状态卡住受害者：SIGKILL 后仍在 D+，超时标记 stuck 并按启动时间换人
set -u
TESTS_DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
. "$TESTS_DIR/lib.sh"
need_root; check_limit; compile_tools
load threshold_mb=0 sync_kill=1 stuck_timeout_ms=3000
insmod "$DKO" sleep_ms=15000
dmesg --clear 2>/dev/null || true
"$BUILD/dstate_probe" -m 120 >/tmp/skoom-dstate.log 2>&1 & D=$!
sleep 1
echo 1 > /proc/superkiller_oom
sleep 3.5
echo "--- 此刻 victim 状态（期望 D+）---"
ps -p "$D" -o pid,stat,comm --no-headers || echo gone
echo 1048576 > /sys/module/superkiller_oom/parameters/kill_min_rss_mb
python3 -c "import ctypes,time; b=ctypes.create_string_buffer(2500*1024*1024); time.sleep(20)" >/dev/null 2>&1 & Y=$!
sleep 7
echo "期望：SKOOM victim ... stuck after 3000ms，随后换杀下一个"
show
kill -9 "$D" "$Y" 2>/dev/null || true
cleanup_hogs; unload
