/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * gpon-igmp: Active RFC 4541 / RFC 2236 / RFC 3376 IGMP snooping daemon
 * for Lantiq Falcon GPON SoC (/dev/onu0 short-forwarding IPv4 multicast table).
 */
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/filter.h>
#include <linux/if_ether.h>
#include <linux/if_packet.h>
#include <netinet/in.h>
#include <net/if.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "drv_onu_std_defs.h"
#include "drv_onu_interface.h"
#include "drv_onu_common_interface.h"
#include "drv_onu_gpe_interface.h"
#include "drv_onu_gpe_tables_interface.h"

#define IGMP_MAX_CAP 256
#define STATUS_DIR "/var/run/gpon-igmp"
#define STATUS_PATH "/var/run/gpon-igmp/status.json"

struct mc_group {
	int used;
	uint8_t ip[4];
	uint32_t fid;
	uint8_t version;
	int64_t expires_s;
};

struct igmp_cfg {
	char iface[32];
	uint32_t lan_port;
	uint32_t fid;
	uint32_t robustness;
	uint32_t query_interval;
	uint32_t query_resp_interval;
	uint32_t max_groups;
	int fast_leave;
	const char *status_path;
};

struct igmp_ctx {
	struct igmp_cfg cfg;
	struct mc_group groups[IGMP_MAX_CAP];
	uint64_t joins_total;
	uint64_t leaves_total;
	uint64_t timeouts_total;
	uint64_t hw_errors;
	int (*hw_op)(void *hw_ctx, int add, uint32_t fid, uint32_t lan_port, const uint8_t ip[4]);
	int (*fid_lookup)(void *hw_ctx, uint16_t vid, uint32_t *fid);
	void *hw_ctx;
};

#ifndef GPON_IGMP_TEST
static volatile sig_atomic_t g_stop;

static void on_sig(int s)
{
	(void)s;
	g_stop = 1;
}

#endif

static uint16_t rfc1071_sum(const uint8_t *buf, size_t len)
{
	uint32_t sum = 0;

	while (len > 1) {
		sum += ((uint32_t)buf[0] << 8) | buf[1];
		buf += 2;
		len -= 2;
	}
	if (len == 1)
		sum += ((uint32_t)buf[0] << 8);
	while (sum >> 16)
		sum = (sum & 0xffffu) + (sum >> 16);
	return (uint16_t)~sum;
}

static uint32_t gmi_seconds(const struct igmp_cfg *c)
{
	uint32_t r = c->robustness ? c->robustness : 2u;
	uint32_t qi = c->query_interval ? c->query_interval : 125u;
	uint32_t qri = c->query_resp_interval ? c->query_resp_interval : 10u;
	return r * qi + qri;
}

static int is_valid_snooped_mc(const uint8_t ip[4])
{
	/* Class D 224.0.0.0/4 required; 224.0.0.0/24 bypassed per RFC 4541 §2.1.2 */
	if ((ip[0] & 0xf0u) != 0xe0u)
		return 0;
	if (ip[0] == 224u && ip[1] == 0u && ip[2] == 0u)
		return 0;
	return 1;
}

#ifndef GPON_IGMP_TEST
static int onu_hw_mc_op(void *hw_ctx, int add, uint32_t fid, uint32_t lan_port, const uint8_t ip[4])
{
	int fd = *(const int *)hw_ctx;
	struct gpe_ipv4_mc_port req;
	struct fio_exchange ex;

	if (fd < 0)
		return -1;
	memset(&req, 0, sizeof(req));
	req.fid = fid;
	req.lan_port_index = lan_port;
	req.igmp = 1;
	memcpy(req.ip, ip, 4);

	ex.error = 0;
	ex.length = sizeof(req);
	ex.p_data = &req;
	return (ioctl(fd, add ? FIO_GPE_SHORT_FWD_IPV4_MC_PORT_ADD : FIO_GPE_SHORT_FWD_IPV4_MC_PORT_DELETE,
		      &ex) == 0 && ex.error == 0) ? 0 : -1;
}

