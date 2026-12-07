/* SPDX-License-Identifier: GPL-2.0-only OR BSD-2-Clause */
/*
 * The probe diagnostic may halt TC1 to read TCRESTART. It must put
 * TCHalt back before it leaves VPE configuration state. vpe_run()
 * treats a TC with TCSTATUS.A set or with H clear as already active
 * and refuses to start it; leaving H set also freezes whoever was
 * running. An already-halted TC must not be resumed.
 *
 * Copyright (c) 2026 the falcon-gpon-feed authors
 */
#include "sfp_eeprom.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_fail;

static void expect(int cond, const char *msg)
{
	if (!cond) {
		fprintf(stderr, "FAIL: %s\n", msg);
		g_fail++;
	}
}

/* Register after the writes sfp_log_vpe_state is required to make. */
static uint32_t after_sample(uint32_t before)
{
	struct sfp_tc_sample plan;
	uint32_t reg = before;

	sfp_tc_sample_plan(before, &plan);
	if (plan.action == SFP_TC_SAMPLE_HALT) {
		reg = plan.halt_value;
		reg = plan.restore;
	}
	return reg;
}

static void check_one(uint32_t before)
{
	struct sfp_tc_sample plan;
	uint32_t forgotten;

	sfp_tc_sample_plan(before, &plan);
	expect(after_sample(before) == before,
	       "sampling TCHalt leaves the register as it was");
	if (before & SFP_TC_SAMPLE_H) {
		expect(plan.action == SFP_TC_SAMPLE_LEAVE,
		       "an already halted TC is not written");
		expect(plan.restore == before,
		       "restore of a halted TC still has H set");
		return;
	}
	expect(plan.action == SFP_TC_SAMPLE_HALT,
	       "a running TC is halted so TCRESTART is the PC");
	expect((plan.halt_value & SFP_TC_SAMPLE_H) != 0,
	       "the halt write sets H");
	expect((plan.restore & SFP_TC_SAMPLE_H) == 0,
	       "the value written back has H clear");
	expect(plan.restore == (before & ~SFP_TC_SAMPLE_H),
	       "bits other than H are preserved");
	forgotten = plan.halt_value;
	expect(forgotten != before,
	       "halting without the write-back is a different register");
}

static char *read_file(const char *path)
{
	FILE *f;
	char *src;
	long n;

	f = fopen(path, "r");
	if (!f)
		return NULL;
	if (fseek(f, 0, SEEK_END) != 0) {
		fclose(f);
		return NULL;
	}
	n = ftell(f);
	if (n < 0 || n > 1024 * 1024) {
		fclose(f);
		return NULL;
	}
	rewind(f);
	src = malloc((size_t)n + 1);
	if (!src) {
		fclose(f);
		return NULL;
	}
	if (fread(src, 1, (size_t)n, f) != (size_t)n) {
		free(src);
		fclose(f);
		return NULL;
	}
	src[n] = '\0';
	fclose(f);
	return src;
}

/* Body of sfp_log_vpe_state, including the outer braces. */
static char *fn_body(const char *src)
{
	const char *sig = "static void sfp_log_vpe_state";
	const char *p = strstr(src, sig);
	const char *q;
	char *body;
	int depth = 0;
	size_t n = 0, cap;

	if (!p)
		return NULL;
	q = strchr(p, '{');
	if (!q)
		return NULL;
	cap = strlen(q) + 1;
	body = malloc(cap);
	if (!body)
		return NULL;
	for (; *q; q++) {
		body[n++] = *q;
		if (*q == '{')
			depth++;
		else if (*q == '}') {
			depth--;
			if (depth == 0) {
				body[n] = '\0';
				return body;
			}
		}
	}
	free(body);
	return NULL;
}

static void check_driver(void)
{
	char *src = read_file("../gpon_sfp_eeprom.c");
	char *body;
	char *restart, *vpc, *halt_wr, *res_wr;
	char *guard_halt, *guard_restore;

	if (!src)
		src = read_file("gpon-sfp-eeprom/gpon_sfp_eeprom.c");
	expect(src != NULL, "driver source is readable");
	if (!src)
		return;
	body = fn_body(src);
	expect(body != NULL, "sfp_log_vpe_state is present");
	if (!body) {
		free(src);
		return;
	}

	expect(strstr(body, "sfp_tc_sample_plan") != NULL,
	       "the diagnostic uses sfp_tc_sample_plan");
	restart = strstr(body, "read_tc_c0_tcrestart");
	halt_wr = strstr(body, "write_tc_c0_tchalt(plan.halt_value)");
	res_wr = strstr(body, "write_tc_c0_tchalt(plan.restore)");
	vpc = strstr(body, "clear_c0_mvpcontrol");
	expect(restart && halt_wr && res_wr && vpc,
	       "halt, PC read, restore and VPC release are all present");
	if (restart && halt_wr && res_wr && vpc) {
		expect(halt_wr < restart,
		       "H is set before TCRESTART is read");
		expect(restart < res_wr,
		       "TCHalt is restored after the PC read");
		expect(res_wr < vpc,
		       "TCHalt is restored before VPC is cleared");
	}
	guard_halt = strstr(body, "if (plan.action == SFP_TC_SAMPLE_HALT)");
	guard_restore = guard_halt ?
		strstr(guard_halt + 1, "if (plan.action == SFP_TC_SAMPLE_HALT)") :
		NULL;
	expect(guard_halt && guard_restore && halt_wr && res_wr &&
	       guard_halt < halt_wr && halt_wr < guard_restore &&
	       guard_restore < res_wr,
	       "both TCHalt writes are guarded, so a halted TC is not resumed");
	expect(strstr(body, "write_tc_c0_tcstatus") == NULL,
	       "the diagnostic does not clear TCSTATUS.A");
	expect(strstr(body, "vpe1_sw_stop") == NULL,
	       "the diagnostic does not stop the TC");
	expect(strstr(body, "halted to sample PC") == NULL,
	       "the log does not claim the TC was left halted");

	free(body);
	free(src);
}

int main(void)
{
	static const uint32_t samples[] = {
		0u, 1u, 0x2u, 0x3u,
		0x80000000u, 0x80000001u,
		0xfffffffeu, 0xffffffffu
	};
	size_t i;

	for (i = 0; i < sizeof(samples) / sizeof(samples[0]); i++)
		check_one(samples[i]);
	check_driver();

	if (g_fail) {
		fprintf(stderr, "%d failure(s)\n", g_fail);
		return 1;
	}
	return 0;
}
