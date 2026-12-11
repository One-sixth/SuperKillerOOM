#!/bin/sh
# Debian / Ubuntu 一键卸载 SuperKillerOOM（恢复内核默认 OOM）
# 用法：sudo sh uninstall.sh
set -eu

NAME=superkiller-oom
VER=0.1
DST=/usr/src/${NAME}-${VER}
KVER=$(uname -r)

if [ "$(id -u)" -ne 0 ]; then
    echo "请用 sudo 运行：sudo sh uninstall.sh" >&2
    exit 1
fi

echo "== 取消开机自动加载 =="
rm -f /etc/modules-load.d/superkiller-oom.conf /etc/modprobe.d/superkiller-oom.conf

echo "== 卸载模块 =="
modprobe -r superkiller_oom 2>/dev/null || true
modprobe -r dstate_stuck 2>/dev/null || true

echo "== 移除 DKMS 注册 =="
dkms remove -m "$NAME" -v "$VER" -k "$KVER" --all 2>/dev/null || true
dkms remove -m "$NAME" -v "$VER" --all 2>/dev/null || true
rm -rf "$DST"
depmod -a "$KVER" 2>/dev/null || true

echo "已卸载。系统 OOM 恢复为内核默认行为。"
grep -E 'superkiller_oom|dstate_stuck' /proc/modules || echo '(模块未加载)'
