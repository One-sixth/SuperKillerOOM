# DKMS: make KDIR=${kernel_source_dir}   （由 dkms.conf 传入）
# 手工: make KDIR=/path/to/full/kernel/tree
# WSL 无完整 headers 时请用项目根的 build.sh，它直接指定预处理过的源码树。
ifneq ($(KERNELRELEASE),)
obj-m += superkiller_oom.o
obj-m += dstate_stuck.o
else
KDIR ?= /lib/modules/$(shell uname -r)/build
PWD := $(shell pwd)

.PHONY: all clean
all:
	$(MAKE) -C $(KDIR) M=$(PWD) modules

clean:
	$(MAKE) -C $(KDIR) M=$(PWD) clean
endif
