// SPDX-License-Identifier: GPL-2.0
/*
 * SuperKillerOOM - 接管 Linux 全局 OOM 的内核模块
 *
 * 原理：
 *   1. register_oom_notifier() 挂进内核 OOM 通知链。内核 out_of_memory()
 *      调用通知链后若 freed > 0 就直接 return true，完全跳过内核自己的
 *      select_bad_process()/oom_kill_process()，即"系统 OOM 被跳过"。
 *   2. 模块自带的内核线程周期采样 si_mem_available()（不含 swap），
 *      并在收到 OOM 通知或可用内存低于阈值时接管击杀：
 *        - RSS 最大的进程
 *        - 采样窗口内 RSS 增长最快的进程
 *
 * 所有击杀通过 SIGKILL 投递；dry_run=1 时只打印不杀，便于安全验证。
 */

#include <linux/module.h>
#include <linux/init.h>
#include <linux/kernel.h>
#include <linux/notifier.h>
#include <linux/oom.h>
#include <linux/sched.h>
#include <linux/sched/signal.h>
#include <linux/mm.h>
#include <linux/mm_types.h>
#include <linux/signal.h>
#include <linux/kthread.h>
#include <linux/delay.h>
#include <linux/jiffies.h>
#include <linux/spinlock.h>
#include <linux/hashtable.h>
#include <linux/slab.h>
#include <linux/proc_fs.h>
#include <linux/seq_file.h>
#include <linux/uaccess.h>
#include <linux/atomic.h>
#include <linux/string.h>
#include <linux/moduleparam.h>

#define SKOOM_PROC_NAME "superkiller_oom"
#define SKOOM_WHITELIST_MAX 256
#define SKOOM_MAX_SHORTCUTS 20

/* ---- 运行时参数校验：sysfs 写入必须重新钳制，不能绕过 __init 的默认值 ---- */
static int skoom_param_set_uint(const char *val, const struct kernel_param *kp)
{
	unsigned int v;
	int ret;

	if (!val)
		return -EINVAL;
	ret = kstrtouint(val, 0, &v);
	if (ret)
		return ret;

	if (!strcmp(kp->name, "threshold_mb")) {
		if (v > (1U << 20))
			return -EINVAL;
	} else if (!strcmp(kp->name, "sample_ms")) {
		if (v < 50 || v > 10000)
			return -EINVAL;
	} else if (!strcmp(kp->name, "min_interval_ms")) {
		if (v < 50 || v > 5000)
			return -EINVAL;
	} else if (!strcmp(kp->name, "growth_min_rss_mb")) {
		if (v < 1 || v > (1U << 20))
			return -EINVAL;
	} else if (!strcmp(kp->name, "kill_min_rss_mb")) {
		if (v < 1 || v > (1U << 20))
			return -EINVAL;
	} else if (!strcmp(kp->name, "stuck_timeout_ms")) {
		if (v < 100 || v > 60000)
			return -EINVAL;
	} else if (!strcmp(kp->name, "release_wait_ms")) {
		if (v < 100 || v > 5000)
			return -EINVAL;
	} else {
		return -EINVAL;
	}

	*(unsigned int *)kp->arg = v;
	pr_info("SKOOM param %s=%u\n", kp->name, v);
	return 0;
}

static const struct kernel_param_ops skoom_uint_ops = {
	.set = skoom_param_set_uint,
	.get = param_get_uint,
};

static int skoom_param_set_ulong(const char *val, const struct kernel_param *kp)
{
	unsigned long v;
	int ret;

	if (!val)
		return -EINVAL;
	ret = kstrtoul(val, 0, &v);
	if (ret)
		return ret;
	if (v > 1024UL * 1024UL)
		return -EINVAL;
	*(unsigned long *)kp->arg = v;
	pr_info("SKOOM param %s=%lu\n", kp->name, v);
	return 0;
}

static const struct kernel_param_ops skoom_ulong_ops = {
	.set = skoom_param_set_ulong,
	.get = param_get_ulong,
};

static int skoom_param_set_charp(const char *val, const struct kernel_param *kp)
{
	size_t max = !strcmp(kp->name, "whitelist") ? SKOOM_WHITELIST_MAX : TASK_COMM_LEN;

	if (!val || strnlen(val, max + 1) > max)
		return -EINVAL;
	pr_info("SKOOM param %s=%s\n", kp->name, val);
	return param_set_charp(val, kp);
}

static const struct kernel_param_ops skoom_charp_ops = {
	.set = skoom_param_set_charp,
	.get = param_get_charp,
	.free = param_free_charp,
};

static unsigned int threshold_mb = 10;
module_param_cb(threshold_mb, &skoom_uint_ops, &threshold_mb, 0644);
MODULE_PARM_DESC(threshold_mb, "可用内存低于该 MB 数时触发接管（不含 swap），上限 1TB");

static unsigned int sample_ms = 200;
module_param_cb(sample_ms, &skoom_uint_ops, &sample_ms, 0644);
MODULE_PARM_DESC(sample_ms, "采样与增长统计周期（毫秒），50~10000");

