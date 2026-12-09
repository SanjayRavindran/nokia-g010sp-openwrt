/* SPDX-License-Identifier: GPL-2.0-only */
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <inttypes.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>
#include <time.h>
#include <sys/ioctl.h>
#if defined(__linux__) && !defined(LINUX)
#define LINUX 1
#endif
#include "drv_onu_ploam_interface.h"
#include "drv_onu_gtc_interface.h"
#include "drv_onu_lan_interface.h"
#include "drv_onu_gpe_interface.h"
#include "drv_onu_gpe_tables_interface.h"
#include "drv_optic_interface.h"
#include "drv_optic_goi_interface.h"
#include "drv_optic_mm_interface.h"
#include "drv_optic_cal_interface.h"
#include "drv_optic_bosa_interface.h"
#include "drv_optic_dcdc_apd_interface.h"

#define MAX_TCONTS 32
#define MAX_GEMS   64
#define MAX_VIDS   64
#define MAX_BPS    16

struct tcont_entry {
	uint32_t idx;
	uint32_t alloc_id;
	uint32_t epn;
};

struct bp_entry {
	uint32_t idx;
	uint32_t tp_type;
	uint32_t tp_ptr;
	uint32_t learning_en;
	uint32_t tag_f_eg;
	uint32_t tag_f_in;
	uint32_t eg_untag_drop;
	uint32_t in_untag_drop;
	int has_cnt;
	uint64_t ibp_good;
	uint64_t ibp_discard;
	uint64_t ebp_good;
	uint64_t ebp_discard;
	uint64_t learning_discard;
};

struct gem_entry {
	uint32_t gpix;
	int32_t gem_id; /* -1 if unknown */
	int is_omci;
	int is_mc;
	int dir;        /* 0 unknown, 1 US, 2 DS, 3 BiDi */
	int enc;
	uint64_t rx_frames;
	uint64_t rx_bytes;
	uint64_t tx_frames;
	uint64_t tx_bytes;
};

struct sample {
	uint64_t ts_ms;
	int state, onu_id, rx, temp, bosa_temp, bias;
	double tx_uw; /* < 0 = no data */
	int onu_dev, optic_dev;
	int tx_lockout; /* -1 unknown, 0 false, 1 true */
	int optic_state, mode, rx_enable, tx_enable, pll_lock;
	int los, lol, temp_warn, temp_crit;
	int has_ext;
	double bias_lut_ma, mod_lut_ma, rssi1490_mv, rssi1490_ua;
	double rssi1550_mv, rf1550_mv;
	int has_vapd, vapd_en, vapd_sat;
	double vapd_v, vapd_target_v;
	int has_gtc, ds_fec_en, us_fec_en, ds_state, ds_sf_state;
	int has_ranging, ranged_en;
	uint32_t eqd_bits, preassigned_delay, random_delay;
	int has_cnt;
	struct gtc_cnt_value cnt;
	int has_pon_id, reach_extender, odn_class;
	uint16_t olt_tx_power_raw;
	uint8_t pon_id[7];
	int has_last_change;
	uint32_t last_change_s;

	/* UNI / LAN port 3 status & counters */
	int has_lan_st, has_lan_cnt;
	uint32_t lan_port;
	struct lan_port_status lan_st;
	struct lan_cnt_val lan_cnt;

	/* GPE runtime tables & counters */
	unsigned n_tconts;
	struct tcont_entry tconts[MAX_TCONTS];
	unsigned n_gems;
	struct gem_entry gems[MAX_GEMS];
	unsigned n_vids, n_fids;
	uint16_t vids[MAX_VIDS];
	int has_ext_vlan;
	int ev_in_en, ev_out_en;
	unsigned ev_in_idx, ev_out_idx, ev_rules, ev_discard_rules;

	/* lct0 netdev & host OS health */
	int has_lct0;
	char lct0_state[16];
	uint64_t lct0_rx_bytes, lct0_rx_packets, lct0_tx_bytes, lct0_tx_packets;
	uint64_t lct0_rx_errors, lct0_tx_errors;
	int has_sys;
	uint64_t uptime_s, mem_total_kb, mem_free_kb, mem_avail_kb;
	double load1, load5, load15;

	/* PE microcode, GPE hardware, FSQM & GPEARB */
	int has_pe_fw;
	uint8_t pe_fw[4];
	int has_gpe_st;
	uint32_t num_pe, ssb_size, dbru_mode;
	int has_aging;
	uint32_t aging_time;
	int has_lan_cfg;
	uint16_t max_frame_size;
	int has_gpe_cfg;
	uint32_t gem_blk_len, gem_payload_size_max, pdu_size_max_eth, pdu_size_max_omci, pdu_size_max_ip;
	int has_fsqm;
	uint32_t fsqm_llt_max, fsqm_free, fsqm_irnicr;
	int has_gpearb;
	uint32_t gpearb_cntr;

	/* Bridge ports + microcode parity */
	unsigned n_bps;
	struct bp_entry bps[MAX_BPS];
	int has_parity;
	uint32_t lp_ext_vlan_inc, lp_q_mark_mode, lp_exc_profile, lp_base_qid, lp_per_vlan_meter, lp_dot1x;
	unsigned ds_gem_cnt, us_gem_cnt, tagg_cnt;

	/* GTC silicon registers */
	int has_gtc_regs;
	uint32_t gtc_dsstat_1, gtc_usstat, gtc_sfcnt, gtc_berrcnt, gtc_gem_rxbcnt, gtc_laser, gtc_rst_rogue;

	/* BOSA laser calibration, alarms & MPD calibration monitor */
	int has_bosa_cal;
	double ith_ma, se_uw_ma;
	int has_bosa_alarms;
	struct optic_bosa_alarm bosa_alarm;
	int has_optic_mon;
	int tia_gain_ref, tia_gain_global, mpd_cal_ref, mpd_cal_global;
	double p0_dref, p1_dref, p0_dcal, p1_dcal;

	/* Driver health (/proc/driver/onu/status & /proc/driver/optic/status) */
	int has_drv_onu;
	uint64_t onu_omci_ds, onu_omci_ds_drop, onu_omci_us, onu_nfc_avail, onu_nfc_lost;
	uint32_t onu_max_ioctl_ms;
	int has_drv_optic;
	uint64_t opt_fifo_avail, opt_fifo_lost;
	uint32_t opt_bp0iba, opt_bp0ba, opt_sigdet, opt_los;
};

struct xchg {
	int error;
	uint32_t length;
	void *p_data;
};

static int xio(int fd, unsigned long cmd, void *p, uint32_t n)
{
	struct xchg ex = { 0, n, p };

	return ioctl(fd, cmd, &ex) == 0 && ex.error == 0 ? 0 : -1;
}

static uint64_t mono_ms(void)
{
	struct timespec ts;

	if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0)
		return 0;
	return (uint64_t)ts.tv_sec * 1000ULL + (uint64_t)(ts.tv_nsec / 1000000L);
}

static int read_str_file(const char *path, char *buf, size_t cap)
{
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	ssize_t n;
	size_t len;

	if (fd < 0 || cap == 0)
		return -1;
	n = read(fd, buf, cap - 1);
	close(fd);
	if (n <= 0) {
		buf[0] = 0;
		return -1;
	}
	len = (size_t)n;
	while (len > 0 && (buf[len - 1] == '\n' || buf[len - 1] == '\r' ||
			   buf[len - 1] == ' ' || buf[len - 1] == '\t'))
		len--;
	buf[len] = 0;
	return 0;
}

static int read_u64_file(const char *path, uint64_t *out)
{
	char buf[32];
	char *end = NULL;
	unsigned long long v;

	if (read_str_file(path, buf, sizeof buf) != 0)
		return -1;
	v = strtoull(buf, &end, 10);
	if (!end || *end != 0)
		return -1;
	*out = (uint64_t)v;
	return 0;
}

static void add_vid(struct sample *s, unsigned v)
{
	unsigned i;

	if (v == 0 || v >= 4095)
		return;
	for (i = 0; i < s->n_vids; i++)
		if (s->vids[i] == v)
			return;
	if (s->n_vids < MAX_VIDS)
		s->vids[s->n_vids++] = (uint16_t)v;
}

static int split_semi(char *line, char *cols[], int max_cols)
{
	int n = 0;
	char *p = line;

	while (n < max_cols) {
		cols[n++] = p;
		p = strchr(p, ';');
		if (!p)
			break;
		*p++ = 0;
	}
	return n;
}

static uint32_t parse_u32_col(const char *s)
{
	unsigned long v = 0;

	if (!s || sscanf(s, " %lu", &v) != 1)
		return 0;
	return (uint32_t)v;
}

