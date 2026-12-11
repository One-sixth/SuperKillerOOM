// SPDX-License-Identifier: GPL-2.0
// 测试用字符设备：read() 时进入不可中断睡眠（TASK_UNINTERRUPTIBLE），
// 有界时长后自动醒来。SIGKILL 对它也必须等睡眠结束才能生效。
// 仅用于 WSL 研究环境验证 OOM killer 的"卡住受害者跳过"逻辑。
#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/init.h>
#include <linux/fs.h>
#include <linux/cdev.h>
#include <linux/device.h>
#include <linux/delay.h>
#include <linux/uaccess.h>

#define DSTATE_NAME "skoom_dstate"

static dev_t dstate_devno;
static struct cdev dstate_cdev;
static struct class *dstate_class;

static unsigned int sleep_ms = 5000;
module_param(sleep_ms, uint, 0644);
MODULE_PARM_DESC(sleep_ms, "read() 时不可中断睡眠时长（毫秒），默认 5000");

static int dstate_open(struct inode *inode, struct file *file)
{
	return 0;
}

static ssize_t dstate_read(struct file *file, char __user *buf,
			   size_t count, loff_t *ppos)
{
	pr_info("SKOOM_DSTATE: pid=%d entering uninterruptible sleep %ums\n",
		task_pid_nr(current), sleep_ms);
	msleep(sleep_ms);	/* TASK_UNINTERRUPTIBLE，信号不可唤醒 */
	pr_info("SKOOM_DSTATE: pid=%d woke\n", task_pid_nr(current));
	return 0;
}

static const struct file_operations dstate_fops = {
	.owner		= THIS_MODULE,
	.open		= dstate_open,
	.read		= dstate_read,
	.llseek		= noop_llseek,
};

static int __init dstate_init(void)
{
	struct device *dev;
	int ret;

	ret = alloc_chrdev_region(&dstate_devno, 0, 1, DSTATE_NAME);
	if (ret)
		return ret;
	cdev_init(&dstate_cdev, &dstate_fops);
	dstate_cdev.owner = THIS_MODULE;
	ret = cdev_add(&dstate_cdev, dstate_devno, 1);
	if (ret)
		goto err_region;

	dstate_class = class_create(DSTATE_NAME);
	if (IS_ERR(dstate_class)) {
		ret = PTR_ERR(dstate_class);
		goto err_cdev;
	}
	dev = device_create(dstate_class, NULL, dstate_devno, NULL, DSTATE_NAME);
	if (IS_ERR(dev)) {
		ret = PTR_ERR(dev);
		class_destroy(dstate_class);
		goto err_cdev;
	}

	pr_info("SKOOM_DSTATE ready: major=%d minor=%d sleep_ms=%u\n",
		MAJOR(dstate_devno), MINOR(dstate_devno), sleep_ms);
	return 0;

err_cdev:
	cdev_del(&dstate_cdev);
err_region:
	unregister_chrdev_region(dstate_devno, 1);
	return ret;
}

static void __exit dstate_exit(void)
{
	device_destroy(dstate_class, dstate_devno);
	class_destroy(dstate_class);
	cdev_del(&dstate_cdev);
	unregister_chrdev_region(dstate_devno, 1);
	pr_info("SKOOM_DSTATE unloaded\n");
}

module_init(dstate_init);
module_exit(dstate_exit);

MODULE_LICENSE("GPL");
MODULE_VERSION("0.1");
MODULE_AUTHOR("作者");
MODULE_DESCRIPTION("测试用：read() 进入有界不可中断睡眠，模拟卡住的 OOM victim");
