# SuperKillerOOM 0.1

English version: [`README_EN.md`](README_EN.md)

Linux 内核模块接管系统全局 OOM：让内核自己的 OOM killer「跳过」，改由本项目策略执行击杀。

**定位**：WSL2 环境下的研究原型，不是生产守护。所有验证都在 2GB 限额的 WSL2 Debian 中完成。

**许可证**：项目脚本/测试/文档为 MIT（见 `LICENSE`）；`src/` 下的内核模块源码因调用 GPL-only 内核导出符号，保留 `SPDX-License-Identifier: GPL-2.0` 与 `MODULE_LICENSE("GPL")`。版本历史见 `CHANGELOG.md`。

## 功能概览

- **双触发**：内核全局 OOM 通知，或 `si_mem_available()`（页数，**不含 swap**）低于 `threshold_mb`。
- **双目标击杀**：RSS 最大进程 + RSS 增长最快进程；同一轮允许两个都杀。
- **每轮至少杀一个**：1 秒内连续 OOM 通知算一轮；常规候选全不合格时，按 `start_time` 杀启动最晚的进程（`reason=newest-fallback`）。
- **卡住换人**：被杀进程超过 `stuck_timeout_ms` 仍未退出则标记 `stuck`，后续选择跳过它、换启动第二晚的，依次类推；每个卡住受害者只升级一次，避免风暴里反复换人。
- **先杀后记**：击杀日志在 `send_sig()` 之后写，带 `trigger=` 与 `sigret=`。
- **安全闸**：只有「确实杀了」或「刚真正杀过、还在等内存释放」才短路内核 OOM；`dry_run` 或无合格候选时交回内核 OOM，避免分配器无限重试。

默认豁免：PID 1、内核线程、`oom_score_adj == -1000`、`ignore_comm` 匹配的进程，以及 RSS 低于 64MB 的进程。

## 工作原理

内核 `mm/oom_kill.c` 的 `out_of_memory()`：

```c
blocking_notifier_call_chain(&oom_notify_list, 0, &freed);
if (freed > 0 && !is_sysrq_oom(oc))
        return true;   /* 内核 OOM 选 victim 被完全跳过 */
```

模块注册 `register_oom_notifier()`（`EXPORT_SYMBOL_GPL`）。默认 `sync_kill=1` 时，回调先用 kthread 采样缓存的候选**同步投递 SIGKILL**，再按安全闸决定是否置 `freed`。只拿 `task_struct` 引用，不碰 mm、不等待退出——内存释放走进程退出路径异步完成。`sync_kill=0` 可回退到旧版「回调只唤醒 kthread 异步击杀」。

kthread 始终每 200ms 采样，在 `task_lock` 下读 `p->mm` 并用 `get_mm_rss()` 取 RSS（刻意不在 RCU 内调会睡眠的 `mmput`），按 tgid 存哈希表并计算 `ΔRSS/Δt`。

## 目录

| 路径 | 说明 |
|---|---|
| `src/superkiller_oom.c` | 主内核模块源码 |
| `src/dstate_stuck.c` | 测试模块：`read()` 进入有界不可中断睡眠，模拟卡住 victim |
| `src/Makefile` / `Makefile` | kbuild 构建文件 |
| `prepare_tree.sh` | 用运行中内核的 `/proc/config.gz` 准备完整内核构建树（WSL 手工路径） |
| `build.sh` | WSL 手工编译两个模块并输出到 `build/` |
| `dkms.conf` | DKMS 配置：两个模块，`/updates/superkiller-oom`，AUTOINSTALL |
| `tools/install_dkms.sh` / `tools/uninstall_dkms.sh` | 生产机 DKMS 注册/编译/安装与移除 |
| `install.sh` / `uninstall.sh` | Debian / Ubuntu 一键安装并启动 / 一键卸载（DKMS） |
| `config/modules-load.d/` / `config/modprobe.d/` | 开机自动加载配置与模块启动参数 |
| `tests/` | WSL 专项花式 OOM 测试集（`run_all.sh` 一键跑完） |
| `LICENSE` / `CHANGELOG.md` | MIT 许可证说明与 0.1 版本变更记录 |
| `tools/hog.c` | 用户态吃内存程序（可控速率/上限） |
| `tools/cuda_hog.c` | CUDA 驱动通讯压测（只依赖 `libcuda.so`，无需 nvcc） |
| `tools/dstate_probe.c` | D 状态测试进程（占内存后 `read()` 卡住设备） |
| `tools/run_crisis.sh` | 双 hog 内存危机压测脚本 |
| `tools/verify.sh` | 汇总 dmesg / proc / 内存状态 |
| `安装配置指导.md` | 从零构建、加载与故障排查步骤 |
| `docs/健壮性测试记录.md` | 10 组场景、CUDA、D 状态与两轮复审的实测记录 |
| `MEMORY.md` | 项目记忆（架构、改进历史、约定） |

