// 用户态吃内存测试程序：按指定速率持续分配并触碰内存，到达上限后驻留等待被杀
// 用法：./hog -r 128 -m 1800 -n hog-big
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <unistd.h>

static long rss_kb(void)
{
	FILE *f = fopen("/proc/self/statm", "r");
	long total = 0, resident = 0;

	if (!f)
		return 0;
	if (fscanf(f, "%ld %ld", &total, &resident) != 2)
		resident = 0;
	fclose(f);
	return resident * (sysconf(_SC_PAGESIZE) / 1024);
}

int main(int argc, char **argv)
{
	long rate_mbps = 64, max_mb = 0;
	int interval_ms = 100;
	const char *name = "hog";
	long chunk_kb, total_kb = 0;
	int i;

	for (i = 1; i < argc; i++) {
		if (!strcmp(argv[i], "-r") && i + 1 < argc)
			rate_mbps = atol(argv[++i]);
		else if (!strcmp(argv[i], "-m") && i + 1 < argc)
			max_mb = atol(argv[++i]);
		else if (!strcmp(argv[i], "-i") && i + 1 < argc)
			interval_ms = atoi(argv[++i]);
		else if (!strcmp(argv[i], "-n") && i + 1 < argc)
			name = argv[++i];
		else {
			fprintf(stderr, "usage: %s [-r MB/s] [-m maxMB] [-i ms] [-n name]\n", argv[0]);
			return 2;
		}
	}

	prctl(PR_SET_NAME, (unsigned long)name, 0, 0, 0);
	chunk_kb = rate_mbps * 1024 * interval_ms / 1000;
	if (chunk_kb < 1)
		chunk_kb = 1;

	fprintf(stderr, "%s pid=%ld rate=%ldMB/s max=%ldMB chunk=%ldKB\n",
		name, (long)getpid(), rate_mbps, max_mb, chunk_kb);

	for (;;) {
		void *p = malloc((size_t)chunk_kb * 1024);
		if (!p) {
			fprintf(stderr, "%s malloc failed at %ldMB\n", name, total_kb / 1024);
			break;
		}
		memset(p, 0x5a, (size_t)chunk_kb * 1024);
		total_kb += chunk_kb;
		if (total_kb % (1024 * 16) < chunk_kb)
			fprintf(stderr, "%s allocated=%ldMB rss=%ldMB\n",
				name, total_kb / 1024, rss_kb() / 1024);
		if (max_mb && total_kb >= max_mb * 1024) {
			fprintf(stderr, "%s reached max=%ldMB, holding...\n", name, max_mb);
			break;
		}
		usleep((useconds_t)interval_ms * 1000);
	}

	for (;;)
		pause();
	return 0;
}
