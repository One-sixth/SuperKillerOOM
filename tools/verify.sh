#!/bin/sh
# 汇总验证信息
echo "=== 模块状态 ==="
grep -E 'superkiller_oom|skoom' /proc/modules || echo '(未加载)'
echo
echo "=== 内核日志（SKOOM / OOM） ==="
dmesg | grep -E 'SKOOM|Out of memory|oom-kill|oom_reaper|Killed process|Memory cgroup' | tail -40
echo
echo "=== proc 接口 ==="
cat /proc/superkiller_oom 2>/dev/null || echo '(无 /proc/superkiller_oom)'
echo
echo "=== 内存 ==="
free -m
