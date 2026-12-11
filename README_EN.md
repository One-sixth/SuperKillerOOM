# SuperKillerOOM 0.1

A Linux kernel module that takes over global OOM: the kernel's own OOM killer is bypassed, and this project's policy decides which processes to kill.

**Scope**: a research prototype developed and verified in WSL2. All validation was done in WSL2 Debian with a 2 GB memory limit.

**License**: project scripts, tests and documentation are MIT (see `LICENSE`). The kernel module sources in `src/` keep `SPDX-License-Identifier: GPL-2.0` and `MODULE_LICENSE("GPL")` because they call GPL-only exported kernel symbols. See `CHANGELOG.md` for version history.

## Features

- **Two triggers**: a global OOM notification, or `si_mem_available()` (in pages, **excluding swap**) below `threshold_mb`.
- **Two kill targets**: the process with the largest RSS and the process whose RSS grows fastest; both may be killed in the same round.
- **At least one kill per OOM round**: consecutive notifications within one second count as one round. When no regular candidate qualifies, the most recently started process is killed (`reason=newest-fallback`).
- **Stuck-victim handover**: a victim still alive after `stuck_timeout_ms` is marked `stuck` and skipped; the next-most-recently-started process is killed, and so on. Each stuck victim consumes only one escalation, preventing thrash during notification storms.
- **Kill-then-log**: the kill log is written *after* `send_sig()`, with `trigger=` and `sigret=`.
- **Safety gate**: kernel OOM is suppressed only when a kill actually happened, or just happened and memory is still being released. With `dry_run` or no eligible candidate, OOM is handed back to the kernel, avoiding an infinite allocator retry loop.

Excluded by default: PID 1, kernel threads, processes with `oom_score_adj < 0` (including `-1000`), names matching `ignore_comm`, processes on the `whitelist`, and processes with RSS below `kill_min_rss_mb`.

## How it works

In `mm/oom_kill.c`, `out_of_memory()` does:

```c
blocking_notifier_call_chain(&oom_notify_list, 0, &freed);
if (freed > 0 && !is_sysrq_oom(oc))
        return true;   /* the kernel's own victim selection is skipped entirely */
```

The module registers `register_oom_notifier()` (`EXPORT_SYMBOL_GPL`). With the default `sync_kill=1`, the callback **synchronously delivers SIGKILL** using candidates cached by the kthread, then decides whether to set `freed` according to the safety gate. It only holds a `task_struct` reference — it never touches mm and never waits for exit; memory is released asynchronously by the normal process-exit path. `sync_kill=0` restores the old behavior where the callback only wakes the kthread.

The kthread samples every 200 ms. Under `task_lock` it reads `p->mm` and calls `get_mm_rss()` (deliberately avoiding `mmput()`, which can sleep inside an RCU read section), stores samples in a per-tgid hash table, and computes `ΔRSS/Δt`.

## Layout

| Path | Description |
|---|---|
| `src/superkiller_oom.c` | Main kernel module source |
| `src/dstate_stuck.c` | Test module: `read()` enters a bounded uninterruptible sleep to simulate a stuck victim |
| `src/Makefile` / `Makefile` | kbuild files |
| `prepare_tree.sh` | Prepares a full kernel build tree from the running kernel's `/proc/config.gz` (manual WSL path) |
| `build.sh` | Manual WSL build of both modules into `build/` |
| `dkms.conf` | DKMS config: both modules, `/updates/superkiller-oom`, AUTOINSTALL |
| `tools/install_dkms.sh` / `tools/uninstall_dkms.sh` | DKMS register/build/install and removal on production hosts |
| `install.sh` / `uninstall.sh` | One-click Debian/Ubuntu install+start and uninstall (via DKMS) |
| `config/modules-load.d/` / `config/modprobe.d/` | Boot-time autoload config and module options |
| `tests/` | WSL-focused OOM test suite (`run_all.sh` runs all) |
| `LICENSE` / `CHANGELOG.md` | MIT license note and 0.1 changelog |
| `tools/hog.c` | Userspace memory hog (configurable rate and cap) |
| `tools/cuda_hog.c` | CUDA driver-traffic stress (only needs `libcuda.so`, no nvcc) |
| `tools/dstate_probe.c` | D-state test process (allocates memory, then blocks in `read()`) |
| `tools/run_crisis.sh` | Two-hog memory crisis script |
| `tools/verify.sh` | Summarizes dmesg / proc / memory state |
| `安装配置指导.md` | Chinese install & troubleshooting guide |
| `docs/健壮性测试记录.md` | Chinese test record: 10 scenarios, CUDA, D-state, two review rounds |
| `MEMORY.md` | Project memory (architecture, change history, conventions) |