static unsigned int min_interval_ms = 250;
module_param_cb(min_interval_ms, &skoom_uint_ops, &min_interval_ms, 0644);
MODULE_PARM_DESC(min_interval_ms, "按轮限速的击杀最小间隔（毫秒），50~5000");

static unsigned long growth_min_kbps = 512;
module_param_cb(growth_min_kbps, &skoom_ulong_ops, &growth_min_kbps, 0644);
MODULE_PARM_DESC(growth_min_kbps, "增长速率低于该 KB/s 不参与'增长最快'评选，上限 1GB/s");

static unsigned int growth_min_rss_mb = 64;
module_param_cb(growth_min_rss_mb, &skoom_uint_ops, &growth_min_rss_mb, 0644);
MODULE_PARM_DESC(growth_min_rss_mb, "RSS 小于该 MB 不参与'增长最快'，1MB~1TB");

static unsigned int kill_min_rss_mb = 64;
module_param_cb(kill_min_rss_mb, &skoom_uint_ops, &kill_min_rss_mb, 0644);
MODULE_PARM_DESC(kill_min_rss_mb, "RSS 小于该 MB 一律不杀，1MB~1TB");

static unsigned int release_wait_ms = 1000;
module_param_cb(release_wait_ms, &skoom_uint_ops, &release_wait_ms, 0644);
MODULE_PARM_DESC(release_wait_ms, "短路内核 OOM 后等待内存释放的最大时间（毫秒），100~5000；超时触发熔断交还内核");

static bool dry_run;
module_param(dry_run, bool, 0644);
MODULE_PARM_DESC(dry_run, "1=只打印决策不真正发 SIGKILL（验证用）");

static char *ignore_comm;
module_param_cb(ignore_comm, &skoom_charp_ops, &ignore_comm, 0644);
MODULE_PARM_DESC(ignore_comm, "按 comm 前缀豁免单个进程名，长度不超过 15");

static char *whitelist = "systemd,systemd-journal,sshd";
module_param_cb(whitelist, &skoom_charp_ops, &whitelist, 0644);
MODULE_PARM_DESC(whitelist, "逗号分隔的 comm 白名单（完全匹配），最长 256 字符");

struct skoom_rec {
	pid_t			tgid;
	unsigned long		rss_pages;
	unsigned long long	stamp;		/* 上次采样时刻 jiffies_64 */
	long			rate_kbps;	/* 上次算出的增长速率 KB/s */
	unsigned int		gen;		/* 本轮是否被看到 */
	struct hlist_node	node;
};

struct skoom_victim {
	pid_t			tgid;
	char			comm[TASK_COMM_LEN];
	unsigned long		metric;
	unsigned long long	stamp;
	unsigned int		count;
};

static DEFINE_HASHTABLE(skoom_table, 8);
static DEFINE_SPINLOCK(skoom_lock);
static DEFINE_SPINLOCK(victim_lock);
static unsigned int skoom_gen;

static struct skoom_victim last_big;
static struct skoom_victim last_fast;

static atomic_t oom_events = ATOMIC_INIT(0);
static atomic_t kill_events = ATOMIC_INIT(0);
static unsigned long oom_last_jiffies;
/* next_kill_jiffies 只做节流；last_real_kill_jiffies 只在真正投递 SIGKILL 成功后更新，
 * 供 notifier 判断"刚杀过、正在等内存释放"的安全闸使用——两者必须解耦。 */
static unsigned long next_kill_jiffies;
static unsigned long last_real_kill_jiffies;
/* 释放确认与熔断：短路内核 OOM 的最长等待、连续无击杀短路计数、熔断冷却 */
static unsigned long shortcut_start;
static unsigned int shortcut_count;
static unsigned long circuit_until;
static pid_t last_victim_tgid;
static unsigned long last_victim_jiffies;
/* 保护上述击杀状态与整轮 cycle 的串行化 */
static DEFINE_SPINLOCK(kill_state_lock);
static DEFINE_MUTEX(cycle_lock);

/* notifier 内直接发 SIGKILL 用的候选缓存：由 kthread 采样刷新，读取时只拿引用、不碰 mm */
static DEFINE_SPINLOCK(cache_lock);
static struct task_struct *cached_big;
static struct task_struct *cached_fast;
static unsigned long cached_big_metric;
static unsigned long cached_fast_metric;

static bool sync_kill = true;
module_param(sync_kill, bool, 0644);
MODULE_PARM_DESC(sync_kill, "OOM notifier 内同步发 SIGKILL（不等待进程退出）；0=回退到旧的 kthread 异步击杀");

static unsigned int stuck_timeout_ms = 3000;
module_param_cb(stuck_timeout_ms, &skoom_uint_ops, &stuck_timeout_ms, 0644);
MODULE_PARM_DESC(stuck_timeout_ms, "被击杀进程超过该毫秒数仍未退出则标记卡住，后续选择跳过它");

