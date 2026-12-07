# SPDX-License-Identifier: GPL-2.0-only
# Cross build via luci.mk (CC/CFLAGS from OpenWrt) or host build for tests.
GPON_ROOT ?= $(if $(TOPDIR),$(TOPDIR)/feeds/g010sp,../..)
override CPPFLAGS += -I$(GPON_ROOT)/gpon-onu-drv/src/src/include \
	-I$(GPON_ROOT)/gpon-optic-drv/src/include \
	-I$(GPON_ROOT)/ltq-osal/include
override CFLAGS += -Wall -Wextra -Werror

all compile: gpon-status
gpon-status: gpon-status.c
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -o $@ $<
install: gpon-status
	install -d $(DESTDIR)/usr/sbin
	install -m 0755 gpon-status $(DESTDIR)/usr/sbin/gpon-status
clean:
	rm -f gpon-status
