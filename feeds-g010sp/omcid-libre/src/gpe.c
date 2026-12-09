/* SPDX-License-Identifier: GPL-2.0-only */
/*
  * Phase 1b-A: ME -> GPE reconciliation engine (see gpe.h and DESIGN.md).
  *
  * Layers, in application order (teardown is the reverse order):
  *   TCONT (flat path + TCONT_SET), GEM, PMAP, TAGF, FID, BP, BRIDGE,
  *   GEMTAB, EXTV, LAN
  * Each layer has a descriptor (derived only from the MIB and the assigned
  * indexes) and a "final" (the exact structure that is written, which may depend
  * on the gpix the driver picked for each GEM). It is only written if the final changed.
  */
#include "gpe.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <time.h>

#include "drv_onu_std_defs.h"
#include "drv_onu_interface.h"
#include "drv_onu_resource.h"

/* ponytail: a single physical UNI. The OLT provisions PPTP 0x0101 (LAN 0 on the
  * stock firmware); in this driver the SGMII is the LAN of lct_uni. -1 = stock mapping. */
static int g_data_lan = -1;

void omci_gpe_set_data_lan(int lan)
{
	g_data_lan = lan;
}

int omci_gpe_data_lan(void)
{
	return g_data_lan;
}

static uint8_t uni_lan(uint16_t tp)
{
	if (g_data_lan >= 0 && (tp & 0xff) == 1)
		return (uint8_t)g_data_lan;
	return (uint8_t)((tp & 0xff) - 1);
}
#include "drv_onu_common_interface.h"
#include "drv_onu_gpe_interface.h"
#include "drv_onu_gpe_tables_interface.h"
#include "drv_onu_lan_interface.h"
#include "drv_onu_error.h"

enum {
	L_TCONT, L_METER, L_GEM, L_PMAP, L_TAGF, L_FID, L_BP, L_BRIDGE, L_GEMTAB, L_EXTV, L_LAN, L_N
};

#define MAXI 256
#define POOLN 256
#define KEY_VOICE 0x10000u
#define HOST_BP 4u
static int g_last_ex_error; /* ponytail: diagnostics, last ex.error != 0 */
static int fd_xchg(void *ctx, unsigned long cmd, void *data, size_t len);
#define HOST_LAN 4u
#define EXC_PROFILE 5u
#define VLAN_BASE 32u
#define VLAN_UNIT 4u
#define RULE_UNIT 2u
#define DS_RULE_BASE 64u
#define NO_BP 127
/*
  * Flat path of a T-CONT (US). EPN = T-CONT index (ANI, < 64).
  * Scheduler = ONU_GPE_SCHEDULER_INDEX_TCONT + index (93..108), below
  * the exception (125) and OMCI (126) ones, above the LCT (64..69).
  * 8 queues per T-CONT, QID = index*8 + leaf: matches ME 277
  * (`me_id & 0x00ff`) of the stock custom.ini and queues 7 and 18
  * of the production dump. The 0..127 block stays below the LCT queues
  * (0x80.., 0xa8). TCONT_CREATE does not program the TMU if it is already on
  * (`gpe_scheduler_create` returns OK without writing); the ioctl that does build
  * port, scheduler, queues and enqueue is FLAT_EGRESS_PATH_CREATE.
  */
#define TCONT_QID_PER 8u
#define TCONT_FLAT_MAX 16u
_Static_assert(ONU_GPE_SCHEDULER_INDEX_TCONT == 93, "base T-CONT");
_Static_assert(ONU_GPE_SCHEDULER_INDEX_EXCEPTION == 125, "exception");
_Static_assert(ONU_GPE_SCHEDULER_INDEX_OMCI_US == 126, "OMCI");
_Static_assert(ONU_GPE_OMCI_EGRESS_PORT == 63, "EPN OMCI");
_Static_assert(ONU_GPE_UNI0_EGRESS_PORT_NUMBER == 64, "EPN LAN0");
_Static_assert(ONU_GPE_EPN_VUNI1 == 69, "EPN LCT CPU");
_Static_assert(TCONT_FLAT_MAX * TCONT_QID_PER == 0x80u, "colas T-CONT bajo LCT");
_Static_assert(TCONT_FLAT_MAX - 1u < ONU_GPE_OMCI_EGRESS_PORT, "T-CONT EPN is not OMCI");
_Static_assert(TCONT_FLAT_MAX - 1u < ONU_GPE_UNI0_EGRESS_PORT_NUMBER, "T-CONT EPN is not LAN");
_Static_assert(ONU_GPE_SCHEDULER_INDEX_TCONT + TCONT_FLAT_MAX - 1u <
		       ONU_GPE_SCHEDULER_INDEX_EXCEPTION,
	       "sbid T-CONT bajo 125");
_Static_assert(ONU_GPE_SCHEDULER_INDEX_TCONT + TCONT_FLAT_MAX - 1u <
		       ONU_GPE_SCHEDULER_INDEX_OMCI_US,
	       "sbid T-CONT bajo 126");
_Static_assert(ONU_GPE_SCHEDULER_INDEX_TCONT > ONU_GPE_UNI3_EGRESS_PORT_NUMBER,
	       "sbid T-CONT sobre LCT LAN");
_Static_assert(ONU_GPE_SCHEDULER_INDEX_TCONT > ONU_GPE_EPN_VUNI1,
	       "sbid T-CONT sobre LCT CPU");
_Static_assert(sizeof(struct gpe_flat_egress_path) == 5 * sizeof(uint32_t),
	       "flat path");
_Static_assert(FIO_GPE_FLAT_EGRESS_PATH_CREATE ==
		       _IOW(GPE_MAGIC, 0x56, struct gpe_flat_egress_path),
	       "FIO_GPE_FLAT_EGRESS_PATH_CREATE");
_Static_assert(FIO_GPE_TCONT_GET == _IOWR(GPE_MAGIC, 0x1E, union gpe_tcont_get_u),
	       "FIO_GPE_TCONT_GET");
_Static_assert(OMCI_TCIX == 31, "T-CONT OMCI");

struct item {
	uint8_t layer;
	uint32_t key;
	void *desc;
	size_t dn;
	void *fin;
	size_t fn;
	uint32_t aux; /* GEM: gpix */
};

struct pool {
	uint32_t own[POOLN]; /* clave + 1; 0 libre */
	unsigned n;
};

struct omci_gpe {
	struct gpe_io io;
	struct item *have;
	unsigned nhave;
	unsigned caphave;
	struct pool bp, pm, tf, vl, br, ev, ru_us, ru_ds;
	int voice;
	struct omci_gpe_stats st;
	unsigned max_writes, window_s;
	unsigned win_writes;
	int64_t win_start;
	int64_t (*now)(void *);
	void *now_ctx;
	struct omci_sink *sink;
};

/* ---------- descriptores ---------- */
struct d_pmap {
	uint32_t idx;
	uint16_t port[8]; /* 0xFFFF sin GEM */
	uint8_t unmarked, defpcp;
};
struct d_tagf {
	uint32_t idx, vlan_base;
	uint8_t n, op;
	uint16_t tci[12];
};
struct d_bp {
	uint32_t idx;
	uint8_t kind; /* 1 UNI, 3 mapper, 6 multicast, 4 host */
	uint16_t tp;  /* lan, pmapper index, GEM port, lan */
	uint8_t br;
	int16_t tf; /* -1 sin filtro */
	uint16_t limit;
	uint8_t untagged_drop;
	uint16_t max_frame;
};
struct d_bridge {
	uint32_t idx;
	uint8_t slot[16];
	uint16_t flood;
	uint16_t aging_time;
};
struct d_gtab {
	uint16_t port;
	uint16_t tds_ds;
	uint8_t mc, bp;
	int16_t usq;
	int8_t dsoff;
};
struct f_gtab {
	uint32_t gpix;
	int32_t meter_id;
	struct d_gtab d;
};
struct d_lan {
	uint8_t lan;
	uint8_t en_in, en_out;
	uint8_t idx_in, idx_out;
};
struct d_ev {
	uint8_t lan;
	uint8_t has_ds;
	struct gpe_ext_vlan dir[2]; /* 0 = UNI ingress (upstream), 1 = egress */
};

/* ---------- pools ---------- */
static int pool_find(const struct pool *p, uint32_t key)
{
	unsigned i;

	for (i = 0; i < p->n; i++)
		if (p->own[i] == key + 1)
			return (int)i;
	return -1;
}

static void pool_free_key(struct pool *p, uint32_t key)
{
	unsigned i;

	for (i = 0; i < p->n; i++)
		if (p->own[i] == key + 1)
			p->own[i] = 0;
}

/* Contiguous run of `len` units in [0, n) for `key`; keeps the current one
  * if it has the same length. */
static int pool_get(struct pool *p, uint32_t key, unsigned len)
{
	int at = pool_find(p, key);
	unsigned i, j;

	if (len == 0)
		return -1;
	if (at >= 0) {
		unsigned run = 0;

		while ((unsigned)at + run < p->n && p->own[at + run] == key + 1)
			run++;
		if (run == len)
			return at;
		pool_free_key(p, key);
	}
	for (i = 0; i + len <= p->n; i++) {
		for (j = 0; j < len && p->own[i + j] == 0; j++)
			;
		if (j == len) {
			for (j = 0; j < len; j++)
				p->own[i + j] = key + 1;
			return (int)i;
		}
	}
	return -1;
}

static void pools_init(struct omci_gpe *g)
{
	g->bp.n = 64;
	g->bp.own[HOST_BP] = 0xFFFFFFFFu; /* reservado al host */
	g->pm.n = ONU_GPE_PMAPPER_TABLE_SIZE;
	g->tf.n = 128;
	g->vl.n = (1024 - VLAN_BASE) / VLAN_UNIT;
	g->br.n = ONU_GPE_MAX_BRIDGES;
	g->ev.n = 128;
	g->ru_us.n = DS_RULE_BASE / RULE_UNIT;
	g->ru_ds.n = DS_RULE_BASE / RULE_UNIT;
}

/* ---------- items ---------- */
static void item_free(struct item *it)
{
	free(it->desc);
	free(it->fin);
	memset(it, 0, sizeof *it);
}

static int item_copy(struct item *dst, const struct item *src)
{
	*dst = *src;
	dst->desc = src->dn ? malloc(src->dn) : NULL;
	dst->fin = src->fn ? malloc(src->fn) : NULL;
	if ((src->dn && !dst->desc) || (src->fn && !dst->fin)) {
		free(dst->desc);
		free(dst->fin);
		memset(dst, 0, sizeof *dst);
		return -1;
	}
	if (src->dn)
		memcpy(dst->desc, src->desc, src->dn);
	if (src->fn)
		memcpy(dst->fin, src->fin, src->fn);
	return 0;
}

struct wset {
	struct item it[MAXI];
	unsigned n;
	int rc;
};

static void wset_free(struct wset *w)
{
	unsigned i;

	for (i = 0; i < w->n; i++)
		item_free(&w->it[i]);
	w->n = 0;
}

static int wset_add(struct wset *w, unsigned layer, uint32_t key, const void *desc, size_t dn)
{
	struct item *it;

	if (w->n >= MAXI) {
		w->rc = OMCI_RC_PROCESSING;
		return -1;
	}
	it = &w->it[w->n];
	memset(it, 0, sizeof *it);
	it->layer = (uint8_t)layer;
	it->key = key;
	it->desc = malloc(dn);
	if (!it->desc) {
		w->rc = OMCI_RC_PROCESSING;
		return -1;
	}
	memcpy(it->desc, desc, dn);
	it->dn = dn;
	w->n++;
	return 0;
}

static struct item *have_find(struct omci_gpe *g, unsigned layer, uint32_t key)
{
	unsigned i;

	for (i = 0; i < g->nhave; i++)
		if (g->have[i].layer == layer && g->have[i].key == key)
			return &g->have[i];
	return NULL;
}

static int have_put(struct omci_gpe *g, const struct item *src)
{
	struct item *dst = have_find(g, src->layer, src->key);
	struct item tmp;

	if (item_copy(&tmp, src) != 0)
		return -1;
	if (dst) {
		item_free(dst);
		*dst = tmp;
		return 0;
	}
	if (g->nhave == g->caphave) {
		unsigned nc = g->caphave ? g->caphave * 2 : 32;
		struct item *nh = realloc(g->have, nc * sizeof *nh);

		if (!nh) {
			item_free(&tmp);
			return -1;
		}
		g->have = nh;
		g->caphave = nc;
	}
	g->have[g->nhave++] = tmp;
	return 0;
}