#define SKOOM_TRACK_MAX 16
struct skoom_track {
	struct task_struct *task;	/* 持引用 */
	unsigned long kill_jiffies;
	bool stuck;
	bool escalated;		/* 该卡住受害者已经升级过一次，避免风暴里重复换人 */
	bool active;
};
static struct skoom_track skoom_track[SKOOM_TRACK_MAX];
static DEFINE_SPINLOCK(track_lock);
static bool burst_killed;
static unsigned long last_oom_notify_jiffies;

static struct task_struct *skoom_thread;

/* 前向声明：受害者跟踪与兜底 */
static void skoom_track_add(struct task_struct *p);
static bool skoom_track_skipped(pid_t tgid);
static bool skoom_track_stuck_needs_escalation(pid_t *tgid_out);
static void skoom_track_mark_escalated_tgid(pid_t tgid);
static bool skoom_kill_newest(const char *trigger, pid_t escalate_tgid);
static bool skoom_candidate_ok(const struct task_struct *p);

/* 逗号分隔白名单，按 comm 完全匹配；不分配内存，可在 OOM 上下文调用 */
static bool skoom_comm_whitelisted(const char *comm)
{
	const char *s = whitelist;
	char name[TASK_COMM_LEN];
	size_t n;

	if (!s)
		return false;
	while (*s) {
		while (*s == ',' || *s == ' ' || *s == '\t')
			s++;
		n = 0;
		while (*s && *s != ',' && n < TASK_COMM_LEN - 1)
			name[n++] = *s++;
		while (n && name[n - 1] == ' ')
			n--;
		name[n] = '\0';
		if (n && !strcmp(name, comm))
			return true;
		while (*s && *s != ',')
			s++;
	}
	return false;
}

static bool skoom_ignored(const struct task_struct *p)
{
	if (!p)
		return true;
	if (p->pid == 1)
		return true;
	if (p->flags & PF_KTHREAD)
		return true;
	/* oom_score_adj < 0 的服务视为受保护，不给任何击杀路径选中 */
	if (p->signal && p->signal->oom_score_adj < 0)
		return true;
	if (skoom_comm_whitelisted(p->comm))
		return true;
	if (ignore_comm && ignore_comm[0] &&
	    !strncmp(p->comm, ignore_comm, strlen(ignore_comm)))
		return true;
	return false;
}

/* notifier 与 kthread 两条击杀路径共用的候选过滤，避免标准分叉 */
static bool skoom_candidate_ok(const struct task_struct *p)
{
	return p && !(p->flags & PF_EXITING) && !p->exit_state &&
	       !skoom_track_skipped(p->tgid);
}

/* 调用方必须持有 skoom_lock */
static struct skoom_rec *skoom_find(pid_t tgid)
{
	struct skoom_rec *rec;

	hash_for_each_possible(skoom_table, rec, node, (unsigned int)tgid) {
		if (rec->tgid == tgid)
			return rec;
	}
	return NULL;
}

/* 用本轮采样结果刷新候选缓存；传入的 big/fast 已各自持有引用 */
static void skoom_cache_update(struct task_struct *big, unsigned long big_metric,
			       struct task_struct *fast, unsigned long fast_metric)
{
	struct task_struct *old_big, *old_fast;
	unsigned long flags;

	spin_lock_irqsave(&cache_lock, flags);
	old_big = cached_big;
	old_fast = cached_fast;
	cached_big = big;
	cached_fast = fast;
	cached_big_metric = big_metric;
	cached_fast_metric = fast_metric;
	if (big)
		get_task_struct(big);
	if (fast)
		get_task_struct(fast);
	spin_unlock_irqrestore(&cache_lock, flags);

	if (old_big)
		put_task_struct(old_big);
	if (old_fast)
		put_task_struct(old_fast);
}

static void skoom_record(struct skoom_victim *slot, const struct task_struct *p,
			 unsigned long metric)
{
	unsigned long flags;

	spin_lock_irqsave(&victim_lock, flags);
	slot->tgid = p->tgid;
	strscpy(slot->comm, p->comm, sizeof(slot->comm));
	slot->metric = metric;
	slot->stamp = jiffies_64;
	slot->count++;
	spin_unlock_irqrestore(&victim_lock, flags);
}

