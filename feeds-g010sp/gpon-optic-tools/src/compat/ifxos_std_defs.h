/* SPDX-License-Identifier: GPL-2.0-only OR BSD-2-Clause */
/* Userspace shim: the optic driver headers include the IFXOS headers, which
 * only matter inside the kernel (ltq-osal is a kernel-only replacement).
 * The control tool only needs the libc headers IFXOS used to pull in. */
#ifndef OPTIC_TOOLS_IFXOS_SHIM_H
#define OPTIC_TOOLS_IFXOS_SHIM_H
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#endif