## 快速开始

完整步骤见 [`安装配置指导.md`](安装配置指导.md)。最短路径：

```sh
# WSL 内：准备内核树并编译
sh prepare_tree.sh
sh build.sh

# 加载（先试 dry_run，只打印不杀）
sudo insmod build/superkiller_oom.ko dry_run=1
echo 1 | sudo tee /proc/superkiller_oom
cat /proc/superkiller_oom
sudo rmmod superkiller_oom

# 正式接管
sudo insmod build/superkiller_oom.ko
sh tools/run_crisis.sh
sh tools/verify.sh
```

压测前必须在 Windows 侧 `.wslconfig` 设 `memory=2048MB` 并 `wsl --shutdown`，测完恢复。详见安装配置指导。

**开机自动加载**（Debian/Ubuntu 一键安装时自动部署）：`install.sh` 会把 `config/modules-load.d/superkiller-oom.conf` 装到 `/etc/modules-load.d/`，把 `config/modprobe.d/superkiller-oom.conf` 装到 `/etc/modprobe.d/`，由 `systemd-modules-load.service` 在开机早期加载模块并应用参数。`uninstall.sh` 会清理这两个文件。`dkms.conf` 的 `AUTOINSTALL=yes` 只负责内核升级后重编译，不等于开机加载。

## 模块参数

| 参数 | 默认 | 含义 |
|---|---|---|
| `threshold_mb` | 10 | 可用内存阈值（MB，不含 swap） |
| `sample_ms` | 200 | 采样周期（毫秒） |
| `min_interval_ms` | 250 | 按轮限速：两轮击杀最小间隔（毫秒），50~5000 |
| `release_wait_ms` | 1000 | 短路内核 OOM 后等待内存释放的最长时间（毫秒），100~5000；超时熔断交还内核 |
| `growth_min_kbps` | 512 | 增长速率低于该 KB/s 不参与「增长最快」 |
| `growth_min_rss_mb` | 64 | RSS 小于该 MB 不参与「增长最快」 |
| `kill_min_rss_mb` | 64 | RSS 小于该 MB 一律不杀 |
| `dry_run` | 0 | 1=只打印决策不发 SIGKILL |
| `sync_kill` | 1 | 1=notifier 内同步 SIGKILL；0=回退 kthread 异步 |
| `stuck_timeout_ms` | 3000 | 被杀进程超过该毫秒仍存活则标记卡住并跳过，100~60000 |
| `ignore_comm` | 空 | 按 comm 前缀豁免单个进程名（长度 ≤15） |
| `whitelist` | `systemd,systemd-journal,sshd` | 逗号分隔的 comm 白名单（完全匹配），最长 256 字符 |

所有数值/字符串参数在加载期和 sysfs 运行时写入时都会做范围校验（`module_param_cb`），非法写入返回 `EINVAL` 并保留原值；参数变更会写 dmesg 审计行。`oom_score_adj < 0` 的进程也一律豁免。

运行中可改：`echo 9999 | sudo tee /sys/module/superkiller_oom/parameters/threshold_mb`。

## 观测与日志

击杀日志格式（在 SIGKILL 之后写）：

```
[...] SKOOM KILL: <comm>[<pid>] reason=<largest-rss|fastest-growth|newest-fallback> metric=<...> trigger=<源> sigret=0
```