static bool skoom_do_kill(struct task_struct *p, const char *reason,
			  unsigned long metric, bool is_fast, const char *trigger)
{
	unsigned long now = jiffies, flags, old_jiffies;
	pid_t old_tgid;
	int ret;

	/* 冷却检查 + 认领在同一临界区完成，notifier 与 kthread 并发时不会双杀同一 PID */
	spin_lock_irqsave(&kill_state_lock, flags);
	if (p->tgid == last_victim_tgid &&
	    time_before(now, last_victim_jiffies + msecs_to_jiffies(5000))) {
		spin_unlock_irqrestore(&kill_state_lock, flags);
		return false;
	}
	if (dry_run) {
		spin_unlock_irqrestore(&kill_state_lock, flags);
		pr_info("SKOOM dry-run: would kill %.16s[%d] reason=%s metric=%lu trigger=%s\n",
			p->comm, p->tgid, reason, metric, trigger);
		return false;
	}
	old_tgid = last_victim_tgid;
	old_jiffies = last_victim_jiffies;
	last_victim_tgid = p->tgid;
	last_victim_jiffies = now;
	spin_unlock_irqrestore(&kill_state_lock, flags);

	ret = send_sig(SIGKILL, p, 0);
	/* 日志在 SIGKILL 投递之后写，顺序即"先杀后记" */
	pr_info("SKOOM KILL: %.16s[%d] reason=%s metric=%lu trigger=%s sigret=%d\n",
		p->comm, p->tgid, reason, metric, trigger, ret);
	if (ret == 0) {
		atomic_inc(&kill_events);
		spin_lock_irqsave(&kill_state_lock, flags);
		WRITE_ONCE(last_real_kill_jiffies, now);
		spin_unlock_irqrestore(&kill_state_lock, flags);
		skoom_track_add(p);
		skoom_record(is_fast ? &last_fast : &last_big, p, metric);
	} else {
		/* 投递失败回滚认领，避免错误占用 5 秒冷却窗口 */
		spin_lock_irqsave(&kill_state_lock, flags);
		if (last_victim_tgid == p->tgid && last_victim_jiffies == now) {
			last_victim_tgid = old_tgid;
			last_victim_jiffies = old_jiffies;
		}
		spin_unlock_irqrestore(&kill_state_lock, flags);
	}
	return ret == 0;
}

/* 在 notifier 上下文中同步发 SIGKILL；候选来自 kthread 最近一次采样。
 * 只拿 task_struct 引用、不做任何 mm 操作、不等待退出——回收由进程退出异步完成。 */
static bool skoom_dispatch_cached(const char *trigger)
{
	struct task_struct *b, *f;
	unsigned long bm, fm, flags;
	bool handled = false;

	/* 整轮限速：同轮允许最大+最快双杀，轮与轮之间隔 min_interval_ms */
	spin_lock_irqsave(&kill_state_lock, flags);
	if (time_before(jiffies, next_kill_jiffies)) {
		spin_unlock_irqrestore(&kill_state_lock, flags);
		return false;
	}
	spin_unlock_irqrestore(&kill_state_lock, flags);

	spin_lock_irqsave(&cache_lock, flags);
	b = cached_big;
	f = cached_fast;
	bm = cached_big_metric;
	fm = cached_fast_metric;
	/* 卡住的旧受害者即使在缓存/冷却窗口里也不能再选，必须换下一个 */
	if (skoom_candidate_ok(b))
		get_task_struct(b);
	else
		b = NULL;
	if (skoom_candidate_ok(f))
		get_task_struct(f);
	else
		f = NULL;
	spin_unlock_irqrestore(&cache_lock, flags);

	if (b) {
		handled |= skoom_do_kill(b, "largest-rss", bm, false, trigger);
		put_task_struct(b);
	}
	if (f && f != b) {
		handled |= skoom_do_kill(f, "fastest-growth", fm, true, trigger);
		put_task_struct(f);
	} else if (f) {
		put_task_struct(f);
	}
	if (handled) {
		spin_lock_irqsave(&kill_state_lock, flags);
		next_kill_jiffies = jiffies + msecs_to_jiffies(min_interval_ms);
		spin_unlock_irqrestore(&kill_state_lock, flags);
	}
	return handled;
}

/* ---- 受害者跟踪：卡住标记 + 最新启动进程兜底 ---- */
static void skoom_track_add(struct task_struct *p)
{
	int i, oldest = 0;
	unsigned long flags;

	spin_lock_irqsave(&track_lock, flags);
	for (i = 0; i < SKOOM_TRACK_MAX; i++)
		if (!skoom_track[i].active)
			break;
	if (i == SKOOM_TRACK_MAX) {
		for (i = 1; i < SKOOM_TRACK_MAX; i++)
			if (time_before(skoom_track[i].kill_jiffies,
					skoom_track[oldest].kill_jiffies))
				oldest = i;
		i = oldest;
		if (skoom_track[i].task)
			put_task_struct(skoom_track[i].task);
	}
	get_task_struct(p);
	skoom_track[i].task = p;
	skoom_track[i].kill_jiffies = jiffies;
	skoom_track[i].stuck = false;
	skoom_track[i].escalated = false;
	skoom_track[i].active = true;
	spin_unlock_irqrestore(&track_lock, flags);
}

static bool skoom_track_skipped(pid_t tgid)
{
	int i;
	bool skipped = false;
	unsigned long flags;

	spin_lock_irqsave(&track_lock, flags);
	for (i = 0; i < SKOOM_TRACK_MAX; i++) {
		if (skoom_track[i].active && skoom_track[i].stuck &&
		    skoom_track[i].task && skoom_track[i].task->tgid == tgid) {
			skipped = true;
			break;
		}
	}
	spin_unlock_irqrestore(&track_lock, flags);
	return skipped;
}

