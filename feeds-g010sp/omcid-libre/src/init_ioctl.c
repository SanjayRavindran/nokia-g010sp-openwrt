/* SPDX-License-Identifier: GPL-2.0-only */
/*
  * real hw: 4.5.0 ioctls on /dev/onu0. They all go through fio_exchange
  * (the driver always reads an fio_exchange from the argument, not the bare structure).
  * There is no TX operation here: see init.h.
  */
#include "init.h"

#include <fcntl.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include "drv_onu_std_defs.h"
#include "drv_onu_interface.h"
#include "drv_onu_resource.h"
#include "drv_onu_common_interface.h"
#include "drv_onu_ploam_interface.h"
#include "drv_onu_gpe_interface.h"
#include "drv_onu_gpe_tables_interface.h"
#include "drv_onu_gtc_interface.h"
#include "drv_onu_event_interface.h"
#include "drv_onu_error.h"
#include "drv_onu_resource_gpe_tables.h"

_Static_assert(FIO_PLOAM_INIT == _IO(PLOAM_MAGIC, 6), "FIO_PLOAM_INIT");
_Static_assert(FIO_GTC_INIT == _IOW(GTC_MAGIC, 0, struct gtc_init_data), "FIO_GTC_INIT");
_Static_assert(FIO_GPE_INIT == _IOW(GPE_MAGIC, 0, struct gpe_init_data), "FIO_GPE_INIT");
_Static_assert(FIO_GPE_LOW_LEVEL_MODULES_ENABLE == _IOW(GPE_MAGIC, 0x48, struct gpe_ll_mod_sel),
	       "FIO_GPE_LOW_LEVEL_MODULES_ENABLE");
_Static_assert(sizeof(struct gpe_ll_mod_sel) == 13 * sizeof(uint32_t), "gpe_ll_mod_sel");
_Static_assert(FIO_GPE_FLAT_EGRESS_PATH_CREATE == _IOW(GPE_MAGIC, 0x56, struct gpe_flat_egress_path),
	       "FIO_GPE_FLAT_EGRESS_PATH_CREATE");
_Static_assert(FIO_GPE_LAN_EXCEPTION_CFG_SET == _IOW(GPE_MAGIC, 0x64, struct gpe_lan_exception_cfg),
	       "FIO_GPE_LAN_EXCEPTION_CFG_SET");
_Static_assert(FIO_GPE_TABLE_ENTRY_GET == _IOWR(GPE_TABLE_MAGIC, 0x1, union gpe_table_entry_u),
	       "FIO_GPE_TABLE_ENTRY_GET");
_Static_assert(FIO_GPE_TABLE_ENTRY_SET == _IOW(GPE_TABLE_MAGIC, 0x0, struct gpe_table_entry),
	       "FIO_GPE_TABLE_ENTRY_SET");
_Static_assert(ONU_GPE_ALL_PE_MASK == 0x3Fu, "LAN write to the PEs");
_Static_assert(FIO_GPE_EXCEPTION_QUEUE_CFG_SET == _IOW(GPE_MAGIC, 0x68, struct gpe_exception_queue_cfg),
	       "FIO_GPE_EXCEPTION_QUEUE_CFG_SET");
_Static_assert(FIO_GPE_EXCEPTION_PROFILE_CFG_SET ==
		       _IOW(GPE_MAGIC, 0x6D, struct gpe_exception_profile_cfg),
	       "FIO_GPE_EXCEPTION_PROFILE_CFG_SET");
_Static_assert(sizeof(struct gpe_flat_egress_path) == 5 * sizeof(uint32_t), "flat path");
_Static_assert(sizeof(struct gpe_exception_queue_cfg) == 3 * sizeof(uint32_t), "exc queue");
_Static_assert(sizeof(struct gpe_exception_profile_cfg) == 3 * sizeof(uint32_t), "exc profile");
_Static_assert(sizeof(struct gpe_lan_exception_cfg) == 6 * sizeof(uint32_t), "lan exc");
_Static_assert(ONU_GPE_EPN_VUNI1 == 69, "EPN lct");
/* 125 and 251 are the driver's generic names. gpe_init does not create them:
  * only the OMCI path does (scheduler 126, queue 254). T-CONTs use
  * schedulers from 93. The stock EPN 69 block is a different one. */
