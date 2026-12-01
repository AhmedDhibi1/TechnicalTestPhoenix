# SPDX-License-Identifier: GPL-2.0
ifneq ($(KERNELRELEASE),)

obj-m := phoenix_mon.o
ccflags-y := -I$(src)/../include

else

KDIR ?= /lib/modules/$(shell uname -r)/build

all:
	$(MAKE) -C $(KDIR) M=$(CURDIR) modules

clean:
	$(MAKE) -C $(KDIR) M=$(CURDIR) clean

.PHONY: all clean

endif
