# Host tests. Not used by the OpenWrt package build.
CC ?= gcc
CFLAGS ?= -std=c11 -Wall -Wextra -Werror -D_GNU_SOURCE -g \
	-fno-omit-frame-pointer -fsanitize=address,undefined -fno-sanitize-recover=all
SRC := ../src/identity.c
BIN_DIR := .

.PHONY: test clean

test: $(BIN_DIR)/test_identity $(BIN_DIR)/gpon-identity
	./test_identity
	python3 ./test_fw_env.py
	sh ./apply-macs.sh
	mkdir -p testdata
	printf '%s\n' \
		'ont_serial=abcd12345678' \
		'ont_password=s3cret' \
		'ethaddr=02:00:00:00:00:10' \
		> testdata/factory.env
	printf '%s\n' \
		"gpon.identity.serial=''" \
		"gpon.identity.ploam_password=''" \
		> testdata/uci.show
	GPON_IDENTITY_NO_SYSLOG=1 \
	GPON_IDENTITY_FACTORY=$$(pwd)/testdata/factory.env \
	GPON_IDENTITY_UCI=$$(pwd)/testdata/uci.show \
	GPON_IDENTITY_OUT=$$(pwd)/testdata/identity \
		./gpon-identity
	GPON_IDENTITY_NO_SYSLOG=1 \
	GPON_IDENTITY_FACTORY=$$(pwd)/testdata/factory.env \
	GPON_IDENTITY_UCI=$$(pwd)/testdata/uci.show \
		./gpon-identity --json > testdata/out.json
	grep -q '"ploam_password": "********"' testdata/out.json
	grep -q '"serial": "ABCD12345678"' testdata/out.json
	if grep -q s3cret testdata/out.json; then echo "json leaked password"; exit 1; fi
	if grep -q 733363726574 testdata/out.json; then echo "json leaked password hex"; exit 1; fi
	# Rewrite with a new serial and expect a re-range notice without the secret.
	printf '%s\n' "gpon.identity.serial='ZZZZDEADBEEF'" > testdata/uci2.show
	GPON_IDENTITY_NO_SYSLOG=1 \
	GPON_IDENTITY_FACTORY=$$(pwd)/testdata/factory.env \
	GPON_IDENTITY_UCI=$$(pwd)/testdata/uci2.show \
	GPON_IDENTITY_OUT=$$(pwd)/testdata/identity \
		./gpon-identity --reload > testdata/reload.out 2> testdata/reload.err
	grep -q 're-ranging required: serial changed; not triggered' testdata/reload.err
	if grep -q s3cret testdata/reload.err; then echo "reload log leaked password"; exit 1; fi
	grep -q 'serial=ZZZZDEADBEEF' testdata/identity
	grep -q 'ploam_password=73336372657400000000' testdata/identity
	mode=$$(stat -c '%a' testdata/identity); \
		test "$$mode" = 600
	GPON_IDENTITY_NO_SYSLOG=1 \
	GPON_IDENTITY_FACTORY=$$(pwd)/testdata/factory.env \
	GPON_IDENTITY_UCI=$$(pwd)/testdata/uci.show \
		./gpon-identity --mac-lines > testdata/macs.txt
	test ! -s testdata/macs.txt
	# A failed factory read must not replace a previously written identity.
	if GPON_IDENTITY_NO_SYSLOG=1 \
		GPON_IDENTITY_FACTORY=$$(pwd)/testdata/missing.env \
		GPON_IDENTITY_UCI=$$(pwd)/testdata/uci2.show \
		GPON_IDENTITY_OUT=$$(pwd)/testdata/identity \
		./gpon-identity --reload > testdata/failure.out 2> testdata/failure.err; then \
		echo "missing factory unexpectedly accepted"; exit 1; \
	fi
	grep -q 'serial=ZZZZDEADBEEF' testdata/identity
	grep -q 'factory env unavailable' testdata/failure.err
	# No factory env, but UCI has a valid serial + password: file is written
	# with those two fields plus the vendor derived from the serial.
	rm -f testdata/identity
	printf '%s\n' "gpon.identity.serial='ZZZZDEADBEEF'" \
		"gpon.identity.ploam_password='0123456789'" \
		"gpon.identity.mac_lct='01:00:5e:00:00:01'" > testdata/uci3.show
	GPON_IDENTITY_NO_SYSLOG=1 \
	GPON_IDENTITY_FACTORY=$$(pwd)/testdata/missing.env \
	GPON_IDENTITY_UCI=$$(pwd)/testdata/uci3.show \
	GPON_IDENTITY_OUT=$$(pwd)/testdata/identity \
		./gpon-identity --reload 2> testdata/degraded.err
	grep -q 'serial=ZZZZDEADBEEF' testdata/identity
	grep -q 'ploam_password=' testdata/identity
	grep -q 'vendor_id=ZZZZ' testdata/identity
	test $$(wc -l < testdata/identity) = 3
	grep -q 'identity from UCI only' testdata/degraded.err
	# multicast mac_lct override is rejected by the binary
	GPON_IDENTITY_NO_SYSLOG=1 GPON_IDENTITY_FACTORY=$$(pwd)/testdata/factory.env \
	GPON_IDENTITY_UCI=$$(pwd)/testdata/uci3.show ./gpon-identity --mac-lines > testdata/macs3.txt
	test ! -s testdata/macs3.txt
	grep -q 'procd_add_reload_trigger gpon' ../files/gpon-identity.init
	grep -q 'procd_send_signal omcid' ../files/gpon-identity.init

$(BIN_DIR)/test_identity: test_identity.c $(SRC) ../src/identity.h
	$(CC) $(CFLAGS) -I../src -o $@ test_identity.c $(SRC)

$(BIN_DIR)/gpon-identity: ../src/main.c $(SRC) ../src/identity.h
	$(CC) $(CFLAGS) -DGPON_IDENTITY_TESTING -I../src -o $@ ../src/main.c $(SRC)

clean:
	rm -f test_identity gpon-identity
	rm -rf testdata
