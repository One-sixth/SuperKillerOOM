// 触发 D 状态的测试进程：先占主机内存成为候选 victim，再 read /dev/skoom_dstate 进入不可中断睡眠
// 用法：./dstate_probe [-m 主机内存MB] [-n 名称]
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/prctl.h>

int main(int argc, char **argv)
{
	long host_mb = 120;
	const char *name = "dstate-probe";
	char *p, buf[1];
	int fd, i;

	for (i = 1; i < argc; i++) {
		if (!strcmp(argv[i], "-m") && i + 1 < argc)
			host_mb = atol(argv[++i]);
		else if (!strcmp(argv[i], "-n") && i + 1 < argc)
			name = argv[++i];
	}

	prctl(PR_SET_NAME, (unsigned long)name, 0, 0, 0);
	p = malloc((size_t)host_mb * 1024 * 1024);
	if (!p)
		return 1;
	memset(p, 0x5a, (size_t)host_mb * 1024 * 1024);

	fd = open("/dev/skoom_dstate", O_RDONLY);
	if (fd < 0) {
		perror("open");
		return 2;
	}
	printf("pid=%ld name=%s entering D state\n", (long)getpid(), name);
	fflush(stdout);
	read(fd, buf, 1);	/* 内核 msleep()，进程 TASK_UNINTERRUPTIBLE */
	printf("pid=%ld woke\n", (long)getpid());
	fflush(stdout);
	close(fd);
	return 0;
}