_Static_assert(ONU_GPE_SCHEDULER_INDEX_EXCEPTION == 125, "sbid generico");
_Static_assert(ONU_GPE_DEFAULT_EXCEPTION_QUEUE == 251, "cola generica");
_Static_assert(ONU_GPE_SCHEDULER_INDEX_OMCI_US == 126, "sbid OMCI");
_Static_assert(ONU_GPE_QUEUE_INDEX_OMCI_HI_US == 254, "cola OMCI");
_Static_assert(ONU_GPE_SCHEDULER_INDEX_TCONT == 93, "base T-CONT");
_Static_assert(ONU_GPE_EPN_VUNI1 < ONU_GPE_SCHEDULER_INDEX_TCONT, "sbid 69 libre");
_Static_assert(ONU_GPE_EPN_VUNI1 != ONU_GPE_SCHEDULER_INDEX_OMCI_US, "does not overwrite OMCI");
_Static_assert((ONU_GPE_EPN_VUNI1 - 0x40u + 0x10u) * 8u == 0xa8u, "primer qid");
_Static_assert(0xa8u < ONU_GPE_DEFAULT_EXCEPTION_QUEUE, "0xa8 bajo 251..254");
_Static_assert(ONU_GPE_REDIRECTION_TABLE_SIZE == 32, "redireccion");
/* LAN uni = EPN 64+uni. octrll_init writes it into OCTRLL.CFG; the VUNIs start at 68. */
_Static_assert(ONU_GPE_UNI0_EGRESS_PORT_NUMBER == 64, "EPN LAN0");
_Static_assert(ONU_GPE_UNI3_EGRESS_PORT_NUMBER == 67, "EPN LAN3");
_Static_assert(ONU_GPE_UNI0_EGRESS_PORT_NUMBER + 3u == ONU_GPE_UNI3_EGRESS_PORT_NUMBER,
	       "LAN 0..3 contiguos");
_Static_assert(ONU_GPE_CPU0_EGRESS_PORT_NUMBER == ONU_GPE_EPN_VUNI0, "CPU0 is VUNI0");
_Static_assert(ONU_GPE_UNI3_EGRESS_PORT_NUMBER + 1u == ONU_GPE_EPN_VUNI0,
	       "the LAN ends before the VUNIs");
_Static_assert(ONU_GPE_OMCI_EGRESS_PORT == 63, "EPN OMCI");
_Static_assert(ONU_GPE_OMCI_EGRESS_PORT < ONU_GPE_UNI0_EGRESS_PORT_NUMBER, "OMCI is not LAN");
_Static_assert(ONU_GPE_MAX_ANI_TMU_EGRESS_PORT < ONU_GPE_UNI0_EGRESS_PORT_NUMBER,
	       "T-CONT does not use a LAN EPN");
_Static_assert(ONU_GPE_UNI3_EGRESS_PORT_NUMBER < ONU_GPE_SCHEDULER_INDEX_TCONT,
	       "sbid 64..67 bajo T-CONT");
_Static_assert(ONU_GPE_UNI3_EGRESS_PORT_NUMBER != ONU_GPE_SCHEDULER_INDEX_EXCEPTION,
	       "LAN sbid is not 125");
_Static_assert(ONU_GPE_UNI3_EGRESS_PORT_NUMBER != ONU_GPE_SCHEDULER_INDEX_OMCI_US,
	       "LAN sbid is not OMCI");

