#!/bin/sh
# 20 次 insmod / rmmod 压力，检查引用计数与卸载竞态
set -u
TESTS_DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
. "$TESTS_DIR/lib.sh"
need_root; check_limit; compile_tools
unload
dmesg --clear 2>/dev/null || true
fail=0
for i in $(seq 1 20); do
    insmod "$KO" sync_kill=1 2>/dev/null || fail=$((fail+1))
    rmmod superkiller_oom 2>/dev/null || fail=$((fail+1))
done
echo "RELOAD_FAIL=$fail"
grep -E 'superkiller_oom' /proc/modules || echo '(模块未加载)'
echo "期望：RELOAD_FAIL=0 且 dmesg 无 BUG/Oops/WARNING"
show