/* 仅当存在「已卡住且尚未升级过」的受害者时才允许换人 */
static bool skoom_track_stuck_needs_escalation(pid_t *tgid_out)
{
	int i;
	bool exists = false;
	unsigned long flags;

	spin_lock_irqsave(&track_lock, flags);
	for (i = 0; i < SKOOM_TRACK_MAX; i++)
		if (skoom_track[i].active && skoom_track[i].stuck &&
		    !skoom_track[i].escalated) {
			if (tgid_out)
				*tgid_out = skoom_track[i].task ?
					skoom_track[i].task->tgid : 0;
			exists = true;
			break;
		}
	spin_unlock_irqrestore(&track_lock, flags);
	return exists;
}

/* 只消耗本次真正被换掉的那个卡住受害者的升级额度 */
static void skoom_track_mark_escalated_tgid(pid_t tgid)
{
	int i;
	unsigned long flags;

	spin_lock_irqsave(&track_lock, flags);
	for (i = 0; i < SKOOM_TRACK_MAX; i++)
		if (skoom_track[i].active && skoom_track[i].stuck &&
		    skoom_track[i].task && skoom_track[i].task->tgid == tgid)
			skoom_track[i].escalated = true;
	spin_unlock_irqrestore(&track_lock, flags);
}

/* kthread 周期调用：已退出的清理，超时未退出的标记卡住，过期的回收 */
static void skoom_track_check(void)
{
	int i;
	unsigned long flags;

	spin_lock_irqsave(&track_lock, flags);
	for (i = 0; i < SKOOM_TRACK_MAX; i++) {
		struct task_struct *p = skoom_track[i].task;

		if (!skoom_track[i].active || !p)
			continue;
		/* 只有确认已退出才回收；D 状态卡住进程即使很久也不能解除跟踪，
		 * 否则它会重新变成合格候选，被反复投递无效 SIGKILL。 */
		if (p->exit_state || (p->flags & PF_EXITING)) {
			put_task_struct(p);
			skoom_track[i].task = NULL;
			skoom_track[i].active = false;
		} else if (!skoom_track[i].stuck &&
			   time_after(jiffies, skoom_track[i].kill_jiffies +
				      msecs_to_jiffies(stuck_timeout_ms))) {
			skoom_track[i].stuck = true;
			pr_info("SKOOM victim %.16s[%d] stuck after %ums, will skip\n",
				p->comm, p->tgid, stuck_timeout_ms);
		}
	}
	spin_unlock_irqrestore(&track_lock, flags);
}

/* 无合格受害者时按 start_time 选启动最晚的进程 */
static bool skoom_kill_newest(const char *trigger, pid_t escalate_tgid)
{
	struct task_struct *p, *best = NULL;
	u64 best_start = 0;
	pid_t cooling_tgid = READ_ONCE(last_victim_tgid);
	unsigned long cooling_until = READ_ONCE(last_victim_jiffies) + msecs_to_jiffies(5000);
	unsigned long flags;
	bool handled = false;

	rcu_read_lock();
	for_each_process(p) {
		if (skoom_ignored(p) || !skoom_candidate_ok(p))
			continue;
		if (p->tgid == cooling_tgid && time_before(jiffies, cooling_until))
			continue;
		if (!best || p->start_time > best_start) {
			best = p;
			best_start = p->start_time;
		}
	}
	if (best)
		get_task_struct(best);
	rcu_read_unlock();

	if (best) {
		handled = skoom_do_kill(best, "newest-fallback", 0, false, trigger);
		put_task_struct(best);
	}
	if (handled) {
		/* 兜底击杀同样推进节流窗口，恢复"按轮限速" */
		spin_lock_irqsave(&kill_state_lock, flags);
		next_kill_jiffies = jiffies + msecs_to_jiffies(min_interval_ms);
		spin_unlock_irqrestore(&kill_state_lock, flags);
		/* 只消耗本次被换掉的那个卡住受害者的升级额度 */
		if (escalate_tgid)
			skoom_track_mark_escalated_tgid(escalate_tgid);
	}
	return handled;
}

static void skoom_sweep(void)
{
	struct skoom_rec *rec;
	struct hlist_node *tmp;
	int b;
	unsigned long flags;

	spin_lock_irqsave(&skoom_lock, flags);
	hash_for_each_safe(skoom_table, b, tmp, rec, node) {
		if (rec->gen != skoom_gen) {
			hash_del(&rec->node);
			kfree(rec);
		}
	}
	spin_unlock_irqrestore(&skoom_lock, flags);
}