/* Scheduler = EPN. Cola = primer qid del bloque (epn - 0x40 + 0x10) * 8. */
#define LCT_CPU_SBID ONU_GPE_EPN_VUNI1
#define LCT_CPU_QID  ((ONU_GPE_EPN_VUNI1 - 0x40u + 0x10u) * 8u)
#define HOST_CPU_QID ((ONU_GPE_EPN_VUNI0 - 0x40u + 0x10u) * 8u)
#define LCT_LAN_EPN(uni) ((uint32_t)ONU_GPE_UNI0_EGRESS_PORT_NUMBER + (uint32_t)(uni))
#define LCT_LAN_QID(uni) ((LCT_LAN_EPN(uni) - 0x40u + 0x10u) * 8u)
_Static_assert(LCT_LAN_QID(0) == 0x80u, "cola LAN0");
_Static_assert(LCT_LAN_QID(3) == 0x98u, "cola LAN3");
_Static_assert(LCT_LAN_QID(3) + 7u == 0x9fu, "end of the LAN block");
_Static_assert(HOST_CPU_QID == 0xa0u, "cola host VUNI0");
_Static_assert(0x9fu < LCT_CPU_QID, "LAN block below the CPU queue");
_Static_assert(0x9fu < ONU_GPE_DEFAULT_EXCEPTION_QUEUE, "bloque LAN bajo 251");
_Static_assert(0x9fu < ONU_GPE_QUEUE_INDEX_OMCI_HI_US, "bloque LAN bajo OMCI");
_Static_assert(ONU_GPE_MAX_UNI == 4, "UNI");
_Static_assert(ONU_GPE_EXCEPTION_PROFILE_UNI3 == 3, "perfil UNI 3");
_Static_assert(ONU_GPE_EXCEPTION_OFFSET_ETH == 0, "ETH is all Ethernet");
_Static_assert(ONU_GPE_EXCEPTION_OFFSET_ETH_BC == 1, "broadcast Ethernet");
_Static_assert(ONU_GPE_EXCEPTION_OFFSET_ARP == 16, "ARP");
_Static_assert(ONU_GPE_EXCEPTION_OFFSET_PPPOE_8864 == 7, "sesion PPPoE");
_Static_assert(ONU_GPE_EXCEPTION_OFFSET_PPPOE_8863 == 26, "discovery PPPoE");
_Static_assert(ONU_GPE_EXCEPTION_OFFSET_PPPOE_8863_BC == 13, "PADI");
_Static_assert(ONU_GPE_EXCEPTION_OFFSET_LOCAL_MAC == 28, "LOCAL_MAC");
_Static_assert(ONU_GPE_CONST_LOCALMAC_ADRH == 11, "MAC local alta");
_Static_assert(ONU_GPE_CONST_LOCALMAC_ADRL == 12, "MAC local baja");
/* mgmt = ARP | LOCAL_MAC. No ETH (it would swallow PPPoE), no ETH_BC
  * (it would swallow PADI) and no IPv4/ICMP (unicast to lct0 already enters through
  * LOCAL_MAC; those bits would catch transit traffic). */
_Static_assert(((1u << ONU_GPE_EXCEPTION_OFFSET_ARP) |
		(1u << ONU_GPE_EXCEPTION_OFFSET_LOCAL_MAC)) == 0x10010000u,
	       "mascara mgmt");
_Static_assert((((1u << ONU_GPE_EXCEPTION_OFFSET_ARP) |
		 (1u << ONU_GPE_EXCEPTION_OFFSET_LOCAL_MAC)) &
		((1u << ONU_GPE_EXCEPTION_OFFSET_ETH) |
		 (1u << ONU_GPE_EXCEPTION_OFFSET_ETH_BC) |
		 (1u << ONU_GPE_EXCEPTION_OFFSET_IPV4) |
		 (1u << ONU_GPE_EXCEPTION_OFFSET_ICMP) |
		 (1u << ONU_GPE_EXCEPTION_OFFSET_PPPOE_8863) |
		 (1u << ONU_GPE_EXCEPTION_OFFSET_PPPOE_8863_BC) |
		 (1u << ONU_GPE_EXCEPTION_OFFSET_PPPOE_8864))) == 0,
	       "mgmt carries no ETH, broadcast, PPPoE, IPv4 or ICMP");