static void read_proc_gpe_tables(struct sample *s, int onu_fd)
{
	FILE *f;
	char line[512];
	int gem_id_by_gpix[MAX_GEMS];
	int seen_gpix[MAX_GEMS];
	unsigned i;

	for (i = 0; i < MAX_GEMS; i++) {
		gem_id_by_gpix[i] = -1;
		seen_gpix[i] = 0;
	}

	/* 1. Map GPIX <-> GEM ID from /proc/driver/onu/ictrlg_table gpt table */
	f = fopen("/proc/driver/onu/ictrlg_table", "r");
	if (f) {
		int in_gpt = 0;
		unsigned long base_addr = 0;
		int have_base = 0;

		while (fgets(line, sizeof line, f)) {
			if (!in_gpt) {
				if (strncmp(line, "gpt table", 9) == 0)
					in_gpt = 1;
				continue;
			}
			if (strncmp(line, "gpix_", 5) == 0 || strncmp(line, "max_", 4) == 0)
				break;
			{
				char *colon = strchr(line, ':');
				unsigned long addr;
				char *p;
				unsigned col = 0;

				if (!colon)
					continue;
				addr = strtoul(line, NULL, 16);
				if (!have_base) {
					base_addr = addr;
					have_base = 1;
				}
				if (addr < base_addr)
					continue;
				p = colon + 1;
				while (*p && col < 16) {
					char *end = NULL;
					unsigned long w;
					while (*p == ' ' || *p == '\t')
						p++;
					if (*p == '\n' || *p == '\r' || *p == 0)
						break;
					w = strtoul(p, &end, 16);
					if (end == p)
						break;
					if (w & 0x100UL) {
						unsigned gpix = (unsigned)(w & 0xffUL);
						unsigned gid = (unsigned)(((addr - base_addr) / 4UL) + col);
						if (gpix < MAX_GEMS && gid < 4096) {
							gem_id_by_gpix[gpix] = (int)gid;
							seen_gpix[gpix] = 1;
						}
					}
					col++;
					p = end;
				}
			}
		}
		fclose(f);
	}

	/* Also capture active GPIXes from gpe_dsgem / gpe_usgem in case gpt missed any */
	f = fopen("/proc/driver/onu/gpe_dsgem", "r");
	if (f) {
		while (fgets(line, sizeof line, f)) {
			unsigned gpix = 0;
			if (line[0] >= '0' && line[0] <= '9' && sscanf(line, "%u;", &gpix) == 1) {
				s->ds_gem_cnt++;
				if (gpix < MAX_GEMS)
					seen_gpix[gpix] = 1;
			}
		}
		fclose(f);
	}
	f = fopen("/proc/driver/onu/gpe_usgem", "r");
	if (f) {
		while (fgets(line, sizeof line, f)) {
			unsigned gpix = 0;
			if (line[0] >= '0' && line[0] <= '9' && sscanf(line, "%u;", &gpix) == 1) {
				s->us_gem_cnt++;
				if (gpix < MAX_GEMS)
					seen_gpix[gpix] = 1;
			}
		}
		fclose(f);
	}

	for (i = 0; i < MAX_GEMS && s->n_gems < MAX_GEMS; i++) {
		struct gem_entry *ge;
		union gpe_gem_counter_get_u gcu;

		if (!seen_gpix[i])
			continue;
		ge = &s->gems[s->n_gems++];
		memset(ge, 0, sizeof *ge);
		ge->gpix = i;
		ge->gem_id = gem_id_by_gpix[i];
		if (ge->gem_id >= 0) {
			union gpe_gem_port_get_u gpu;
			memset(&gpu, 0, sizeof gpu);
			gpu.in.val = (uint32_t)ge->gem_id;
			if (!xio(onu_fd, FIO_GPE_GEM_PORT_GET, &gpu, sizeof gpu)) {
				ge->is_omci = gpu.out.gem_port_is_omci ? 1 : 0;
				ge->is_mc = gpu.out.gem_port_is_mc ? 1 : 0;
				ge->dir = (int)gpu.out.data_direction;
				ge->enc = gpu.out.encryption_enable ? 1 : 0;
			}
		}
		memset(&gcu, 0, sizeof gcu);
		gcu.in.gem_port_index = i;
		gcu.in.curr = 1;
		if (!xio(onu_fd, FIO_GPE_GEM_COUNTER_GET, &gcu, sizeof gcu)) {
			ge->rx_frames = gcu.out.cnt_val.rx.rx_frames;
			ge->rx_bytes = gcu.out.cnt_val.rx.rx_bytes;
			ge->tx_frames = gcu.out.cnt_val.tx.tx_frames;
			ge->tx_bytes = gcu.out.cnt_val.tx.tx_bytes;
		}
	}

	/* 2. VLANs from gpe_fidass */
	f = fopen("/proc/driver/onu/gpe_fidass", "r");
	if (f) {
		while (fgets(line, sizeof line, f)) {
			char *cols[8];
			int nc;
			unsigned v1 = 0, v2 = 0;

			if (line[0] < '0' || line[0] > '9')
				continue;
			nc = split_semi(line, cols, 8);
			s->n_fids++;
			if (nc >= 5) {
				if (sscanf(cols[2], "%u", &v1) == 1)
					add_vid(s, v1);
				if (sscanf(cols[4], "%u", &v2) == 1)
					add_vid(s, v2);
			}
		}
		fclose(f);
	}
	/* Sort VIDs ascending */
	for (i = 0; i < s->n_vids; i++) {
		unsigned j;
		for (j = i + 1; j < s->n_vids; j++) {
			if (s->vids[j] < s->vids[i]) {
				uint16_t tmp = s->vids[i];
				s->vids[i] = s->vids[j];
				s->vids[j] = tmp;
			}
		}
	}

	/* 3. ExtVLAN enable state & microcode parity fields on UNI port from gpe_lanport */
	f = fopen("/proc/driver/onu/gpe_lanport", "r");
	if (f) {
		while (fgets(line, sizeof line, f)) {
			char *cols[34];
			int nc;
			unsigned pno = 0;

			if (line[0] < '0' || line[0] > '9')
				continue;
			nc = split_semi(line, cols, 34);
			if (nc >= 8 && sscanf(cols[0], "%u", &pno) == 1 && pno == s->lan_port) {
				unsigned v = 0;
				s->has_ext_vlan = 1;
				if (sscanf(cols[6], "%u", &v) == 1 && v)
					s->ev_in_en = 1;
				if (sscanf(cols[7], "%u", &v) == 1)
					s->ev_in_idx = v;
				if (sscanf(cols[4], "%u", &v) == 1 && v)
					s->ev_out_en = 1;
				if (sscanf(cols[5], "%u", &v) == 1)
					s->ev_out_idx = v;
				if (nc >= 31) {
					s->has_parity = 1;
					s->lp_ext_vlan_inc = parse_u32_col(cols[1]);
					s->lp_q_mark_mode = parse_u32_col(cols[12]);
					s->lp_exc_profile = parse_u32_col(cols[19]);
					s->lp_base_qid = parse_u32_col(cols[26]);
					s->lp_per_vlan_meter = parse_u32_col(cols[29]);
					s->lp_dot1x = parse_u32_col(cols[30]);
				}
				break;
			}
		}
		fclose(f);
	}

	/* 3b. Active TAGG filters */
	f = fopen("/proc/driver/onu/gpe_tagg", "r");
	if (f) {
		while (fgets(line, sizeof line, f)) {
			if (line[0] >= '0' && line[0] <= '9')
				s->tagg_cnt++;
		}
		fclose(f);
	}

	/* 3c. Bridge ports table & hardware counters */
	f = fopen("/proc/driver/onu/gpe_bridgeport", "r");
	if (f) {
		while (fgets(line, sizeof line, f) && s->n_bps < MAX_BPS) {
			char *cols[32];
			int nc;
			struct bp_entry *bp;
			union gpe_bridge_port_counter_get_u bcu;

			if (line[0] < '0' || line[0] > '9')
				continue;
			nc = split_semi(line, cols, 32);
			if (nc < 10)
				continue;
			bp = &s->bps[s->n_bps++];
			memset(bp, 0, sizeof *bp);
			bp->idx = parse_u32_col(cols[0]);
			bp->learning_en = parse_u32_col(cols[7]);
			bp->tp_type = parse_u32_col(cols[8]);
			bp->tp_ptr = parse_u32_col(cols[9]);
			if (nc >= 30) {
				bp->tag_f_eg = parse_u32_col(cols[26]);
				bp->tag_f_in = parse_u32_col(cols[27]);
				bp->eg_untag_drop = parse_u32_col(cols[28]);
				bp->in_untag_drop = parse_u32_col(cols[29]);
			}
			memset(&bcu, 0, sizeof bcu);
			bcu.in.index = bp->idx;
			bcu.in.curr = 1;
			if (onu_fd >= 0 && !xio(onu_fd, FIO_GPE_BRIDGE_PORT_COUNTER_GET, &bcu, sizeof bcu)) {
				bp->has_cnt = 1;
				bp->learning_discard = bcu.out.val.learning_discard;
				bp->ibp_good = bcu.out.val.ibp_good;
				bp->ibp_discard = bcu.out.val.ibp_discard;
				bp->ebp_good = bcu.out.val.ebp_good;
				bp->ebp_discard = bcu.out.val.ebp_discard;
			}
		}
		fclose(f);
	}

	/* 3d. FSQM shared buffer pool & GPEARB */
	f = fopen("/proc/driver/onu/fsqm", "r");
	if (f) {
		while (fgets(line, sizeof line, f)) {
			unsigned val = 0;
			if (sscanf(line, "llt_max = 0x%x", &val) == 1) {
				s->fsqm_llt_max = val;
				s->has_fsqm = 1;
			} else if (sscanf(line, "ofsc = 0x%x", &val) == 1) {
				s->fsqm_free = val;
				s->has_fsqm = 1;
			} else if (sscanf(line, "irnicr = 0x%x", &val) == 1) {
				s->fsqm_irnicr = val;
			}
		}
		fclose(f);
	}
	f = fopen("/proc/driver/onu/gpearb", "r");
	if (f) {
		while (fgets(line, sizeof line, f)) {
			unsigned val = 0;
			if (sscanf(line, "%x,", &val) == 1) {
				s->gpearb_cntr = val;
				s->has_gpearb = 1;
				break;
			}
		}
		fclose(f);
	}

	/* 3e. GTC silicon registers & rx_gem_bytes fallback */
	f = fopen("/proc/driver/onu/gtc", "r");
	if (f) {
		int expect = 0; /* 1: dsstat_1, 2: sfcnt, 3: berrcnt, 4: gem_rxfcnt/rxbcnt, 5: usstat, 6: laser, 7: rst_rogue */
		while (fgets(line, sizeof line, f)) {
			unsigned a = 0, b = 0, c = 0, d = 0;
			if (expect == 1) {
				if (sscanf(line, "%x,%x", &a, &b) >= 1) {
					s->gtc_dsstat_1 = a;
					s->has_gtc_regs = 1;
				}
				expect = 0;
			} else if (expect == 2) {
				if (sscanf(line, "%x,%x,%x,%x", &a, &b, &c, &d) == 4) {
					s->gtc_sfcnt = d;
					s->has_gtc_regs = 1;
				}
				expect = 0;
			} else if (expect == 3) {
				if (sscanf(line, "%x,", &a) == 1) {
					s->gtc_berrcnt = a;
					s->has_gtc_regs = 1;
				}
				expect = 0;
			} else if (expect == 4) {
				if (sscanf(line, "%x,%x,%x", &a, &b, &c) == 3) {
					s->gtc_gem_rxbcnt = c;
					s->has_gtc_regs = 1;
				}
				expect = 0;
			} else if (expect == 5) {
				if (sscanf(line, "%x,%x,%x,%x", &a, &b, &c, &d) == 4) {
					s->gtc_usstat = d;
					s->has_gtc_regs = 1;
				}
				expect = 0;
			} else if (expect == 6) {
				if (sscanf(line, "%x,", &a) == 1) {
					s->gtc_laser = a;
					s->has_gtc_regs = 1;
				}
				expect = 0;
			} else if (expect == 7) {
				if (sscanf(line, "%x,%x,%x,%x", &a, &b, &c, &d) == 4) {
					s->gtc_rst_rogue = d;
					s->has_gtc_regs = 1;
				}
				expect = 0;
			} else {
				if (strncmp(line, "gtc_dsstat_1,", 13) == 0) expect = 1;
				else if (strncmp(line, "gtc_dstest_2,", 13) == 0) expect = 2;
				else if (strncmp(line, "gtc_berrcnt,", 12) == 0) expect = 3;
				else if (strncmp(line, "gem_bwmuerr,", 12) == 0) expect = 4;
				else if (strncmp(line, "gtc_rtime_1,", 12) == 0) expect = 5;
				else if (strncmp(line, "gtc_laser,", 10) == 0) expect = 6;
				else if (strncmp(line, "gtc_fuerrcnt,", 13) == 0) expect = 7;
			}
		}
		fclose(f);
	}

	/* 3f. Driver interrupt / FIFO health */
	f = fopen("/proc/driver/onu/status", "r");
	if (f) {
		while (fgets(line, sizeof line, f)) {
			unsigned long long v = 0;
			unsigned u = 0;
			if (sscanf(line, "OMCI downstream = %llu", &v) == 1) { s->onu_omci_ds = v; s->has_drv_onu = 1; }
			else if (sscanf(line, "OMCI dropped downstream = %llu", &v) == 1) s->onu_omci_ds_drop = v;
			else if (sscanf(line, "OMCI upstream = %llu", &v) == 1) s->onu_omci_us = v;
			else if (sscanf(line, "NFC FIFO avail = %llu", &v) == 1) s->onu_nfc_avail = v;
			else if (sscanf(line, "NFC FIFO lost = %llu", &v) == 1) s->onu_nfc_lost = v;
			else if (sscanf(line, "max ioctrl duration = %u", &u) == 1) s->onu_max_ioctl_ms = u;
		}
		fclose(f);
	}
	f = fopen("/proc/driver/optic/status", "r");
	if (f) {
		while (fgets(line, sizeof line, f)) {
			unsigned long long v = 0;
			unsigned a = 0, b = 0, c = 0, d = 0;
			if (sscanf(line, "OPTIC FIFO avail = %llu", &v) == 1) { s->opt_fifo_avail = v; s->has_drv_optic = 1; }
			else if (sscanf(line, "OPTIC FIFO lost = %llu", &v) == 1) { s->opt_fifo_lost = v; s->has_drv_optic = 1; }
			else if (sscanf(line, "BP0IBA = %u, BP0BA = %u, SIGDET = %u, LOS = %u", &a, &b, &c, &d) == 4) {
				s->opt_bp0iba = a; s->opt_bp0ba = b; s->opt_sigdet = c; s->opt_los = d;
				s->has_drv_optic = 1;
			}
		}
		fclose(f);
	}
	f = fopen("/proc/driver/optic/monitor", "r");
	if (f) {
		while (fgets(line, sizeof line, f)) {
			int a = 0, b = 0, c = 0, d = 0;
			double f1 = 0, f2 = 0, f3 = 0;
			if (sscanf(line, " tia gain selector %*[^:]: %d %d %d %d", &a, &b, &c, &d) == 4) {
				s->tia_gain_ref = a; s->tia_gain_global = d; s->has_optic_mon = 1;
			} else if (sscanf(line, " MPD calibration selector: %d %d %d %d", &a, &b, &c, &d) == 4) {
				s->mpd_cal_ref = a; s->mpd_cal_global = d; s->has_optic_mon = 1;
			} else if (sscanf(line, " P0 Dcal_ref: %lf %lf %lf", &f1, &f2, &f3) >= 1) {
				s->p0_dcal = f1; s->has_optic_mon = 1;
			} else if (sscanf(line, " P1 Dcal_ref: %lf %lf %lf", &f1, &f2, &f3) >= 1) {
				s->p1_dcal = f1; s->has_optic_mon = 1;
			} else if (sscanf(line, " P0 Dref: %lf %lf %lf", &f1, &f2, &f3) >= 1) {
				s->p0_dref = f1; s->has_optic_mon = 1;
			} else if (sscanf(line, " P1 Dref: %lf %lf %lf", &f1, &f2, &f3) >= 1) {
				s->p1_dref = f1; s->has_optic_mon = 1;
			}
		}
		fclose(f);
	}

	/* 4. ExtVLAN active rules & discard count */
	f = fopen("/proc/driver/onu/gpe_vlanrule", "r");
	if (f) {
		while (fgets(line, sizeof line, f)) {
			if (line[0] >= '0' && line[0] <= '9')
				s->ev_rules++;
		}
		fclose(f);
	}
	f = fopen("/proc/driver/onu/gpe_vlantreatment", "r");
	if (f) {
		while (fgets(line, sizeof line, f)) {
			char *cols[8];
			unsigned d = 0;
			if (line[0] < '0' || line[0] > '9')
				continue;
			if (split_semi(line, cols, 8) >= 4 && sscanf(cols[3], "%u", &d) == 1 && d)
				s->ev_discard_rules++;
		}
		fclose(f);
	}
}

