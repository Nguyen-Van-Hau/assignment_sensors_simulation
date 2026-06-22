# obj-m := helloworld.o

# KERNELDIR ?= /lib/modules/$(shell uname -r)/build

# all default: modules
# install: modules_install

# modules modules_install help clean:
# 	$(MAKE) -C $(KERNELDIR) M=$(shell pwd) $@ 

obj-m += sensor_driver.o

ccflags-y := -Wall -Wextra

all:
	make -C /lib/modules/$(shell uname -r)/build M=$(PWD) modules

clean:
	make -C /lib/modules/$(shell uname -r)/build M=$(PWD) clean