_Static_assert(FIO_ONU_LINE_ENABLE_SET == _IOW(ONU_MAGIC, 7, struct onu_enable), "line set");
_Static_assert(sizeof(struct onu_enable) == 4, "onu_enable");
_Static_assert(sizeof(struct gtc_serial_num) == 8, "gtc_serial_num");
_Static_assert(sizeof(((struct gtc_password *)0)->password) == 10, "gtc_password");
_Static_assert(sizeof(((struct gtc_cfg *)0)->password) == 10, "gtc_cfg.password");
_Static_assert(ONU_STATUS_GPE_NOT_INITIALIZED == -4, "GPE_NOT_INITIALIZED");

struct hw_ctx {
	int fd;
};

/* 0 ok (also also_ok, if non-zero); 1 the driver answered "GPE not
  * initialised"; -1 error. also_ok == 0 adds no code. */
static int xchg(int fd, unsigned long cmd, void *data, size_t len, int also_ok)
{
	struct fio_exchange ex;

	memset(&ex, 0, sizeof ex);
	ex.length = (uint32_t)len;
	ex.p_data = data;
	if (ioctl(fd, cmd, &ex) < 0)
		return -1;
	if (ex.error == 0 || (also_ok != 0 && ex.error == also_ok))
		return 0;
	if (ex.error == ONU_STATUS_GPE_NOT_INITIALIZED)
		return 1;
	return -1;
}

#define FD(ctx) (((struct hw_ctx *)(ctx))->fd)
#define XCHG(ctx, cmd, obj) strict(xchg(FD(ctx), (cmd), &(obj), sizeof(obj), 0))

static int strict(int rc)
{
	return rc == 0 ? 0 : -1;
}

static int hw_ploam_init(void *ctx)
{
	return strict(xchg(FD(ctx), FIO_PLOAM_INIT, NULL, 0, 0));
}

static int hw_gtc_init(void *ctx, const struct init_params *p)
{
	struct gtc_init_data d;

	memset(&d, 0, sizeof d);
	d.dlos.dlos_enable = p->dlos_enable;
	d.dlos.dlos_inversion = p->dlos_inversion;
	d.dlos.dlos_window_size = p->dlos_window_size;
	d.dlos.dlos_trigger_threshold = p->dlos_trigger_threshold;
	d.laser_gap = p->laser_gap;
	d.laser_offset = p->laser_offset;
	d.laser_en_end_ext = p->laser_en_end_ext;
	d.laser_en_start_ext = p->laser_en_start_ext;
	return XCHG(ctx, FIO_GTC_INIT, d);
}

void omcid_gpe_ll_mod_fill(struct gpe_ll_mod_sel *s, const struct init_params *p)
{
	unsigned i;

	memset(s, 0, sizeof *s);
	s->fsqm = 1;
	s->iqm = 1;
	s->tmu = 1;
	for (i = 0; i < 4; i++) {
		s->ictrll[i] = (p->gpe_uni_mask >> i) & 1u;
		s->octrll[i] = (p->gpe_uni_mask >> i) & 1u;
	}
	s->ictrlg = 1;
	s->octrlg = 1;
}

static int hw_gpe_init(void *ctx, const struct init_params *p)
{
	struct gpe_init_data d;

	memset(&d, 0, sizeof d);
	snprintf(d.fw_name, sizeof d.fw_name, "%s", p->gpe_fw);
	omcid_gpe_ll_mod_fill(&d.ll_mod_sel, p);
	d.arb_mode = (enum gpe_arb_mode)p->gpe_arb_mode;
	d.num_pe = p->gpe_num_pe;
	return XCHG(ctx, FIO_GPE_INIT, d);
}