static void have_del(struct omci_gpe *g, unsigned layer, uint32_t key)
{
	unsigned i;

	for (i = 0; i < g->nhave; i++) {
		if (g->have[i].layer == layer && g->have[i].key == key) {
			item_free(&g->have[i]);
			memmove(&g->have[i], &g->have[i + 1], (g->nhave - i - 1) * sizeof g->have[0]);
			g->nhave--;
			return;
		}
	}
}

/* ---------- ioctl ---------- */
static int is_write_cmd(unsigned long c)
{
	return c == FIO_GPE_TCONT_SET || c == FIO_GPE_TCONT_DELETE ||
	       c == FIO_GPE_FLAT_EGRESS_PATH_CREATE || c == FIO_GPE_GEM_PORT_ADD ||
	       c == FIO_GPE_GEM_PORT_SET || c == FIO_GPE_GEM_PORT_DELETE ||
	       c == FIO_GPE_TABLE_ENTRY_SET || c == FIO_GPE_TABLE_ENTRY_DELETE ||
	       c == FIO_GPE_BRIDGE_PORT_CFG_SET || c == FIO_GPE_TAGGING_FILTER_SET ||
	       c == FIO_GPE_EXT_VLAN_SET || c == FIO_GPE_VLAN_FID_ADD ||
	       c == FIO_GPE_VLAN_FID_DELETE || c == FIO_GPE_ANI_EXCEPTION_CFG_SET ||
	       c == FIO_GPE_METER_CREATE || c == FIO_GPE_METER_CFG_SET ||
	       c == FIO_GPE_METER_DELETE;
}

