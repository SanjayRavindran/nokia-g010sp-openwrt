CFLAGS := -std=c11 -Wall -Wextra -Werror -g -D_GNU_SOURCE -DLINUX -I../../gpon-onu-drv/src/src/include -I../../gpon-optic-drv/src/include
SAN := -fsanitize=address,undefined

.PHONY: test clean
test: test_monit
	./test_monit
test_monit: test_monit.c ../src/gpon_monit.c
	$(CC) $(CFLAGS) $(SAN) -o $@ test_monit.c
clean:
	rm -f test_monit