static int hw_gpe_ll_enable(void *ctx, const struct init_params *p)
{
	struct gpe_ll_mod_sel s;

	omcid_gpe_ll_mod_fill(&s, p);
	/* -3009: some module was already on. The driver still sets
	 	 * onu_control.init and, with the same mask, does not switch off those that
	 	 * were already on. On a healthy respawn this is expected. */
	return strict(xchg(FD(ctx), FIO_GPE_LOW_LEVEL_MODULES_ENABLE, &s, sizeof s,
			   GPE_STATUS_VALUE_LL_MODULE_ENABLE_ERR));
}

/* gpe_init leaves valid=0. The comment on FIO_GPE_TABLE_ENTRY_SET says it
  * sets valid, but in a PE table the driver copies the bytes
  * (gpe_table_entry_intcmd). valid=0 is an empty entry: the microcode does not
  * use the profile. The entry is read and rewritten only with valid=1, before
  * the exception cfg: that ioctl re-reads and rewrites the whole entry
  * (drv_onu_gpe.c, gpe_lan_exception_cfg_set) and keeps it if valid is already 1.
  * Instance 1 when reading (one PE); 0x3F when writing (all six). */
static int lct_lan_valid(void *ctx, uint32_t uni)
{
	union gpe_table_entry_u u;
	struct gpe_table_entry e;

	memset(&u, 0, sizeof u);
	u.in.id = ONU_GPE_LAN_PORT_TABLE_ID;
	u.in.instance = 1;
	u.in.index = uni;
	if (XCHG(ctx, FIO_GPE_TABLE_ENTRY_GET, u) != 0)
		return -1;
	e = u.out;
	e.id = ONU_GPE_LAN_PORT_TABLE_ID;
	e.instance = ONU_GPE_ALL_PE_MASK;
	e.index = uni;
	e.data.lan_port.valid = 1;
	e.data.lan_port.default_bit30 = 1;
	e.data.lan_port.dot1_xstate = 1;
	e.data.lan_port.queue_marking_mode = 3;
	return XCHG(ctx, FIO_GPE_TABLE_ENTRY_SET, e);
}

static int flat_egress(void *ctx, uint32_t epn, uint32_t qid, uint32_t queues)
{
	struct gpe_flat_egress_path path;

	memset(&path, 0, sizeof path);
	path.num_ports = 1;
	path.base_epn = epn;
	path.base_sbid = epn;
	path.base_qid = qid;
	path.qid_per_sb = queues;
	return XCHG(ctx, FIO_GPE_FLAT_EGRESS_PATH_CREATE, path);
}

