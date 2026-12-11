# SuperKillerOOM 项目记忆

## 项目记忆整理规则

- 项目知识留在项目内；可跨项目复用的构建/内核经验进小窝知识库。
- 不记录测试通过数/总数、不记录 git 发布状态、不写文档级人工时间戳。

## 定位

用 Linux 内核模块接管 WSL2 的全局 OOM：内核 OOM 被短路，改由本项目策略击杀「RSS 最大」与「RSS 增长最快」的进程。研究原型，非生产守护。

## 架构与通道

- `src/superkiller_oom.c`：注册 `register_oom_notifier()`；默认 `sync_kill=1` 时回调内用采样缓存候选**同步发 SIGKILL**，只在「确实杀了」或「刚真正杀过、等异步释放」窗口内置 `freed` 短路内核 OOM，dry_run/无候选交回内核；`sync_kill=0` 才是旧「只唤醒 kthread」路径。
- kthread 始终 200ms 采样 `si_mem_available()`（不含 swap）+ `task_lock` 下读 `p->mm` 并用 `get_mm_rss()`（刻意不在 RCU 内调会睡眠的 `mmput`），按 tgid 哈希算增长速率；触发才发 SIGKILL。
- `/proc/superkiller_oom`：只读状态 + 写 `1` 强制一轮（绕过触发条件）。

## 字段与语义

- 触发：OOM 通知 或 `si_mem_available() < threshold_mb`。
- 击杀双目标：`largest-rss` / `fastest-growth`；同一进程 5 秒冷却；`min_interval_ms=250` 防连杀。
- 过滤：`kill_min_rss_mb`（默认 64）与 `growth_min_rss_mb`（默认 64）防误伤 journald 类小进程。

## 已知边界

- 只接管全局 OOM，memcg/cgroup OOM 不走 notifier。
- 内核 OOM 短路后分配器重试，靠 `min_interval_ms` 限速，非严格保证。
- 增长速率依赖 200ms 采样，极短命暴涨进程可能采不到。

## 待定工作

- 真实压测中「增长最快」与「最大」常是同一进程，双目标同时命中只在 dry-run 稳定复现；可在 WSL 外再用独立 VM 复测。
- 考虑增加白名单文件名列表（当前 `ignore_comm` 只支持单个前缀）。
- 考虑生成完整 `Module.symvers`（全量编 modules）以消除 modpost 警告。

## 改进历史