static int64_t mono_ms_(void *ctx)
{
	struct timespec ts;

	(void)ctx;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static void gpe_log(struct omci_gpe *g, const char *msg)
{
	if (g->sink && g->sink->record)
		g->sink->record(g->sink->ctx, msg);
}

/* Counts a write in the window. 0 = allowed, -1 = throttled until window elapses. */
static int write_budget(struct omci_gpe *g)
{
	int64_t now;
	char msg[160];

	if (!g->max_writes) {
		g->st.degraded = 0;
		return 0;
	}
	now = (g->now ? g->now : mono_ms_)(g->now_ctx);
	if (g->win_writes == 0 || now - g->win_start >= (int64_t)g->window_s * 1000) {
		g->win_start = now;
		g->win_writes = 0;
		g->st.degraded = 0;
	}
	if (g->st.degraded)
		return -1;
	if (g->win_writes >= g->max_writes) {
		g->st.degraded = 1;
		snprintf(msg, sizeof msg,
			 "gpe: DEGRADED (throttled): more than %u writes in %u s; pausing until window resets",
			 g->max_writes, g->window_s);
		gpe_log(g, msg);
		return -1;
	}
	g->win_writes++;
	return 0;
}

static int io(struct omci_gpe *g, unsigned long cmd, void *data, size_t len)
{
	if (is_write_cmd(cmd)) {
		if (write_budget(g) != 0) {
			g->st.blocked++;
			return -1;
		}
		g->st.writes++;
	}
	g->st.ioctls++;
	return g->io.xchg(g->io.ctx, cmd, data, len);
}

#define IO(g, cmd, obj) io((g), (cmd), &(obj), sizeof(obj))

static int tbl_instance(uint32_t id)
{
	return GPE_IS_PE_TABLE(id) ? ONU_GPE_ALL_PE_MASK : 0;
}

static int tbl_get(struct omci_gpe *g, uint32_t id, uint32_t idx, struct gpe_table_entry *out)
{
	union gpe_table_entry_u u;

	memset(&u, 0, sizeof u);
	u.in.id = id;
	u.in.instance = GPE_IS_PE_TABLE(id) ? 1u : 0u;
	u.in.index = idx;
	if (IO(g, FIO_GPE_TABLE_ENTRY_GET, u) != 0)
		return -1;
	*out = u.out;
	return 0;
}

static int tbl_set(struct omci_gpe *g, struct gpe_table_entry *e, uint32_t id, uint32_t idx)
{
	e->id = id;
	e->instance = (uint32_t)tbl_instance(id);
	e->index = idx;
	return IO(g, FIO_GPE_TABLE_ENTRY_SET, *e);
}

static int tbl_del(struct omci_gpe *g, uint32_t id, uint32_t idx)
{
	struct gpe_table_entry e;

	memset(&e, 0, sizeof e);
	e.id = id;
	e.instance = (uint32_t)tbl_instance(id);
	e.index = idx;
	return IO(g, FIO_GPE_TABLE_ENTRY_DELETE, e);
}

/* ---------- lectura del MIB ---------- */
static int a_u(const struct omci_mib *m, uint16_t c, uint16_t me, unsigned idx, unsigned *v)
{
	size_t len = 0;
	const uint8_t *p = omci_mib_scalar(m, c, me, idx, &len);

	if (!p || len == 0 || len > 4)
		return 0;
	*v = 0;
	while (len--)
		*v = (*v << 8) | *p++;
	return 1;
}

#define NGEM 64
#define NMETER 32
#define NMAP 16
#define NBP 64
#define NBR 8
#define NTF 32
#define NEV 8

struct m_gem {
	uint16_t me, port, tm, dsq, tds_ds;
	uint8_t dir;
};
struct m_meter {
	uint16_t me;
	struct gpe_meter_cfg cfg;
};
struct m_iw {
	uint16_t me, ctp, svc;
	uint8_t opt;
};
struct m_mc_iw {
	uint16_t me, ctp;
};
struct m_map {
	uint16_t me, ptr[8];
	uint8_t unmarked, defpcp, ok;
	uint32_t idx;
};
struct m_bp {
	uint16_t me, br, tp;
	uint8_t type, ok, untagged_drop;
	uint32_t idx, key;
	uint8_t lan;
	int16_t tf;
	int8_t pmi;     /* mapper -> index in maps[] */
	uint16_t port;  /* multicast: puerto GEM */
	uint16_t limit;
	uint16_t max_frame;
};
struct m_tf {
	uint16_t me;
	uint8_t op, n, untagged_drop;
	uint16_t tci[12];
	uint8_t ok;
	uint32_t idx;
};

struct model {
	struct m_gem gem[NGEM];
	unsigned ngem;
	struct m_meter meter[NMETER];
	unsigned nmeter;
	struct m_iw iw[NGEM];
	unsigned niw;
	struct m_mc_iw mc_iw[NGEM];
	unsigned nmc_iw;
	struct m_map map[NMAP];
	unsigned nmap;
	struct m_bp bp[NBP];
	unsigned nbp;
	uint16_t br[NBR];
	uint32_t bridx[NBR];
	uint16_t br_age[NBR];
	unsigned nbr;
	struct m_tf tf[NTF];
	unsigned ntf;
};

static int find_gem(const struct model *md, uint16_t me)
{
	unsigned i;

	for (i = 0; i < md->ngem; i++)
		if (md->gem[i].me == me)
			return (int)i;
	return -1;
}

static int find_iw(const struct model *md, uint16_t me)
{
	unsigned i;

	for (i = 0; i < md->niw; i++)
		if (md->iw[i].me == me)
			return (int)i;
	return -1;
}

static int find_mc_iw(const struct model *md, uint16_t me)
{
	unsigned i;

	for (i = 0; i < md->nmc_iw; i++)
		if (md->mc_iw[i].me == me)
			return (int)i;
	return -1;
}

static int find_map(const struct model *md, uint16_t me)
{
	unsigned i;

	for (i = 0; i < md->nmap; i++)
		if (md->map[i].me == me)
			return (int)i;
	return -1;
}

static int find_br(const struct model *md, uint16_t me)
{
	unsigned i;

	for (i = 0; i < md->nbr; i++)
		if (md->br[i] == me)
			return (int)i;
	return -1;
}

/* GEM of an IW TP (by the IW's ME id). */
static int iw_gem(const struct model *md, uint16_t iw_me)
{
	int i = find_iw(md, iw_me);

	return i < 0 ? -1 : find_gem(md, md->iw[i].ctp);
}

static int scan_mib(const struct omci_mib *m, struct model *md, struct wset *w)
{
	size_t n = omci_mib_len(m);
	size_t i;

	memset(md, 0, sizeof *md);
	for (i = 0; i < n; i++) {
		uint16_t c, me;
		unsigned v, k;

		if (!omci_mib_at(m, i, &c, &me))
			continue;
		switch (c) {
		case 268: {
			struct m_gem *e;

			if (md->ngem >= NGEM)
				return w->rc = OMCI_RC_PROCESSING;
			e = &md->gem[md->ngem];
			memset(e, 0, sizeof *e);
			e->me = me;
			e->tds_ds = 0xFFFFu;
			if (!a_u(m, c, me, 0, &v) || v >= ONU_GPE_MAX_GEM_PORT_ID)
				return w->rc = OMCI_RC_PARAMETER;
			e->port = (uint16_t)v;
			if (!a_u(m, c, me, 2, &v) || v < 1 || v > 3)
				return w->rc = OMCI_RC_PARAMETER;
			e->dir = (uint8_t)v;
			if (a_u(m, c, me, 3, &v))
				e->tm = (uint16_t)v;
			if (a_u(m, c, me, 6, &v))
				e->dsq = (uint16_t)v;
			if (a_u(m, c, me, 8, &v) && v != 0)
				e->tds_ds = (uint16_t)v;
			for (k = 0; k < md->ngem; k++)
				if (md->gem[k].port == e->port)
					return w->rc = OMCI_RC_PARAMETER;
			md->ngem++;
			break;
		}
		case 280: {
			struct m_meter *mt;
			uint32_t cir = ONU_GPE_METER_CIR_MIN, pir = ONU_GPE_METER_CIR_MIN;
			uint32_t cbs = ONU_GPE_METER_CBS_DEF, pbs = ONU_GPE_METER_PBS_DEF;
			unsigned col = 0, mtype = 0;

			if (md->nmeter >= NMETER)
				return w->rc = OMCI_RC_PROCESSING;
			mt = &md->meter[md->nmeter++];
			memset(mt, 0, sizeof *mt);
			mt->me = me;
			if (a_u(m, c, me, 0, &v))
				cir = v;
			if (a_u(m, c, me, 1, &v))
				pir = v;
			if (a_u(m, c, me, 2, &v))
				cbs = v;
			if (a_u(m, c, me, 3, &v))
				pbs = v;
			(void)a_u(m, c, me, 4, &col);
			(void)a_u(m, c, me, 7, &mtype);
			if (cir < ONU_GPE_METER_CIR_MIN)
				cir = ONU_GPE_METER_CIR_MIN;
			if (cir > ONU_GPE_METER_CIR_MAX)
				cir = ONU_GPE_METER_CIR_MAX;
			if (pir < cir)
				pir = cir;
			if (pir > ONU_GPE_METER_PIR_MAX)
				pir = ONU_GPE_METER_PIR_MAX;
			if (cbs == 0 || cbs > ONU_GPE_METER_CBS_MAX)
				cbs = ONU_GPE_METER_CBS_DEF;
			if (pbs < cbs)
				pbs = cbs;
			if (pbs > ONU_GPE_METER_PBS_MAX)
				pbs = ONU_GPE_METER_PBS_MAX;
			mt->cfg.cir = cir;
			mt->cfg.pir = pir;
			mt->cfg.cbs = cbs;
			mt->cfg.pbs = pbs;
			mt->cfg.color_aware = (col == 1) ? 1u : 0u;
			mt->cfg.mode = (mtype == 2) ? GPE_METER_RFC2698 : GPE_METER_RFC4115;
			break;
		}
		case 266: {
			struct m_iw *e;

			if (md->niw >= NGEM)
				return w->rc = OMCI_RC_PROCESSING;
			e = &md->iw[md->niw++];
			e->me = me;
			if (!a_u(m, c, me, 0, &v))
				return w->rc = OMCI_RC_PARAMETER;
			e->ctp = (uint16_t)v;
			if (!a_u(m, c, me, 1, &v) || (v != 1 && v != 5 && v != 6))
				return w->rc = OMCI_RC_PARAMETER;
			e->opt = (uint8_t)v;
			if (!a_u(m, c, me, 2, &v))
				return w->rc = OMCI_RC_PARAMETER;
			e->svc = (uint16_t)v;
			break;
		}
		case 281: {
			struct m_mc_iw *e;

			if (md->nmc_iw >= NGEM)
				return w->rc = OMCI_RC_PROCESSING;
			e = &md->mc_iw[md->nmc_iw++];
			e->me = me;
			if (!a_u(m, c, me, 0, &v))
				return w->rc = OMCI_RC_PARAMETER;
			e->ctp = (uint16_t)v;
			break;
		}
		case 130: {
			struct m_map *e;

			if (md->nmap >= NMAP)
				return w->rc = OMCI_RC_PROCESSING;
			e = &md->map[md->nmap++];
			memset(e, 0, sizeof *e);
			e->me = me;
			for (k = 0; k < 8; k++)
				e->ptr[k] = a_u(m, c, me, 1 + k, &v) ? (uint16_t)v : 0xFFFF;
			e->unmarked = (uint8_t)(a_u(m, c, me, 9, &v) ? (v & 1) : 0);
			e->defpcp = (uint8_t)(a_u(m, c, me, 11, &v) ? (v & 7) : 0);
			break;
		}
		case 45:
			if (md->nbr >= NBR)
				return w->rc = OMCI_RC_PROCESSING;
			md->br_age[md->nbr] = (uint16_t)((a_u(m, c, me, 9, &v) && v > 0 && v <= 0xffffu) ? v : 300u);
			md->br[md->nbr++] = me;
			break;
		case 47: {
			struct m_bp *e;

			if (md->nbp >= NBP)
				return w->rc = OMCI_RC_PROCESSING;
			e = &md->bp[md->nbp++];
			memset(e, 0, sizeof *e);
			e->me = me;
			e->tf = -1;
			e->pmi = -1;
			if (!a_u(m, c, me, 0, &v))
				return w->rc = OMCI_RC_PARAMETER;
			e->br = (uint16_t)v;
			if (!a_u(m, c, me, 2, &v) ||
			    (v != 1 && v != 3 && v != 4 && v != 5 && v != 6 && v != 11))
				return w->rc = OMCI_RC_PARAMETER;
			e->type = (uint8_t)v;
			if (!a_u(m, c, me, 3, &v))
				return w->rc = OMCI_RC_PARAMETER;
			e->tp = (uint16_t)v;
			e->limit = (uint16_t)((a_u(m, c, me, 12, &v) && v) ? v : 1023);
			if ((e->type == 1 || e->type == 11) && a_u(m, 11, e->tp, 7, &v) &&
			    v >= 1518u && v <= 2000u)
				e->max_frame = (uint16_t)v;
			break;
		}
		case 84: {
			struct m_tf *e;
			const uint8_t *lst;
			size_t len = 0;

			if (md->ntf >= NTF)
				return w->rc = OMCI_RC_PROCESSING;
			e = &md->tf[md->ntf++];
			memset(e, 0, sizeof *e);
			e->me = me;
			lst = omci_mib_scalar(m, c, me, 0, &len);
			if (!lst || len < 24 || !a_u(m, c, me, 1, &v))
				return w->rc = OMCI_RC_PARAMETER;
			e->op = (uint8_t)v;
			if (!a_u(m, c, me, 2, &v) || v > 12)
				return w->rc = OMCI_RC_PARAMETER;
			e->n = (uint8_t)v;
			for (k = 0; k < e->n; k++)
				e->tci[k] = omci_be16(lst + 2 * k);
			switch (e->op) {
			case 0x00: case 0x03:
			case 0x04: case 0x05: case 0x06:
			case 0x0C:
			case 0x10: case 0x11: case 0x12:
			case 0x14: case 0x15:
			case 0x18: case 0x19: case 0x1A:
				break;
			default:
				return w->rc = OMCI_RC_PARAMETER;
			}
			e->untagged_drop = (e->op == 0x10 || e->op == 0x11 || e->op == 0x12 ||
					    e->op == 0x14 || e->op == 0x18 || e->op == 0x19 ||
					    e->op == 0x1A);
			break;
		}
		default:
			break;
		}
	}
	return 0;
}

/* ---------- Extended VLAN rule translation (ME 171) ---------- */
struct xr {
	struct gpe_vlan_rule_table r;
	struct gpe_vlan_treatment_table t;
	int c;       /* frame tags: 0, 1, 2 */
	int def;
	int rem;
	int sent;    /* etiquetas que agrega */
	int discard;
	int vid_out; /* explicit VID of the added tag (tagb), -1 */
	int pcp_out; /* explicit PCP, -1 */
	int vid_in;  /* explicit VID of the rule (filter), -1 */
};

static int filt_fill(uint32_t pri, uint32_t vid, uint32_t tp, int inner, struct gpe_vlan_rule_table *r)
{
	int pe = pri <= 7, ve = vid < 4096;

	if (!(pri <= 8 || pri == 14 || pri == 15) || vid > 4096)
		return -1;
	if (tp != 0 && tp != 4 && tp != 5 && tp != 6 && tp != 7)
		return -1;
	if (!inner) {
		r->outer_priority_enable = pe;
		r->outer_priority_filter = pe ? pri : 0;
		r->outer_vid_enable = ve;
		r->outer_vid_filter = ve ? vid : 0;
		if (tp == 4) {
			r->outer_reg_tpid_enable = 1;
		} else if (tp >= 5) {
			r->outer_input_tpid_enable = 1;
			if (tp == 6 || tp == 7) {
				r->outer_de_enable = 1;
				r->outer_de_filter = (tp == 7);
			}
		}
	} else {
		r->inner_priority_enable = pe;
		r->inner_priority_filter = pe ? pri : 0;
		r->inner_vid_enable = ve;
		r->inner_vid_filter = ve ? vid : 0;
		if (tp == 4) {
			r->inner_reg_tpid_enable = 1;
		} else if (tp >= 5) {
			r->inner_input_tpid_enable = 1;
			if (tp == 6 || tp == 7) {
				r->inner_de_enable = 1;
				r->inner_de_filter = (tp == 7);
			}
		}
	}
	return 0;
}

/* New tag. `shift`: the frame has a single tag (in the GPE it is the
  * "outer" one), so references to OMCI's inner one go to the outer one.
  * zero: the frame has no tags to copy. Returns 0 ok, -1 invalid. */
static int treat_tag(uint32_t pri, uint32_t vid, uint32_t tp, int c, uint32_t *o_pri,
		     uint32_t *o_vid, uint32_t *o_tp)
{
	if (pri > 10) { /* not added */
		*o_pri = 15;
		*o_vid = 0;
		*o_tp = 0;
		return 0;
	}
	if (vid == 4095 || vid > 4097 || tp == 5)
		return -1;
	*o_pri = pri;
	*o_vid = vid;
	*o_tp = tp;
	if (c == 0) {
		if (tp == 0 || tp == 1)
			*o_tp = 4;
		if (pri == 8 || pri == 9 || vid >= 4096)
			return -1;
	} else if (c == 1) {
		if (pri == 9 || vid == 4097 || tp == 1)
			return -1;
		if (pri == 8)
			*o_pri = 9;
		if (vid == 4096)
			*o_vid = 4097;
		if (tp == 0)
			*o_tp = 1;
		else if (tp == 2)
			*o_tp = 3;
	}
	return 0;
}

static int xlate_rule(const uint8_t *row, struct xr *x)
{
	uint32_t fo = omci_be32(row), fi = omci_be32(row + 4);
	uint32_t to = omci_be32(row + 8), ti = omci_be32(row + 12);
	uint32_t opri = fo >> 28, ovid = (fo >> 15) & 0x1fff, otp = (fo >> 12) & 7;
	uint32_t ipri = fi >> 28, ivid = (fi >> 15) & 0x1fff, itp = (fi >> 12) & 7, iet = fi & 0xf;
	uint32_t rem = to >> 30;
	uint32_t tapri = (to >> 16) & 0xf, tavid = (to >> 3) & 0x1fff, tatp = to & 7;
	uint32_t tbpri = (ti >> 16) & 0xf, tbvid = (ti >> 3) & 0x1fff, tbtp = ti & 7;
	uint32_t p, v, t;

	memset(x, 0, sizeof *x);
	x->vid_out = x->pcp_out = x->vid_in = -1;
	if (opri != 15)
		x->c = 2;
	else
		x->c = ipri == 15 ? 0 : 1;
	if (iet > 5)
		return -1;
	if (x->c == 0) {
		x->r.zero_enable = 1;
		x->def = (iet == 0); /* default only when not ethertype-specific */
	} else if (x->c == 1) {
		x->r.one_enable = 1;
		if (filt_fill(ipri, ivid, itp, 0, &x->r) != 0)
			return -1;
		x->def = ipri == 14;
		if (ipri <= 7 || ivid < 4096)
			x->def = 0;
		if (ivid < 4096)
			x->vid_in = (int)ivid;
	} else {
		x->r.two_enable = 1;
		if (filt_fill(opri, ovid, otp, 0, &x->r) != 0 || filt_fill(ipri, ivid, itp, 1, &x->r) != 0)
			return -1;
		x->def = opri == 14;
		if (ovid < 4096)
			x->vid_in = (int)ovid;
	}
	x->r.def = x->def;
	switch (iet) {
	case 1: x->r.ethertype_filter1_enable = 1; break;
	case 2: x->r.ethertype_filter2_enable = 1; break;
	case 3: x->r.ethertype_filter3_enable = 1; break;
	case 4: x->r.ethertype_filter4_enable = 1; break;
	case 5: x->r.ethertype_filter5_enable = 1; break;
	default: break;
	}
	x->rem = (int)rem;
	if (rem == 3) {
		x->discard = 1;
		x->t.discard_enable = 1;
		x->t.inner_not_generate = 1;
		x->t.outer_not_generate = 1;
		x->t.taga_tpid_treatment = 4;
		x->t.taga_treatment = 15;
		x->t.tagb_tpid_treatment = 4;
		x->t.tagb_treatment = 15;
		return 0;
	}
	if ((int)rem > x->c)
		return -1;
	if (treat_tag(tapri, tavid, tatp, x->c, &p, &v, &t) != 0)
		return -1;
	x->t.taga_treatment = p;
	x->t.taga_vid_treatment = v;
	x->t.taga_tpid_treatment = t;
	if (p <= 10) {
		x->sent++;
		if (v < 4095)
			x->vid_out = (int)v;
		if (p <= 7)
			x->pcp_out = (int)p;
	}
	if (treat_tag(tbpri, tbvid, tbtp, x->c, &p, &v, &t) != 0)
		return -1;
	x->t.tagb_treatment = p;
	x->t.tagb_vid_treatment = v;
	x->t.tagb_tpid_treatment = t;
	if (p <= 10) {
		x->sent++;
		if (v < 4095)
			x->vid_out = (int)v;
		if (p <= 7)
			x->pcp_out = (int)p;
	}
	x->t.inner_not_generate = x->c <= 1 || rem >= 2;
	x->t.outer_not_generate = x->c == 0 || rem >= 1;
	return 0;
}

/* Inverse rule (downstream, mode 0/2/3/4). 1 = generated, 0 = not applicable, -1 = unsupported. */
static int xlate_inverse(const struct xr *u, struct xr *d)
{
	memset(d, 0, sizeof *d);
	d->vid_out = d->pcp_out = d->vid_in = -1;
	if (u->discard)
		return 0;
	if (u->c == 0 && u->rem == 0 && u->sent == 1 && u->vid_out >= 0) {
		d->c = 1;
		d->r.one_enable = 1;
		d->r.outer_vid_enable = 1;
		d->r.outer_vid_filter = (uint32_t)u->vid_out;
		if (u->pcp_out >= 0) {
			d->r.outer_priority_enable = 1;
			d->r.outer_priority_filter = (uint32_t)u->pcp_out;
		}
		d->t.taga_treatment = d->t.tagb_treatment = 15;
		d->t.inner_not_generate = d->t.outer_not_generate = 1;
		return 1;
	}
	if (u->c == 0 && u->rem == 0 && u->sent == 2 && u->t.taga_vid_treatment < 4095 &&
	    u->t.tagb_vid_treatment < 4095 && u->t.taga_treatment <= 7 && u->t.tagb_treatment <= 7) {
		d->c = 2;
		d->r.two_enable = 1;
		d->r.outer_vid_enable = 1;
		d->r.outer_vid_filter = u->t.taga_vid_treatment;
		d->r.inner_vid_enable = 1;
		d->r.inner_vid_filter = u->t.tagb_vid_treatment;
		d->t.taga_treatment = d->t.tagb_treatment = 15;
		d->t.inner_not_generate = d->t.outer_not_generate = 1;
		return 1;
	}
	if (u->c == 1 && u->rem == 0 && u->sent == 1 && u->vid_out >= 0) {
		/* Q-in-Q push on single-tagged -> pop outer tag on double-tagged DS */
		d->c = 2;
		d->r.two_enable = 1;
		d->r.outer_vid_enable = 1;
		d->r.outer_vid_filter = (uint32_t)u->vid_out;
		if (u->vid_in >= 0) {
			d->r.inner_vid_enable = 1;
			d->r.inner_vid_filter = (uint32_t)u->vid_in;
		}
		d->t.taga_treatment = 15;
		d->t.tagb_treatment = 8;
		d->t.tagb_vid_treatment = 4096;
		d->t.tagb_tpid_treatment = 0;
		d->t.outer_not_generate = 1;
		d->t.inner_not_generate = 0;
		return 1;
	}
	if (u->c == 1 && u->rem == 1 && u->sent == 1 && u->vid_in >= 0 && u->vid_out >= 0 &&
	    u->t.taga_treatment > 10) {
		d->c = 1;
		d->r.one_enable = 1;
		d->r.outer_vid_enable = 1;
		d->r.outer_vid_filter = (uint32_t)u->vid_out;
		d->t.taga_treatment = 15;
		d->t.tagb_treatment = 9;
		d->t.tagb_vid_treatment = (uint32_t)u->vid_in;
		d->t.tagb_tpid_treatment = 1;
		d->t.inner_not_generate = d->t.outer_not_generate = 1;
		return 1;
	}
	if (u->c == 1 && u->rem == 1 && u->sent == 0 && u->vid_in >= 0) {
		/* Strip single tag US -> re-insert tag on untagged DS */
		d->c = 0;
		d->r.zero_enable = 1;
		d->t.taga_treatment = 15;
		d->t.tagb_treatment = 0;
		d->t.tagb_vid_treatment = (uint32_t)u->vid_in;
		d->t.tagb_tpid_treatment = 4;
		d->t.inner_not_generate = d->t.outer_not_generate = 1;
		return 1;
	}
	if ((u->rem == 0 && u->sent == 0) || (u->c == 2 && u->sent == 0))
		return 0; /* pass-through or pop-only */
	return -1;
}

static int ev_build(const struct omci_mib *m, uint16_t me, struct d_ev *ev, unsigned nrules[2],
		    uint16_t *tpid_in, uint16_t *tpid_out)
{
	uint8_t rows[32 * 16];
	struct xr us[32], ds[40];
	unsigned nu = 0, nd = 0, i, mode = 0, v;
	int total = omci_mib_table(m, 171, me, 5, rows, sizeof rows);

	if (total < 0 || total % 16)
		return -1;
	nu = (unsigned)total / 16;
	if (nu == 0 || nu > 32)
		return nu == 0 ? 1 : -1;
	for (i = 0; i < nu; i++)
		if (xlate_rule(rows + 16 * i, &us[i]) != 0)
			return -1;
	*tpid_in = a_u(m, 171, me, 2, &v) ? (uint16_t)v : 0x8100;
	*tpid_out = a_u(m, 171, me, 3, &v) ? (uint16_t)v : 0x8100;
	if (a_u(m, 171, me, 4, &v))
		mode = v;
	memset(ev, 0, sizeof *ev);
	for (i = 0; i < nu; i++) {
		ev->dir[0].vlan_rule_tbl[i] = us[i].r;
		ev->dir[0].vlan_treatment_tbl[i] = us[i].t;
	}
	nrules[0] = nu;
	nrules[1] = 0;
	if (mode == 0 || mode == 2 || mode == 3 || mode == 4) {
		for (i = 0; i < nu; i++) { /* inverses first, in the OLT's order */
			int rc = xlate_inverse(&us[i], &ds[nd]);

			if (rc < 0)
				return -1;
			if (rc > 0 && nd + 1 < 40)
				nd++;
		}
		if (mode != 2) {
			for (i = 0; i < nu; i++) { /* free pass-through rules */
				if (!us[i].discard && us[i].rem == 0 && us[i].sent == 0 && nd < 32)
					ds[nd++] = us[i];
			}
		}
		if (nd > 32)
			return -1;
		for (i = 0; i < nd; i++) {
			ev->dir[1].vlan_rule_tbl[i] = ds[i].r;
			ev->dir[1].vlan_treatment_tbl[i] = ds[i].t;
		}
		nrules[1] = nd;
		ev->has_ds = nd > 0;
	} else if (mode != 1) {
		return -1;
	}
	return 0;
}

/* ---------- building the desired state ---------- */
static int build_want(struct omci_gpe *g, const struct omci_mib *m, struct wset *w)
{
	struct model md;
	unsigned i, j, k;
	unsigned v;
	int voice_ok = 0, voice_bi = -1;

	if (scan_mib(m, &md, w) != 0)
		return w->rc;

	/* T-CONT: one ioctl per assigned alloc-id */
	for (i = 0; i < omci_mib_len(m); i++) {
		uint16_t c, me;
		struct gpe_tcont t;

		if (!omci_mib_at(m, i, &c, &me) || c != 262)
			continue;
		if (!a_u(m, c, me, 0, &v))
			return w->rc = OMCI_RC_PARAMETER;
		if (v == 0x00FF || v == 0xFFFF)
			continue; /* sin asignar */
		if (v >= ONU_GPE_MAX_ALLOCATION_ID || (me & 0x7fff) >= TCONT_FLAT_MAX)
			return w->rc = OMCI_RC_PARAMETER;
		memset(&t, 0, sizeof t);
		t.tcont_idx = me & 0x7fffu;
		t.alloc_id = v;
		t.reg_egress_port = t.tcont_idx; /* ANI EPN = index; TCONT_SET does not accept > 63 */
		t.pre_egress_port = 127;
		if (wset_add(w, L_TCONT, t.tcont_idx, &t, sizeof t))
			return w->rc;
	}

	/* Dual token bucket meters (ME 280 Traffic Descriptor) */
	for (i = 0; i < md.nmeter; i++) {
		if (wset_add(w, L_METER, md.meter[i].me, &md.meter[i].cfg, sizeof md.meter[i].cfg))
			return w->rc;
	}

	/* GEM ports */
	for (i = 0; i < md.ngem; i++) {
		struct gpe_gem_port p;

		memset(&p, 0, sizeof p);
		p.gem_port_id = md.gem[i].port;
		p.gem_port_is_mc = md.gem[i].dir == 2; /* downstream only = multicast */
		p.data_direction = (enum gpe_direction)md.gem[i].dir;
		p.gem_port_enable = 1;
		if (wset_add(w, L_GEM, p.gem_port_id, &p, sizeof p))
			return w->rc;
	}

	/* pmapper: only when all its pointers resolve to a present GEM */
	for (i = 0; i < md.nmap; i++) {
		struct m_map *mp = &md.map[i];
		struct d_pmap d;

		mp->ok = 1;
		memset(&d, 0, sizeof d);
		for (k = 0; k < 8; k++) {
			d.port[k] = 0xFFFF;
			if (mp->ptr[k] == 0xFFFF)
				continue;
			j = (unsigned)iw_gem(&md, mp->ptr[k]);
			if ((int)j < 0) {
				mp->ok = 0;
				break;
			}
			d.port[k] = md.gem[j].port;
		}
		if (!mp->ok)
			continue;
		{
			int at = pool_get(&g->pm, mp->me, 1);

			if (at < 0)
				return w->rc = OMCI_RC_PROCESSING;
			mp->idx = (uint32_t)at;
		}
		d.idx = mp->idx;
		d.unmarked = mp->unmarked;
		d.defpcp = mp->defpcp;
		if (wset_add(w, L_PMAP, mp->me, &d, sizeof d))
			return w->rc;
	}

	/* ME 84 programs the filter and FID; the ME 47 BP references it once it exists. */
	for (i = 0; i < md.ntf; i++) {
		struct m_tf *tf = &md.tf[i];
		struct d_tagf d;
		int at, vb = 0;
		int need_vl = !(tf->op == 0x0C || tf->op == 0x14 || tf->op == 0x15) && tf->n > 0;

		tf->ok = 0;
		if (tf->op == 0x00 || tf->op == 0x03 || (!need_vl && tf->n == 0 &&
		    tf->op != 0x0C && tf->op != 0x14 && tf->op != 0x15))
			continue;
		at = pool_get(&g->tf, tf->me, 1);
		if (need_vl)
			vb = pool_get(&g->vl, tf->me, (tf->n + VLAN_UNIT - 1) / VLAN_UNIT);
		if (at < 0 || vb < 0)
			return w->rc = OMCI_RC_PROCESSING;
		tf->idx = (uint32_t)at;
		tf->ok = 1;
		memset(&d, 0, sizeof d);
		d.idx = tf->idx;
		d.vlan_base = need_vl ? (VLAN_BASE + (uint32_t)vb * VLAN_UNIT) : 0;
		d.n = need_vl ? tf->n : 0;
		d.op = tf->op;
		memcpy(d.tci, tf->tci, sizeof d.tci);
		if (wset_add(w, L_TAGF, tf->me, &d, sizeof d))
			return w->rc;
		for (k = 0; k < d.n; k++) { /* one FID per distinct VID */
			uint16_t vid = tf->tci[k] & 0x0fff;
			unsigned q, dup = 0;

			for (q = 0; q < w->n; q++)
				if (w->it[q].layer == L_FID && w->it[q].key == vid)
					dup = 1;
			if (!dup && wset_add(w, L_FID, vid, &vid, sizeof vid))
				return w->rc;
		}
	}

	/* bridges */
	for (i = 0; i < md.nbr; i++) {
		int at = pool_get(&g->br, md.br[i], 1);

		if (at < 0)
			return w->rc = OMCI_RC_PROCESSING;
		md.bridx[i] = (uint32_t)at;
	}

	/* puertos de bridge */
	{
		unsigned n_ani = 0, n_uni = 0, host_seen = 0;

		for (i = 0; i < md.nbp; i++) {
			struct m_bp *bp = &md.bp[i];
			int bi = find_br(&md, bp->br);
			int x;

			bp->ok = 0;
			bp->key = bp->me;
			if (bi < 0)
				continue;
			switch (bp->type) {
			case 3:
				x = find_map(&md, bp->tp);
				if (x < 0 || !md.map[x].ok)
					continue;
				bp->pmi = (int8_t)x;
				break;
			case 1:
			case 11:
				bp->lan = uni_lan(bp->tp);
				if ((bp->tp & 0xff) < 1 || (bp->tp & 0xff) > 4)
					return w->rc = OMCI_RC_PARAMETER;
				if (!omci_mib_contains(m, bp->type == 11 ? 329 : 11, bp->tp))
					continue;
				break;
			case 5:
				x = iw_gem(&md, bp->tp);
				if (x < 0)
					continue;
				bp->port = md.gem[x].port;
				break;
			case 6: {
				int mi = find_mc_iw(&md, bp->tp);

				x = (mi >= 0) ? find_gem(&md, md.mc_iw[mi].ctp) : find_gem(&md, bp->tp);
				if (x < 0)
					continue;
				bp->port = md.gem[x].port;
				break;
			}
			default: /* 4: IP host -> puerto interno del host */
				host_seen = 1;
				break;
			}
			bp->ok = 1;
			if (bp->type == 4)
				bp->idx = HOST_BP;
			else {
				int at = pool_get(&g->bp, bp->key, 1);

				if (at < 0)
					return w->rc = OMCI_RC_PROCESSING;
				bp->idx = (uint32_t)at;
			}
			if (bp->type == 3 || bp->type == 5)
				n_ani++;
			if (bp->type == 1 || bp->type == 11)
				n_uni++;
			for (j = 0; j < md.ntf; j++) {
				if (md.tf[j].me == bp->me) {
					bp->untagged_drop = md.tf[j].untagged_drop;
					if (md.tf[j].ok)
						bp->tf = (int16_t)md.tf[j].idx;
				}
			}
		}
		voice_ok = g->voice && !host_seen && n_ani > 0 && n_uni > 0;
		for (i = 0; i < md.nbp; i++) {
			struct m_bp *bp = &md.bp[i];
			struct d_bp d;

			if (!bp->ok)
				continue;
			memset(&d, 0, sizeof d);
			d.idx = bp->idx;
			d.kind = bp->type;
			d.br = (uint8_t)md.bridx[find_br(&md, bp->br)];
			d.tf = bp->tf;
			d.limit = bp->limit;
			d.untagged_drop = bp->untagged_drop;
			d.max_frame = bp->max_frame;
			d.tp = bp->type == 3 ? (uint16_t)md.map[bp->pmi].idx :
			       (bp->type == 1 || bp->type == 11) ? bp->lan :
			       (bp->type == 5 || bp->type == 6) ? bp->port : HOST_LAN;
			if (wset_add(w, L_BP, bp->key, &d, sizeof d))
				return w->rc;
		}
		if (voice_ok) { /* 47/259: TP type 4, internal, in the first bridge with ports */
			struct d_bp d;
			int first = -1;

			for (i = 0; i < md.nbp && first < 0; i++)
				if (md.bp[i].ok && md.bp[i].type == 3)
					first = find_br(&md, md.bp[i].br);
			voice_bi = first;
			memset(&d, 0, sizeof d);
			d.idx = HOST_BP;
			d.kind = 4;
			d.br = (uint8_t)md.bridx[first];
			d.tf = -1;
			d.tp = HOST_LAN;
			d.limit = 1023;
			if (wset_add(w, L_BP, KEY_VOICE, &d, sizeof d))
				return w->rc;
		}
	}

	/* bridge rows: BP in its slot; the host goes to the first free slot after the mappers */
	for (i = 0; i < md.nbr; i++) {
		struct d_bridge d;
		unsigned nmap = 0, nhost = 0;

		memset(&d, 0, sizeof d);
		memset(d.slot, NO_BP, sizeof d.slot);
		d.idx = md.bridx[i];
		d.flood = 0;
		d.aging_time = md.br_age[i];
		for (j = 0; j < md.nbp; j++) {
			struct m_bp *bp = &md.bp[j];
			unsigned slot;

			if (!bp->ok || bp->br != md.br[i] || bp->type == 6 || bp->type == 4 || bp->type == 5)
				continue;
			if (bp->type == 1 || bp->type == 11)
				slot = bp->lan;
			else {
				slot = 4 + md.map[bp->pmi].idx;
				nmap++;
			}
			if (slot >= 16)
				return w->rc = OMCI_RC_PROCESSING;
			d.slot[slot] = (uint8_t)bp->idx;
			d.flood = (uint16_t)(d.flood | (1u << slot));
		}
		for (j = 0; j < md.nbp; j++) {
			struct m_bp *bp = &md.bp[j];
			unsigned slot = 4;

			if (!bp->ok || bp->br != md.br[i] || bp->type != 5)
				continue;
			while (slot < 16 && d.slot[slot] != NO_BP)
				slot++;
			if (slot >= 16)
				return w->rc = OMCI_RC_PROCESSING;
			d.slot[slot] = (uint8_t)bp->idx;
			d.flood = (uint16_t)(d.flood | (1u << slot));
			nmap++;
		}
		for (j = 0; j < md.nbp; j++)
			if (md.bp[j].ok && md.bp[j].br == md.br[i] && md.bp[j].type == 4)
				nhost = 1;
		if (voice_ok && !nhost && voice_bi == (int)i)
			nhost = 1;
		if (nhost) {
			unsigned slot = 4 + nmap;

			while (slot < 16 && d.slot[slot] != NO_BP)
				slot++;
			if (slot >= 16)
				return w->rc = OMCI_RC_PROCESSING;
			d.slot[slot] = HOST_BP;
			d.flood = (uint16_t)(d.flood | (1u << slot));
		}
		if (wset_add(w, L_BRIDGE, md.br[i], &d, sizeof d))
			return w->rc;
	}

	/* tablas DS/US por GEM */
	for (i = 0; i < md.ngem; i++) {
		struct m_gem *ge = &md.gem[i];
		struct d_gtab d;
		int bpi = -1;

		memset(&d, 0, sizeof d);
		d.port = ge->port;
		d.tds_ds = 0xFFFFu;
		for (k = 0; k < md.nmeter; k++)
			if (md.meter[k].me == ge->tds_ds) {
				d.tds_ds = ge->tds_ds;
				break;
			}
		d.usq = -1;
		d.dsoff = -1;
		if (ge->dir == 2) {
			d.mc = 1;
			for (j = 0; j < md.nbp; j++) {
				if (!md.bp[j].ok || md.bp[j].type != 6)
					continue;
				if (md.bp[j].tp == ge->me) {
					bpi = (int)j;
					break;
				}
				{
					int mi = find_mc_iw(&md, md.bp[j].tp);

					if (mi >= 0 && md.mc_iw[mi].ctp == ge->me) {
						bpi = (int)j;
						break;
					}
				}
			}
		} else {
			for (k = 0; k < md.niw && bpi < 0; k++) {
				if (md.iw[k].ctp != ge->me)
					continue;
				for (j = 0; j < md.nbp; j++) {
					if (!md.bp[j].ok)
						continue;
					if ((md.bp[j].type == 3 && md.bp[j].tp == md.iw[k].svc) ||
					    (md.bp[j].type == 5 && md.bp[j].tp == md.iw[k].me)) {
						bpi = (int)j;
						break;
					}
				}
			}
			if (ge->dir & 1 && omci_mib_contains(m, 277, ge->tm))
				d.usq = (int16_t)(ge->tm & 0x7fff);
			if (ge->dsq && omci_mib_contains(m, 277, ge->dsq))
				d.dsoff = (int8_t)(ge->dsq & 7);
		}
		if (bpi < 0)
			continue;
		d.bp = (uint8_t)md.bp[bpi].idx;
		if (wset_add(w, L_GEMTAB, ge->port, &d, sizeof d))
			return w->rc;
	}

	/* Extended VLAN asociada a una UNI (PPTP assoc=2, VEIP assoc=10, o Bridge Port assoc=0) */
	for (i = 0; i < omci_mib_len(m); i++) {
		uint16_t c, me;
		unsigned assoc, ptr;
		struct d_ev *ev;
		unsigned nr[2];
		uint16_t tin, tout;
		int rc, ui, di, bu, bd;
		struct d_lan dl;
		unsigned d;
		uint8_t lan = 0;
		unsigned q;
		int dup_lan = 0;

		if (!omci_mib_at(m, i, &c, &me) || c != 171)
			continue;
		if (!a_u(m, c, me, 0, &assoc) || !a_u(m, c, me, 6, &ptr))
			return w->rc = OMCI_RC_PARAMETER;
		if (assoc == 2 || assoc == 10) {
			if ((ptr & 0xff) < 1 || (ptr & 0xff) > 4)
				return w->rc = OMCI_RC_PARAMETER;
			if (!omci_mib_contains(m, assoc == 10 ? 329 : 11, (uint16_t)ptr))
				continue;
			lan = uni_lan((uint16_t)ptr);
		} else if (assoc == 0) {
			int found_uni_bp = 0;
			for (j = 0; j < md.nbp; j++) {
				if (md.bp[j].ok && md.bp[j].me == (uint16_t)ptr &&
				    (md.bp[j].type == 1 || md.bp[j].type == 11)) {
					lan = md.bp[j].lan;
					found_uni_bp = 1;
					break;
				}
			}
			if (!found_uni_bp)
				continue; /* ANI BP or pending BP */
		} else {
			return w->rc = OMCI_RC_PARAMETER;
		}
		for (q = 0; q < w->n; q++) {
			if (w->it[q].layer == L_LAN && w->it[q].key == lan) {
				dup_lan = 1;
				break;
			}
		}
		if (dup_lan)
			continue;
		ev = calloc(1, sizeof *ev);
		if (!ev)
			return w->rc = OMCI_RC_PROCESSING;
		rc = ev_build(m, me, ev, nr, &tin, &tout);
		if (rc != 0) {
			free(ev);
			if (rc > 0)
				continue; /* no rules yet */
			return w->rc = OMCI_RC_PARAMETER;
		}
		ev->lan = lan;
		ui = pool_get(&g->ev, (uint32_t)me << 1, 1);
		di = ev->has_ds ? pool_get(&g->ev, ((uint32_t)me << 1) | 1, 1) : -1;
		bu = pool_get(&g->ru_us, me, (nr[0] + RULE_UNIT - 1) / RULE_UNIT);
		bd = ev->has_ds ? pool_get(&g->ru_ds, me, (nr[1] + RULE_UNIT - 1) / RULE_UNIT) : 0;
		if (ev->has_ds == 0)
			pool_free_key(&g->ev, ((uint32_t)me << 1) | 1);
		if (ui < 0 || bu < 0 || bd < 0 || (ev->has_ds && di < 0)) {
			free(ev);
			return w->rc = OMCI_RC_PROCESSING;
		}
		for (d = 0; d < 2; d++) {
			struct gpe_ext_vlan *e = &ev->dir[d];
			int idx = d ? di : ui;
			int base = d ? (int)DS_RULE_BASE + bd * (int)RULE_UNIT : bu * (int)RULE_UNIT;

			if (d && !ev->has_ds)
				break;
			e->index = (uint32_t)idx;
			e->max_vlans = nr[d];
			e->num_valid_rules = (uint16_t)nr[d];
			e->extended_vlan_tbl.valid = 1;
			e->extended_vlan_tbl.input_tpid = tin;
			e->extended_vlan_tbl.output_tpid = tout;
			e->extended_vlan_tbl.vlan_rule_table_pointer = (uint32_t)base;
		}
		memset(&dl, 0, sizeof dl);
		dl.lan = ev->lan;
		dl.en_in = 1;
		dl.idx_in = (uint8_t)ui;
		if (ev->has_ds) {
			dl.en_out = 1;
			dl.idx_out = (uint8_t)di;
		}
		if (wset_add(w, L_EXTV, me, ev, sizeof *ev) || wset_add(w, L_LAN, ev->lan, &dl, sizeof dl)) {
			free(ev);
			return w->rc;
		}
		free(ev);
	}
	return 0;
}

/* ---------- final values (depend on what the driver picked) ---------- */
struct f_pmap {
	uint32_t idx;
	struct gpe_pmapper_table t;
};
struct f_bridge {
	uint32_t idx;
	struct gpe_bridge_table t;
};

static int gpix_of(struct omci_gpe *g, uint16_t port, uint32_t *gpix)
{
	struct item *it = have_find(g, L_GEM, port);

	if (!it)
		return -1;
	*gpix = it->aux;
	return 0;
}

static void set_slot(struct gpe_bridge_table *t, unsigned s, unsigned v)
{
	switch (s) {
#define SL(n) case n: t->egress_bridge_port_index##n = v; break;
	SL(0) SL(1) SL(2) SL(3) SL(4) SL(5) SL(6) SL(7)
	SL(8) SL(9) SL(10) SL(11) SL(12) SL(13) SL(14) SL(15)
#undef SL
	default:
		break;
	}
}

static int finalize(struct omci_gpe *g, const struct item *w, void **fin, size_t *fn)
{
	void *out = NULL;
	size_t n = 0;
	uint32_t gx;

	switch (w->layer) {
	case L_PMAP: {
		const struct d_pmap *d = w->desc;
		struct f_pmap *f = calloc(1, sizeof *f);
		uint32_t p[8];
		unsigned k;

		if (!f)
			return -1;
		for (k = 0; k < 8; k++) {
			if (d->port[k] == 0xFFFF)
				p[k] = 0xFF;
			else if (gpix_of(g, d->port[k], &p[k]) != 0) {
				free(f);
				return -1;
			}
		}
		f->idx = d->idx;
		f->t.valid = 1;
		f->t.unmarked_frame_option = d->unmarked;
		f->t.default_pcp = d->defpcp;
		f->t.itp_id0 = p[0]; f->t.itp_id1 = p[1]; f->t.itp_id2 = p[2]; f->t.itp_id3 = p[3];
		f->t.itp_id4 = p[4]; f->t.itp_id5 = p[5]; f->t.itp_id6 = p[6]; f->t.itp_id7 = p[7];
		out = f;
		n = sizeof *f;
		break;
	}
	case L_TAGF: {
		const struct d_tagf *d = w->desc;
		struct gpe_tagging *t = calloc(1, sizeof *t);
		unsigned k;

		if (!t)
			return -1;
		t->index = d->idx;
		t->tagging_filter_tbl.valid = 1;
		/* PE v9.90.6.1 moves untagged_drop to bridge_port_table. */
		t->tagging_filter_tbl.untagged_drop_enable = 0;
		switch (d->op) {
		case 0x04:
		case 0x10:
			t->tagging_filter_tbl.pass_on_match_enable = 1;
			t->tagging_filter_tbl.tci_mask = 0x0fff;
			break;
		case 0x05:
		case 0x11:
			t->tagging_filter_tbl.pass_on_match_enable = 1;
			t->tagging_filter_tbl.tci_mask = 0xe000;
			break;
		case 0x06:
		case 0x12:
			t->tagging_filter_tbl.pass_on_match_enable = 1;
			t->tagging_filter_tbl.tci_mask = 0xefff;
			break;
		case 0x18:
			t->tagging_filter_tbl.pass_on_match_enable = 0;
			t->tagging_filter_tbl.tci_mask = 0x0fff;
			break;
		case 0x19:
			t->tagging_filter_tbl.pass_on_match_enable = 0;
			t->tagging_filter_tbl.tci_mask = 0xe000;
			break;
		case 0x1A:
			t->tagging_filter_tbl.pass_on_match_enable = 0;
			t->tagging_filter_tbl.tci_mask = 0xefff;
			break;
		case 0x0C:
			t->tagging_filter_tbl.tagged_drop_enable = 1;
			t->tagging_filter_tbl.tci_mask = 0;
			break;
		case 0x14:
		case 0x15:
			t->tagging_filter_tbl.tagged_pass_enable = 1;
			t->tagging_filter_tbl.tci_mask = 0;
			break;
		default:
			t->tagging_filter_tbl.pass_on_match_enable = 1;
			t->tagging_filter_tbl.tci_mask = 0x0fff;
			break;
		}
		t->tagging_filter_tbl.vlan_table_index = d->vlan_base;
		t->num_valid_vlans = d->n;
		for (k = 0; k < d->n; k++)
			t->vlan_tbl[k].tci = d->tci[k];
		out = t;
		n = sizeof *t;
		break;
	}
	case L_FID: {
		struct gpe_vlan_fid_in *f = calloc(1, sizeof *f);

		if (!f)
			return -1;
		f->vlan_1 = *(const uint16_t *)w->desc;
		out = f;
		n = sizeof *f;
		break;
	}
	case L_BP: {
		const struct d_bp *d = w->desc;
		struct gpe_bridge_port *b = calloc(1, sizeof *b);
		struct gpe_bridge_port_table *t;

		if (!b)
			return -1;
		t = &b->gpe_bridge_port_tbl;
		b->index = d->idx;
		t->valid = 1;
		t->bridge_index = d->br;
		t->local_switching_enable = 0;
		if (d->kind == 3) {
			t->tp_type = 2;
			t->tp_pointer = d->tp;
			t->ingress_color_marking = 3;
			t->learning_enable = 1;
		} else if (d->kind == 5) {
			if (gpix_of(g, d->tp, &gx) != 0) {
				free(b);
				return -1;
			}
			t->tp_type = 3;
			t->tp_pointer = gx;
			t->ingress_color_marking = 3;
			t->learning_enable = 1;
		} else if (d->kind == 6) {
			if (gpix_of(g, d->tp, &gx) != 0) {
				free(b);
				return -1;
			}
			t->tp_type = 3;
			t->tp_pointer = gx;
			t->umc_flood_disable = 1;
			t->umc_flood_disable_ipv6 = 1;
		} else {
			t->tp_type = 0;
			t->tp_pointer = d->tp;
			t->ingress_color_marking = 1;
			t->learning_enable = 1;
		}
		t->egress_untagged_drop = d->untagged_drop;
		t->ingress_untagged_drop = d->untagged_drop;
		if (d->tf >= 0) {
			t->tagging_filter_egress = (uint32_t)d->tf;
			t->tagging_filter_ingress = (uint32_t)d->tf;
			t->tagging_filter_egress_enable = 1;
			t->tagging_filter_ingress_enable = 1;
		}
		b->gpe_learning_limitation_tbl.learning_limit = d->limit;
		out = b;
		n = sizeof *b;
		break;
	}
	case L_BRIDGE: {
		const struct d_bridge *d = w->desc;
		struct f_bridge *f = calloc(1, sizeof *f);
		unsigned s;

		if (!f)
			return -1;
		f->idx = d->idx;
		for (s = 0; s < 16; s++)
			set_slot(&f->t, s, d->slot[s]);
		f->t.flooding_bridge_port_enable = d->flood;
		out = f;
		n = sizeof *f;
		break;
	}
	case L_GEMTAB: {
		struct f_gtab *f = calloc(1, sizeof *f);
		struct item *mit;

		if (!f)
			return -1;
		f->d = *(const struct d_gtab *)w->desc;
		f->meter_id = -1;
		if (gpix_of(g, f->d.port, &f->gpix) != 0) {
			free(f);
			return -1;
		}
		if (f->d.tds_ds != 0xFFFFu) {
			mit = have_find(g, L_METER, f->d.tds_ds);
			if (!mit) {
				free(f);
				return -1;
			}
			f->meter_id = (int32_t)mit->aux;
		}
		out = f;
		n = sizeof *f;
		break;
	}
	default: /* TCONT, GEM, EXTV, LAN: the descriptor is what gets written */
		out = malloc(w->dn);
		if (!out)
			return -1;
		memcpy(out, w->desc, w->dn);
		n = w->dn;
		break;
	}
	*fin = out;
	*fn = n;
	return 0;
}

/* Reads a GTC slot. 0 ok, -1 if the ioctl fails (not "empty": the driver
  * answers anyway and sets alloc_id 0xFF when the slot is unused). */
static int tcont_slot(struct omci_gpe *g, uint32_t idx, struct gpe_tcont *out)
{
	union gpe_tcont_get_u u;

	memset(&u, 0, sizeof u);
	u.in.tcont_idx = idx;
	if (IO(g, FIO_GPE_TCONT_GET, u) != 0)
		return -1;
	*out = u.out;
	return 0;
}

/* 1: that alloc-id is the OMCI T-CONT's (TCIX 31, written by PLOAM with the
  * ONU-ID). 0: no. -1: the GET failed. TCONT_SET does TCMAP[alloc_id] = index
  * (octrlg_tcont_set): moving the OMCI one leaves the management channel's grants
  * on the data EPN and the OMCI/PLOAM upstream is cut. */
static int alloc_is_omci(struct omci_gpe *g, uint32_t alloc_id)
{
	struct gpe_tcont t;

	if (tcont_slot(g, OMCI_TCIX, &t) != 0)
		return -1;
	if (t.alloc_id == 0xFFu || t.alloc_id == 0xFFFFu)
		return 0;
	return t.alloc_id == alloc_id;
}

struct foreign_log {
	struct gpe_tcont slot[ONU_GPE_MAX_TCONT];
	unsigned n;
};

static void save_tcont(struct foreign_log *log, const struct gpe_tcont *t)
{
	unsigned i;

	if (!log)
		return;
	for (i = 0; i < log->n; i++)
		if (log->slot[i].tcont_idx == t->tcont_idx)
			return;
	log->slot[log->n++] = *t;
}

/* Assign_Alloc-ID (PLOAM) takes the first free GTC slot, which is not the ME's
  * index. If TCONT_SET later writes another index, the same alloc-id ends up
  * USED in two slots and the GTC opens two bursts per grant. The foreign one is freed
  * before installing ours. Slot 31 is left alone: TCONT_DELETE of that alloc
  * wipes TCMAP[alloc] and would take the OMCI one with it. */
static int release_foreign_alloc(struct omci_gpe *g, uint32_t alloc_id, uint32_t keep,
				 struct foreign_log *foreign)
{
	uint32_t i;

	for (i = 0; i < ONU_GPE_MAX_TCONT; i++) {
		struct gpe_tcont t;
		struct tcont_index del;

		if (i == keep || i == OMCI_TCIX)
			continue;
		if (tcont_slot(g, i, &t) != 0)
			return -1;
		if (t.alloc_id != alloc_id)
			continue;
		memset(&del, 0, sizeof del);
		del.tcont_idx = i;
		save_tcont(foreign, &t);
		if (IO(g, FIO_GPE_TCONT_DELETE, del) != 0)
			return -1;
	}
	return 0;
}

/* ---------- aplicar / desarmar una pieza ---------- */
static int apply_item(struct omci_gpe *g, struct item *it, int existed,
		      struct foreign_log *foreign)
{
	switch (it->layer) {
	case L_TCONT: {
		const struct gpe_tcont *t = it->fin;
		struct gpe_flat_egress_path path;
		struct gpe_tcont prior;
		int omci;

		omci = alloc_is_omci(g, t->alloc_id);
		if (omci < 0)
			return -1;
		if (omci) {
			/* aux: the delete does not send TCONT_DELETE (it would wipe the OMCI's TCMAP). */
			it->aux = 1;
			gpe_log(g, "T-CONT: the alloc-id is already in the OMCI T-CONT (TCIX 31); not rewritten");
			return 0;
		}
		{
			/* ponytail: if PLOAM already put this alloc in a GTC slot, that
			 			 * slot is adopted and the ME's EPN is attached to it; nothing is moved or deleted
			 			 * (moving/deleting broke ranging on HW with the OLT, HW 10-31). */
			struct gpe_tcont cur, a = *t;
			uint32_t s;

			for (s = 0; s < OMCI_TCIX; s++) {
				if (tcont_slot(g, s, &cur) != 0)
					return -1;
				if (cur.alloc_id == t->alloc_id)
					break;
			}
			if (s < OMCI_TCIX && s != t->tcont_idx) {
				if (!existed) {
					memset(&path, 0, sizeof path);
					path.num_ports = 1;
					path.base_epn = t->tcont_idx;
					path.base_sbid = ONU_GPE_SCHEDULER_INDEX_TCONT + t->tcont_idx;
					path.base_qid = t->tcont_idx * TCONT_QID_PER;
					path.qid_per_sb = TCONT_QID_PER;
					if (IO(g, FIO_GPE_FLAT_EGRESS_PATH_CREATE, path) != 0)
						return -1;
				}
				a.tcont_idx = s;
				it->aux = 1; /* the delete does not touch the PLOAM slot */
				gpe_log(g, "T-CONT: alloc-id already assigned by PLOAM in another slot; adopted and the ME's EPN is attached to it");
				return io(g, FIO_GPE_TCONT_SET, &a, sizeof a);
			}
		}
		if (release_foreign_alloc(g, t->alloc_id, t->tcont_idx, foreign) != 0)
			return -1;
		if (!existed && tcont_slot(g, t->tcont_idx, &prior) != 0)
			return -1;
		if (!existed && prior.alloc_id != 0xFFu)
			save_tcont(foreign, &prior);
		it->aux = 0;
		if (!existed) {
			/* TMU already on: TCONT_CREATE creates no scheduler or queues. */
			memset(&path, 0, sizeof path);
			path.num_ports = 1;
			path.base_epn = t->tcont_idx;
			path.base_sbid = ONU_GPE_SCHEDULER_INDEX_TCONT + t->tcont_idx;
			path.base_qid = t->tcont_idx * TCONT_QID_PER;
			path.qid_per_sb = TCONT_QID_PER;
			if (IO(g, FIO_GPE_FLAT_EGRESS_PATH_CREATE, path) != 0)
				return -1;
		}
		return io(g, FIO_GPE_TCONT_SET, it->fin, sizeof(struct gpe_tcont));
	}
	case L_METER: {
		struct gpe_meter_cfg cfg = *(const struct gpe_meter_cfg *)it->fin;
		struct gpe_meter m;

		if (existed) {
			cfg.index = it->aux;
			return IO(g, FIO_GPE_METER_CFG_SET, cfg);
		}
		memset(&m, 0, sizeof m);
		if (IO(g, FIO_GPE_METER_CREATE, m) != 0)
			return -1;
		cfg.index = m.index;
		if (IO(g, FIO_GPE_METER_CFG_SET, cfg) != 0) {
			(void)IO(g, FIO_GPE_METER_DELETE, m);
			return -1;
		}
		it->aux = m.index;
		return 0;
	}
	case L_GEM: {
		struct gpe_gem_port p = *(struct gpe_gem_port *)it->fin;
		union gpe_gem_port_get_u u;

		if (existed) {
			p.gem_port_index = it->aux;
			return IO(g, FIO_GPE_GEM_PORT_SET, p);
		}
		if (IO(g, FIO_GPE_GEM_PORT_ADD, p) != 0)
			return -1;
		memset(&u, 0, sizeof u);
		u.in.val = p.gem_port_id;
		if (IO(g, FIO_GPE_GEM_PORT_GET, u) != 0) /* the gpix is picked by the driver */
			return -1;
		it->aux = u.out.gem_port_index;
		return 0;
	}
	case L_PMAP: {
		const struct f_pmap *f = it->fin;
		struct gpe_table_entry e;

		memset(&e, 0, sizeof e);
		memcpy(&e.data.pmapper, &f->t, sizeof f->t);
		return tbl_set(g, &e, ONU_GPE_PMAPPER_TABLE_ID, f->idx);
	}
	case L_TAGF:
		return io(g, FIO_GPE_TAGGING_FILTER_SET, it->fin, sizeof(struct gpe_tagging));
	case L_FID: {
		union gpe_vlan_fid_u u;

		memset(&u, 0, sizeof u);
		u.in = *(struct gpe_vlan_fid_in *)it->fin;
		return IO(g, FIO_GPE_VLAN_FID_ADD, u);
	}
	case L_BP: {
		const struct gpe_bridge_port *b = it->fin;
		const struct gpe_bridge_port_table *t = &b->gpe_bridge_port_tbl;
		const struct d_bp *db = it->desc;
		struct gpe_table_entry e;

		if (io(g, FIO_GPE_BRIDGE_PORT_CFG_SET, it->fin, sizeof(struct gpe_bridge_port)) != 0) {
			char m[96];

			snprintf(m, sizeof m, "GPE: BRIDGE_PORT_CFG_SET BP %u tp %u/%u failed (ex.error %d)",
				 b->index, t->tp_type, t->tp_pointer, g_last_ex_error);
			gpe_log(g, m);
			return -1;
		}
		if (g->io.xchg == fd_xchg && db && db->max_frame >= 1518u &&
		    t->tp_type == 0 && t->tp_pointer < HOST_LAN) {
			union lan_port_cfg_get_u lcfg;

			memset(&lcfg, 0, sizeof lcfg);
			lcfg.in.index = t->tp_pointer;
			if (fd_xchg(g->io.ctx, FIO_LAN_PORT_CFG_GET, &lcfg, sizeof lcfg) == 0 &&
			    lcfg.out.max_frame_size < db->max_frame) {
				struct lan_port_cfg set = lcfg.out;

				set.max_frame_size = db->max_frame;
				(void)fd_xchg(g->io.ctx, FIO_LAN_PORT_CFG_SET, &set, sizeof set);
			}
		}
		if (t->tp_type != 0 || t->tp_pointer > HOST_LAN)
			return 0;
		/* The LAN ingress enters the bridge through this BP (interworking 0 =
		 		 * bridging), as the stock firmware does: LAN 0 with interworking_index 3 in prod. */
		if (tbl_get(g, ONU_GPE_LAN_PORT_TABLE_ID, t->tp_pointer, &e) != 0)
			return -1;
		e.data.lan_port.interworking_option = 0;
		e.data.lan_port.interworking_index = b->index;
		e.data.lan_port.base_queue_index = 0x80u + 8u * t->tp_pointer;
		e.data.lan_port.queue_marking_mode = 3;
		e.data.lan_port.default_bit30 = 1;
		e.data.lan_port.dot1_xstate = 1;
		if (t->tp_pointer == HOST_LAN)
			e.data.lan_port.valid = 1;
		return tbl_set(g, &e, ONU_GPE_LAN_PORT_TABLE_ID, t->tp_pointer);
	}
	case L_BRIDGE: {
		const struct f_bridge *f = it->fin;
		const struct d_bridge *db = it->desc;
		struct gpe_table_entry e;

		memset(&e, 0, sizeof e);
		memcpy(&e.data.bridge, &f->t, sizeof f->t);
		if (tbl_set(g, &e, ONU_GPE_BRIDGE_TABLE_ID, f->idx) != 0)
			return -1;
		if (g->io.xchg == fd_xchg && db) {
			struct sce_aging_time age;

			age.aging_time = db->aging_time ? db->aging_time : 300u;
			(void)fd_xchg(g->io.ctx, FIO_GPE_AGING_TIME_SET, &age, sizeof age);
		}
		return 0;
	}
	case L_GEMTAB: {
		const struct f_gtab *f = it->fin;
		struct gpe_table_entry e;
		struct gpe_ani_exception_cfg x;

		if (tbl_get(g, ONU_GPE_DS_GEM_PORT_TABLE_ID, f->gpix, &e) != 0)
			return -1;
		e.data.ds_gem_port.valid = 1;
		e.data.ds_gem_port.bridge_port_index0 = f->d.bp;
		e.data.ds_gem_port.exception_profile = EXC_PROFILE;
		e.data.ds_gem_port.ingress_color_marking = 3;
		e.data.ds_gem_port.interworking_option = 6;
		e.data.ds_gem_port.gem_port_type = f->d.mc;
		e.data.ds_gem_port.queue_selection_mode = f->d.dsoff >= 0;
		e.data.ds_gem_port.egress_queue_offset = f->d.dsoff >= 0 ? (uint32_t)f->d.dsoff : 0;
		e.data.ds_gem_port.ds_gem_meter_enable = f->meter_id >= 0 ? 1u : 0u;
		e.data.ds_gem_port.ds_gem_meter_id = f->meter_id >= 0 ? (uint32_t)f->meter_id : 0u;
		if (tbl_set(g, &e, ONU_GPE_DS_GEM_PORT_TABLE_ID, f->gpix) != 0)
			return -1;
		if (f->d.usq >= 0) {
			if (tbl_get(g, ONU_GPE_US_GEM_PORT_TABLE_ID, f->gpix, &e) != 0)
				return -1;
			e.data.us_gem_port.valid = 1;
			e.data.us_gem_port.us_gem_meter_enable = 0;
			e.data.us_gem_port.us_gem_meter_id = 0;
			e.data.us_gem_port.exception_profile = EXC_PROFILE;
			e.data.us_gem_port.queue_marking_mode = 1;
			e.data.us_gem_port.egress_queue_index = (uint32_t)f->d.usq;
			if (tbl_set(g, &e, ONU_GPE_US_GEM_PORT_TABLE_ID, f->gpix) != 0)
				return -1;
		}
		memset(&x, 0, sizeof x);
		x.gem_port_index = f->gpix;
		x.ds_exception_profile = EXC_PROFILE;
		x.us_exception_profile = EXC_PROFILE;
		return IO(g, FIO_GPE_ANI_EXCEPTION_CFG_SET, x);
	}
	case L_EXTV: {
		struct d_ev *ev = it->fin;

		if (io(g, FIO_GPE_EXT_VLAN_SET, &ev->dir[0], sizeof ev->dir[0]) != 0)
			return -1;
		if (ev->has_ds)
			return io(g, FIO_GPE_EXT_VLAN_SET, &ev->dir[1], sizeof ev->dir[1]);
		return 0;
	}
	case L_LAN: {
		const struct d_lan *d = it->fin;
		struct gpe_table_entry e;

		if (tbl_get(g, ONU_GPE_LAN_PORT_TABLE_ID, d->lan, &e) != 0)
			return -1;
		e.data.lan_port.ext_vlan_enable_ingress = d->en_in;
		e.data.lan_port.ext_vlan_index_ingress = d->idx_in;
		e.data.lan_port.ext_vlan_enable_egress = d->en_out;
		e.data.lan_port.ext_vlan_index_egress = d->idx_out;
		e.data.lan_port.ext_vlan_incremental_enable = 1;
		e.data.lan_port.queue_marking_mode = 3;
		e.data.lan_port.default_bit30 = 1;
		e.data.lan_port.dot1_xstate = 1;
		return tbl_set(g, &e, ONU_GPE_LAN_PORT_TABLE_ID, d->lan);
	}
	default:
		return -1;
	}
}

static int delete_item(struct omci_gpe *g, const struct item *it)
{
	switch (it->layer) {
	case L_TCONT: {
		struct tcont_index t;

		/* The alloc belongs to PLOAM (adopted slot or OMCI). TCONT_DELETE
		 		 * would clear its TCMAP entry and cut the grants. */
		if (it->aux)
			return 0;
		memset(&t, 0, sizeof t);
		t.tcont_idx = ((const struct gpe_tcont *)it->fin)->tcont_idx;
		return IO(g, FIO_GPE_TCONT_DELETE, t);
	}
	case L_METER: {
		struct gpe_meter m;

		memset(&m, 0, sizeof m);
		m.index = it->aux;
		return IO(g, FIO_GPE_METER_DELETE, m);
	}
	case L_GEM: {
		struct gem_port_id p;

		p.val = ((const struct gpe_gem_port *)it->fin)->gem_port_id;
		return IO(g, FIO_GPE_GEM_PORT_DELETE, p);
	}
	case L_PMAP:
		return tbl_del(g, ONU_GPE_PMAPPER_TABLE_ID, ((const struct f_pmap *)it->fin)->idx);
	case L_TAGF:
		return tbl_del(g, ONU_GPE_TAGGING_FILTER_TABLE_ID, ((const struct gpe_tagging *)it->fin)->index);
	case L_FID: {
		struct gpe_vlan_fid_in f = *(const struct gpe_vlan_fid_in *)it->fin;

		return IO(g, FIO_GPE_VLAN_FID_DELETE, f);
	}
	case L_BP: {
		const struct gpe_bridge_port *b = it->fin;
		const struct gpe_bridge_port_table *t = &b->gpe_bridge_port_tbl;
		struct gpe_table_entry e;

		if (t->tp_type == 0 && t->tp_pointer <= HOST_LAN) {
			if (tbl_get(g, ONU_GPE_LAN_PORT_TABLE_ID, t->tp_pointer, &e) != 0)
				return -1;
			e.data.lan_port.interworking_index = 0;
			e.data.lan_port.base_queue_index = 0;
			if (t->tp_pointer == HOST_LAN)
				e.data.lan_port.valid = 0;
			if (tbl_set(g, &e, ONU_GPE_LAN_PORT_TABLE_ID, t->tp_pointer) != 0)
				return -1;
		}
		return tbl_del(g, ONU_GPE_BRIDGE_PORT_TABLE_ID, b->index);
	}
	case L_BRIDGE:
		return tbl_del(g, ONU_GPE_BRIDGE_TABLE_ID, ((const struct f_bridge *)it->fin)->idx);
	case L_GEMTAB: {
		const struct f_gtab *f = it->fin;

		if (tbl_del(g, ONU_GPE_DS_GEM_PORT_TABLE_ID, f->gpix) != 0)
			return -1;
		return f->d.usq >= 0 ? tbl_del(g, ONU_GPE_US_GEM_PORT_TABLE_ID, f->gpix) : 0;
	}
	case L_EXTV: {
		const struct d_ev *ev = it->fin;

		if (tbl_del(g, ONU_GPE_EXTENDED_VLAN_TABLE_ID, ev->dir[0].index) != 0)
			return -1;
		return ev->has_ds ? tbl_del(g, ONU_GPE_EXTENDED_VLAN_TABLE_ID, ev->dir[1].index) : 0;
	}
	case L_LAN: {
		const struct d_lan *d = it->fin;
		struct gpe_table_entry e;

		if (tbl_get(g, ONU_GPE_LAN_PORT_TABLE_ID, d->lan, &e) != 0)
			return -1;
		e.data.lan_port.ext_vlan_enable_ingress = 0;
		e.data.lan_port.ext_vlan_index_ingress = 0;
		e.data.lan_port.ext_vlan_enable_egress = 0;
		e.data.lan_port.ext_vlan_index_egress = 0;
		e.data.lan_port.ext_vlan_incremental_enable = 0;
		return tbl_set(g, &e, ONU_GPE_LAN_PORT_TABLE_ID, d->lan);
	}
	default:
		return -1;
	}
}

/* ---------- reconciliation ---------- */
enum { U_NEW = 1, U_UPD, U_DEL };
struct undo {
	int op;
	struct item prev; /* U_UPD / U_DEL */
	uint8_t layer;
	uint32_t key;
};

struct ulog {
	struct undo *e;
	unsigned n, cap;
};

static int ulog_push(struct ulog *u, int op, const struct item *prev, unsigned layer, uint32_t key)
{
	struct undo *x;

	if (u->n == u->cap) {
		unsigned nc = u->cap ? u->cap * 2 : 32;
		struct undo *ne = realloc(u->e, nc * sizeof *ne);

		if (!ne)
			return -1;
		u->e = ne;
		u->cap = nc;
	}
	x = &u->e[u->n];
	memset(x, 0, sizeof *x);
	x->op = op;
	x->layer = (uint8_t)layer;
	x->key = key;
	if (prev && item_copy(&x->prev, prev) != 0)
		return -1;
	u->n++;
	return 0;
}

static void ulog_free(struct ulog *u)
{
	unsigned i;

	for (i = 0; i < u->n; i++)
		item_free(&u->e[i].prev);
	free(u->e);
	memset(u, 0, sizeof *u);
}

static int in_want(const struct wset *w, unsigned layer, uint32_t key)
{
	unsigned i;

	for (i = 0; i < w->n; i++)
		if (w->it[i].layer == layer && w->it[i].key == key)
			return 1;
	return 0;
}

static void undo_all(struct omci_gpe *g, struct ulog *u)
{
	unsigned i;

	for (i = u->n; i-- > 0;) {
		struct undo *x = &u->e[i];
		struct item *cur = have_find(g, x->layer, x->key);

		g->st.undone++;
		if (x->op == U_NEW) {
			/* `prev` is the piece that was being built: it may be half done */
			const struct item *d = cur ? cur : &x->prev;

			if (d->fin && delete_item(g, d) != 0)
				g->st.failures++;
			have_del(g, x->layer, x->key);
		} else {
			struct item t = x->prev;

			/* Extended VLAN: what the new version wrote at indexes the previous one did not use
			 			 * is withdrawn (the Set may have changed DS branch) */
			if (x->op == U_UPD && x->layer == L_EXTV && cur && cur->fin && x->prev.fin) {
				const struct d_ev *c = cur->fin, *p = x->prev.fin;
				unsigned a, b;

				for (a = 0; a < (c->has_ds ? 2u : 1u); a++) {
					int used = 0;

					for (b = 0; b < (p->has_ds ? 2u : 1u); b++)
						used |= c->dir[a].index == p->dir[b].index;
					if (!used && tbl_del(g, ONU_GPE_EXTENDED_VLAN_TABLE_ID, c->dir[a].index) != 0)
						g->st.failures++;
				}
			}

			/* A failed single-ioctl teardown had no effect: nothing to redo. Multi-ioctl ones
			 			 * (DS/US tables, Extended VLAN) may be half done. */
			if (x->op == U_DEL && cur && x->layer != L_GEMTAB && x->layer != L_EXTV && x->layer != L_BP)
				continue;

			t.fin = NULL;
			t.fn = 0;
			if (finalize(g, &t, &t.fin, &t.fn) != 0) {
				g->st.failures++;
				continue;
			}
			if (apply_item(g, &t, x->op == U_UPD || cur != NULL, NULL) != 0)
				g->st.failures++;
			else if (have_put(g, &t) != 0)
				g->st.failures++;
			free(t.fin);
		}
	}
}

static int reconcile(struct omci_gpe *g, struct wset *w)
{
	struct ulog u;
	struct foreign_log foreign;
	unsigned layer, i;

	memset(&u, 0, sizeof u);
	memset(&foreign, 0, sizeof foreign);
	/* 1. tear down what is no longer wanted, from the highest layer to the lowest */
	for (layer = L_N; layer-- > 0;) {
		for (i = g->nhave; i-- > 0;) {
			struct item *h = &g->have[i];
			struct item prev;

			if (h->layer != layer || in_want(w, layer, h->key))
				continue;
			if (item_copy(&prev, h) != 0)
				goto fail;
			/* recorded BEFORE: a multi-ioctl teardown may be left half done */
			if (ulog_push(&u, U_DEL, &prev, layer, prev.key) != 0) {
				item_free(&prev);
				goto fail;
			}
			if (delete_item(g, &prev) != 0) {
				char m[96];

				snprintf(m, sizeof m, "GPE: falla desarmar capa %u clave 0x%x (errno %d)", layer, prev.key, errno);
				gpe_log(g, m);
				item_free(&prev);
				goto fail;
			}
			item_free(&prev);
			have_del(g, layer, g->have[i].key);
		}
	}
	/* 2. apply the differences, from the lowest layer to the highest */
	for (layer = 0; layer < L_N; layer++) {
		for (i = 0; i < w->n; i++) {
			struct item *wi = &w->it[i];
			struct item *h, t;
			void *fin = NULL;
			size_t fn = 0;
			int existed, rc;

			if (wi->layer != layer)
				continue;
			if (finalize(g, wi, &fin, &fn) != 0) {
				char m[96];

				snprintf(m, sizeof m, "GPE: falla finalizar capa %u clave 0x%x", layer, wi->key);
				gpe_log(g, m);
				goto fail;
			}
			h = have_find(g, layer, wi->key);
			if (h && h->fn == fn && memcmp(h->fin, fin, fn) == 0) {
				free(fin);
				continue; /* idempotencia: nada que escribir */
			}
			existed = h != NULL;
			t = *wi;
			t.fin = fin;
			t.fn = fn;
			/* Until there has been a write, the rollback must not delete the slot
			 			 * PLOAM may have taken at this index. */
			t.aux = layer == L_TCONT && !existed ? 2 : h ? h->aux : 0;
			if (ulog_push(&u, existed ? U_UPD : U_NEW, existed ? h : &t, layer, wi->key) != 0) {
				free(fin);
				goto fail;
			}
			rc = apply_item(g, &t, existed, &foreign);
			if (!existed && (layer == L_TCONT || layer == L_METER))
				u.e[u.n - 1].prev.aux = t.aux;
			if (rc != 0) {
				char m[96];

				snprintf(m, sizeof m, "GPE: falla aplicar capa %u clave 0x%x (ex.error %d)", layer, wi->key, g_last_ex_error);
				gpe_log(g, m);
				free(fin);
				goto fail;
			}
			rc = have_put(g, &t);
			free(fin);
			if (rc != 0)
				goto fail;
		}
	}
	ulog_free(&u);
	return 0;
fail:
	g->st.failures++;
	undo_all(g, &u);
	/* The rollback's TCONT_DELETE wipes TCMAP[alloc]; restore at the end the
	 	 * slots Assign_Alloc-ID had installed before the apply. The repair
	 	 * does not consume the limit: that limit may have triggered the rollback itself. */
	for (i = foreign.n; i-- > 0;) {
		g->st.ioctls++;
		g->st.writes++;
		if (g->io.xchg(g->io.ctx, FIO_GPE_TCONT_SET,
			       &foreign.slot[i], sizeof foreign.slot[i]) != 0)
			g->st.failures++;
	}
	ulog_free(&u);
	return -1;
}

static void pool_gc(struct omci_gpe *g, struct pool *p, unsigned layer, unsigned shift)
{
	unsigned i;

	for (i = 0; i < p->n; i++) {
		uint32_t key;

		if (p->own[i] == 0 || p->own[i] == 0xFFFFFFFFu)
			continue;
		key = (p->own[i] - 1) >> shift;
		if (!have_find(g, layer, key))
			p->own[i] = 0;
	}
}

struct pools {
	struct pool bp, pm, tf, vl, br, ev, ru_us, ru_ds;
};

_Static_assert(offsetof(struct omci_gpe, ru_ds) + sizeof(struct pool) ==
	       offsetof(struct omci_gpe, bp) + sizeof(struct pools),
	       "contiguous pools for the snapshot");

int omci_gpe_sync(struct omci_gpe *g, const struct omci_mib *m)
{
	struct pools snap;
	struct wset *w;
	int rc;

	if (!g || !m)
		return OMCI_RC_PROCESSING;
	if (g->st.degraded) {
		int64_t now = (g->now ? g->now : mono_ms_)(g->now_ctx);

		if (!g->max_writes || now - g->win_start >= (int64_t)g->window_s * 1000) {
			g->win_start = now;
			g->win_writes = 0;
			g->st.degraded = 0;
		} else {
			g->st.blocked++;
			return OMCI_RC_PROCESSING;
		}
	}
	w = calloc(1, sizeof *w);
	if (!w)
		return OMCI_RC_PROCESSING;
	g->st.syncs++;
	memcpy(&snap, &g->bp, sizeof snap);
	rc = build_want(g, m, w);
	if (rc == 0 && reconcile(g, w) != 0)
		rc = OMCI_RC_PROCESSING;
	if (rc != 0) {
		memcpy(&g->bp, &snap, sizeof snap);
	} else {
		pool_gc(g, &g->bp, L_BP, 0);
		pool_gc(g, &g->pm, L_PMAP, 0);
		pool_gc(g, &g->tf, L_TAGF, 0);
		pool_gc(g, &g->vl, L_TAGF, 0);
		pool_gc(g, &g->br, L_BRIDGE, 0);
		pool_gc(g, &g->ev, L_EXTV, 1);
		pool_gc(g, &g->ru_us, L_EXTV, 0);
		pool_gc(g, &g->ru_ds, L_EXTV, 0);
	}
	g->st.items = g->nhave;
	wset_free(w);
	free(w);
	return rc;
}

/* ---------- hook, ciclo de vida, ioctl real ---------- */
static int gpe_event(void *ctx, const struct omci_mib *m, int ev, uint16_t cls, uint16_t me)
{
	(void)me;
	if (ev != OMCI_HOOK_RESET) {
		switch (cls) {
		case 11: case 45: case 47: case 84: case 130: case 171: case 262: case 266: case 268: case 280: case 281:
			break;
		default:
			return OMCI_RC_SUCCESS;
		}
	}
	return omci_gpe_sync(ctx, m);
}

struct omci_gpe *omci_gpe_new(const struct gpe_io *io_)
{
	struct omci_gpe *g;

	if (!io_ || !io_->xchg)
		return NULL;
	g = calloc(1, sizeof *g);
	if (!g)
		return NULL;
	g->io = *io_;
	/* Voice (BP 4 / LAN 4) stays off until omci_gpe_arm / voice_enable.
	 	 * The stock BP 4 is invalid: the manual CPU script was a different config. */
	g->voice = 0;
	g->max_writes = GPE_DEF_MAX_WRITES;
	g->window_s = GPE_DEF_WINDOW_S;
	pools_init(g);
	return g;
}

void omci_gpe_free(struct omci_gpe *g)
{
	unsigned i;

	if (!g)
		return;
	for (i = 0; i < g->nhave; i++)
		item_free(&g->have[i]);
	free(g->have);
	free(g);
}

void omci_gpe_attach(struct omci_gpe *g, struct omci_mib *m)
{
	struct omci_hook h;

	h.event = gpe_event;
	h.ctx = g;
	omci_mib_set_hook(m, &h);
}

void omci_gpe_set_limit(struct omci_gpe *g, unsigned max_writes, unsigned window_s)
{
	if (!g)
		return;
	g->max_writes = max_writes;
	g->window_s = window_s ? window_s : GPE_DEF_WINDOW_S;
	g->win_writes = 0;
}

void omci_gpe_set_clock(struct omci_gpe *g, int64_t (*now_ms)(void *), void *ctx)
{
	if (g) {
		g->now = now_ms;
		g->now_ctx = ctx;
	}
}

void omci_gpe_set_sink(struct omci_gpe *g, struct omci_sink *sink)
{
	if (g)
		g->sink = sink;
}

void omci_gpe_voice_enable(struct omci_gpe *g, int on)
{
	if (g)
		g->voice = on != 0;
}

/* BP 4 and LAN 4 are not in `have` after a respawn. valid=0 is the empty
  * entry: the PE does not use it. If they are already 0 it is not rewritten (an extra write
  * on every respawn counts against the limit and does not change the hardware).
  * The rest of the row is kept. If the BP GET fails the LAN is still tried.
  * If the LAN GET fails no zero row is invented. */
static int voice_bp_clear(struct omci_gpe *g)
{
	union gpe_bridge_port_cfg_get_u u;
	struct gpe_table_entry e;
	int rc = 0;

	memset(&u, 0, sizeof u);
	u.in.index = HOST_BP;
	if (io(g, FIO_GPE_BRIDGE_PORT_CFG_GET, &u, sizeof u) != 0)
		rc = -1;
	else if (u.out.gpe_bridge_port_tbl.valid) {
		u.out.index = HOST_BP;
		u.out.gpe_bridge_port_tbl.valid = 0;
		if (io(g, FIO_GPE_BRIDGE_PORT_CFG_SET, &u.out, sizeof u.out) != 0)
			rc = -1;
	}
	if (tbl_get(g, ONU_GPE_LAN_PORT_TABLE_ID, HOST_LAN, &e) != 0)
		return -1;
	if (e.data.lan_port.valid) {
		e.data.lan_port.valid = 0;
		if (tbl_set(g, &e, ONU_GPE_LAN_PORT_TABLE_ID, HOST_LAN) != 0)
			rc = -1;
	}
	return rc;
}

int omci_gpe_arm(struct omci_gpe *g, int voice_on, int drop_stale)
{
	if (!g)
		return -1;
	omci_gpe_voice_enable(g, voice_on);
	if (drop_stale && !g->voice)
		return voice_bp_clear(g);
	return 0;
}

void omci_gpe_stats(const struct omci_gpe *g, struct omci_gpe_stats *s)
{
	if (g && s)
		*s = g->st;
}

static int fd_xchg(void *ctx, unsigned long cmd, void *data, size_t len)
{
	struct fio_exchange ex;

	memset(&ex, 0, sizeof ex);
	ex.length = (uint32_t)len;
	ex.p_data = data;
	if (ioctl(*(int *)ctx, cmd, &ex) < 0) {
		g_last_ex_error = -errno;
		return -1;
	}
	if (ex.error)
		g_last_ex_error = ex.error;
	/* On a respawn the FID may exist in the driver even if `have` starts empty. */
	if (cmd == FIO_GPE_VLAN_FID_ADD && ex.error == GPE_STATUS_EXISTS)
		return 0;
	return ex.error == 0 ? 0 : -1;
}

void omci_gpe_io_fd(struct gpe_io *io_, int *fd_slot)
{
	io_->ctx = fd_slot;
	io_->xchg = fd_xchg;
}

int omci_gpe_bridge_idx(const struct omci_gpe *g, uint16_t me_id, uint32_t *out)
{
	const struct item *it;

	if (!g || !out)
		return -1;
	it = have_find((struct omci_gpe *)g, L_BRIDGE, me_id);
	if (!it || !it->fin)
		return -1;
	*out = ((const struct f_bridge *)it->fin)->idx;
	return 0;
}

int omci_gpe_bp_idx(const struct omci_gpe *g, uint16_t me_id, uint32_t *out)
{
	const struct item *it;

	if (!g || !out)
		return -1;
	it = have_find((struct omci_gpe *)g, L_BP, me_id);
	if (!it || !it->fin)
		return -1;
	*out = ((const struct gpe_bridge_port *)it->fin)->index;
	return 0;
}