static int onu_hw_fid_lookup(void *hw_ctx, uint16_t vid, uint32_t *fid)
{
	int fd = *(const int *)hw_ctx;
	union gpe_vlan_fid_u u;
	struct fio_exchange ex;

	if (fd < 0 || !fid)
		return -1;
	memset(&u, 0, sizeof(u));
	u.in.vlan_1 = vid & 0x0fffu;
	ex.error = 0;
	ex.length = sizeof(u);
	ex.p_data = &u;
	if (ioctl(fd, FIO_GPE_VLAN_FID_GET, &ex) == 0 && ex.error == 0) {
		*fid = u.out.fid;
		return 0;
	}
	return -1;
}

#endif

static int group_find(const struct igmp_ctx *c, const uint8_t ip[4], uint32_t fid)
{
	size_t i;

	for (i = 0; i < IGMP_MAX_CAP; i++) {
		if (c->groups[i].used && c->groups[i].fid == fid &&
		    memcmp(c->groups[i].ip, ip, 4) == 0)
			return (int)i;
	}
	return -1;
}

static unsigned group_count(const struct igmp_ctx *c)
{
	size_t i;
	unsigned n = 0;

	for (i = 0; i < IGMP_MAX_CAP; i++)
		if (c->groups[i].used)
			n++;
	return n;
}

static void group_join(struct igmp_ctx *c, const uint8_t ip[4], uint32_t fid,
		       uint8_t ver, int64_t now_s)
{
	int idx;
	int64_t ttl = (int64_t)gmi_seconds(&c->cfg);
	size_t i;

	if (!is_valid_snooped_mc(ip))
		return;
	idx = group_find(c, ip, fid);
	if (idx >= 0) {
		c->groups[idx].expires_s = now_s + ttl;
		c->groups[idx].version = ver;
		return;
	}
	if (group_count(c) >= c->cfg.max_groups)
		return;
	for (i = 0; i < IGMP_MAX_CAP; i++) {
		if (!c->groups[i].used) {
			if (c->hw_op && c->hw_op(c->hw_ctx, 1, fid, c->cfg.lan_port, ip) != 0) {
				c->hw_errors++;
				return;
			}
			c->groups[i].used = 1;
			memcpy(c->groups[i].ip, ip, 4);
			c->groups[i].fid = fid;
			c->groups[i].version = ver;
			c->groups[i].expires_s = now_s + ttl;
			c->joins_total++;
			return;
		}
	}
}

static void group_leave(struct igmp_ctx *c, const uint8_t ip[4], uint32_t fid, int64_t now_s)
{
	int idx = group_find(c, ip, fid);

	if (idx < 0)
		return;
	if (!c->cfg.fast_leave) {
		int64_t lmqt = (int64_t)(c->cfg.robustness ? c->cfg.robustness : 2u);
		if (c->groups[idx].expires_s > now_s + lmqt)
			c->groups[idx].expires_s = now_s + lmqt;
		return;
	}
	if (c->hw_op && c->hw_op(c->hw_ctx, 0, fid, c->cfg.lan_port, ip) != 0)
		c->hw_errors++;
	c->groups[idx].used = 0;
	c->leaves_total++;
}