`trigger`：`force`（写 `/proc/superkiller_oom`）、`oom`（OOM 通知）、`low-mem`（扫描阈值），多个成立会拼成 `oom+low-mem`。`sigret=0` 表示信号投递成功。

`/proc/superkiller_oom` 可读状态、写 `1` 强制一轮；包含 `oom_events`、`kill_events`、最近 victim 和全部参数值（含 `sync_kill`）。

## 验证脚本

- `tools/run_crisis.sh`：起 `hog-big`（256MB/s 到 900MB）与 `hog-fast`（96MB/s 无限涨），期望分别命中「最大」与「增长最快」。
- `tools/verify.sh`：打印模块状态、相关 dmesg、proc 状态和 `free -m`。
- D 状态：`sudo insmod build/dstate_stuck.ko sleep_ms=15000`，再跑 `build/dstate_probe -m 120`，可验证 SIGKILL 后仍处 `D+`、超时标记 `stuck` 并换下一个目标。
- CUDA：`gcc -O2 -o build/cuda_hog tools/cuda_hog.c -L/usr/lib/wsl/lib -lcuda -Wl,-rpath,/usr/lib/wsl/lib`，再跑 `build/cuda_hog -v 1024 -m 1200`。

## 生产化状态

已完成三项关键加固（经实机验证）：

1. **运行时参数校验**：所有数值/字符串参数用 `module_param_cb` 钳制，非法写入被拒绝；`dry_run` 在运行时切换后也绝不短路内核 OOM。
2. **服务白名单**：默认豁免 `systemd` / `systemd-journal` / `sshd`，支持逗号分隔的多 comm 白名单与 `oom_score_adj < 0` 全豁免；兜底会跳过白名单进程。
3. **释放确认与熔断**：短路内核 OOM 使用独立且受限的 `release_wait_ms`，不再复用节流窗口；连续短路超限或等待超时仍未释放内存时熔断并交还内核 OOM（dmesg 出现 `SKOOM circuit breaker`）。

**仍不具备完整生产条件**，上线前必须解决：

- `build.sh` 用 `KBUILD_MODPOST_WARN=1` 且缺 `Module.symvers`，MODVERSIONS 的符号 CRC 校验整体失效，只剩 vermagic 一道防线；生产构建应生成真实 `Module.symvers` 并让 modpost 硬失败。具体命令与验收判据见 `安装配置指导.md`「生产构建：启用 MODVERSIONS 校验」及 `README_EN.md`。
- 零跨版本守卫：强绑 `6.18.54.1-microsoft-standard-WSL2`，依赖 `proc_ops`(5.6+)、单参 `class_create`(5.14+)、自旋锁内 `put_task_struct` 的 RCU 延迟释放(5.9+)。
- 已提供 DKMS 配置与安装/移除脚本（`dkms.conf`、`tools/install_dkms.sh`），用完整源码树模拟验证了 build 路径；但尚未在带完整头文件的生产机上做 DKMS 端到端测试，模块签名强制/lockdown、开机自动加载也未覆盖。WSL 仍走 `/proc/config.gz` + WSL 内核 tag 的手工构建链。
- 已补 LICENSE（MIT，内核模块源码保留 GPL-2.0）、CHANGELOG、0.1 版本标识与 `MODULE_VERSION`；构建产物仍无校验清单。
- 兜底按「最新启动」选目标，仍可能选中不在白名单中的关键服务；上线前需在真实服务集上用 `dry_run=1` 长时观察候选。

## 已知边界

- 只接管**全局 OOM**（memcg/cgroup OOM 不走 notifier）。
- 兜底按「最新启动」选目标，未必是内存最大者；若内存仍不足或熔断触发，内核 OOM 会接手。
- 同一进程 5 秒内不重复选为 victim；增长速率依赖 200ms 采样，极短命的暴涨进程可能采不到。
- SIGKILL 是异步投递，D 状态进程可能延迟退出，内存释放也可能滞后。
- 本模块是研究原型，不建议直接在承载重要数据的生产机长期加载。

更完整的实测数据与边界见 `docs/健壮性测试记录.md`。
