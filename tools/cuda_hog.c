// CUDA 驱动通讯压测进程：占显存 + 占主机内存，并持续调用 cuMemsetD8 制造驱动 ioctl
// 只依赖 WSL 的 libcuda.so，不需要 nvcc / CUDA Toolkit
// 用法：./cuda_hog [-v 显存MB] [-m 主机内存MB]
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/prctl.h>

typedef int CUresult;
typedef int CUdevice;
typedef void *CUdeviceptr;
typedef void *CUcontext;

extern CUresult cuInit(unsigned int Flags);
extern CUresult cuDeviceGet(CUdevice *device, int ordinal);
extern CUresult cuCtxCreate(CUcontext *pctx, unsigned int flags, CUdevice dev);
extern CUresult cuMemAlloc(CUdeviceptr *dptr, size_t bytesize);
extern CUresult cuMemsetD8(CUdeviceptr dst, unsigned char uc, size_t N);
extern CUresult cuMemFree(CUdeviceptr dptr);

int main(int argc, char **argv)
{
	long vram_mb = 1024, host_mb = 1200;
	CUdeviceptr d = 0;
	CUdevice dev = 0;
	CUcontext ctx = 0;
	CUresult r;
	char *p;
	int i;

	for (i = 1; i < argc; i++) {
		if (!strcmp(argv[i], "-v") && i + 1 < argc)
			vram_mb = atol(argv[++i]);
		else if (!strcmp(argv[i], "-m") && i + 1 < argc)
			host_mb = atol(argv[++i]);
	}

	prctl(PR_SET_NAME, (unsigned long)"cuda-hog", 0, 0, 0);
	printf("pid=%ld vram=%ldMB host=%ldMB\n", (long)getpid(), vram_mb, host_mb);
	fflush(stdout);

	r = cuInit(0);
	printf("cuInit=%d\n", r);
	fflush(stdout);
	if (r != 0)
		return 1;

	r = cuDeviceGet(&dev, 0);
	printf("cuDeviceGet=%d dev=%d\n", r, dev);
	fflush(stdout);
	if (r != 0)
		return 1;

	r = cuCtxCreate(&ctx, 0, dev);
	printf("cuCtxCreate=%d ctx=%p\n", r, ctx);
	fflush(stdout);
	if (r != 0)
		return 1;

	r = cuMemAlloc(&d, (size_t)vram_mb * 1024 * 1024);
	printf("cuMemAlloc=%d ptr=%p\n", r, d);
	fflush(stdout);
	if (r != 0)
		return 2;

	p = malloc((size_t)host_mb * 1024 * 1024);
	if (!p)
		return 3;
	memset(p, 0x5a, (size_t)host_mb * 1024 * 1024);
	printf("host_ready\n");
	fflush(stdout);

	for (;;) {
		r = cuMemsetD8(d, 0x5a, 1024 * 1024);
		if (r != 0)
			printf("cuMemsetD8 err=%d\n", r);
		usleep(100000);
	}
	return 0;
}