int igmp_process_frame(struct igmp_ctx *c, const uint8_t *pkt, size_t len, int64_t now_s)
{
	size_t off = 14;
	uint16_t ethertype;
	uint16_t outer_vid = 0;
	int have_vid = 0;
	uint32_t fid;
	uint8_t ihl, proto, igmp_type;
	uint16_t ip_tot, igmp_len;
	const uint8_t *ip, *igmp;

	if (!c || !pkt || len < 34)
		return -1;
	ethertype = (uint16_t)(((uint16_t)pkt[12] << 8) | pkt[13]);
	while ((ethertype == 0x8100u || ethertype == 0x88a8u) && off + 4 <= len) {
		if (!have_vid) {
			outer_vid = (uint16_t)((((uint16_t)pkt[off] << 8) | pkt[off + 1]) & 0x0fffu);
			have_vid = 1;
		}
		ethertype = (uint16_t)(((uint16_t)pkt[off + 2] << 8) | pkt[off + 3]);
		off += 4;
	}
	if (ethertype != 0x0800u || off + 20 > len)
		return -1;
	ip = pkt + off;
	if ((ip[0] >> 4) != 4u)
		return -1;
	ihl = (uint8_t)((ip[0] & 0x0fu) * 4u);
	if (ihl < 20 || off + ihl > len)
		return -1;
	if (rfc1071_sum(ip, ihl) != 0)
		return -1;
	ip_tot = (uint16_t)(((uint16_t)ip[2] << 8) | ip[3]);
	if (ip_tot < ihl || off + ip_tot > len)
		return -1;
	proto = ip[9];
	if (proto != 2u)
		return -1;
	igmp = ip + ihl;
	igmp_len = (uint16_t)(ip_tot - ihl);
	if (igmp_len < 8 || rfc1071_sum(igmp, igmp_len) != 0)
		return -1;

	fid = c->cfg.fid;
	if (have_vid && c->fid_lookup)
		(void)c->fid_lookup(c->hw_ctx, outer_vid, &fid);

	igmp_type = igmp[0];
	switch (igmp_type) {
	case 0x11: /* Membership Query */
		for (size_t i = 0; i < IGMP_MAX_CAP; i++) {
			if (c->groups[i].used && c->groups[i].expires_s < now_s + (int64_t)gmi_seconds(&c->cfg))
				c->groups[i].expires_s = now_s + (int64_t)gmi_seconds(&c->cfg);
		}
		return 0;
	case 0x12: /* IGMPv1 Membership Report */
	case 0x16: /* IGMPv2 Membership Report */
		group_join(c, igmp + 4, fid, igmp_type == 0x12 ? 1 : 2, now_s);
		return 0;
	case 0x17: /* IGMPv2 Leave Group */
		group_leave(c, igmp + 4, fid, now_s);
		return 0;
	case 0x22: { /* IGMPv3 Membership Report (RFC 3376 §4.2) */
		uint16_t nrec, r;
		size_t pos = 8;

		if (igmp_len < 8)
			return -1;
		nrec = (uint16_t)(((uint16_t)igmp[6] << 8) | igmp[7]);
		for (r = 0; r < nrec && pos + 8 <= igmp_len; r++) {
			uint8_t rtype = igmp[pos];
			uint8_t aux_words = igmp[pos + 1];
			uint16_t nsrc = (uint16_t)(((uint16_t)igmp[pos + 2] << 8) | igmp[pos + 3]);
			const uint8_t *mcast = igmp + pos + 4;
			size_t rec_len = 8u + (size_t)nsrc * 4u + (size_t)aux_words * 4u;

			if (pos + rec_len > igmp_len)
				break;
			if (rtype == 2 || rtype == 4 || ((rtype == 1 || rtype == 5) && nsrc > 0)) {
				group_join(c, mcast, fid, 3, now_s);
			} else if ((rtype == 3 || rtype == 1) && nsrc == 0) {
				group_leave(c, mcast, fid, now_s);
			}
			pos += rec_len;
		}
		return 0;
	}
	default:
		return 0;
	}
}

void igmp_tick(struct igmp_ctx *c, int64_t now_s)
{
	size_t i;

	for (i = 0; i < IGMP_MAX_CAP; i++) {
		if (c->groups[i].used && c->groups[i].expires_s <= now_s) {
			if (c->hw_op && c->hw_op(c->hw_ctx, 0, c->groups[i].fid,
						 c->cfg.lan_port, c->groups[i].ip) != 0)
				c->hw_errors++;
			c->groups[i].used = 0;
			c->timeouts_total++;
		}
	}
}

void igmp_cleanup_all(struct igmp_ctx *c)
{
	size_t i;

	for (i = 0; i < IGMP_MAX_CAP; i++) {
		if (c->groups[i].used) {
			if (c->hw_op)
				(void)c->hw_op(c->hw_ctx, 0, c->groups[i].fid,
					       c->cfg.lan_port, c->groups[i].ip);
			c->groups[i].used = 0;
		}
	}
}

