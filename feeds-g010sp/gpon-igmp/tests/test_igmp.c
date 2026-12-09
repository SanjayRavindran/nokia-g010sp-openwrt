/* SPDX-License-Identifier: GPL-2.0-only */
#define GPON_IGMP_TEST 1
#include "../src/gpon_igmp.c"

#include <assert.h>

struct hw_call {
	int add;
	uint32_t fid, lan_port;
	uint8_t ip[4];
};

static struct hw_call g_calls[32];
static unsigned g_ncalls;

static int mock_hw_op(void *ctx, int add, uint32_t fid, uint32_t lan_port, const uint8_t ip[4])
{
	(void)ctx;
	assert(g_ncalls < 32);
	g_calls[g_ncalls].add = add;
	g_calls[g_ncalls].fid = fid;
	g_calls[g_ncalls].lan_port = lan_port;
	g_calls[g_ncalls].ip[0] = ip[0];
	memcpy(g_calls[g_ncalls].ip, ip, 4);
	g_ncalls++;
	return 0;
}

static int mock_fid_lookup(void *ctx, uint16_t vid, uint32_t *fid)
{
	(void)ctx;
	if (vid == 100) {
		*fid = 7;
		return 0;
	}
	return -1;
}

static size_t build_igmp_pkt(uint8_t *out, uint16_t vlan, const uint8_t *igmp, size_t ilen)
{
	size_t off = 0;

	memset(out, 0, 128);
	out[0] = 0x01; out[1] = 0x00; out[2] = 0x5e; out[5] = 0x01;
	out[6] = 0x02; out[7] = 0x11;
	if (vlan) {
		out[12] = 0x81; out[13] = 0x00;
		out[14] = (uint8_t)(vlan >> 8); out[15] = (uint8_t)vlan;
		out[16] = 0x08; out[17] = 0x00;
		off = 18;
	} else {
		out[12] = 0x08; out[13] = 0x00;
		off = 14;
	}
	uint8_t *ip = out + off;
	uint16_t tot = (uint16_t)(20 + ilen);
	ip[0] = 0x45;
	ip[2] = (uint8_t)(tot >> 8); ip[3] = (uint8_t)tot;
	ip[8] = 1; /* TTL 1 */
	ip[9] = 2; /* IGMP */
	ip[12] = 192; ip[13] = 168; ip[14] = 1; ip[15] = 10;
	ip[16] = 224; ip[17] = 0; ip[18] = 0; ip[19] = 22;
	uint16_t ipcsum = rfc1071_sum(ip, 20);
	ip[10] = (uint8_t)(ipcsum >> 8); ip[11] = (uint8_t)ipcsum;

	memcpy(ip + 20, igmp, ilen);
	ip[22] = 0; ip[23] = 0;
	uint16_t icsum = rfc1071_sum(ip + 20, ilen);
	ip[22] = (uint8_t)(icsum >> 8); ip[23] = (uint8_t)icsum;
	return off + tot;
}

int main(void)
{
	struct igmp_ctx c;
	uint8_t pkt[256], ig[32];
	size_t n;

	memset(&c, 0, sizeof c);
	snprintf(c.cfg.iface, sizeof c.cfg.iface, "lct0");
	c.cfg.lan_port = 3;
	c.cfg.fid = 0;
	c.cfg.robustness = 2;
	c.cfg.query_interval = 10;
	c.cfg.query_resp_interval = 5;
	c.cfg.max_groups = 2;
	c.cfg.fast_leave = 1;
	c.cfg.status_path = "/tmp/test-gpon-igmp-status.json";
	c.hw_op = mock_hw_op;
	c.fid_lookup = mock_fid_lookup;

	/* 1. Link-local 224.0.0.22 MUST be bypassed (RFC 4541 §2.1.2) */
	memset(ig, 0, 8);
	ig[0] = 0x16; ig[4] = 224; ig[5] = 0; ig[6] = 0; ig[7] = 22;
	n = build_igmp_pkt(pkt, 0, ig, 8);
	assert(igmp_process_frame(&c, pkt, n, 100) == 0);
	assert(g_ncalls == 0);

	/* 2. VLAN-tagged IGMPv2 Join 239.1.2.3 */
	ig[4] = 239; ig[5] = 1; ig[6] = 2; ig[7] = 3;
	n = build_igmp_pkt(pkt, 100, ig, 8);
	assert(igmp_process_frame(&c, pkt, n, 100) == 0);
	assert(g_ncalls == 1 && g_calls[0].add == 1 && g_calls[0].fid == 7 && g_calls[0].ip[0] == 239 && g_calls[0].ip[3] == 3);

	/* 3. Bad IGMP checksum rejected */
	pkt[n - 1] ^= 0xff;
	assert(igmp_process_frame(&c, pkt, n, 101) == -1);
	assert(g_ncalls == 1);

	/* 4. IGMPv3 Membership Report (CHANGE_TO_EXCLUDE 239.9.9.9) */
	memset(ig, 0, 16);
	ig[0] = 0x22;
	ig[6] = 0; ig[7] = 1; /* 1 record */
	ig[8] = 4; /* CHANGE_TO_EXCLUDE */
	ig[12] = 239; ig[13] = 9; ig[14] = 9; ig[15] = 9;
	n = build_igmp_pkt(pkt, 0, ig, 16);
	assert(igmp_process_frame(&c, pkt, n, 105) == 0);
	assert(g_ncalls == 2 && g_calls[1].add == 1 && g_calls[1].ip[1] == 9);

	/* 5. max_groups=2 blocks 3rd group */
	memset(ig, 0, 8);
	ig[0] = 0x16; ig[4] = 239; ig[5] = 5; ig[6] = 5; ig[7] = 5;
	n = build_igmp_pkt(pkt, 0, ig, 8);
	assert(igmp_process_frame(&c, pkt, n, 106) == 0);
	assert(g_ncalls == 2);

	/* 6. Fast leave 239.1.2.3 on VLAN 100 -> DELETE fid 7 */
	ig[0] = 0x17; ig[4] = 239; ig[5] = 1; ig[6] = 2; ig[7] = 3;
	n = build_igmp_pkt(pkt, 100, ig, 8);
	assert(igmp_process_frame(&c, pkt, n, 107) == 0);
	assert(g_ncalls == 3 && g_calls[2].add == 0 && g_calls[2].fid == 7 && g_calls[2].ip[3] == 3);

	/* 7. Aging timeout of 239.9.9.9 after GMI (2*10+5 = 25s -> expires at 130) */
	igmp_tick(&c, 130);
	assert(g_ncalls == 4 && g_calls[3].add == 0 && g_calls[3].ip[1] == 9);
	assert(c.timeouts_total == 1);

	assert(igmp_write_status(&c, 130) == 0);
	printf("test_igmp: ALL PASSED\n");
	return 0;
}
