# WSL 专项 OOM 测试集

所有脚本在 **WSL2 Debian** 内运行，需 root。运行前把 WSL 内存限制到 2GB：

```powershell
# Windows PowerShell
# 在 %USERPROFILE%\.wslconfig 追加 [wsl2] memory=2048MB
wsl --shutdown
```

脚本会检查 `MemTotal`，超过 2.5GB 时拒绝运行，避免撑爆 Windows 宿主。测试完恢复 `.wslconfig`（删掉 `[wsl2]` 段）并 `wsl --shutdown`。

## 用法

```sh
sudo sh tests/01_baseline.sh        # 单项
sudo sh tests/run_all.sh            # 全部（每项前后自动清理）
```

每项脚本自己做 `insmod` / `rmmod` 和 hog 清理；输出看 dmesg 与 `/proc/superkiller_oom`。测试程序源码在 `tools/`，编译产物落到 `build/`（持久路径，避免 `/tmp` 被 systemd 清理）。

## 场景

| 脚本 | 场景 | 期望 |
|---|---|---|
| `01_baseline.sh` | 模块未加载，内核自己 OOM | 内核 `Out of memory: Killed process` |
| `02_threshold.sh` | 默认阈值（10MB）触发 | `reason=largest-rss` / `fastest-growth`，`trigger=low-mem` |
| `03_oom_sync.sh` | `threshold_mb=0`，纯 OOM 通知 | `trigger=oom`，`oom_events` 个位数 |
| `04_dry_run.sh` | `dry_run=1` 切到运行时 | 模块只打印，内核 OOM 接管 |
| `05_fallback.sh` | 所有进程 RSS 门槛不满足 | `reason=newest-fallback` |
| `06_stuck_dstate.sh` | D 状态受害者 | `stuck after 3000ms`，按启动时间换人 |
| `07_cuda.sh` | CUDA 驱动通讯进程 | SIGKILL 生效，显存回落 |
| `08_whitelist.sh` | 白名单保护 | 兜底跳过白名单进程 |
| `09_params.sh` | 非法参数写入 | `EINVAL`，原值保留 |
| `10_reload.sh` | 20 次装卸压力 | 无失败、无 oops |