static void read_os_stats(struct sample *s)
{
	FILE *f;
	char line[256];

	if (read_str_file("/sys/class/net/lct0/operstate", s->lct0_state, sizeof s->lct0_state) == 0) {
		size_t k;
		for (k = 0; s->lct0_state[k]; k++) {
			char c = s->lct0_state[k];
			if (!((c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') ||
			      (c >= 'a' && c <= 'z') || c == '_' || c == '-'))
				s->lct0_state[k] = '_';
		}
		s->has_lct0 = 1;
		(void)read_u64_file("/sys/class/net/lct0/statistics/rx_bytes", &s->lct0_rx_bytes);
		(void)read_u64_file("/sys/class/net/lct0/statistics/rx_packets", &s->lct0_rx_packets);
		(void)read_u64_file("/sys/class/net/lct0/statistics/tx_bytes", &s->lct0_tx_bytes);
		(void)read_u64_file("/sys/class/net/lct0/statistics/tx_packets", &s->lct0_tx_packets);
		(void)read_u64_file("/sys/class/net/lct0/statistics/rx_errors", &s->lct0_rx_errors);
		(void)read_u64_file("/sys/class/net/lct0/statistics/tx_errors", &s->lct0_tx_errors);
	}

	if (read_str_file("/proc/uptime", line, sizeof line) == 0) {
		double up = 0.0;
		if (sscanf(line, "%lf", &up) == 1 && up >= 0.0) {
			s->uptime_s = (uint64_t)up;
			s->has_sys = 1;
		}
	}
	if (read_str_file("/proc/loadavg", line, sizeof line) == 0) {
		(void)sscanf(line, "%lf %lf %lf", &s->load1, &s->load5, &s->load15);
	}
	f = fopen("/proc/meminfo", "r");
	if (f) {
		while (fgets(line, sizeof line, f)) {
			unsigned long long kb = 0;
			if (sscanf(line, "MemTotal: %llu kB", &kb) == 1)
				s->mem_total_kb = (uint64_t)kb;
			else if (sscanf(line, "MemFree: %llu kB", &kb) == 1)
				s->mem_free_kb = (uint64_t)kb;
			else if (sscanf(line, "MemAvailable: %llu kB", &kb) == 1)
				s->mem_avail_kb = (uint64_t)kb;
		}
		fclose(f);
	}
}

static int read_tx_lockout(void)
{
	char buf[8] = {0};
	int fd = open("/sys/module/mod_optic/parameters/tx_lockout", O_RDONLY | O_CLOEXEC);
	ssize_t n;

	if (fd < 0)
		return -1;
	n = read(fd, buf, sizeof buf - 1);
	close(fd);
	if (n <= 0)
		return -1;
	if (buf[0] == 'Y' || buf[0] == 'y' || buf[0] == '1')
		return 1;
	if (buf[0] == 'N' || buf[0] == 'n' || buf[0] == '0')
		return 0;
	return -1;
}

static int read_hardware(struct sample *s)
{
	struct ploam_state_data_get p;
	struct gtc_status g;
	struct optic_power r;
	struct optic_temperature t;
	struct optic_bias b;
	struct optic_bosa_tx_status x;
	struct optic_ext_status ext;
	struct optic_dcdc_apd_status apd;
	int onu, optic;

	memset(&p, 0, sizeof p);
	memset(&g, 0, sizeof g);
	memset(&r, 0, sizeof r);
	memset(&t, 0, sizeof t);
	memset(&b, 0, sizeof b);
	memset(&x, 0, sizeof x);
	memset(&ext, 0, sizeof ext);
	memset(&apd, 0, sizeof apd);

	s->ts_ms = mono_ms();
	s->lan_port = 3;
	s->tx_lockout = read_tx_lockout();
	read_os_stats(s);
	onu = open("/dev/onu0", O_RDONLY | O_CLOEXEC);
	optic = open("/dev/optic0", O_RDONLY | O_CLOEXEC);
	if (onu >= 0) {
		struct gtc_ranging_val rng;
		union gtc_counter_get_u cu;
		struct gtc_pon_id pid;
		struct gtc_last_change_time lct;
		union lan_port_status_get_u lps;
		union lan_counter_get_u lcu;
		uint32_t ti;

		s->onu_dev = 1;
		if (!xio(onu, FIO_PLOAM_STATE_GET, &p, sizeof p) && p.curr_state <= 7)
			s->state = (int)p.curr_state;
		if (!xio(onu, FIO_GTC_STATUS_GET, &g, sizeof g)) {
			if (g.onu_id <= 255)
				s->onu_id = (int)g.onu_id;
			s->has_gtc = 1;
			s->ds_fec_en = g.ds_fec_enable ? 1 : 0;
			s->us_fec_en = g.us_fec_enable ? 1 : 0;
			s->ds_state = (int)g.ds_state;
			s->ds_sf_state = (int)g.ds_sf_state;
		}
		memset(&rng, 0, sizeof rng);
		if (!xio(onu, FIO_GTC_RANGING_GET, &rng, sizeof rng)) {
			s->has_ranging = 1;
			s->ranged_en = rng.ranged_delay_enable ? 1 : 0;
			s->eqd_bits = rng.ranged_delay;
			s->preassigned_delay = rng.preassigned_delay;
			s->random_delay = rng.random_delay;
		}
		memset(&cu, 0, sizeof cu);
		cu.in.curr = 1;
		if (!xio(onu, FIO_GTC_COUNTER_GET, &cu, sizeof cu)) {
			s->has_cnt = 1;
			s->cnt = cu.out.val;
		}
		memset(&pid, 0, sizeof pid);
		if (!xio(onu, FIO_GTC_PON_ID_GET, &pid, sizeof pid)) {
			s->has_pon_id = 1;
			s->reach_extender = pid.reach_extender_present ? 1 : 0;
			s->odn_class = (int)pid.odn_class;
			s->olt_tx_power_raw = pid.olt_tx_power;
			memcpy(s->pon_id, pid.pon_id, sizeof s->pon_id);
		}
		memset(&lct, 0, sizeof lct);
		if (!xio(onu, FIO_GTC_LAST_CHANGE_TIME_GET, &lct, sizeof lct)) {
			s->has_last_change = 1;
			s->last_change_s = lct.time;
		}
		memset(&lps, 0, sizeof lps);
		lps.in.index = s->lan_port;
		if (!xio(onu, FIO_LAN_PORT_STATUS_GET, &lps, sizeof lps)) {
			s->has_lan_st = 1;
			s->lan_st = lps.out;
		}
		memset(&lcu, 0, sizeof lcu);
		lcu.in.index = s->lan_port;
		lcu.in.curr = 1;
		if (!xio(onu, FIO_LAN_COUNTER_GET, &lcu, sizeof lcu)) {
			s->has_lan_cnt = 1;
			s->lan_cnt = lcu.out.val;
		}
		for (ti = 0; ti < MAX_TCONTS && s->n_tconts < MAX_TCONTS; ti++) {
			union gpe_tcont_get_u tu;
			memset(&tu, 0, sizeof tu);
			tu.in.tcont_idx = ti;
			if (!xio(onu, FIO_GPE_TCONT_GET, &tu, sizeof tu)) {
				uint32_t aid = tu.out.alloc_id;
				if (aid != 0 && aid != 0xffu && aid != 0xffffu &&
				    tu.out.reg_egress_port != 127) {
					s->tconts[s->n_tconts].idx = tu.out.tcont_idx;
					s->tconts[s->n_tconts].alloc_id = aid;
					s->tconts[s->n_tconts].epn = tu.out.reg_egress_port;
					s->n_tconts++;
				}
			}
		}
		read_proc_gpe_tables(s, onu);
		{
			union sce_version_get_u svu;
			struct gpe_status gst;
			struct sce_aging_time sat;
			union lan_port_cfg_get_u lcg;
			struct gpe_cfg gcfg;

			memset(&svu, 0, sizeof svu);
			svu.in.pid = 0xffu;
			if (!xio(onu, FIO_GPE_SCE_VERSION_GET, &svu, sizeof svu)) {
				s->has_pe_fw = 1;
				memcpy(s->pe_fw, svu.out.data, 4);
			} else {
				memset(&svu, 0, sizeof svu);
				svu.in.pid = 0;
				if (!xio(onu, FIO_GPE_SCE_VERSION_GET, &svu, sizeof svu)) {
					s->has_pe_fw = 1;
					memcpy(s->pe_fw, svu.out.data, 4);
				}
			}
			if (!s->has_pe_fw || (s->pe_fw[0] == 0 && s->pe_fw[1] == 0 &&
					      s->pe_fw[2] == 0 && s->pe_fw[3] == 0)) {
				FILE *pf = fopen("/lib/firmware/a2x/falcon_gpe_fw.bin", "rb");
				uint8_t hdr[4];
				if (!pf)
					pf = fopen("/lib/firmware/falcon_gpe_fw.bin", "rb");
				if (pf) {
					if (fread(hdr, 1, 4, pf) == 4 && (hdr[0] || hdr[1])) {
						memcpy(s->pe_fw, hdr, 4);
						s->has_pe_fw = 1;
					}
					fclose(pf);
				}
			}
			memset(&gst, 0, sizeof gst);
			if (!xio(onu, FIO_GPE_STATUS_GET, &gst, sizeof gst)) {
				s->has_gpe_st = 1;
				s->num_pe = gst.num_pe;
				s->ssb_size = gst.ssb_size;
				s->dbru_mode = gst.dbru_mode;
			}
			memset(&sat, 0, sizeof sat);
			if (!xio(onu, FIO_GPE_AGING_TIME_GET, &sat, sizeof sat)) {
				s->has_aging = 1;
				s->aging_time = sat.aging_time;
			}
			memset(&lcg, 0, sizeof lcg);
			lcg.in.index = s->lan_port;
			if (!xio(onu, FIO_LAN_PORT_CFG_GET, &lcg, sizeof lcg)) {
				s->has_lan_cfg = 1;
				s->max_frame_size = lcg.out.max_frame_size;
			}
			memset(&gcfg, 0, sizeof gcfg);
			if (!xio(onu, FIO_GPE_CFG_GET, &gcfg, sizeof gcfg)) {
				s->has_gpe_cfg = 1;
				s->gem_blk_len = gcfg.gem_blk_len;
				s->gem_payload_size_max = gcfg.gem_payload_size_max;
				s->pdu_size_max_eth = gcfg.pdu_size_max_eth;
				s->pdu_size_max_omci = gcfg.pdu_size_max_omci;
				s->pdu_size_max_ip = gcfg.pdu_size_max_ip;
			}
		}
		close(onu);
	}
	if (optic >= 0) {
		s->optic_dev = 1;
		if (!xio(optic, FIO_GOI_EXT_STATUS_GET, &ext, sizeof ext)) {
			double vshift = (double)(1 << OPTIC_FLOAT2INTSHIFT_VOLTAGE_FINE);
			double cshift = (double)(1 << OPTIC_FLOAT2INTSHIFT_CURRENT);
			s->has_ext = 1;
			s->optic_state = (int)ext.state_history[0];
			s->mode = (int)ext.mode;
			s->rx_enable = ext.rx_enable ? 1 : 0;
			s->tx_enable = ext.tx_enable ? 1 : 0;
			s->pll_lock = ext.pll_lock_status ? 1 : 0;
			s->los = ext.loss_of_signal ? 1 : 0;
			s->lol = ext.loss_of_lock ? 1 : 0;
			s->temp_warn = ext.temp_alarm_yellow ? 1 : 0;
			s->temp_crit = ext.temp_alarm_red ? 1 : 0;
			s->bias_lut_ma = ext.bias_current / cshift;
			s->mod_lut_ma = ext.modulation_current / cshift;
			s->rssi1490_mv = (ext.meas_voltage_1490_rssi * 1000.0) / vshift;
			s->rssi1490_ua = (ext.meas_current_1490_rssi * 1000.0) / vshift;
			s->rssi1550_mv = (ext.meas_voltage_1550_rssi * 1000.0) / vshift;
			s->rf1550_mv = (ext.meas_voltage_1550_rf * 1000.0) / vshift;
		}
		if (!xio(optic, FIO_MM_1490_OPTICAL_POWER_GET, &r, sizeof r) && r.power_val != 0xffff)
			s->rx = r.power_val;
		if (!xio(optic, FIO_MM_DIE_TEMPERATURE_GET, &t, sizeof t) && t.temperature != 0xffff)
			s->temp = t.temperature;
		memset(&t, 0, sizeof t);
		if (!xio(optic, FIO_MM_LASER_TEMPERATURE_GET, &t, sizeof t) && t.temperature != 0xffff)
			s->bosa_temp = t.temperature;
		if (!xio(optic, FIO_BOSA_TX_STATUS_GET, &x, sizeof x)) {
			if (!s->has_ext)
				s->tx_enable = x.tx_enable ? 1 : 0;
			if (x.laser_threshold != 0xffffu && x.slope_efficiency != 0xffffu) {
				s->has_bosa_cal = 1;
				s->ith_ma = x.laser_threshold / (double)(1 << OPTIC_FLOAT2INTSHIFT_CURRENT);
				s->se_uw_ma = (double)x.slope_efficiency /
					      (double)(1 << OPTIC_FLOAT2INTSHIFT_SLOPEEFFICIENCY);
			}
			if (x.tx_enable) {
				s->bias = x.bias_current;
				if (s->state >= 3 && s->state <= 5) {
					double cur = 1 << OPTIC_FLOAT2INTSHIFT_CURRENT;
					double pw = (double)x.slope_efficiency /
						    (1 << OPTIC_FLOAT2INTSHIFT_SLOPEEFFICIENCY) *
						    (x.bias_current / cur + 0.5 * x.modulation_current / cur -
						     x.laser_threshold / cur);
					s->tx_uw = pw > 0 ? pw : 0;
				}
			} else {
				s->bias = 0;
			}
		} else if (!xio(optic, FIO_CAL_ACT_BIAS_CURRENT_GET, &b, sizeof b) && b.bias_current != 0xffff) {
			s->bias = (s->has_ext && !s->tx_enable) ? 0 : b.bias_current;
		}
		if (!xio(optic, FIO_BOSA_ALARM_STATUS_GET, &s->bosa_alarm, sizeof s->bosa_alarm))
			s->has_bosa_alarms = 1;
		if (!xio(optic, FIO_DCDC_APD_STATUS_GET, &apd, sizeof apd)) {
			double vshift = (double)(1 << OPTIC_FLOAT2INTSHIFT_VOLTAGE);
			s->has_vapd = 1;
			s->vapd_en = apd.enable ? 1 : 0;
			s->vapd_v = apd.voltage / vshift;
			s->vapd_target_v = apd.target_voltage / vshift;
			s->vapd_sat = (int)apd.saturation;
		}
		close(optic);
	}
	return 0;
}

#ifdef GPON_STATUS_TEST
static int read_fixture(struct sample *s, const char *path)
{
	char key[32];
	int value;
	FILE *f = fopen(path, "r");
	if (!f) return -1;
	while (fscanf(f, "%31[^=]=%d\n", key, &value) == 2) {
		if (!strcmp(key, "state")) s->state = value;
		else if (!strcmp(key, "onu_id")) s->onu_id = value;
		else if (!strcmp(key, "rx")) s->rx = value;
		else if (!strcmp(key, "temp")) s->temp = value;
		else if (!strcmp(key, "bosa_temp")) s->bosa_temp = value;
		else if (!strcmp(key, "bias")) s->bias = value;
		else if (!strcmp(key, "tx_uw")) s->tx_uw = value;
		else if (!strcmp(key, "onu_dev")) s->onu_dev = value;
		else if (!strcmp(key, "optic_dev")) s->optic_dev = value;
		else if (!strcmp(key, "tx_lockout")) s->tx_lockout = value;
		else if (!strcmp(key, "tx_enable")) { s->has_ext = 1; s->tx_enable = value; }
		else if (!strcmp(key, "rx_enable")) { s->has_ext = 1; s->rx_enable = value; }
	}
	fclose(f);
	return 0;
}
#endif

static void print_bool_or_null(int flag, int val)
{
	if (!flag) printf("null");
	else printf("%s", val ? "true" : "false");
}

static const char *odn_class_str(int c)
{
	switch (c) {
	case 0: return "A";
	case 1: return "B";
	case 2: return "B+";
	case 3: return "C";
	case 4: return "C+";
	default: return NULL;
	}
}

static const char *lan_mode_str(enum lan_mode_interface m)
{
	switch (m) {
	case LAN_MODE_OFF: return "Off";
	case LAN_MODE_GPHY: return "GPHY";
	case LAN_MODE_EPHY: return "EPHY";
	case LAN_MODE_SGMII_SLOW: return "SGMII 1.25G";
	case LAN_MODE_SGMII_FAST: return "SGMII 2.5G (HSGMII)";
	case LAN_MODE_RGMII_MAC: return "RGMII MAC";
	default: return "Other";
	}
}

static const char *lan_link_str(enum lan_mode_interface m, enum lan_phy_status st)
{
	switch (st) {
	case LAN_PHY_STATUS_OFF: return "Off";
	case LAN_PHY_STATUS_DOWN: return "Down";
	case LAN_PHY_STATUS_10_UP: return "10M";
	case LAN_PHY_STATUS_100_UP: return "100M";
	case LAN_PHY_STATUS_1000_UP: return m == LAN_MODE_SGMII_FAST ? "2500M" : "1000M";
	case LAN_PHY_STATUS_NONE: return m == LAN_MODE_SGMII_FAST ? "2500M" : "No PHY";
	default: return "Unknown";
	}
}

static const char *lan_duplex_str(enum lan_mode_duplex d)
{
	switch (d) {
	case LAN_PHY_MODE_DUPLEX_FULL: return "Full";
	case LAN_PHY_MODE_DUPLEX_HALF: return "Half";
	case LAN_PHY_MODE_DUPLEX_AUTO: return "Auto";
	default: return "Unknown";
	}
}

static const char *gem_dir_str(int d)
{
	switch (d) {
	case 1: return "US";
	case 2: return "DS";
	case 3: return "BiDi";
	default: return "?";
	}
}

int main(int argc, char **argv)
{
	struct sample s;
	unsigned i;
	memset(&s, 0, sizeof s);
	s.state = -1;
	s.onu_id = -1;
	s.rx = -1;
	s.temp = -1;
	s.bosa_temp = -1;
	s.bias = -1;
	s.tx_uw = -1.0;
	s.tx_lockout = -1;
	if (argc == 2 && !strcmp(argv[1], "--json")) read_hardware(&s);
#ifdef GPON_STATUS_TEST
	else if (argc == 3 && !strcmp(argv[1], "--fixture")) {
		if (read_fixture(&s, argv[2])) return 1;
	}
#endif
	else { fprintf(stderr, "usage: gpon-status --json\n"); return 2; }

	printf("{\"timestamp_ms\":%" PRIu64 ",\"onu_dev\":%s,\"optic_dev\":%s,\"ploam\":",
	       s.ts_ms, s.onu_dev ? "true" : "false", s.optic_dev ? "true" : "false");
	if (s.state >= 0 && s.state <= 7) printf("\"O%d\"", s.state); else printf("null");
	printf(",\"onu_id\":");
	if (s.onu_id >= 0 && s.onu_id <= 255) printf("%d", s.onu_id); else printf("null");
	printf(",\"rx_mw\":");
	if (s.rx >= 0 && s.rx != 65535) printf("%.4f", s.rx / 16384.0); else printf("null");
	printf(",\"tx_mw\":");
	if (s.tx_uw >= 0) printf("%.4f", s.tx_uw / 1000.0); else printf("null");
	printf(",\"temperature_c\":");
	if (s.temp > 0 && s.temp != 65535) printf("%.1f", s.temp - 273.15); else printf("null");
	printf(",\"die_temp_c\":");
	if (s.temp > 0 && s.temp != 65535) printf("%.1f", s.temp - 273.15); else printf("null");
	printf(",\"bosa_temp_c\":");
	if (s.bosa_temp > 0 && s.bosa_temp != 65535) printf("%.1f", s.bosa_temp - 273.15); else printf("null");
	printf(",\"bias_ma\":");
	if (s.bias >= 0 && s.bias != 65535) printf("%.2f", s.bias / 256.0); else printf("null");

	printf(",\"tx_lockout\":");
	print_bool_or_null(s.tx_lockout >= 0, s.tx_lockout);
	printf(",\"optic_state\":");
	if (s.has_ext) printf("%d", s.optic_state); else printf("null");
	printf(",\"mode\":");
	if (s.has_ext) printf("%d", s.mode); else printf("null");
	printf(",\"rx_enable\":");
	print_bool_or_null(s.has_ext, s.rx_enable);
	printf(",\"tx_enable\":");
	print_bool_or_null(s.has_ext, s.tx_enable);
	printf(",\"pll_lock_status\":");
	print_bool_or_null(s.has_ext, s.pll_lock);
	printf(",\"loss_of_signal\":");
	print_bool_or_null(s.has_ext, s.los);
	printf(",\"loss_of_lock\":");
	print_bool_or_null(s.has_ext, s.lol);
	printf(",\"temp_alarm_yellow\":");
	print_bool_or_null(s.has_ext, s.temp_warn);
	printf(",\"temp_alarm_red\":");
	print_bool_or_null(s.has_ext, s.temp_crit);
	printf(",\"bias_lut_ma\":");
	if (s.has_ext) printf("%.2f", s.bias_lut_ma); else printf("null");
	printf(",\"mod_lut_ma\":");
	if (s.has_ext) printf("%.2f", s.mod_lut_ma); else printf("null");
	printf(",\"rssi1490_mv\":");
	if (s.has_ext) printf("%.2f", s.rssi1490_mv); else printf("null");
	printf(",\"rssi1490_ua\":");
	if (s.has_ext) printf("%.2f", s.rssi1490_ua); else printf("null");
	printf(",\"rssi1550_mv\":");
	if (s.has_ext) printf("%.2f", s.rssi1550_mv); else printf("null");
	printf(",\"rf1550_mv\":");
	if (s.has_ext) printf("%.2f", s.rf1550_mv); else printf("null");

	printf(",\"vapd_en\":");
	print_bool_or_null(s.has_vapd, s.vapd_en);
	printf(",\"vapd_v\":");
	if (s.has_vapd) printf("%.2f", s.vapd_v); else printf("null");
	printf(",\"vapd_target_v\":");
	if (s.has_vapd) printf("%.2f", s.vapd_target_v); else printf("null");
	printf(",\"vapd_sat\":");
	if (s.has_vapd) printf("%d", s.vapd_sat); else printf("null");
	printf(",\"gtc\":");
	if (!s.has_gtc) {
		printf("null");
	} else {
		const char *odn = odn_class_str(s.odn_class);
		printf("{\"ds_fec_enable\":%s,\"us_fec_enable\":%s,"
		       "\"ds_state\":%d,\"ds_sf_state\":%d",
		       s.ds_fec_en ? "true" : "false",
		       s.us_fec_en ? "true" : "false",
		       s.ds_state, s.ds_sf_state);
		printf(",\"last_change_s\":");
		if (s.has_last_change) printf("%u", s.last_change_s); else printf("null");
		if (s.has_ranging) {
			printf(",\"ranged_delay_enable\":%s,\"eqd_bits\":%u,"
			       "\"eqd_ns\":%.1f,\"preassigned_delay\":%u,\"random_delay\":%u",
			       s.ranged_en ? "true" : "false", s.eqd_bits,
			       s.eqd_bits * 0.803755, s.preassigned_delay, s.random_delay);
		} else {
			printf(",\"ranged_delay_enable\":null,\"eqd_bits\":null,"
			       "\"eqd_ns\":null,\"preassigned_delay\":null,\"random_delay\":null");
		}
		if (s.has_cnt) {
			printf(",\"bip_errors\":%" PRIu64 ",\"hec_corr\":%" PRIu64
			       ",\"hec_uncorr\":%" PRIu64 ",\"bwmap_corr\":%" PRIu64
			       ",\"bwmap_uncorr\":%" PRIu64 ",\"fec_bytes_corr\":%" PRIu64
			       ",\"fec_words_corr\":%" PRIu64 ",\"fec_words_uncorr\":%" PRIu64
			       ",\"fec_words_total\":%" PRIu64 ",\"rx_gem_frames\":%" PRIu64
			       ",\"rx_gem_bytes\":%" PRIu64 ",\"rx_gem_dropped\":%" PRIu64
			       ",\"tx_gem_frames\":%" PRIu64 ",\"tx_gem_bytes\":%" PRIu64
			       ",\"omci_drop\":%" PRIu64 ",\"allocations_total\":%" PRIu64
			       ",\"allocations_lost\":%" PRIu64,
			       s.cnt.bip, s.cnt.hec_error_corr, s.cnt.hec_error_uncorr,
			       s.cnt.bwmap_error_corr, s.cnt.bwmap_error_uncorr,
			       s.cnt.fec_error_corr, s.cnt.fec_words_corr,
			       s.cnt.fec_words_uncorr, s.cnt.fec_words_total,
			       s.cnt.rx_gem_frames_total,
			       (s.cnt.rx_gem_bytes_total == 0 && s.has_gtc_regs && s.gtc_gem_rxbcnt > 0)
				   ? (uint64_t)s.gtc_gem_rxbcnt : s.cnt.rx_gem_bytes_total,
			       s.cnt.rx_gem_frames_dropped, s.cnt.tx_gem_frames_total,
			       s.cnt.tx_gem_bytes_total, s.cnt.omci_drop,
			       s.cnt.allocations_total, s.cnt.allocations_lost);
		} else {
			printf(",\"bip_errors\":null,\"hec_corr\":null,"
			       "\"hec_uncorr\":null,\"bwmap_corr\":null,"
			       "\"bwmap_uncorr\":null,\"fec_bytes_corr\":null,"
			       "\"fec_words_corr\":null,\"fec_words_uncorr\":null,"
			       "\"fec_words_total\":null,\"rx_gem_frames\":null,"
			       "\"rx_gem_bytes\":null,\"rx_gem_dropped\":null,"
			       "\"tx_gem_frames\":null,\"tx_gem_bytes\":null,"
			       "\"omci_drop\":null,\"allocations_total\":null,"
			       "\"allocations_lost\":null");
		}
		if (s.has_pon_id) {
			printf(",\"odn_class\":\"");
			if (odn) printf("%s", odn); else printf("%d", s.odn_class);
			printf("\",\"reach_extender\":%s,\"olt_tx_power_raw\":%u,"
			       "\"pon_id\":\"%02x%02x%02x%02x%02x%02x%02x\"",
			       s.reach_extender ? "true" : "false",
			       (unsigned)s.olt_tx_power_raw,
			       s.pon_id[0], s.pon_id[1], s.pon_id[2], s.pon_id[3],
			       s.pon_id[4], s.pon_id[5], s.pon_id[6]);
		} else {
			printf(",\"odn_class\":null,\"reach_extender\":null,"
			       "\"olt_tx_power_raw\":null,\"pon_id\":null");
		}
		printf("}");
	}

	printf(",\"lan\":");
	if (!s.has_lan_st && !s.has_lan_cnt) {
		printf("null");
	} else {
		printf("{\"port\":%u", s.lan_port);
		if (s.has_lan_st) {
			printf(",\"uni_en\":%s,\"mode\":\"%s\",\"link\":\"%s\",\"duplex\":\"%s\"",
			       s.lan_st.uni_port_en ? "true" : "false",
			       lan_mode_str(s.lan_st.mode),
			       lan_link_str(s.lan_st.mode, s.lan_st.link_status),
			       lan_duplex_str(s.lan_st.phy_duplex));
		} else {
			printf(",\"uni_en\":null,\"mode\":null,\"link\":null,\"duplex\":null");
		}
		if (s.has_lan_cnt) {
			printf(",\"rx_frames\":%" PRIu64 ",\"rx_bytes\":%" PRIu64
			       ",\"tx_frames\":%" PRIu64 ",\"tx_bytes\":%" PRIu64
			       ",\"rx_uc\":%" PRIu64 ",\"rx_mc\":%" PRIu64
			       ",\"rx_bc\":%" PRIu64 ",\"rx_fcs_err\":%" PRIu64
			       ",\"rx_mac_err\":%" PRIu64 ",\"rx_oversize\":%" PRIu64
			       ",\"rx_undersize\":%" PRIu64 ",\"rx_overflow\":%" PRIu64
			       ",\"tx_drop\":%" PRIu64 ",\"tx_mac_err\":%" PRIu64
			       ",\"rx_buckets\":[%" PRIu64 ",%" PRIu64 ",%" PRIu64 ",%" PRIu64 ",%" PRIu64 ",%" PRIu64 ",%" PRIu64 "]"
			       ",\"tx_buckets\":[%" PRIu64 ",%" PRIu64 ",%" PRIu64 ",%" PRIu64 ",%" PRIu64 ",%" PRIu64 ",%" PRIu64 "]",
			       s.lan_cnt.rx.rx_frames, s.lan_cnt.rx.rx_bytes,
			       s.lan_cnt.tx.tx_frames, s.lan_cnt.tx.tx_bytes,
			       s.lan_cnt.sce.rx_uc_frames, s.lan_cnt.sce.rx_mc_frames,
			       s.lan_cnt.sce.rx_bc_frames, s.lan_cnt.mac.rx_fcs_err,
			       s.lan_cnt.rx.mac_error, s.lan_cnt.rx.rx_oversized_frames,
			       s.lan_cnt.rx.rx_undersized_frames, s.lan_cnt.rx.buffer_overflow,
			       s.lan_cnt.mac.tx_drop_events, s.lan_cnt.mac.tx_mac_err,
			       s.lan_cnt.rx.rx64, s.lan_cnt.rx.rx65, s.lan_cnt.rx.rx128,
			       s.lan_cnt.rx.rx256, s.lan_cnt.rx.rx512, s.lan_cnt.rx.rx1024,
			       s.lan_cnt.rx.rx1519,
			       s.lan_cnt.tx.tx64, s.lan_cnt.tx.tx65, s.lan_cnt.tx.tx128,
			       s.lan_cnt.tx.tx256, s.lan_cnt.tx.tx512, s.lan_cnt.tx.tx1024,
			       s.lan_cnt.tx.tx1519);
		}
		printf("}");
	}

	printf(",\"tconts\":[");
	for (i = 0; i < s.n_tconts; i++) {
		printf("%s{\"idx\":%u,\"alloc_id\":%u,\"epn\":%u}",
		       i ? "," : "", s.tconts[i].idx, s.tconts[i].alloc_id, s.tconts[i].epn);
	}
	printf("]");

	printf(",\"gems\":[");
	for (i = 0; i < s.n_gems; i++) {
		const struct gem_entry *ge = &s.gems[i];
		printf("%s{\"gpix\":%u,\"gem_id\":", i ? "," : "", ge->gpix);
		if (ge->gem_id >= 0) printf("%d", ge->gem_id); else printf("null");
		printf(",\"dir\":\"%s\",\"mc\":%s,\"omci\":%s,\"enc\":%s"
		       ",\"rx_frames\":%" PRIu64 ",\"rx_bytes\":%" PRIu64
		       ",\"tx_frames\":%" PRIu64 ",\"tx_bytes\":%" PRIu64 "}",
		       gem_dir_str(ge->dir), ge->is_mc ? "true" : "false",
		       ge->is_omci ? "true" : "false", ge->enc ? "true" : "false",
		       ge->rx_frames, ge->rx_bytes, ge->tx_frames, ge->tx_bytes);
	}
	printf("]");

	printf(",\"vlans\":[");
	for (i = 0; i < s.n_vids; i++)
		printf("%s%u", i ? "," : "", (unsigned)s.vids[i]);
	printf("],\"fid_count\":%u", s.n_fids);

	printf(",\"ext_vlan\":");
	if (!s.has_ext_vlan) {
		printf("null");
	} else {
		printf("{\"in_en\":%s,\"in_idx\":%u,\"out_en\":%s,\"out_idx\":%u,"
		       "\"rules\":%u,\"discard_rules\":%u}",
		       s.ev_in_en ? "true" : "false", s.ev_in_idx,
		       s.ev_out_en ? "true" : "false", s.ev_out_idx,
		       s.ev_rules, s.ev_discard_rules);
	}

	printf(",\"lct0\":");
	if (!s.has_lct0) {
		printf("null");
	} else {
		printf("{\"operstate\":\"%s\",\"rx_bytes\":%" PRIu64 ",\"rx_packets\":%" PRIu64
		       ",\"tx_bytes\":%" PRIu64 ",\"tx_packets\":%" PRIu64
		       ",\"rx_errors\":%" PRIu64 ",\"tx_errors\":%" PRIu64 "}",
		       s.lct0_state, s.lct0_rx_bytes, s.lct0_rx_packets,
		       s.lct0_tx_bytes, s.lct0_tx_packets,
		       s.lct0_rx_errors, s.lct0_tx_errors);
	}

	printf(",\"sys\":");
	if (!s.has_sys) {
		printf("null");
	} else {
		printf("{\"uptime_s\":%" PRIu64 ",\"load1\":%.2f,\"load5\":%.2f,\"load15\":%.2f,"
		       "\"mem_total_kb\":%" PRIu64 ",\"mem_free_kb\":%" PRIu64 ",\"mem_avail_kb\":%" PRIu64 "}",
		       s.uptime_s, s.load1, s.load5, s.load15,
		       s.mem_total_kb, s.mem_free_kb, s.mem_avail_kb);
	}

	printf(",\"pe_fw_version\":");
	if (s.has_pe_fw)
		printf("\"%u.%u.%u.%u\"", s.pe_fw[0], s.pe_fw[1], s.pe_fw[2], s.pe_fw[3]);
	else
		printf("null");

	printf(",\"gpe_hw\":");
	if (!s.has_gpe_st && !s.has_aging && !s.has_lan_cfg && !s.has_gpe_cfg && !s.has_fsqm && !s.has_gpearb) {
		printf("null");
	} else {
		printf("{");
		printf("\"num_pe\":"); if (s.has_gpe_st) printf("%u", s.num_pe); else printf("null");
		printf(",\"ssb_size\":"); if (s.has_gpe_st) printf("%u", s.ssb_size); else printf("null");
		printf(",\"dbru_mode\":"); if (s.has_gpe_st) printf("%u", s.dbru_mode); else printf("null");
		printf(",\"aging_time\":"); if (s.has_aging) printf("%u", s.aging_time); else printf("null");
		printf(",\"max_frame_size\":"); if (s.has_lan_cfg) printf("%u", s.max_frame_size); else printf("null");
		printf(",\"gem_blk_len\":"); if (s.has_gpe_cfg) printf("%u", s.gem_blk_len); else printf("null");
		printf(",\"gem_payload_max\":"); if (s.has_gpe_cfg) printf("%u", s.gem_payload_size_max); else printf("null");
		printf(",\"pdu_max_eth\":"); if (s.has_gpe_cfg) printf("%u", s.pdu_size_max_eth); else printf("null");
		printf(",\"pdu_max_omci\":"); if (s.has_gpe_cfg) printf("%u", s.pdu_size_max_omci); else printf("null");
		printf(",\"pdu_max_ip\":"); if (s.has_gpe_cfg) printf("%u", s.pdu_size_max_ip); else printf("null");
		printf(",\"fsqm_llt_max\":"); if (s.has_fsqm) printf("%u", s.fsqm_llt_max); else printf("null");
		printf(",\"fsqm_free\":"); if (s.has_fsqm) printf("%u", s.fsqm_free); else printf("null");
		printf(",\"fsqm_irnicr\":"); if (s.has_fsqm) printf("%u", s.fsqm_irnicr); else printf("null");
		printf(",\"gpearb_cntr\":"); if (s.has_gpearb) printf("%u", s.gpearb_cntr); else printf("null");
		printf("}");
	}

	printf(",\"bridge_ports\":[");
	for (i = 0; i < s.n_bps; i++) {
		const struct bp_entry *bp = &s.bps[i];
		printf("%s{\"idx\":%u,\"tp_type\":%u,\"tp_ptr\":%u,\"learning_en\":%u"
		       ",\"tag_f_eg\":%u,\"tag_f_in\":%u,\"eg_untag_drop\":%u,\"in_untag_drop\":%u",
		       i ? "," : "", bp->idx, bp->tp_type, bp->tp_ptr, bp->learning_en,
		       bp->tag_f_eg, bp->tag_f_in, bp->eg_untag_drop, bp->in_untag_drop);
		if (bp->has_cnt) {
			printf(",\"ibp_good\":%" PRIu64 ",\"ibp_discard\":%" PRIu64
			       ",\"ebp_good\":%" PRIu64 ",\"ebp_discard\":%" PRIu64
			       ",\"learning_discard\":%" PRIu64 "}",
			       bp->ibp_good, bp->ibp_discard, bp->ebp_good,
			       bp->ebp_discard, bp->learning_discard);
		} else {
			printf(",\"ibp_good\":null,\"ibp_discard\":null,\"ebp_good\":null"
			       ",\"ebp_discard\":null,\"learning_discard\":null}");
		}
	}
	printf("]");

	printf(",\"microcode_parity\":");
	if (!s.has_parity) {
		printf("null");
	} else {
		printf("{\"ext_vlan_inc\":%u,\"queue_marking_mode\":%u,\"exception_profile\":%u"
		       ",\"base_queue_index\":%u,\"per_vlan_meter\":%u,\"dot1_xstate\":%u"
		       ",\"ds_gems\":%u,\"us_gems\":%u,\"tagg_filters\":%u}",
		       s.lp_ext_vlan_inc, s.lp_q_mark_mode, s.lp_exc_profile,
		       s.lp_base_qid, s.lp_per_vlan_meter, s.lp_dot1x,
		       s.ds_gem_cnt, s.us_gem_cnt, s.tagg_cnt);
	}

	printf(",\"gtc_regs\":");
	if (!s.has_gtc_regs) {
		printf("null");
	} else {
		printf("{\"dsstat_1\":\"0x%08x\",\"usstat\":\"0x%08x\",\"sfcnt\":%u"
		       ",\"berrcnt\":%u,\"gem_rxbcnt\":%u,\"laser\":\"0x%08x\",\"rst_rogue\":\"0x%08x\"}",
		       s.gtc_dsstat_1, s.gtc_usstat, s.gtc_sfcnt,
		       s.gtc_berrcnt, s.gtc_gem_rxbcnt, s.gtc_laser, s.gtc_rst_rogue);
	}

	printf(",\"bosa_hw\":");
	if (!s.has_bosa_cal && !s.has_bosa_alarms && !s.has_optic_mon) {
		printf("null");
	} else {
		printf("{");
		printf("\"ith_ma\":"); if (s.has_bosa_cal) printf("%.2f", s.ith_ma); else printf("null");
		printf(",\"se_uw_ma\":"); if (s.has_bosa_cal) printf("%.1f", s.se_uw_ma); else printf("null");
		printf(",\"rx_overload\":"); print_bool_or_null(s.has_bosa_alarms, s.bosa_alarm.rx_overload);
		printf(",\"bias_overload\":"); print_bool_or_null(s.has_bosa_alarms, s.bosa_alarm.bias_overload);
		printf(",\"mod_overload\":"); print_bool_or_null(s.has_bosa_alarms, s.bosa_alarm.modulation_overload);
		printf(",\"laser_overload\":"); print_bool_or_null(s.has_bosa_alarms, s.bosa_alarm.laser_overload);
		printf(",\"rogue_p0\":"); print_bool_or_null(s.has_bosa_alarms, s.bosa_alarm.rogue_p0);
		printf(",\"rogue_p1\":"); print_bool_or_null(s.has_bosa_alarms, s.bosa_alarm.rogue_p1);
		printf(",\"tia_gain_ref\":"); if (s.has_optic_mon) printf("%d", s.tia_gain_ref); else printf("null");
		printf(",\"tia_gain_global\":"); if (s.has_optic_mon) printf("%d", s.tia_gain_global); else printf("null");
		printf(",\"mpd_cal_ref\":"); if (s.has_optic_mon) printf("%d", s.mpd_cal_ref); else printf("null");
		printf(",\"mpd_cal_global\":"); if (s.has_optic_mon) printf("%d", s.mpd_cal_global); else printf("null");
		printf(",\"p0_dref\":"); if (s.has_optic_mon) printf("%.1f", s.p0_dref); else printf("null");
		printf(",\"p1_dref\":"); if (s.has_optic_mon) printf("%.1f", s.p1_dref); else printf("null");
		printf(",\"p0_dcal\":"); if (s.has_optic_mon) printf("%.1f", s.p0_dcal); else printf("null");
		printf(",\"p1_dcal\":"); if (s.has_optic_mon) printf("%.1f", s.p1_dcal); else printf("null");
		printf("}");
	}

	printf(",\"driver_health\":");
	if (!s.has_drv_onu && !s.has_drv_optic) {
		printf("null");
	} else {
		printf("{");
		printf("\"omci_ds\":"); if (s.has_drv_onu) printf("%" PRIu64, s.onu_omci_ds); else printf("null");
		printf(",\"omci_ds_drop\":"); if (s.has_drv_onu) printf("%" PRIu64, s.onu_omci_ds_drop); else printf("null");
		printf(",\"omci_us\":"); if (s.has_drv_onu) printf("%" PRIu64, s.onu_omci_us); else printf("null");
		printf(",\"nfc_fifo_avail\":"); if (s.has_drv_onu) printf("%" PRIu64, s.onu_nfc_avail); else printf("null");
		printf(",\"nfc_fifo_lost\":"); if (s.has_drv_onu) printf("%" PRIu64, s.onu_nfc_lost); else printf("null");
		printf(",\"max_ioctl_ms\":"); if (s.has_drv_onu) printf("%u", s.onu_max_ioctl_ms); else printf("null");
		printf(",\"optic_fifo_avail\":"); if (s.has_drv_optic) printf("%" PRIu64, s.opt_fifo_avail); else printf("null");
		printf(",\"optic_fifo_lost\":"); if (s.has_drv_optic) printf("%" PRIu64, s.opt_fifo_lost); else printf("null");
		printf(",\"bp0iba\":"); if (s.has_drv_optic) printf("%u", s.opt_bp0iba); else printf("null");
		printf(",\"bp0ba\":"); if (s.has_drv_optic) printf("%u", s.opt_bp0ba); else printf("null");
		printf(",\"sigdet\":"); if (s.has_drv_optic) printf("%u", s.opt_sigdet); else printf("null");
		printf(",\"los_irq\":"); if (s.has_drv_optic) printf("%u", s.opt_los); else printf("null");
		printf("}");
	}

	puts("}");
	return 0;
}