int igmp_write_status(const struct igmp_ctx *c, int64_t now_s)
{
	const char *path = c->cfg.status_path ? c->cfg.status_path : STATUS_PATH;
	char tmp[160];
	FILE *f;
	unsigned n = 0;
	size_t i;

	(void)mkdir(STATUS_DIR, 0755);
	snprintf(tmp, sizeof(tmp), "%s.tmp", path);
	f = fopen(tmp, "w");
	if (!f)
		return -1;
	fprintf(f, "{\"enabled\":true,\"interface\":\"%s\",\"lan_port\":%u,\"fid\":%u,"
		"\"fast_leave\":%s,\"active_groups\":%u,\"joins_total\":%llu,"
		"\"leaves_total\":%llu,\"timeouts_total\":%llu,\"hw_errors\":%llu,\"groups\":[",
		c->cfg.iface, c->cfg.lan_port, c->cfg.fid,
		c->cfg.fast_leave ? "true" : "false", group_count(c),
		(unsigned long long)c->joins_total, (unsigned long long)c->leaves_total,
		(unsigned long long)c->timeouts_total, (unsigned long long)c->hw_errors);
	for (i = 0; i < IGMP_MAX_CAP; i++) {
		if (!c->groups[i].used)
			continue;
		int64_t ttl = c->groups[i].expires_s - now_s;
		if (ttl < 0)
			ttl = 0;
		fprintf(f, "%s{\"ip\":\"%u.%u.%u.%u\",\"fid\":%u,\"version\":%u,\"ttl_s\":%lld}",
			n ? "," : "", c->groups[i].ip[0], c->groups[i].ip[1],
			c->groups[i].ip[2], c->groups[i].ip[3],
			c->groups[i].fid, c->groups[i].version, (long long)ttl);
		n++;
	}
	fprintf(f, "]}\n");
	fclose(f);
	return rename(tmp, path);
}

#ifndef GPON_IGMP_TEST
static int open_igmp_socket(const char *iface)
{
	int s, ifidx;
	struct sockaddr_ll sll;
	struct packet_mreq mreq;

	s = socket(AF_PACKET, SOCK_RAW, htons(ETH_P_ALL));
	if (s < 0)
		return -1;
	ifidx = (int)if_nametoindex(iface);
	if (ifidx <= 0) {
		close(s);
		return -1;
	}
	memset(&sll, 0, sizeof(sll));
	sll.sll_family = AF_PACKET;
	sll.sll_protocol = htons(ETH_P_ALL);
	sll.sll_ifindex = ifidx;
	if (bind(s, (struct sockaddr *)&sll, sizeof(sll)) < 0) {
		close(s);
		return -1;
	}
	memset(&mreq, 0, sizeof(mreq));
	mreq.mr_ifindex = ifidx;
	mreq.mr_type = PACKET_MR_ALLMULTI;
	(void)setsockopt(s, SOL_PACKET, PACKET_ADD_MEMBERSHIP, &mreq, sizeof(mreq));
	{
		static struct sock_filter bpf_code[] = {
			BPF_STMT(BPF_LD  | BPF_H   | BPF_ABS, 12),
			BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, ETH_P_IP, 7, 0),
			BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, 0x8100,   1, 0),
			BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, 0x88a8,   0, 12),
			BPF_STMT(BPF_LD  | BPF_H   | BPF_ABS, 16),
			BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, ETH_P_IP, 5, 0),
			BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, 0x8100,   0, 9),
			BPF_STMT(BPF_LD  | BPF_H   | BPF_ABS, 20),
			BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, ETH_P_IP, 4, 7),
			BPF_STMT(BPF_LD  | BPF_B   | BPF_ABS, 23),
			BPF_JUMP(BPF_JMP | BPF_JA,  3, 0, 0),
			BPF_STMT(BPF_LD  | BPF_B   | BPF_ABS, 27),
			BPF_JUMP(BPF_JMP | BPF_JA,  1, 0, 0),
			BPF_STMT(BPF_LD  | BPF_B   | BPF_ABS, 31),
			BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, IPPROTO_IGMP, 0, 1),
			BPF_STMT(BPF_RET | BPF_K, 0x00040000),
			BPF_STMT(BPF_RET | BPF_K, 0),
		};
		struct sock_fprog prog = {
			.len = (unsigned short)(sizeof(bpf_code) / sizeof(bpf_code[0])),
			.filter = bpf_code,
		};
		(void)setsockopt(s, SOL_SOCKET, SO_ATTACH_FILTER, &prog, sizeof(prog));
	}
	return s;
}

static int64_t mono_s(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (int64_t)ts.tv_sec;
}

