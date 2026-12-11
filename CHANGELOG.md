# Changelog

## 0.1

- 初始版本：LKM 接管全局 OOM，notifier 短路内核 OOM 并在回调内同步投递 SIGKILL。
- 双目标击杀：RSS 最大进程与采样窗口内增长最快进程；按轮限速与同 PID 5 秒冷却。
- 每轮 OOM 至少杀一个：常规候选全不合格时按 `start_time` 杀启动最晚进程。
- 卡住受害者跟踪：`stuck_timeout_ms` 超时标记并跳过，按启动时间依次换人，每个卡住目标只升级一次。
- 安全闸：仅在确实击杀或刚真杀过、等待释放的窗口内置 `freed`；`release_wait_ms` 独立且受限，连续短路或超时触发熔断交还内核 OOM。
- 运行时参数校验：`module_param_cb` 对所有参数做范围检查并写审计日志。
- 服务白名单：`whitelist`（逗号分隔 comm 完全匹配）与 `oom_score_adj < 0` 全豁免。
- 观测：`/proc/superkiller_oom` 状态与强制轮；dmesg 击杀日志含 `trigger` / `sigret` / `reason`。
- 构建：WSL 手工构建脚本与 DKMS 配置（Debian / Ubuntu 一键安装、卸载脚本）。
- 测试：`tests/` 收录 WSL 专项花式 OOM 场景。
- 已知边界：仍强绑 `6.18.54.1-microsoft-standard-WSL2`，缺 `Module.symvers` 时 MODVERSIONS CRC 校验失效，模块签名/lockdown 未覆盖；不建议直接用于承载重要数据的生产机。