## Quick start

Full steps are in `安装配置指导.md` (Chinese). Shortest WSL path:

```sh
# Prepare the kernel tree and build
sh prepare_tree.sh
sh build.sh

# Load in dry-run mode first (log only, no kill)
sudo insmod build/superkiller_oom.ko dry_run=1
echo 1 | sudo tee /proc/superkiller_oom
cat /proc/superkiller_oom
sudo rmmod superkiller_oom

# Real takeover
sudo insmod build/superkiller_oom.ko
sh tools/run_crisis.sh
sh tools/verify.sh
```

On Windows, set `memory=2048MB` in `.wslconfig` and run `wsl --shutdown` before stress tests; restore afterwards.

On Debian/Ubuntu hosts with full kernel headers, use the one-click scripts instead:

```sh
sudo sh install.sh
sudo sh uninstall.sh
```

**Boot autoload**: `install.sh` installs `config/modules-load.d/superkiller-oom.conf` into `/etc/modules-load.d/` and `config/modprobe.d/superkiller-oom.conf` into `/etc/modprobe.d/`. `systemd-modules-load.service` then loads the module early at boot with those options; `uninstall.sh` removes both files. Note that `AUTOINSTALL=yes` in `dkms.conf` only rebuilds after a kernel upgrade — it does not load the module at boot.

## Module parameters

| Parameter | Default | Meaning |
|---|---|---|
| `threshold_mb` | 10 | Available-memory threshold in MB (swap excluded) |
| `sample_ms` | 200 | Sampling period in ms |
| `min_interval_ms` | 250 | Per-round rate limit: minimum interval between kill rounds, 50–5000 |
| `release_wait_ms` | 1000 | Max time to wait for memory release after suppressing kernel OOM, 100–5000; on timeout the circuit breaker hands OOM back |
| `growth_min_kbps` | 512 | Growth rate below this KB/s is ignored for "fastest-growing" |
| `growth_min_rss_mb` | 64 | RSS below this MB is ignored for "fastest-growing" |
| `kill_min_rss_mb` | 64 | RSS below this MB is never killed |
| `dry_run` | 0 | 1 = log decisions only, no SIGKILL |
| `sync_kill` | 1 | 1 = synchronous SIGKILL in the notifier; 0 = legacy async kthread kill |
| `stuck_timeout_ms` | 3000 | A victim still alive after this many ms is marked stuck and skipped, 100–60000 |
| `ignore_comm` | empty | One comm name prefix to exempt (max 15 chars) |
| `whitelist` | `systemd,systemd-journal,sshd` | Comma-separated exact comm whitelist, max 256 chars |

All numeric/string parameters are range-checked both at load time and on runtime sysfs writes via `module_param_cb`; invalid writes return `EINVAL` and keep the old value. Parameter changes are logged to dmesg. Processes with `oom_score_adj < 0` are always exempt.

Runtime change example: `echo 9999 | sudo tee /sys/module/superkiller_oom/parameters/threshold_mb`.

## Observability

Kill log format (written after the signal is sent):

```
[...] SKOOM KILL: <comm>[<pid>] reason=<largest-rss|fastest-growth|newest-fallback> metric=<...> trigger=<source> sigret=0
```

`trigger` values: `force` (write to `/proc/superkiller_oom`), `oom` (OOM notification), `low-mem` (threshold scan); combinations such as `oom+low-mem` are possible. `sigret=0` means the signal was delivered successfully.

`/proc/superkiller_oom` is readable for status; writing `1` forces one cycle. It exposes `oom_events`, `kill_events`, the most recent victims and all parameter values.

## Verification scripts

