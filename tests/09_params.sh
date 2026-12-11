#!/bin/sh
# 运行时参数校验：非法写入必须被拒，合法写入被接受并审计
set -u
TESTS_DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
. "$TESTS_DIR/lib.sh"
need_root; check_limit; compile_tools
load
dmesg --clear 2>/dev/null || true
for pair in "min_interval_ms:0" "min_interval_ms:6000" "sample_ms:0" "ignore_comm:aaaaaaaaaaaaaaaaaaaa"; do
    p=${pair%%:*}; v=${pair#*:}
    if echo "$v" > "/sys/module/superkiller_oom/parameters/$p" 2>/dev/null; then
        echo "FAIL: $p=$v 竟被接受"
    else
        echo "OK: $p=$v 被拒绝"
    fi
done
echo 300 > /sys/module/superkiller_oom/parameters/min_interval_ms && echo "OK: min_interval_ms=300 被接受"
echo "期望：dmesg 有 SKOOM param 审计行"
show
unload
