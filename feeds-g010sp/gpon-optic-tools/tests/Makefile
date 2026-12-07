# SPDX-License-Identifier: GPL-2.0-only OR BSD-2-Clause
CFLAGS := -std=gnu11 -Wall -Wextra -Werror -g -DLINUX -I../src/compat -I../src -I../../gpon-optic-drv/src/include
SAN := -fsanitize=address,undefined

.PHONY: test clean
test: test_apply test_gpon_cal test_otop
	./test_apply
	./test_gpon_cal
	./test_otop

test_apply: test_apply.c ../src/optic_apply.c ../src/optic_apply.h
	$(CC) $(CFLAGS) $(SAN) -o $@ test_apply.c ../src/optic_apply.c

test_gpon_cal: test_gpon_cal.c ../src/gpon_cal.c
	$(CC) $(CFLAGS) $(SAN) -DGPON_CAL_TEST -Wl,--wrap=open,--wrap=close,--wrap=read,--wrap=ioctl \
		-o $@ test_gpon_cal.c ../src/gpon_cal.c -lm

test_otop: test_otop.c ../src/otop.c
	$(CC) $(CFLAGS) $(SAN) -DOTOP_TEST -Wl,--wrap=open,--wrap=close,--wrap=read,--wrap=ioctl \
		-o $@ test_otop.c ../src/otop.c -lm

clean:
	rm -f test_apply test_gpon_cal test_otop
