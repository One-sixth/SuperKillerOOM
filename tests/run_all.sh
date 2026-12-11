#!/bin/sh
# 依次跑完所有 WSL 专项 OOM 测试
set -u
TESTS_DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
. "$TESTS_DIR/lib.sh"
need_root; check_limit; compile_tools

for t in "$TESTS_DIR"/0*.sh "$TESTS_DIR"/10_*.sh; do
    echo
    echo "================ $(basename "$t") ================"
    sh "$t" || echo "FAIL: $t"
    unload
    cleanup_hogs
    sleep 2
done

echo
echo "全部测试结束。记得恢复 Windows 的 .wslconfig 并 wsl --shutdown。"