static void skoom_cycle_locked(bool force)
{
	struct task_struct *p, *big = NULL, *fast = NULL;
	unsigned long big_rss = 0;
	long fast_rate = 0, min_rate;
	unsigned long avail, now = jiffies, flags2;
	unsigned long min_rss_pages, kill_min_rss_pages;
	unsigned long long now64 = jiffies_64;
	bool oom_recent, low_mem, act, killed = false;
	unsigned int trig_mask;
	const char *trigger;

	avail = si_mem_available();
	oom_recent = time_before(now, READ_ONCE(oom_last_jiffies) + HZ);
	low_mem = (long)avail < (long)(threshold_mb * 1024UL * 1024UL / PAGE_SIZE);
	act = force || oom_recent || low_mem;

	trig_mask = (force ? 1U : 0U) | (oom_recent ? 2U : 0U) | (low_mem ? 4U : 0U);
	switch (trig_mask) {
	case 1: trigger = "force"; break;
	case 2: trigger = "oom"; break;
	case 3: trigger = "force+oom"; break;
	case 4: trigger = "low-mem"; break;
	case 5: trigger = "force+low-mem"; break;
	case 6: trigger = "oom+low-mem"; break;
	case 7: trigger = "force+oom+low-mem"; break;
	default: trigger = "unknown"; break;
	}

	/* 采样始终执行，保证增长速率一直有上一周期基线 */

	min_rate = (long)growth_min_kbps;
	min_rss_pages = (unsigned long)growth_min_rss_mb * 1024UL * 1024UL / PAGE_SIZE;
	kill_min_rss_pages = (unsigned long)kill_min_rss_mb * 1024UL * 1024UL / PAGE_SIZE;
	skoom_gen++;

	rcu_read_lock();
	for_each_process(p) {
		struct mm_struct *mm;
		unsigned long rss;
		long rate = 0;
		struct skoom_rec *rec;
		unsigned long flags;

		if (skoom_ignored(p) || !skoom_candidate_ok(p))
			continue;

		/* 不用 get_task_mm/mmput：mmput 在 mm 引用归零时会 sleep（exit_mmap），
		 * 不能放在 rcu_read_lock 临界区里。task_lock 是自旋锁，安全。 */
		task_lock(p);
		mm = p->mm;
		if (mm)
			rss = get_mm_rss(mm);
		task_unlock(p);
		if (!mm)
			continue;

		spin_lock_irqsave(&skoom_lock, flags);
		rec = skoom_find(p->tgid);
		if (rec) {
			unsigned long long dt = now64 - rec->stamp;
			if (dt) {
				long delta_kb = (long)((rss > rec->rss_pages ?
					rss - rec->rss_pages : 0) * (PAGE_SIZE / 1024));
				rate = (long)(delta_kb * HZ / dt);
				if (rate < 0)
					rate = 0;
			}
			rec->rss_pages = rss;
			rec->stamp = now64;
			rec->rate_kbps = rate;
			rec->gen = skoom_gen;
		} else {
			rec = kmalloc(sizeof(*rec), GFP_ATOMIC);
			if (rec) {
				rec->tgid = p->tgid;
				rec->rss_pages = rss;
				rec->stamp = now64;
				rec->rate_kbps = 0;
				rec->gen = skoom_gen;
				hash_add(skoom_table, &rec->node, (unsigned int)p->tgid);
			}
		}
		spin_unlock_irqrestore(&skoom_lock, flags);

		if (rss < kill_min_rss_pages)
			continue;

		if (rss > big_rss) {
			if (big)
				put_task_struct(big);
			big = p;
			get_task_struct(p);
			big_rss = rss;
		}
		if (rss >= min_rss_pages && rate > fast_rate && rate >= min_rate) {
			if (fast)
				put_task_struct(fast);
			fast = p;
			get_task_struct(p);
			fast_rate = rate;
		}
	}
	rcu_read_unlock();

	skoom_sweep();
	/* 无论本轮是否击杀都刷新缓存，供 notifier 同步路径使用 */
	skoom_cache_update(big, big_rss, fast, (unsigned long)fast_rate);

	spin_lock_irqsave(&kill_state_lock, flags2);
	if (time_before(jiffies, next_kill_jiffies))
		killed = true;	/* 节流中：本轮不推进窗口 */
	spin_unlock_irqrestore(&kill_state_lock, flags2);

	if (!act || killed) {
		if (big)
			put_task_struct(big);
		if (fast)
			put_task_struct(fast);
		return;
	}

	killed = false;
	if (big) {
		killed |= skoom_do_kill(big, "largest-rss", big_rss, false, trigger);
		put_task_struct(big);
	}
	if (fast && fast != big) {
		killed |= skoom_do_kill(fast, "fastest-growth", (unsigned long)fast_rate, true, trigger);
		put_task_struct(fast);
	} else if (fast) {
		put_task_struct(fast);
	}
	/* 只有真的杀成功才推进节流窗口；dry_run / 无候选一律不推进，
	 * 否则 notifier 的安全闸会误判"刚杀过"而短路内核 OOM。 */
	if (killed) {
		spin_lock_irqsave(&kill_state_lock, flags2);
		next_kill_jiffies = jiffies + msecs_to_jiffies(min_interval_ms);
		spin_unlock_irqrestore(&kill_state_lock, flags2);
	}
}

/* proc 强制轮与 kthread 周期轮共用同一状态，必须串行化 */
static void skoom_cycle(bool force)
{
	mutex_lock(&cycle_lock);
	skoom_cycle_locked(force);
	mutex_unlock(&cycle_lock);
}

static int skoom_thread_fn(void *unused)
{
	while (!kthread_should_stop()) {
		skoom_cycle(false);
		skoom_track_check();
		msleep_interruptible(sample_ms);
	}
	return 0;
}