int main(int argc, char **argv)
{
	struct igmp_ctx ctx;
	int onu_fd = -1, sock = -1, i;
	int64_t last_tick;
	uint8_t buf[2048];

	memset(&ctx, 0, sizeof(ctx));
	snprintf(ctx.cfg.iface, sizeof(ctx.cfg.iface), "lct0");
	ctx.cfg.lan_port = 3;
	ctx.cfg.fid = 0;
	ctx.cfg.robustness = 2;
	ctx.cfg.query_interval = 125;
	ctx.cfg.query_resp_interval = 10;
	ctx.cfg.max_groups = 64;
	ctx.cfg.fast_leave = 0;
	ctx.cfg.status_path = STATUS_PATH;

	for (i = 1; i < argc; i++) {
		if (strcmp(argv[i], "--iface") == 0 && i + 1 < argc)
			snprintf(ctx.cfg.iface, sizeof(ctx.cfg.iface), "%s", argv[++i]);
		else if (strcmp(argv[i], "--lan-port") == 0 && i + 1 < argc)
			ctx.cfg.lan_port = (uint32_t)strtoul(argv[++i], NULL, 0);
		else if (strcmp(argv[i], "--fid") == 0 && i + 1 < argc)
			ctx.cfg.fid = (uint32_t)strtoul(argv[++i], NULL, 0);
		else if (strcmp(argv[i], "--robustness") == 0 && i + 1 < argc)
			ctx.cfg.robustness = (uint32_t)strtoul(argv[++i], NULL, 0);
		else if (strcmp(argv[i], "--query-interval") == 0 && i + 1 < argc)
			ctx.cfg.query_interval = (uint32_t)strtoul(argv[++i], NULL, 0);
		else if (strcmp(argv[i], "--query-resp") == 0 && i + 1 < argc)
			ctx.cfg.query_resp_interval = (uint32_t)strtoul(argv[++i], NULL, 0);
		else if (strcmp(argv[i], "--max-groups") == 0 && i + 1 < argc)
			ctx.cfg.max_groups = (uint32_t)strtoul(argv[++i], NULL, 0);
		else if (strcmp(argv[i], "--fast-leave") == 0)
			ctx.cfg.fast_leave = 1;
	}
	if (ctx.cfg.max_groups > IGMP_MAX_CAP)
		ctx.cfg.max_groups = IGMP_MAX_CAP;

	signal(SIGTERM, on_sig);
	signal(SIGINT, on_sig);

	onu_fd = open("/dev/onu0", O_RDWR);
	if (onu_fd < 0)
		fprintf(stderr, "gpon-igmp: warning: cannot open /dev/onu0 (%s)\n", strerror(errno));
	ctx.hw_op = onu_hw_mc_op;
	ctx.fid_lookup = onu_hw_fid_lookup;
	ctx.hw_ctx = &onu_fd;

	sock = open_igmp_socket(ctx.cfg.iface);
	if (sock < 0) {
		fprintf(stderr, "gpon-igmp: cannot open raw socket on %s: %s\n",
			ctx.cfg.iface, strerror(errno));
		if (onu_fd >= 0)
			close(onu_fd);
		return 1;
	}

	last_tick = mono_s();
	(void)igmp_write_status(&ctx, last_tick);

	while (!g_stop) {
		fd_set rfds;
		struct timeval tv = { .tv_sec = 1, .tv_usec = 0 };
		int r;

		FD_ZERO(&rfds);
		FD_SET(sock, &rfds);
		r = select(sock + 1, &rfds, NULL, NULL, &tv);
		int64_t now = mono_s();
		if (r > 0 && FD_ISSET(sock, &rfds)) {
			ssize_t n = recv(sock, buf, sizeof(buf), 0);
			if (n > 0)
				(void)igmp_process_frame(&ctx, buf, (size_t)n, now);
		}
		if (now > last_tick) {
			igmp_tick(&ctx, now);
			(void)igmp_write_status(&ctx, now);
			last_tick = now;
		}
	}

	igmp_cleanup_all(&ctx);
	(void)igmp_write_status(&ctx, mono_s());
	close(sock);
	if (onu_fd >= 0)
		close(onu_fd);
	return 0;
}

#endif