/* LCT: the UNI's ingress goes to the CPU by exception, with no OMCI bridge, and that
  * same LAN's egress leaves through the queue net_pdu_write writes
  * (uni*8+0x80). Both flat paths come before the exceptions.
  * gpe_init leaves the 32 redirections on queue 255 (drop) and creates
  * neither path: only the OMCI one (scheduler 126, queue 254). Scheduler
  * = EPN; the LAN has eight queues from (epn-0x40+0x10)*8. The stock firmware
  * attaches eight; the netdev and the redirection name only the first.
  * gpe.c with gpe_apply=1 creates the T-CONT path (EPN = index < 16,
  * scheduler 93+index, 8 queues from index*8). TCONT_SET rejects an EPN
  * above 63, so the LCT (64..69) does not come out of there. This LCT create
  * always runs; there is no second creator for these EPNs. A respawn
  * rewrites the same registers (the ioctl does not fail if the path exists).
  * OCTRLL.CFG.EPN is already 64+uni since octrll_init, during gpe_init.
  * The first thing is to switch off the four profiles (mask 0), the UNI's
  * and then the others. The UNI's own is retried once: it is the one that
  * may carry 0xffffffff from a previous `all`. If that clear keeps
  * failing, the requested mask is not written and
  * LCT_SETUP_PREV_MAY_REMAIN is returned: that profile did not change and the previous capture
  * may still be there. The caller logs and publishes it. If that clear went through and
  * a later step fails, that profile stays at 0 (0xffffffff is not kept)
  * and the requested mask is not written either: the return is -1
  * and claims no more than that. A switch-off that fails does not skip the rest.
  * An invalid UNI or capture returns before any ioctl. Switching off
  * the other UNIs releases the previous profile if lct_uni changed, when
  * lct_setup runs. The requested mask is the last ioctl, and only if
  * everything before it went well.
  * Meters at 0. One queue is enough: the redirection points to it.
  * The redirection table is a single one for the 32 indexes, not per profile.
  * snooping 0: the frame goes only through the exception (it does not follow the
  * data path). snooping 1: the exception and, in addition, a copy through the
  * data path. The firmware publishes a single ex_idx (5 bits) in the header; the
  * driver does not say which one wins if several mask bits match.
  *
  * mgmt (default), mask 0x10010000:
  *   ARP (16), snooping 1. The request is broadcast: the DA is not the local
  *   MAC, so LOCAL_MAC does not see it. The copy reaches the CPU and the
  *   original goes on to the bridge. With snooping 0 ARP would not be bridged.
  *   LOCAL_MAC (28), snooping 0. DA == constants 11/12, the ones gpon-lan
  *   writes with FIO_GPE_SCE_MAC_SET from lct0. It is IP unicast and the
  *   ARP reply to lct0. They must not follow to the PON.
  *   The ETH bit (0) is out: it is all Ethernet, PPPoE included. ETH_BC
  *   is out too: it is all broadcast, PADI included. IPv4 and ICMP too: unicast
  *   to lct0 already enters through LOCAL_MAC and those bits would catch transit.
  * all: mask 0xffffffff and snooping 0 on all 32. Bench use, no OLT.
  * The bit-by-bit table is in DESIGN.md. */
/* Stock 7.5.3 PE v9.90.6.1 uses exception bit 15 for ARP; 4.5.0 uses bit 16. */
#ifndef ONU_GPE_EXCEPTION_OFFSET_ARP_753
#define ONU_GPE_EXCEPTION_OFFSET_ARP_753 15u
#endif

static uint32_t lct_ingress_mask(uint32_t capture)
{
	if (capture == LCT_CAPTURE_ALL)
		return 0xffffffffu;
	return (1u << ONU_GPE_EXCEPTION_OFFSET_ARP_753) |
	       (1u << ONU_GPE_EXCEPTION_OFFSET_ARP) |
	       (1u << ONU_GPE_EXCEPTION_OFFSET_IGMP_MLD) |
	       (1u << ONU_GPE_EXCEPTION_OFFSET_LOCAL_MAC);
}

/* Only ARP and IGMP/MLD are copied (snooped). The rest is diverted to CPU. */
static uint32_t lct_snoop(uint32_t capture, uint32_t index)
{
	if (capture == LCT_CAPTURE_MGMT &&
	    (index == ONU_GPE_EXCEPTION_OFFSET_ARP_753 ||
	     index == ONU_GPE_EXCEPTION_OFFSET_ARP ||
	     index == ONU_GPE_EXCEPTION_OFFSET_IGMP_MLD))
		return 1u;
	return 0u;
}

static int lct_profile_set(void *ctx, uint32_t profile, uint32_t ingress)
{
	struct gpe_exception_profile_cfg prof;

	memset(&prof, 0, sizeof prof);
	prof.exception_profile = profile;
	prof.ingress_exception_mask = ingress;
	prof.egress_exception_mask = 0;
	return XCHG(ctx, FIO_GPE_EXCEPTION_PROFILE_CFG_SET, prof);
}

/* The UNI goes first: it is the one that may hold 0xffffffff. That clear is
  * retried once. If it keeps failing, the profile did not change. The others
  * are tried anyway. PREV_MAY_REMAIN wins over a failure of the others:
  * it is the case where the previous capture may still be there. */
static int lct_clear_own(void *ctx, uint32_t uni)
{
	if (lct_profile_set(ctx, uni, 0) == 0)
		return 0;
	return lct_profile_set(ctx, uni, 0);
}

