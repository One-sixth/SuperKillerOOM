#!/bin/sh
# 在生产机（有完整内核头文件）注册并编译 DKMS 模块
# 用法：sudo sh tools/install_dkms.sh [内核版本，默认 uname -r]
set -eu

PROJ=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
NAME=superkiller-oom
VER=0.1
DST=/usr/src/${NAME}-${VER}
KVER=${1:-$(uname -r)}

if [ "$(id -u)" -ne 0 ]; then
    echo "请用 sudo 运行" >&2
    exit 1
fi
if ! command -v dkms >/dev/null 2>&1; then
    echo "未安装 dkms：sudo apt-get install -y dkms" >&2
    exit 1
fi

# 只拷贝源码与 dkms.conf，不带构建产物
mkdir -p "$DST"
cp "$PROJ/dkms.conf" "$DST/"
rm -rf "$DST/src"
cp -r "$PROJ/src" "$DST/src"
find "$DST/src" -type f \( -name '*.o' -o -name '*.ko' -o -name '.*.cmd' \
    -o -name 'Module.symvers' -o -name 'modules.order' -o -name '*.mod' \
    -o -name '*.mod.c' \) -delete

echo "DKMS 源码目录：$DST（内核 $KVER）"
dkms add -m "$NAME" -v "$VER" || true
dkms build -m "$NAME" -v "$VER" -k "$KVER"
dkms install -m "$NAME" -v "$VER" -k "$KVER" --force
depmod -a "$KVER"

echo "== 配置开机自动加载 =="
install -D -m 644 "$PROJ/config/modules-load.d/superkiller-oom.conf" \
    /etc/modules-load.d/superkiller-oom.conf
install -D -m 644 "$PROJ/config/modprobe.d/superkiller-oom.conf" \
    /etc/modprobe.d/superkiller-oom.conf
echo "完成。下次启动自动加载；当前可手动：sudo modprobe superkiller_oom"