- `tools/run_crisis.sh`: starts `hog-big` (256 MB/s up to 900 MB) and `hog-fast` (96 MB/s unbounded), expecting "largest" and "fastest-growing" respectively.
- `tools/verify.sh`: prints module state, relevant dmesg, proc state and `free -m`.
- D-state: `sudo insmod build/dstate_stuck.ko sleep_ms=15000`, then run `build/dstate_probe -m 120`; verify the process stays in `D+` after SIGKILL, gets marked `stuck` after the timeout, and a different victim is killed.
- CUDA: `gcc -O2 -o build/cuda_hog tools/cuda_hog.c -L/usr/lib/wsl/lib -lcuda -Wl,-rpath,/usr/lib/wsl/lib`, then `build/cuda_hog -v 1024 -m 1200`.
- Full WSL suite: `sudo sh tests/run_all.sh` (requires the 2 GB limit).

## Production readiness

Three critical hardening items are implemented and verified:

1. **Runtime parameter validation**: all parameters are clamped by `module_param_cb`; invalid writes are rejected. Toggling `dry_run` at runtime never suppresses kernel OOM.
2. **Service whitelist**: `systemd`, `systemd-journal` and `sshd` are exempt by default; a comma-separated comm whitelist and `oom_score_adj < 0` are supported, and the fallback path also skips whitelisted processes.
3. **Release confirmation and circuit breaker**: kernel-OOM suppression uses an independent, bounded `release_wait_ms` instead of the rate-limit window. After too many consecutive suppressions or a timeout without memory recovery, the module trips the breaker (`SKOOM circuit breaker`) and hands OOM back to the kernel.

**Still not fully production-ready** — these must be addressed before deployment:

- `build.sh` uses `KBUILD_MODPOST_WARN=1` and lacks `Module.symvers`, so MODVERSIONS symbol CRC checking is effectively disabled; only vermagic remains. Production builds should generate a real `Module.symvers` and let modpost fail hard.
- No cross-version guards: the module is tied to `6.18.54.1-microsoft-standard-WSL2` and depends on `proc_ops` (5.6+), single-argument `class_create` (5.14+) and RCU-delayed `put_task_struct` in atomic context (5.9+).
- DKMS config and install/remove scripts are provided and the build path was simulated with a full kernel tree, but no end-to-end DKMS test on a production host with full headers has been done. Module signing / lockdown and boot-time autoload are not covered. WSL still uses the `/proc/config.gz` + WSL-source-tag manual path.
- LICENSE (MIT with the GPL exception), CHANGELOG and the 0.1 version marker exist; build artifacts still have no checksum manifest.
- The fallback still picks the most recently started process, which may be a critical service not on the whitelist. Observe candidates with `dry_run=1` on the real service set before enabling.

### Restoring MODVERSIONS validation for production

The WSL `build.sh` uses `KBUILD_MODPOST_WARN=1` because the hand-prepared tree has no `Module.symvers`. The resulting module has no `__versions` entries, so the kernel prints `no symbol version for ...` and lets it load — vermagic is the only remaining check. For production builds:

```sh
# Standard distro headers already provide Module.symvers:
ls -l /lib/modules/$(uname -r)/build/Module.symvers

# If you prepared the tree yourself, generate it with a full build:
cd <kernel-tree> && make olddefconfig && make -j"$(nproc)" modules

# Strict module build: do NOT pass KBUILD_MODPOST_WARN=1
make -C <kernel-tree> M="$PWD/src" modules

# Verify CRC entries and that insmod no longer warns
readelf -p __versions build/superkiller_oom.ko | grep module_layout
sudo insmod build/superkiller_oom.ko
dmesg | grep 'no symbol version' || echo OK
```

Acceptance: `Module.symvers` exists and is non-empty, `__versions` contains `module_layout` and other imported symbols, and no `no symbol version for ...` appears on load. With this in place, a CRC mismatch is rejected as `disagrees about version of symbol`. The DKMS path never passes the downgrade flag, so on a host with proper `linux-headers-$(uname -r)` it is strict automatically. Full commands are in `安装配置指导.md` (Chinese).

## Known limits

- Only global OOM is intercepted (memcg/cgroup OOM does not go through the notifier).
- The fallback target is not necessarily the biggest memory consumer; if memory is still low or the breaker trips, kernel OOM takes over.
- A PID is not re-selected as a victim within 5 seconds; growth rate depends on 200 ms sampling, so very short spikes may be missed.
- SIGKILL is asynchronous: D-state processes may exit late, and memory release may lag.
- This is a research prototype; do not load it long-term on a host holding important data.

See `docs/健壮性测试记录.md` (Chinese) for the full test record and boundaries.