static int skoom_oom_cb(struct notifier_block *nb, unsigned long action, void *data)
{
	unsigned long *freed = data;
	unsigned long now = jiffies, flags;
	pid_t stuck_tgid = 0;
	bool handled = false, need_kill;

	atomic_inc(&oom_events);
	WRITE_ONCE(oom_last_jiffies, now);

	/* 1 秒内的连续通知算同一轮危机：每轮至少杀一个，已在退出的不重复杀 */
	spin_lock_irqsave(&kill_state_lock, flags);
	if (!time_before(now, last_oom_notify_jiffies + HZ))
		burst_killed = false;
	last_oom_notify_jiffies = now;
	need_kill = !burst_killed;
	spin_unlock_irqrestore(&kill_state_lock, flags);

	/*
	 * 同步击杀：候选来自 kthread 采样缓存；若一个都不合格，
	 * 就按 start_time 杀启动最晚的进程，保证每轮至少有一个受害者。
	 */
	if (sync_kill) {
		bool stuck_pending;

		handled = skoom_dispatch_cached("oom");
		if (!handled) {
			stuck_pending = skoom_track_stuck_needs_escalation(&stuck_tgid);
			/* 兜底保证与卡住升级合并为一次击杀：既满足每轮至少一个，
			 * 又换掉卡住目标，且只消耗该目标的一次升级额度 */
			if (need_kill || stuck_pending)
				handled = skoom_kill_newest(need_kill ? "oom" : "oom-stuck",
							    stuck_pending ? stuck_tgid : 0);
		}
		if (handled) {
			spin_lock_irqsave(&kill_state_lock, flags);
			burst_killed = true;
			spin_unlock_irqrestore(&kill_state_lock, flags);
		}
	}

	/*
	 * out_of_memory():
	 *   blocking_notifier_call_chain(&oom_notify_list, 0, &freed);
	 *   if (freed > 0 && !is_sysrq_oom(oc)) return true;
	 *
	 * 只在"确实杀了进程"或"刚杀过、正在等内存异步释放"时短路内核 OOM。
	 * dry_run / 无合格候选时不置位，交回内核 OOM 处理，避免分配器无限重试
	 * （实测 dry_run + 置位会导致 WSL 陷入 OOM 重试死循环）。
	 */
	/* 释放确认 + 熔断：
	 * - dry_run 绝不短路内核 OOM
	 * - 短路窗口用独立且受限的 release_wait_ms，不再复用节流窗口
	 * - 连续短路超过上限或等待超时仍未真正释放，熔断一段时间并交还内核 OOM
	 */
	if (freed && !dry_run) {
		unsigned long cflags;

		spin_lock_irqsave(&kill_state_lock, cflags);
		if (!time_before(jiffies, circuit_until)) {
			bool recent = handled ||
				time_before(jiffies, READ_ONCE(last_real_kill_jiffies) +
					    msecs_to_jiffies(release_wait_ms));
			if (recent) {
				WRITE_ONCE(*freed, 1);
				if (handled) {
					shortcut_start = jiffies;
					shortcut_count = 0;
				} else {
					if (!shortcut_start)
						shortcut_start = jiffies;
					if (++shortcut_count > SKOOM_MAX_SHORTCUTS ||
					    time_after(jiffies, shortcut_start +
						       msecs_to_jiffies(release_wait_ms))) {
						circuit_until = jiffies + msecs_to_jiffies(1000);
						shortcut_start = 0;
						shortcut_count = 0;
						pr_warn("SKOOM circuit breaker: OOM returned to kernel\n");
					}
				}
			}
		}
		spin_unlock_irqrestore(&kill_state_lock, cflags);
	}

	if (skoom_thread)
		wake_up_process(skoom_thread);
	return NOTIFY_OK;
}

static struct notifier_block skoom_oom_nb = {
	.notifier_call = skoom_oom_cb,
};

static int skoom_proc_show(struct seq_file *m, void *v)
{
	struct skoom_victim b, f;
	unsigned long flags;

	spin_lock_irqsave(&victim_lock, flags);
	b = last_big;
	f = last_fast;
	spin_unlock_irqrestore(&victim_lock, flags);

	seq_printf(m,
		"threshold_mb=%u sample_ms=%u min_interval_ms=%u release_wait_ms=%u\n"
		"growth_min_kbps=%lu growth_min_rss_mb=%u kill_min_rss_mb=%u stuck_timeout_ms=%u\n"
		"sync_kill=%d dry_run=%d whitelist=%s\n"
		"available_mb=%lu oom_events=%d kill_events=%d shortcut_count=%u circuit_until=%lu\n"
		"last_largest:  %d %s metric=%lu count=%u\n"
		"last_fastest:  %d %s metric=%lu count=%u\n"
		"write '1' to this file to force one cycle\n",
		threshold_mb, sample_ms, min_interval_ms, release_wait_ms,
		growth_min_kbps, growth_min_rss_mb, kill_min_rss_mb, stuck_timeout_ms,
		sync_kill, dry_run, whitelist ? whitelist : "",
		(unsigned long)si_mem_available() * PAGE_SIZE / 1024 / 1024,
		atomic_read(&oom_events), atomic_read(&kill_events),
		READ_ONCE(shortcut_count), READ_ONCE(circuit_until),
		b.tgid, b.comm, b.metric, b.count,
		f.tgid, f.comm, f.metric, f.count);
	return 0;
}

