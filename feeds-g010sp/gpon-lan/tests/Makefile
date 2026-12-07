# SPDX-License-Identifier: GPL-2.0-only
# Host test: make -C gpon-lan/tests test
INC := ../../gpon-onu-drv/src/src/include
CFLAGS := -std=c11 -D_GNU_SOURCE -DLINUX -Wall -Wextra -Werror -g -I$(INC) -I../src

.PHONY: test clean
test: test_lan
	./test_lan
test_lan: test_lan.c ../src/gpon-lan.c
	$(CC) $(CFLAGS) -DGPON_LAN_TEST -fsanitize=address,undefined -o $@ test_lan.c ../src/gpon-lan.c
clean:
	rm -f test_lan
