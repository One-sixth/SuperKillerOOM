#!/bin/sh
# Debian / Ubuntu 一键安装并启动 SuperKillerOOM（通过 DKMS）
# 用法：sudo sh install.sh
# 可选参数：sudo env SKOOM_PARAMS="threshold_mb=10 sync_kill=1" sh install.sh
set -eu

PROJ=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
NAME=superkiller-oom
VER=0.1
DST=/usr/src/${NAME}-${VER}
KVER=$(uname -r)

if [ "$(id -u)" -ne 0 ]; then
    echo "请用 sudo 运行：sudo sh install.sh" >&2
    exit 1
fi
if [ ! -f /etc/debian_version ]; then
    echo "仅支持 Debian / Ubuntu（未找到 /etc/debian_version）" >&2
    exit 1
fi
if [ ! -r /proc/config.gz ] && [ ! -d "/lib/modules/${KVER}/build" ]; then
    echo "内核 ${KVER} 缺少完整头文件，请先安装 linux-headers-${KVER}" >&2
fi

echo "== 安装编译依赖 =="
apt-get update
apt-get install -y dkms build-essential "linux-headers-${KVER}"

echo "== 部署 DKMS 源码到 ${DST} =="
mkdir -p "$DST"
cp "$PROJ/dkms.conf" "$DST/"
rm -rf "$DST/src"
cp -r "$PROJ/src" "$DST/src"
find "$DST/src" -type f \( -name '*.o' -o -name '*.ko' -o -name '.*.cmd' \
    -o -name 'Module.symvers' -o -name 'modules.order' -o -name '*.mod' \
    -o -name '*.mod.c' \) -delete

echo "== DKMS 注册 / 编译 / 安装（内核 ${KVER}）=="
dkms add -m "$NAME" -v "$VER" || true
dkms build -m "$NAME" -v "$VER" -k "$KVER"
dkms install -m "$NAME" -v "$VER" -k "$KVER" --force
depmod -a "$KVER"

echo "== 配置开机自动加载 =="
install -D -m 644 "$PROJ/config/modules-load.d/superkiller-oom.conf" \
    /etc/modules-load.d/superkiller-oom.conf
install -D -m 644 "$PROJ/config/modprobe.d/superkiller-oom.conf" \
    /etc/modprobe.d/superkiller-oom.conf

echo "== 启动模块 =="
modprobe -r superkiller_oom 2>/dev/null || true
# shellcheck disable=SC2086
modprobe superkiller_oom ${SKOOM_PARAMS:-}
sleep 1

echo "== 状态 =="
grep -E 'superkiller_oom|dstate_stuck' /proc/modules || true
cat /proc/superkiller_oom 2>/dev/null || true
echo "安装完成（版本 ${VER}）。卸载：sudo sh uninstall.sh"
