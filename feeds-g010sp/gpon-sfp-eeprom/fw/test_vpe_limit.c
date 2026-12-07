/* SPDX-License-Identifier: GPL-2.0-only OR BSD-2-Clause */
/*
 * The VPE1 blob is copied at physical 0x03f00000. ramoops starts at
 * 0x03f20000. A blob the driver accepts must not cross that line.
 * vpe1_mem stays 1 MiB and is a separate check.
 *
 * Copyright (c) 2026 the falcon-gpon-feed authors
 */
#include "sfp_eeprom.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Layout from patch 0010. Independent of the (possibly wrong) cap macro. */
#define VPE_RESERVATION	0x00020000u
#define RAMOOPS_PHYS	0x03f20000u

static int g_fail;

static void expect(int cond, const char *msg)
{
	if (!cond) {
		fprintf(stderr, "FAIL: %s\n", msg);
		g_fail++;
	}
}

/* Bytes [VPE_PHYS, VPE_PHYS + size) do not enter ramoops. */
static int stays_off_ramoops(size_t size)
{
	if (size > (size_t)(0xffffffffu - SFP_EEPROM_VPE_PHYS))
		return 0;
	return SFP_EEPROM_VPE_PHYS + (uint32_t)size <= RAMOOPS_PHYS;
}

/* sfp_start_vpe must ask the helper before it copies. */
static int copy_is_guarded(void)
{
	FILE *f;
	char *src;
	long n;
	const char *fn, *ok, *mem;
	int guarded;

	f = fopen("../gpon_sfp_eeprom.c", "r");
	if (!f)
		f = fopen("gpon-sfp-eeprom/gpon_sfp_eeprom.c", "r");
	if (!f)
		return 0;
	if (fseek(f, 0, SEEK_END) != 0) {
		fclose(f);
		return 0;
	}
	n = ftell(f);
	if (n < 0 || n > 1024 * 1024) {
		fclose(f);
		return 0;
	}
	rewind(f);
	src = malloc((size_t)n + 1);
	if (!src) {
		fclose(f);
		return 0;
	}
	if (fread(src, 1, (size_t)n, f) != (size_t)n) {
		free(src);
		fclose(f);
		return 0;
	}
	src[n] = '\0';
	fclose(f);

	fn = strstr(src, "sfp_start_vpe");
	ok = fn ? strstr(fn, "sfp_eeprom_vpe_copy_ok") : NULL;
	mem = fn ? strstr(fn, "memcpy") : NULL;
	guarded = ok && mem && ok < mem;
	free(src);
	return guarded;
}

int main(void)
{
	static const size_t sizes[] = {
		0, 1, 0x1000, 0x20000, 0x20001, 0x40000,
		0x80000, 0x100000, 0x100001
	};
	size_t i;

	expect(SFP_EEPROM_VPE_MEM == 0x00100000u,
	       "vpe1_mem window stays 1 MiB");
	expect(SFP_EEPROM_VPE_PHYS == 0x03f00000u, "VPE physical base");
	expect(SFP_EEPROM_VPE_PHYS + VPE_RESERVATION == RAMOOPS_PHYS,
	       "128 KiB reservation ends where ramoops starts");
	expect(SFP_EEPROM_VPE_IMAGE_MAX == VPE_RESERVATION,
	       "copy cap is the 128 KiB reservation, not vpe1_mem");

	expect(sfp_eeprom_vpe_copy_ok(VPE_RESERVATION, SFP_EEPROM_VPE_MEM),
	       "128 KiB image is accepted when vpe1_mem is 1 MiB");
	expect(!sfp_eeprom_vpe_copy_ok(VPE_RESERVATION + 1, SFP_EEPROM_VPE_MEM),
	       "128 KiB + 1 is refused before memcpy");
	expect(!sfp_eeprom_vpe_copy_ok(SFP_EEPROM_VPE_MEM, SFP_EEPROM_VPE_MEM),
	       "1 MiB image is refused (it covers ramoops)");
	expect(!sfp_eeprom_vpe_copy_ok(0x10000, 0x8000),
	       "copy also stays inside vpe1_get_max_mem");
	expect(sfp_eeprom_vpe_copy_ok(0x8000, 0x8000),
	       "size equal to a smaller max_mem is accepted");

	for (i = 0; i < sizeof(sizes) / sizeof(sizes[0]); i++) {
		if (!sfp_eeprom_vpe_copy_ok(sizes[i], SFP_EEPROM_VPE_MEM))
			continue;
		if (stays_off_ramoops(sizes[i]))
			continue;
		fprintf(stderr,
			"FAIL: accepted %zu bytes at 0x%08x reaches ramoops\n",
			sizes[i], SFP_EEPROM_VPE_PHYS);
		g_fail++;
	}

	expect(copy_is_guarded(),
	       "sfp_start_vpe calls sfp_eeprom_vpe_copy_ok before memcpy");

	if (g_fail) {
		fprintf(stderr, "%d failure(s)\n", g_fail);
		return 1;
	}
	return 0;
}
