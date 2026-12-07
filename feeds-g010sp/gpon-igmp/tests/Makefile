CFLAGS := -std=c11 -Wall -Wextra -Werror -g -D_GNU_SOURCE -DLINUX -I../../gpon-onu-drv/src/src/include
SAN := -fsanitize=address,undefined

.PHONY: test clean
test: test_igmp
	./test_igmp
test_igmp: test_igmp.c ../src/gpon_igmp.c
	$(CC) $(CFLAGS) $(SAN) -o $@ test_igmp.c
clean:
	rm -f test_igmp
