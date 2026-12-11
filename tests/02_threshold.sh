#!/bin/sh
# 默认阈值 10MB 触发，双目标（最大 + 增长最快）
set -u
TESTS_DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
. "$TESTS_DIR/lib.sh"
need_root; check_limit; compile_tools
load
dmesg --clear 2>/dev/null || true
sh "$PROJ/tools/run_crisis.sh"
sleep 15
echo "期望：reason=largest-rss / fastest-growth，trigger=low-mem"
show
cleanup_hogs; unload
