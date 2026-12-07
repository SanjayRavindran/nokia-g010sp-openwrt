# SPDX-License-Identifier: GPL-2.0-only
CC ?= cc
CPPFLAGS += -I../../include
CFLAGS += -std=c11 -Wall -Wextra -Werror
LDLIBS += -luci -lubox

SRC = main.c monitor.c devio.c page_apply.c sff8472.c sfp_cfg.c sfp_log.c
ONU_INC ?= ../../../gpon-onu-drv/src/src/include
CPPFLAGS += -I$(ONU_INC)

.PHONY: all test clean
all: sfp-eeprom

sfp-eeprom: $(SRC) *.h ../../include/sfp_eeprom.h
	$(CC) $(CPPFLAGS) $(CFLAGS) -DHAVE_UCI -DHAVE_UBOX $(LDFLAGS) -o $@ $(SRC) $(LDLIBS)

test: test_sfp_eeprom.c sff8472.c sfp_cfg.c devio.c page_apply.c *.h ../../include/sfp_eeprom.h
	$(CC) $(CPPFLAGS) -std=c11 -Wall -Wextra -Werror -g -O1 \
		-fsanitize=address,undefined -fno-omit-frame-pointer \
		-o test_sfp_eeprom test_sfp_eeprom.c sff8472.c sfp_cfg.c devio.c \
		page_apply.c
	ASAN_OPTIONS=detect_leaks=1:halt_on_error=1 ./test_sfp_eeprom

clean:
	rm -f sfp-eeprom test_sfp_eeprom
