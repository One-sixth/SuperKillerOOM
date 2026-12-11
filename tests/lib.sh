#!/bin/sh
# 公共函数：各测试脚本先设置 TESTS_DIR 再 source 本文件
PROJ=$(CDPATH= cd -- "$TESTS_DIR/.." && pwd)
BUILD="$PROJ/build"
KO="$BUILD/superkiller_oom.ko"
DKO="$BUILD/dstate_stuck.ko"

need_root() {
    [ "$(id -u)" -eq 0 ] || { echo "请用 sudo 运行" >&2; exit 1; }
}

check_limit() {
    total=$(awk '/MemTotal/{print $2}' /proc/meminfo)
    if [ "$total" -gt 2500000 ]; then
        echo "WSL 未限制内存（${total} kB）。请先在 Windows 的 .wslconfig 设 memory=2048MB 并 wsl --shutdown" >&2
        exit 1
    fi
}

compile_tools() {
    mkdir -p "$BUILD"
    gcc -O2 -o "$BUILD/hog" "$PROJ/tools/hog.c" || exit 1
    gcc -O2 -o "$BUILD/dstate_probe" "$PROJ/tools/dstate_probe.c" || exit 1
    gcc -O2 -o "$BUILD/cuda_hog" "$PROJ/tools/cuda_hog.c" \
        -L/usr/lib/wsl/lib -lcuda -Wl,-rpath,/usr/lib/wsl/lib 2>/dev/null || true
    [ -f "$KO" ] || { echo "缺少 $KO，请先运行 sh build.sh" >&2; exit 1; }
}

unload() {
    rmmod superkiller_oom 2>/dev/null || true
    rmmod dstate_stuck 2>/dev/null || true
}

load() {
    unload
    insmod "$KO" "$@"
}

cleanup_hogs() {
    for n in hog-big hog-fast baseline-hog sync-hog dryhog fb-hog wl-hog normal-hog dstate-probe cuda-hog; do
        pkill -9 -x "$n" 2>/dev/null || true
    done
}

show() {
    echo "--- dmesg（SKOOM / OOM）---"
    dmesg | grep -E 'SKOOM|Out of memory: Killed process' | tail -15
    echo "--- /proc/superkiller_oom ---"
    cat /proc/superkiller_oom 2>/dev/null | head -5 || echo '(未加载)'
}
