/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef LTQ_OSAL_STUB_LINUX_STRING_H
#define LTQ_OSAL_STUB_LINUX_STRING_H

#include <stddef.h>

void *memcpy(void *dst, const void *src, size_t len);
void *memset(void *dst, int value, size_t len);

#endif
