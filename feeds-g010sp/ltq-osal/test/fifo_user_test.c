// SPDX-License-Identifier: GPL-2.0-only
/* x86 userspace runner for fifo_selftest.h. Not built by the kernel module. */
#include <stdio.h>

#include "fifo_selftest.h"

int main(void)
{
	const char *why = NULL;
	int ret = ltq_fifo_selftest(&why);

	if (ret) {
		fprintf(stderr, "fifo selftest failed: %s\n",
			why ? why : "unknown");
		return 1;
	}
	return 0;
}