- 初版落地：notifier + kthread + 双目标 + proc 接口 + dry_run。
- 构建链修正：`get_mm_rss_sum` → 本内核的 `get_mm_rss`；`find_lock_task_mm`（未导出）→ `get_task_mm`/`mmput`；补 pahole 保 BTF 配置以对齐 `struct module` 尺寸；`build.sh` 强制清理旧 .o 并用 `KBUILD_MODPOST_WARN=1`。
- 采样重构：从「触发才采样」改为「始终采样、触发才杀」，解决增长速率无基线问题。
- 防误伤：新增 `growth_min_rss_mb`、`kill_min_rss_mb` 两道闸。
- 压测：2GB WSL 限额下验证阈值路径、纯 OOM 路径（`oom_events=37`、无内核 OOM 击杀日志）、dry-run 双目标；压测后恢复 `.wslconfig` 并删除临时下载物。
- 触发源日志：`SKOOM KILL` 行移到 `send_sig()` 之后并加 `trigger=`（force/oom/low-mem 及组合）与 `sigret=`；三种触发源均实机验证。
- 健壮性测试：10 组场景（见 `docs/健壮性测试记录.md`），无 oops/lockup；`run_crisis.sh` 二进制改到 `build/hog` 避免 /tmp 清理。
- 同步击杀版：notifier 内用缓存候选同步发 SIGKILL（不等待退出、异步回收），按轮限速，`sync_kill` 可回退；A/B：oom_events 48→1。
- livelock 修复：`freed` 仅在 handled 或刚杀过窗口内置位；dry_run 交回内核 OOM，避免分配器无限重试（曾致 WSL 无响应，靠管理员三件套 taskkill wsl.exe/wslservice.exe/vmcompute.exe 恢复）。
- CUDA 强杀实测：`tools/cuda_hog.c`（只链接 libcuda.so，无需 nvcc）持续 cuMemsetD8 制造驱动 ioctl；模块 SIGKILL 后进程 0.3 秒内消失、显存 2309→1448 MiB，无 NVRM/Oops。
- 三路子 agent 复审抓出 HIGH：安全闸误用节流窗口 `next_kill_jiffies` 当释放窗口，dry_run/无候选仍可置 freed 短路 OOM；修复为独立 `last_real_kill_jiffies`（只在 send_sig 成功时更新）+ cycle 串行锁 + proc 模块引用 + 避免 RCU 内 mmput + 候选退出检查；5 种速率回归通过。
- 每轮 OOM 至少杀一个：常规候选全不合格时按 `start_time` 杀启动最晚进程（`reason=newest-fallback`）；16 项跟踪表 + kthread 复查 `exit_state`/`PF_EXITING`，超时 `stuck_timeout_ms` 标记卡住并跳过、改杀下一个（`trigger=oom-stuck`）；兜底与默认路径均实机验证，D 状态卡住升级未复现。
- 卡住跳过加固：dispatch 路径同样过滤 stuck 候选，避免 5 秒冷却过期后重复杀同一卡住进程；成功击杀不再清除 stuck 记录，由退出检测/60 秒过期回收。
- D 状态实测：新增 `src/dstate_stuck.c`（字符设备 read→msleep，有界 TASK_UNINTERRUPTIBLE）+ `tools/dstate_probe.c`，实测 SIGKILL 后 4.5s 仍在 D+、3s 超时标记 stuck、下一个 OOM 杀启动第二晚进程。风暴中发现 stuck 条目导致每次通知都换人（313 次通知反复杀十余次），加 `escalated` 标记改为每个卡住受害者只升级一次。
- 第二轮复审修复：抽出 `skoom_candidate_ok()` 统一 notifier/kthread 候选过滤；冷却检查+认领原子化并失败回滚；兜底击杀推进节流窗口；只标记本次被换掉的 stuck tgid；去掉 60 秒误清仍存活 D 状态跟踪；兜底与卡住升级合并为一次击杀；`stuck_timeout_ms` 钳制；测试模块检查 device_create 返回值。
- 文档：重写 README.md（功能/原理/参数/日志/验证/边界），新增 `安装配置指导.md`（代理、依赖、内核源码、构建树、编译、限内存、装卸、验证、排障、安全）。
- 生产级复审三项加固：① 所有参数改 `module_param_cb` 做运行时范围校验 + 审计日志；② 逗号分隔 comm 白名单（默认 systemd/systemd-journal/sshd）+ `oom_score_adj<0` 全豁免，兜底跳过白名单；③ `release_wait_ms` 独立释放等待窗口 + 连续短路计数/超时熔断交还内核 OOM。实测均通过。
- 剩余生产阻断项（未修，文档已写明）：MODVERSIONS CRC 校验因无 Module.symvers 失效、零跨版本守卫、模块签名/lockdown/裸机端到端未覆盖、无 LICENSE/CHANGELOG/版本标识与产物校验。
- DKMS 支持：新增 dkms.conf（两个模块、AUTOINSTALL、DEST=/updates/superkiller-oom）、src/Makefile 接受 KDIR、tools/install_dkms.sh 与 uninstall_dkms.sh；用完整源码树模拟 make -C src KDIR=... 编译两个 .ko 通过；WSL 仍走 build.sh（headers 不完整，DKMS 不可用）。
- 0.1 发行化：版本统一 0.1（dkms.conf / MODULE_VERSION / CHANGELOG）；新增 MIT LICENSE（内核模块源码保留 GPL-2.0，因 GPL-only 导出符号）、CHANGELOG.md；新增 install.sh / uninstall.sh 一键装/卸（Debian/Ubuntu + DKMS）；新增 tests/ 十组 WSL 专项脚本（run_all.sh 一键跑，09/03 实跑通过）；新增 README_EN.md 英文版并在 README 互链。
- 文档补充：安装指导与 README_EN 增加「生产构建启用 MODVERSIONS 校验」章节，给出生成 Module.symvers、去掉 KBUILD_MODPOST_WARN=1、readelf -p __versions 验证与 insmod 无 no-symbol-version 警告的验收判据。

## 约定

- 压测必须先在 `.wslconfig` 设 `memory=2048MB` 并 `wsl --shutdown`，避免撑爆宿主；结束恢复。
- 内核源码树保留在 `/home/twd/skoom-kernel/WSL2-Linux-Kernel-linux-msft-wsl-6.18.54.1`（1.7GB），供后续重建；临时 tarball 与残留 git 克隆已删除。
- 网络必须走 `socks5h://127.0.0.1:1080`（apt 已写临时代理配置）。