static int skoom_proc_open(struct inode *inode, struct file *file)
{
	int ret;

	/* proc_ops 没有 owner 字段，手动持有模块引用，防止 write 途中被 rmmod */
	if (!try_module_get(THIS_MODULE))
		return -ENODEV;
	ret = single_open(file, skoom_proc_show, NULL);
	if (ret)
		module_put(THIS_MODULE);
	return ret;
}

static ssize_t skoom_proc_write(struct file *file, const char __user *buf,
				size_t count, loff_t *pos)
{
	char c;

	if (!count)
		return -EINVAL;
	if (get_user(c, buf))
		return -EFAULT;
	if (c == '1')
		skoom_cycle(true);
	return count;
}

static int skoom_proc_release(struct inode *inode, struct file *file)
{
	int ret = single_release(inode, file);

	module_put(THIS_MODULE);
	return ret;
}

static const struct proc_ops skoom_proc_ops = {
	.proc_open	= skoom_proc_open,
	.proc_read	= seq_read,
	.proc_write	= skoom_proc_write,
	.proc_lseek	= seq_lseek,
	.proc_release	= skoom_proc_release,
};

static int __init skoom_init(void)
{
	int ret;

	if (sample_ms < 50)
		sample_ms = 50;
	if (min_interval_ms < 50)
		min_interval_ms = 50;
	if (threshold_mb > (1U << 20))
		threshold_mb = 1U << 20;
	if (growth_min_rss_mb > (1U << 20))
		growth_min_rss_mb = 1U << 20;
	if (kill_min_rss_mb > (1U << 20))
		kill_min_rss_mb = 1U << 20;
	if (stuck_timeout_ms < 100)
		stuck_timeout_ms = 100;
	if (stuck_timeout_ms > 60000)
		stuck_timeout_ms = 60000;

	WRITE_ONCE(oom_last_jiffies, jiffies - HZ);
	skoom_thread = kthread_run(skoom_thread_fn, NULL, "skoom-monitor");
	if (IS_ERR(skoom_thread))
		return PTR_ERR(skoom_thread);

	ret = register_oom_notifier(&skoom_oom_nb);
	if (ret) {
		kthread_stop(skoom_thread);
		return ret;
	}

	if (!proc_create(SKOOM_PROC_NAME, 0644, NULL, &skoom_proc_ops)) {
		unregister_oom_notifier(&skoom_oom_nb);
		kthread_stop(skoom_thread);
		return -ENOMEM;
	}

	pr_info("SKOOM loaded: threshold=%uMB sample=%ums sync_kill=%d dry_run=%d (OOM notifier registered)\n",
		threshold_mb, sample_ms, sync_kill, dry_run);
	return 0;
}

static void __exit skoom_exit(void)
{
	struct skoom_rec *rec;
	struct hlist_node *tmp;
	int b;
	unsigned long flags;

	unregister_oom_notifier(&skoom_oom_nb);
	remove_proc_entry(SKOOM_PROC_NAME, NULL);
	if (skoom_thread)
		kthread_stop(skoom_thread);

	/* 等所有在途 cycle（含 proc 强制轮）走完再释放共享对象 */
	mutex_lock(&cycle_lock);
	spin_lock_irqsave(&skoom_lock, flags);
	hash_for_each_safe(skoom_table, b, tmp, rec, node) {
		hash_del(&rec->node);
		kfree(rec);
	}
	spin_unlock_irqrestore(&skoom_lock, flags);

	spin_lock_irqsave(&cache_lock, flags);
	if (cached_big)
		put_task_struct(cached_big);
	if (cached_fast)
		put_task_struct(cached_fast);
	cached_big = NULL;
	cached_fast = NULL;
	spin_unlock_irqrestore(&cache_lock, flags);

	spin_lock_irqsave(&track_lock, flags);
	for (b = 0; b < SKOOM_TRACK_MAX; b++) {
		if (skoom_track[b].task)
			put_task_struct(skoom_track[b].task);
		skoom_track[b].task = NULL;
		skoom_track[b].active = false;
	}
	spin_unlock_irqrestore(&track_lock, flags);
	mutex_unlock(&cycle_lock);

	pr_info("SKOOM unloaded: oom_events=%d kill_events=%d\n",
		atomic_read(&oom_events), atomic_read(&kill_events));
}

module_init(skoom_init);
module_exit(skoom_exit);

MODULE_LICENSE("GPL");
MODULE_VERSION("0.1");
MODULE_AUTHOR("作者");
MODULE_DESCRIPTION("接管 Linux 全局 OOM：可用内存不足或 OOM 时击杀最大与增长最快的进程");