static int lct_clear_profiles(void *ctx, uint32_t uni)
{
	uint32_t i;
	int own_failed = 0;
	int other_failed = 0;

	if (lct_clear_own(ctx, uni) != 0)
		own_failed = 1;
	for (i = 0; i < ONU_GPE_MAX_UNI; i++) {
		if (i == uni)
			continue;
		if (lct_profile_set(ctx, i, 0) != 0)
			other_failed = 1;
	}
	if (own_failed)
		return LCT_SETUP_PREV_MAY_REMAIN;
	if (other_failed)
		return LCT_SETUP_ERR;
	return 0;
}

static int hw_lct_setup(void *ctx, uint32_t uni, uint32_t capture)
{
	struct gpe_exception_queue_cfg q;
	struct gpe_lan_exception_cfg lan;
	uint32_t i;
	int cleared;

	if (uni >= ONU_GPE_MAX_UNI)
		return LCT_SETUP_ERR;
	if (capture != LCT_CAPTURE_MGMT && capture != LCT_CAPTURE_ALL)
		return LCT_SETUP_ERR;

	cleared = lct_clear_profiles(ctx, uni);
	if (cleared != 0)
		return cleared;

	if (flat_egress(ctx, LCT_LAN_EPN(uni), LCT_LAN_QID(uni), 8) != 0)
		return -1;
	if (flat_egress(ctx, LCT_CPU_SBID, LCT_CPU_QID, 8) != 0)
		return -1;
	if (flat_egress(ctx, ONU_GPE_EPN_VUNI0, HOST_CPU_QID, 8) != 0)
		return -1;

	for (i = 0; i < ONU_GPE_REDIRECTION_TABLE_SIZE; i++) {
		memset(&q, 0, sizeof q);
		q.exception_index = i;
		q.exception_queue = LCT_CPU_QID;
		q.snooping_enable = lct_snoop(capture, i);
		if (XCHG(ctx, FIO_GPE_EXCEPTION_QUEUE_CFG_SET, q) != 0)
			return -1;
	}

	if (lct_lan_valid(ctx, uni) != 0)
		return -1;

	/* PE v9.90.6.1 maps ingress queues to IPN numbers non-trivially (IQT[0] ->
	 * IPN 3, IQT[3] -> IPN 1 measured): validate every LAN port entry and
	 * point all of them at the LCT exception profile. */
	for (i = 0; i < ONU_GPE_MAX_UNI; i++) {
		if (lct_lan_valid(ctx, i) != 0)
			return -1;
		memset(&lan, 0, sizeof lan);
		lan.lan_port_index = i;
		lan.exception_profile = uni;
		lan.uni_except_meter_enable = 0;
		lan.uni_except_meter_id = 0;
		if (XCHG(ctx, FIO_GPE_LAN_EXCEPTION_CFG_SET, lan) != 0)
			return -1;
	}

	return lct_profile_set(ctx, uni, lct_ingress_mask(capture));
}

static int hw_omci_enable(void *ctx)
{
	struct onu_event_mask m;

	memset(&m, 0, sizeof m);
	m.val = 1u << ONU_EVENT_OMCI_RECEIVE;
	return XCHG(ctx, FIO_ONU_EVENT_ENABLE_SET, m);
}

static int hw_serial_set(void *ctx, const uint8_t serial[8])
{
	struct gtc_serial_num s;
	int rc;

	memcpy(s.serial_number, serial, sizeof s.serial_number);
	rc = XCHG(ctx, FIO_GTC_SERIAL_NUMBER_SET, s);
	memset(&s, 0, sizeof s);
	return rc;
}

static int hw_password_set(void *ctx, const uint8_t password[10])
{
	struct gtc_password p;
	int rc;

	memcpy(p.password, password, sizeof p.password);
	rc = XCHG(ctx, FIO_GTC_PASSWORD_SET, p);
	memset(&p, 0, sizeof p);
	return rc;
}

