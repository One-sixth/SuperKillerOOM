#!/bin/sh
# 移除 DKMS 模块（先 modprobe -r，再从 DKMS 树移除）
# 用法：sudo sh tools/uninstall_dkms.sh [内核版本，默认 uname -r]
set -eu

NAME=superkiller-oom
VER=0.1
DST=/usr/src/${NAME}-${VER}
KVER=${1:-$(uname -r)}

if [ "$(id -u)" -ne 0 ]; then
    echo "请用 sudo 运行" >&2
    exit 1
fi

rm -f /etc/modules-load.d/superkiller-oom.conf /etc/modprobe.d/superkiller-oom.conf
modprobe -r superkiller_oom 2>/dev/null || true
modprobe -r dstate_stuck 2>/dev/null || true
dkms remove -m "$NAME" -v "$VER" -k "$KVER" --all || true
rm -rf "$DST"
echo "已移除 DKMS 模块；系统 OOM 恢复为内核默认行为"