static int hw_cfg_set(void *ctx, const struct init_params *p, const uint8_t password[10])
{
	struct gtc_cfg c;
	int rc;

	memset(&c, 0, sizeof c);
	c.bip_error_interval = p->bip_error_interval;
	c.sf_threshold = p->sf_threshold;
	c.sd_threshold = p->sd_threshold;
	c.onu_response_time = p->onu_response_time;
	c.serial_number_request_threshold = p->sn_request_threshold;
	c.rogue_msg_id = p->rogue_msg_id;
	c.rogue_msg_rpt = p->rogue_msg_rpt;
	c.rogue_msg_enable = p->rogue_msg_enable;
	c.ploam_timeout_1 = p->ploam_timeout_1;
	c.ploam_timeout_2 = p->ploam_timeout_2;
	c.emergency_stop_state = 0;
	memcpy(c.password, password, sizeof c.password);
	rc = XCHG(ctx, FIO_GTC_CFG_SET, c);
	memset(&c, 0, sizeof c);
	return rc;
}

static int hw_line_enable(void *ctx, int on)
{
	struct onu_enable e;

	e.enable = on ? 1u : 0u;
	return XCHG(ctx, FIO_ONU_LINE_ENABLE_SET, e);
}

static int hw_line_get(void *ctx, int *on)
{
	struct onu_enable e;

	memset(&e, 0, sizeof e);
	if (XCHG(ctx, FIO_ONU_LINE_ENABLE_GET, e) != 0)
		return -1;
	*on = e.enable != 0;
	return 0;
}

static int hw_ploam_state(void *ctx, int *state)
{
	struct ploam_state_data_get g;
	int rc;

	memset(&g, 0, sizeof g);
	rc = xchg(FD(ctx), FIO_PLOAM_STATE_GET, &g, sizeof g, 0);
	if (rc != 0)
		return rc;
	*state = (int)g.curr_state;
	return 0;
}

static int hw_onu_id(void *ctx, int *id)
{
	struct gtc_status g;

	memset(&g, 0, sizeof g);
	if (XCHG(ctx, FIO_GTC_STATUS_GET, g) != 0)
		return -1;
	*id = g.onu_id <= 254 ? (int)g.onu_id : -1;
	return 0;
}

int onu_hw_ioctl_open(struct onu_hw *hw, const char *path, char *err, size_t errlen)
{
	struct hw_ctx *c;
	int fd;

	memset(hw, 0, sizeof *hw);
	fd = open(path, O_RDWR | O_CLOEXEC);
	if (fd < 0) {
		snprintf(err, errlen, "could not open %s", path);
		return -1;
	}
	c = calloc(1, sizeof *c);
	if (!c) {
		close(fd);
		snprintf(err, errlen, "out of memory");
		return -1;
	}
	c->fd = fd;
	hw->ctx = c;
	hw->ploam_init = hw_ploam_init;
	hw->gtc_init = hw_gtc_init;
	hw->gpe_init = hw_gpe_init;
	hw->gpe_ll_enable = hw_gpe_ll_enable;
	hw->lct_setup = hw_lct_setup;
	hw->omci_enable = hw_omci_enable;
	hw->serial_set = hw_serial_set;
	hw->password_set = hw_password_set;
	hw->cfg_set = hw_cfg_set;
	hw->line_enable = hw_line_enable;
	hw->line_get = hw_line_get;
	hw->ploam_state = hw_ploam_state;
	hw->onu_id = hw_onu_id;
	return 0;
}

int onu_hw_ioctl_fd(const struct onu_hw *hw)
{
	return hw && hw->ctx ? FD(hw->ctx) : -1;
}

void onu_hw_ioctl_close(struct onu_hw *hw)
{
	if (!hw || !hw->ctx)
		return;
	close(FD(hw->ctx));
	free(hw->ctx);
	memset(hw, 0, sizeof *hw);
}
