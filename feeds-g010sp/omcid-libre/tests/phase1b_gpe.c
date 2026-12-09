/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Fase 1b-A: handlers GPE contra un driver 4.5.0 falso (estado en memoria).
 * Reproduce la provisión de G6 §4.1 por tramas OMCI y compara el estado
 * resultante con los volcados estado_gpe / estado_forwarding del stick.
 */
#include "omci.h"
#include "gpe.h"
#include "init.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>

#include "drv_onu_std_defs.h"
#include "drv_onu_interface.h"
#include "drv_onu_resource.h"
#include "drv_onu_common_interface.h"
#include "drv_onu_gpe_interface.h"
#include "drv_onu_gpe_tables_interface.h"

static int failures;

#define CHECK(cond, ...)                                              \
	do {                                                          \
		if (!(cond)) {                                        \
			fprintf(stderr, "FALLA %s:%d: ", __FILE__, __LINE__); \
			fprintf(stderr, __VA_ARGS__);                 \
			fprintf(stderr, "\n");                        \
			failures++;                                   \
		}                                                     \
	} while (0)

/* En el barrido de fallos las tramas rechazadas son lo esperado. */
static unsigned g_sweep_op = ~0u;
#define CHECKOP(cond, ...) do { if (g_sweep_op == ~0u) CHECK(cond, __VA_ARGS__); else (void)(cond); } while (0)

/* ---------------- driver falso ---------------- */
struct hw {
	struct gpe_tcont tc[32];
	uint8_t tc_v[32];
	struct gpe_gem_port gem[256]; /* por gpix */
	uint8_t gem_v[256];
	struct gpe_ds_gem_port_table ds[256];
	struct gpe_us_gem_port_table us[256];
	uint8_t ds_v[256], us_v[256];
	struct gpe_ani_exception_cfg exc[256];
	uint8_t exc_v[256];
	struct gpe_pmapper_table pm[32];
	uint8_t pm_v[32];
	struct gpe_bridge_table br[8];
	uint8_t br_v[8];
	struct gpe_bridge_port bp[64];
	uint8_t bp_v[64];
	struct gpe_tagging_filter_table tf[128];
	uint8_t tf_v[128];
	struct gpe_vlan_table vl[1024];
	struct gpe_extended_vlan_table ev[128];
	uint8_t ev_v[128];
	struct gpe_vlan_rule_table ru[1024];
	struct gpe_vlan_treatment_table tr[1024];
	struct gpe_lan_port_table lan[8];
	uint32_t fid[64];
	uint8_t fid_n;
	struct gpe_flat_egress_path path[32];
	uint8_t path_v[32];
};

_Static_assert(ONU_GPE_SCHEDULER_INDEX_TCONT == 93, "base T-CONT");
_Static_assert(ONU_GPE_SCHEDULER_INDEX_EXCEPTION == 125, "excepción");
_Static_assert(ONU_GPE_SCHEDULER_INDEX_OMCI_US == 126, "OMCI");
_Static_assert(ONU_GPE_QUEUE_INDEX_OMCI_HI_US == 254, "cola OMCI");
_Static_assert(ONU_GPE_OMCI_EGRESS_PORT == 63, "EPN OMCI");
_Static_assert(ONU_GPE_UNI0_EGRESS_PORT_NUMBER == 64, "EPN LAN");
_Static_assert(ONU_GPE_UNI3_EGRESS_PORT_NUMBER == 67, "EPN LAN3");
_Static_assert(ONU_GPE_EPN_VUNI1 == 69, "EPN LCT CPU");
_Static_assert(ONU_GPE_DEFAULT_EXCEPTION_QUEUE == 251, "cola excepción");
_Static_assert(93 + 15 < 125, "sbid T-CONT 0..15 bajo 125");
_Static_assert(15 * 8 + 7 < 0x80, "colas T-CONT bajo LCT 0x80");
_Static_assert(sizeof(struct gpe_flat_egress_path) == 5 * sizeof(uint32_t), "flat path");
_Static_assert(FIO_GPE_FLAT_EGRESS_PATH_CREATE ==
		       _IOW(GPE_MAGIC, 0x56, struct gpe_flat_egress_path),
	       "FIO_GPE_FLAT_EGRESS_PATH_CREATE");

struct logent {
	unsigned long cmd;
	uint32_t tid, idx;
};

struct fake {
	struct hw hw;
	struct logent log[4096];
	unsigned nlog;
	unsigned writes;
	unsigned wr_cmds;     /* ioctl de escritura recibidos (incluye GEM_PORT_ADD) */
	unsigned noop_writes; /* escrituras que no cambiaron nada */
	unsigned bad;
	unsigned calls;
	unsigned fail_at; /* 1-based sobre `calls`; 0 = nunca */
};

static int is_write(unsigned long c)
{
	return c == FIO_GPE_TCONT_SET || c == FIO_GPE_TCONT_DELETE ||
	       c == FIO_GPE_FLAT_EGRESS_PATH_CREATE || c == FIO_GPE_GEM_PORT_SET ||
	       c == FIO_GPE_GEM_PORT_DELETE || c == FIO_GPE_TABLE_ENTRY_SET ||
	       c == FIO_GPE_TABLE_ENTRY_DELETE || c == FIO_GPE_BRIDGE_PORT_CFG_SET ||
	       c == FIO_GPE_TAGGING_FILTER_SET || c == FIO_GPE_EXT_VLAN_SET ||
	       c == FIO_GPE_VLAN_FID_ADD || c == FIO_GPE_VLAN_FID_DELETE ||
	       c == FIO_GPE_ANI_EXCEPTION_CFG_SET;
}

#define LEN(t) do { if (len != sizeof(t)) { f->bad++; return -1; } } while (0)

static int fake_table(struct fake *f, unsigned long cmd, struct gpe_table_entry *e, size_t len)
{
	struct hw *h = &f->hw;
	uint32_t id = e->id, i = e->index;

	f->log[f->nlog - 1].tid = id;
	f->log[f->nlog - 1].idx = i;
	(void)len;
	if (id == ONU_GPE_PMAPPER_TABLE_ID && i < 32) {
		if (cmd == FIO_GPE_TABLE_ENTRY_SET) {
			if (e->instance != ONU_GPE_ALL_PE_MASK)
				f->bad++;
			h->pm[i] = e->data.pmapper;
			h->pm_v[i] = 1;
		} else {
			memset(&h->pm[i], 0, sizeof h->pm[i]);
			h->pm_v[i] = 0;
		}
	} else if (id == ONU_GPE_BRIDGE_TABLE_ID && i < 8) {
		if (cmd == FIO_GPE_TABLE_ENTRY_SET) {
			h->br[i] = e->data.bridge;
			h->br_v[i] = 1;
		} else {
			memset(&h->br[i], 0, sizeof h->br[i]);
			h->br_v[i] = 0;
		}
	} else if (id == ONU_GPE_DS_GEM_PORT_TABLE_ID && i < 256) {
		if (cmd == FIO_GPE_TABLE_ENTRY_SET) {
			h->ds[i] = e->data.ds_gem_port;
			h->ds_v[i] = 1;
		} else {
			memset(&h->ds[i], 0, sizeof h->ds[i]);
			h->ds_v[i] = 0;
		}
	} else if (id == ONU_GPE_US_GEM_PORT_TABLE_ID && i < 256) {
		if (cmd == FIO_GPE_TABLE_ENTRY_SET) {
			h->us[i] = e->data.us_gem_port;
			h->us_v[i] = 1;
		} else {
			memset(&h->us[i], 0, sizeof h->us[i]);
			h->us_v[i] = 0;
		}
	} else if (id == ONU_GPE_LAN_PORT_TABLE_ID && i < 8 && cmd == FIO_GPE_TABLE_ENTRY_SET) {
		h->lan[i] = e->data.lan_port;
	} else if (id == ONU_GPE_BRIDGE_PORT_TABLE_ID && i < 64 && cmd == FIO_GPE_TABLE_ENTRY_DELETE) {
		memset(&h->bp[i], 0, sizeof h->bp[i]);
		h->bp_v[i] = 0;
	} else if (id == ONU_GPE_TAGGING_FILTER_TABLE_ID && i < 128 && cmd == FIO_GPE_TABLE_ENTRY_DELETE) {
		memset(&h->tf[i], 0, sizeof h->tf[i]);
		h->tf_v[i] = 0;
	} else if (id == ONU_GPE_EXTENDED_VLAN_TABLE_ID && i < 128 && cmd == FIO_GPE_TABLE_ENTRY_DELETE) {
		memset(&h->ev[i], 0, sizeof h->ev[i]);
		h->ev_v[i] = 0;
	} else {
		f->bad++;
		return -1;
	}
	return 0;
}

static int fake_xchg(void *ctx, unsigned long cmd, void *data, size_t len)
{
	struct fake *f = ctx;
	struct hw *h = &f->hw;
	struct hw *before = NULL;
	int rc = 0;

	f->calls++;
	if (is_write(cmd) || cmd == FIO_GPE_GEM_PORT_ADD)
		f->wr_cmds++;
	if (f->nlog < 4096) {
		f->log[f->nlog].cmd = cmd;
		f->log[f->nlog].tid = 0;
		f->log[f->nlog].idx = 0;
		f->nlog++;
	}
	if (f->fail_at && f->calls == f->fail_at)
		return -1;
	if (is_write(cmd)) {
		before = malloc(sizeof *before);
		if (!before)
			abort();
		memcpy(before, h, sizeof *h);
	}
	if (cmd == FIO_GPE_TCONT_SET) {
		struct gpe_tcont *t = data;

		LEN(*t);
		f->log[f->nlog - 1].idx = t->tcont_idx;
		if (t->tcont_idx >= 32) { f->bad++; rc = -1; } else { h->tc[t->tcont_idx] = *t; h->tc_v[t->tcont_idx] = 1; }
	} else if (cmd == FIO_GPE_FLAT_EGRESS_PATH_CREATE) {
		struct gpe_flat_egress_path *p = data;

		LEN(*p);
		f->log[f->nlog - 1].idx = p->base_epn;
		f->log[f->nlog - 1].tid = p->base_sbid;
		if (p->num_ports != 1 || p->base_epn >= 32 || p->qid_per_sb == 0) {
			f->bad++;
			rc = -1;
		} else {
			h->path[p->base_epn] = *p;
			h->path_v[p->base_epn] = 1;
		}
	} else if (cmd == FIO_GPE_TCONT_GET) {
		union gpe_tcont_get_u *u = data;

		LEN(*u);
		if (u->in.tcont_idx >= 32) {
			f->bad++;
			rc = -1;
		} else if (h->tc_v[u->in.tcont_idx]) {
			u->out = h->tc[u->in.tcont_idx];
		} else {
			memset(&u->out, 0, sizeof u->out);
			u->out.tcont_idx = u->in.tcont_idx;
			u->out.alloc_id = 0xFF;
			u->out.reg_egress_port = 127;
			u->out.pre_egress_port = 127;
		}
	} else if (cmd == FIO_GPE_TCONT_DELETE) {
		struct tcont_index *t = data;

		LEN(*t);
		if (t->tcont_idx >= 32) {
			f->bad++;
			rc = -1;
		} else {
			memset(&h->tc[t->tcont_idx], 0, sizeof h->tc[0]);
			h->tc_v[t->tcont_idx] = 0;
		}
	} else if (cmd == FIO_GPE_GEM_PORT_ADD) {
		struct gpe_gem_port *p = data;
		unsigned i, g;

		LEN(*p);
		for (i = 0; i < 256; i++) /* supera la anterior y libera su gpix */
			if (h->gem_v[i] && h->gem[i].gem_port_id == p->gem_port_id)
				h->gem_v[i] = 0;
		for (g = 0; g < 256 && h->gem_v[g]; g++)
			;
		h->gem[g] = *p;
		h->gem[g].gem_port_index = g;
		h->gem_v[g] = 1;
		p->gem_port_index = g;
	} else if (cmd == FIO_GPE_GEM_PORT_SET) {
		struct gpe_gem_port *p = data;

		LEN(*p);
		if (p->gem_port_index >= 256 || !h->gem_v[p->gem_port_index] ||
		    h->gem[p->gem_port_index].gem_port_id != p->gem_port_id) {
			f->bad++;
			rc = -1;
		} else {
			h->gem[p->gem_port_index] = *p;
		}
	} else if (cmd == FIO_GPE_GEM_PORT_GET) {
		union gpe_gem_port_get_u *u = data;
		unsigned i;
		uint32_t id;

		LEN(*u);
		id = u->in.val;
		rc = -1;
		for (i = 0; i < 256; i++)
			if (h->gem_v[i] && h->gem[i].gem_port_id == id) {
				u->out = h->gem[i];
				rc = 0;
			}
	} else if (cmd == FIO_GPE_GEM_PORT_DELETE) {
		struct gem_port_id *p = data;
		unsigned i;

		LEN(*p);
		rc = -1;
		for (i = 0; i < 256; i++)
			if (h->gem_v[i] && h->gem[i].gem_port_id == p->val) {
				h->gem_v[i] = 0;
				memset(&h->gem[i], 0, sizeof h->gem[i]);
				h->ds_v[i] = h->us_v[i] = h->exc_v[i] = 0;
				memset(&h->ds[i], 0, sizeof h->ds[i]);
				memset(&h->us[i], 0, sizeof h->us[i]);
				memset(&h->exc[i], 0, sizeof h->exc[i]);
				rc = 0;
			}
	} else if (cmd == FIO_GPE_TABLE_ENTRY_SET || cmd == FIO_GPE_TABLE_ENTRY_DELETE) {
		LEN(struct gpe_table_entry);
		rc = fake_table(f, cmd, data, len);
	} else if (cmd == FIO_GPE_TABLE_ENTRY_GET) {
		union gpe_table_entry_u *u = data;
		uint32_t id = u->in.id, i = u->in.index;
		struct gpe_table_entry out;

		LEN(*u);
		f->log[f->nlog - 1].tid = id;
		f->log[f->nlog - 1].idx = i;
		memset(&out, 0, sizeof out);
		out.id = id;
		out.index = i;
		if (id == ONU_GPE_DS_GEM_PORT_TABLE_ID && i < 256)
			out.data.ds_gem_port = h->ds[i];
		else if (id == ONU_GPE_US_GEM_PORT_TABLE_ID && i < 256)
			out.data.us_gem_port = h->us[i];
		else if (id == ONU_GPE_LAN_PORT_TABLE_ID && i < 8)
			out.data.lan_port = h->lan[i];
		else {
			f->bad++;
			rc = -1;
		}
		u->out = out;
	} else if (cmd == FIO_GPE_BRIDGE_PORT_CFG_GET) {
		union gpe_bridge_port_cfg_get_u *u = data;
		uint32_t idx;

		LEN(*u);
		idx = u->in.index;
		f->log[f->nlog - 1].idx = idx;
		if (idx >= 64) {
			f->bad++;
			rc = -1;
		} else {
			memset(&u->out, 0, sizeof u->out);
			u->out = h->bp[idx];
			u->out.index = idx;
		}
	} else if (cmd == FIO_GPE_BRIDGE_PORT_CFG_SET) {
		struct gpe_bridge_port *b = data;

		LEN(*b);
		f->log[f->nlog - 1].idx = b->index;
		if (b->index >= 64) {
			f->bad++;
			rc = -1;
		} else {
			h->bp[b->index] = *b;
			/* valid=0 es la entrada vacía: el mismo criterio que el PE. */
			h->bp_v[b->index] = b->gpe_bridge_port_tbl.valid ? 1 : 0;
		}
	} else if (cmd == FIO_GPE_TAGGING_FILTER_SET) {
		struct gpe_tagging *t = data;
		unsigned k;

		LEN(*t);
		f->log[f->nlog - 1].idx = t->index;
		if (t->index >= 128 || t->tagging_filter_tbl.vlan_table_index + t->num_valid_vlans >= 1024) {
			f->bad++;
			rc = -1;
		} else {
			h->tf[t->index] = t->tagging_filter_tbl;
			h->tf_v[t->index] = 1;
			for (k = 0; k < t->num_valid_vlans; k++) {
				struct gpe_vlan_table *v = &h->vl[t->tagging_filter_tbl.vlan_table_index + k];

				*v = t->vlan_tbl[k];
				v->valid = 1;
				v->end = k == (unsigned)t->num_valid_vlans - 1u;
			}
		}
	} else if (cmd == FIO_GPE_EXT_VLAN_SET) {
		struct gpe_ext_vlan *e = data;
		unsigned k, base;

		LEN(*e);
		f->log[f->nlog - 1].idx = e->index;
		base = e->extended_vlan_tbl.vlan_rule_table_pointer;
		if (e->index >= 128 || base + e->max_vlans >= 1024 || e->num_valid_rules > e->max_vlans) {
			f->bad++;
			rc = -1;
		} else {
			h->ev[e->index] = e->extended_vlan_tbl;
			h->ev_v[e->index] = 1;
			for (k = 0; k < e->num_valid_rules; k++) {
				h->ru[base + k] = e->vlan_rule_tbl[k];
				h->ru[base + k].valid = 1;
				h->ru[base + k].end = k == (unsigned)e->num_valid_rules - 1u;
				h->tr[base + k] = e->vlan_treatment_tbl[k];
				h->tr[base + k].valid = 1;
			}
		}
	} else if (cmd == FIO_GPE_VLAN_FID_ADD) {
		union gpe_vlan_fid_u *u = data;

		LEN(*u);
		if (h->fid_n >= 64) { f->bad++; rc = -1; } else h->fid[h->fid_n++] = u->in.vlan_1;
	} else if (cmd == FIO_GPE_VLAN_FID_DELETE) {
		struct gpe_vlan_fid_in *in = data;
		unsigned k;

		LEN(*in);
		rc = -1;
		for (k = 0; k < h->fid_n; k++)
			if (h->fid[k] == in->vlan_1) {
				memmove(&h->fid[k], &h->fid[k + 1], (h->fid_n - k - 1) * sizeof h->fid[0]);
				h->fid_n--;
				h->fid[h->fid_n] = 0;
				rc = 0;
				break;
			}
	} else if (cmd == FIO_GPE_ANI_EXCEPTION_CFG_SET) {
		struct gpe_ani_exception_cfg *x = data;

		LEN(*x);
		if (x->gem_port_index >= 256 || !h->gem_v[x->gem_port_index]) { f->bad++; rc = -1; }
		else { h->exc[x->gem_port_index] = *x; h->exc_v[x->gem_port_index] = 1; }
	} else {
		f->bad++;
		rc = -1;
	}
	if (before) {
		if (rc == 0) {
			f->writes++;
			if (memcmp(before, h, sizeof *h) == 0)
				f->noop_writes++;
		}
		free(before);
	}
	return rc;
}

/* ---------------- tramas OMCI ---------------- */
struct attrv {
	unsigned idx;
	uint32_t v;
	const uint8_t *b;
	size_t n;
};

/* Instrumentación del barrido de fallos: cuenta las tramas enviadas. */
static struct fake *g_f;
static unsigned g_op, g_fail_op = ~0u, g_fail_k, g_costs[256];
static int g_fail_seen_rc;
static unsigned g_last = ~0u;
static struct hw g_pre;
static size_t g_pre_len;

static int send_frame(struct omci_mib *m, uint8_t action, uint16_t cls, uint16_t me,
		      const uint8_t contents[OMCI_CONTENTS_LEN])
{
	struct omci_frame req;
	uint8_t raw[OMCI_FRAME_LEN], resp[OMCI_FRAME_LEN];
	struct omci_frame out;

	unsigned my = g_op++, calls0 = 0;

	if (my > g_last)
		return 0; /* barrido: las tramas posteriores a la que falla no se envían */
	if (g_f) {
		if (my == g_fail_op) {
			g_pre = g_f->hw;
			g_pre_len = omci_mib_len(m);
			g_f->calls = 0;
			g_f->fail_at = g_fail_k;
		}
		calls0 = g_f->calls;
	}
	memset(&req, 0, sizeof req);
	req.tci = 1;
	req.message_type = (uint8_t)(action | OMCI_AR);
	req.device_id = OMCI_DEVICE_BASELINE;
	req.class_id = cls;
	req.instance = me;
	memcpy(req.contents, contents, OMCI_CONTENTS_LEN);
	omci_encode(&req, &omci_passthrough, raw);
	if (!omci_handle_frame(m, raw, sizeof raw, NULL, &omci_passthrough, resp) ||
	    !omci_decode(resp, sizeof resp, &out)) {
		CHECK(0, "sin respuesta cls %u me %u", cls, me);
		return -1;
	}
	if (g_f) {
		if (my < 256)
			g_costs[my] = my == g_fail_op ? g_f->calls : g_f->calls - calls0;
		if (my == g_fail_op) {
			g_f->fail_at = 0;
			g_fail_seen_rc = out.contents[0];
		}
	}
	return out.contents[0];
}

static void put_attr(uint8_t *dst, const struct omci_attr *a, const struct attrv *kv)
{
	if (kv->b)
		memcpy(dst, kv->b, kv->n < a->size ? kv->n : a->size);
	else if (a->size == 1)
		dst[0] = (uint8_t)kv->v;
	else if (a->size == 2)
		omci_put_be16(dst, (uint16_t)kv->v);
	else if (a->size == 4)
		omci_put_be32(dst, kv->v);
}

static const struct attrv *kv_find(const struct attrv *kv, size_t n, unsigned idx)
{
	size_t i;

	for (i = 0; i < n; i++)
		if (kv[i].idx == idx)
			return &kv[i];
	return NULL;
}

static int create(struct omci_mib *m, uint16_t cls, uint16_t me, const struct attrv *kv, size_t n)
{
	const struct omci_class *cl = omci_class_by_id(cls);
	uint8_t c[OMCI_CONTENTS_LEN] = { 0 };
	unsigned i, off = 0;

	for (i = 0; i < cl->n_attrs; i++) {
		const struct attrv *v;

		if (!omci_attr_set_by_create(&cl->attrs[i]))
			continue;
		v = kv_find(kv, n, i);
		if (v)
			put_attr(c + off, &cl->attrs[i], v);
		off += cl->attrs[i].size;
	}
	return send_frame(m, OMCI_MT_CREATE, cls, me, c);
}

static int setattr(struct omci_mib *m, uint16_t cls, uint16_t me, const struct attrv *kv, size_t n)
{
	const struct omci_class *cl = omci_class_by_id(cls);
	uint8_t c[OMCI_CONTENTS_LEN] = { 0 };
	uint16_t mask = 0;
	unsigned i, off = 2;

	for (i = 0; i < cl->n_attrs; i++) {
		const struct attrv *v = kv_find(kv, n, i);

		if (!v)
			continue;
		mask = (uint16_t)(mask | omci_mask_bit(i));
		put_attr(c + off, &cl->attrs[i], v);
		off += cl->attrs[i].size;
	}
	omci_put_be16(c, mask);
	return send_frame(m, OMCI_MT_SET, cls, me, c);
}

static int delete_me(struct omci_mib *m, uint16_t cls, uint16_t me)
{
	uint8_t c[OMCI_CONTENTS_LEN] = { 0 };

	return send_frame(m, OMCI_MT_DELETE, cls, me, c);
}

static int mib_reset(struct omci_mib *m)
{
	uint8_t c[OMCI_CONTENTS_LEN] = { 0 };

	return send_frame(m, OMCI_MT_MIB_RESET, 2, 0, c);
}

#define N(a) (sizeof(a) / sizeof((a)[0]))
#define V(i, x) { (i), (x), NULL, 0 }

/* ---------------- la provisión de G6 §4.1 ---------------- */
static void p_tcont(struct omci_mib *m)
{
	struct attrv a0[] = { V(0, 1024) }, a2[] = { V(0, 1025) };

	CHECKOP(setattr(m, 262, 0x8000, a0, N(a0)) == 0, "tcont 8000");
	CHECKOP(setattr(m, 262, 0x8002, a2, N(a2)) == 0, "tcont 8002");
}

static void p_gem(struct omci_mib *m)
{
	struct attrv g276[] = { V(0, 276), V(1, 0x8000), V(2, 3), V(3, 0x8007), V(4, 0), V(6, 0x0087), V(8, 0) };
	struct attrv g277[] = { V(0, 277), V(1, 0x8002), V(2, 3), V(3, 0x8012), V(4, 0), V(6, 0x0087), V(8, 0) };
	struct attrv g4095[] = { V(0, 4095), V(1, 0x8000), V(2, 2), V(3, 0x8007), V(4, 0), V(6, 0), V(8, 0) };

	CHECKOP(create(m, 268, 276, g276, N(g276)) == 0, "ctp 276");
	CHECKOP(create(m, 268, 277, g277, N(g277)) == 0, "ctp 277");
	CHECKOP(create(m, 268, 4095, g4095, N(g4095)) == 0, "ctp 4095");
}

static void p_iw(struct omci_mib *m)
{
	struct attrv i276[] = { V(0, 276), V(1, 5), V(2, 258), V(3, 0), V(6, 0x0fff) };
	struct attrv i277[] = { V(0, 277), V(1, 5), V(2, 257), V(3, 0), V(6, 0x0fff) };

	CHECKOP(create(m, 266, 276, i276, N(i276)) == 0, "iw 276");
	CHECKOP(create(m, 266, 277, i277, N(i277)) == 0, "iw 277");
}

static void p_map(struct omci_mib *m)
{
	struct attrv m257[] = { V(0, 0xffff), V(1, 0xffff), V(2, 0xffff), V(3, 0xffff), V(4, 0xffff),
				V(5, 0xffff), V(6, 277), V(7, 0xffff), V(8, 0xffff), V(9, 1), V(11, 0) };
	struct attrv m258[] = { V(0, 0xffff), V(1, 276), V(2, 0xffff), V(3, 0xffff), V(4, 0xffff),
				V(5, 0xffff), V(6, 0xffff), V(7, 0xffff), V(8, 0xffff), V(9, 1), V(11, 0) };

	CHECKOP(create(m, 130, 257, m257, N(m257)) == 0, "mapper 257");
	CHECKOP(create(m, 130, 258, m258, N(m258)) == 0, "mapper 258");
}

static void p_bridge(struct omci_mib *m)
{
	struct attrv b[] = { V(0, 1), V(1, 1), V(2, 1), V(3, 0xffff), V(4, 0x0f00), V(5, 0x0500), V(6, 0x0f00), V(7, 0) };

	CHECKOP(create(m, 45, 1, b, N(b)) == 0, "bridge 45");
}

static void p_bp(struct omci_mib *m)
{
	struct attrv b257[] = { V(0, 1), V(1, 1), V(2, 3), V(3, 257), V(4, 0), V(5, 1), V(6, 1), V(7, 1) };
	struct attrv b258[] = { V(0, 1), V(1, 2), V(2, 3), V(3, 258), V(4, 0), V(5, 1), V(6, 1), V(7, 1) };
	struct attrv b511[] = { V(0, 1), V(1, 31), V(2, 6), V(3, 4095), V(4, 0), V(5, 1), V(6, 1), V(7, 1) };
	struct attrv b8321[] = { V(0, 1), V(1, 33), V(2, 1), V(3, 257), V(4, 0), V(5, 1), V(6, 1), V(7, 1) };

	CHECKOP(create(m, 47, 257, b257, N(b257)) == 0, "bp 257");
	CHECKOP(create(m, 47, 258, b258, N(b258)) == 0, "bp 258");
	CHECKOP(create(m, 47, 511, b511, N(b511)) == 0, "bp 511");
	CHECKOP(create(m, 47, 8321, b8321, N(b8321)) == 0, "bp 8321");
}

static void p_filter(struct omci_mib *m)
{
	static const uint8_t l111[24] = { 0x00, 0x6f };
	static const uint8_t l10[24] = { 0x00, 0x0a };
	static const uint8_t l0[24] = { 0 };
	struct attrv f257[] = { { 0, 0, l111, 24 }, V(1, 0x10), V(2, 1) };
	struct attrv f258[] = { { 0, 0, l10, 24 }, V(1, 0x10), V(2, 1) };
	struct attrv f8321[] = { { 0, 0, l0, 24 }, V(1, 0), V(2, 0) };

	CHECKOP(create(m, 84, 257, f257, N(f257)) == 0, "filtro 257");
	CHECKOP(create(m, 84, 258, f258, N(f258)) == 0, "filtro 258");
	CHECKOP(create(m, 84, 8321, f8321, N(f8321)) == 0, "filtro 8321");
}

static const uint8_t RULES[4][16] = {
	{ 0xf8, 0, 0, 0, 0x88, 0, 0, 0, 0xc0, 0x0f, 0x80, 0, 0, 0x0f, 0x80, 0 },
	{ 0xf8, 0, 0, 0, 0xf8, 0, 0, 0, 0x00, 0x0f, 0x80, 0, 0, 0x00, 0x00, 0x50 },
	{ 0xf8, 0, 0, 0, 0xe8, 0, 0, 0, 0x00, 0x0f, 0x00, 0, 0, 0x0f, 0x00, 0 },
	{ 0xe8, 0, 0, 0, 0xe8, 0, 0, 0, 0x00, 0x0f, 0x00, 0, 0, 0x0f, 0x00, 0 },
};

static void p_extvlan(struct omci_mib *m)
{
	struct attrv e[] = { V(0, 2), V(6, 257) };
	struct attrv tp[] = { V(2, 0x8100), V(3, 0x8100), V(4, 0) };
	unsigned i;

	CHECKOP(create(m, 171, 61953, e, N(e)) == 0, "ext vlan");
	CHECKOP(setattr(m, 171, 61953, tp, N(tp)) == 0, "tpid");
	for (i = 0; i < 4; i++) {
		struct attrv r[] = { { 5, 0, RULES[i], 16 } };

		CHECKOP(setattr(m, 171, 61953, r, N(r)) == 0, "regla %u", i);
	}
}

static void provision(struct omci_mib *m)
{
	p_tcont(m);
	p_gem(m);
	p_iw(m);
	p_map(m);
	p_bridge(m);
	p_bp(m);
	p_filter(m);
	p_extvlan(m);
}

/* ---------------- verificación contra los volcados ---------------- */
static void expect_provisioned(const struct hw *h, int voice)
{
	const struct gpe_bridge_port_table *b;
	unsigned i, n;

	/* estado_gpe: gem cfg (gpix en orden de creación) */
	CHECK(h->gem_v[0] && h->gem[0].gem_port_id == 276 && h->gem[0].data_direction == 3 &&
	      !h->gem[0].gem_port_is_mc && h->gem[0].gem_port_enable, "gem 276");
	CHECK(h->gem_v[1] && h->gem[1].gem_port_id == 277 && h->gem[1].data_direction == 3 &&
	      !h->gem[1].gem_port_is_mc, "gem 277");
	CHECK(h->gem_v[2] && h->gem[2].gem_port_id == 4095 && h->gem[2].data_direction == 2 &&
	      h->gem[2].gem_port_is_mc, "gem 4095");
	CHECK(h->gem[0].gem_port_is_omci == 0 && h->gem[1].encryption_enable == 0, "gem omci/enc");
	n = 0;
	for (i = 0; i < 256; i++)
		n += h->gem_v[i];
	CHECK(n == 3, "3 gem ports, hay %u", n);

	/* gpe_pmapper: fila 0 = 257 (PCP5 -> gpix 1), fila 1 = 258 (PCP0 -> gpix 0) */
	CHECK(h->pm_v[0] && h->pm[0].valid && h->pm[0].unmarked_frame_option == 1 &&
	      h->pm[0].itp_id5 == 1 && h->pm[0].itp_id0 == 0xff && h->pm[0].itp_id1 == 0xff &&
	      h->pm[0].itp_id2 == 0xff && h->pm[0].itp_id3 == 0xff && h->pm[0].itp_id4 == 0xff &&
	      h->pm[0].itp_id6 == 0xff && h->pm[0].itp_id7 == 0xff, "pmapper 0");
	CHECK(h->pm_v[1] && h->pm[1].valid && h->pm[1].itp_id0 == 0 && h->pm[1].itp_id5 == 0xff &&
	      h->pm[1].itp_id7 == 0xff, "pmapper 1");
	CHECK(!h->pm_v[2], "sin pmapper 2");

	/* BP cfg 0..3 */
	b = &h->bp[0].gpe_bridge_port_tbl;
	CHECK(h->bp_v[0] && b->valid && b->tp_type == 2 && b->tp_pointer == 0 && b->bridge_index == 0 &&
	      b->tagging_filter_egress == 0 && b->tagging_filter_ingress == 0 &&
	      b->tagging_filter_egress_enable && b->tagging_filter_ingress_enable &&
	      b->ingress_color_marking == 3 && b->egress_color_marking == 0 && !b->umc_flood_disable &&
	      !b->uuc_flood_disable && !b->local_switching_enable && b->learning_enable &&
	      b->ingress_untagged_drop && b->egress_untagged_drop &&
	      b->forwarding_method == 0 && b->port_state == 0 &&
	      h->bp[0].gpe_learning_limitation_tbl.learning_limit == 1023, "bp 0");
	b = &h->bp[1].gpe_bridge_port_tbl;
	CHECK(h->bp_v[1] && b->valid && b->tp_type == 2 && b->tp_pointer == 1 &&
	      b->tagging_filter_egress == 1 && b->tagging_filter_ingress == 1 &&
	      b->tagging_filter_egress_enable && b->tagging_filter_ingress_enable &&
	      b->ingress_color_marking == 3 && !b->umc_flood_disable && !b->local_switching_enable &&
	      b->learning_enable && b->ingress_untagged_drop && b->egress_untagged_drop &&
	      h->bp[1].gpe_learning_limitation_tbl.learning_limit == 1023, "bp 1");
	b = &h->bp[2].gpe_bridge_port_tbl;
	CHECK(h->bp_v[2] && b->valid && b->tp_type == 3 && b->tp_pointer == 2 &&
	      !b->tagging_filter_egress_enable && !b->tagging_filter_ingress_enable &&
	      b->ingress_color_marking == 0 && b->umc_flood_disable && b->umc_flood_disable_ipv6 &&
	      !b->learning_enable && !b->local_switching_enable, "bp 2 (multicast, ITP = gpix 2)");
	b = &h->bp[3].gpe_bridge_port_tbl;
	CHECK(h->bp_v[3] && b->valid && b->tp_type == 0 && b->tp_pointer == 0 &&
	      !b->tagging_filter_egress_enable && !b->tagging_filter_ingress_enable &&
	      b->ingress_color_marking == 1 && !b->umc_flood_disable && b->learning_enable &&
	      !b->local_switching_enable && b->tagging_filter_egress == 0, "bp 3 (UNI, LAN 0)");
	CHECK(h->lan[0].base_queue_index == 0x80 && h->lan[0].interworking_index == 3,
	      "LAN0 usa cola 128 y BP3");
	if (voice) {
		b = &h->bp[4].gpe_bridge_port_tbl;
		CHECK(h->bp_v[4] && b->valid && b->tp_type == 0 && b->tp_pointer == 4 && b->bridge_index == 0 &&
		      b->ingress_color_marking == 1 && b->learning_enable && !b->local_switching_enable,
		      "bp 4 = voz (host, LAN 4)");
		CHECK(h->lan[4].valid && h->lan[4].base_queue_index == 0xa0 &&
		      h->lan[4].interworking_option == 0 && h->lan[4].interworking_index == 4,
		      "LAN4 usa VUNI0/cola 160 y BP4");
	} else {
		CHECK(!h->bp_v[4], "sin bp 4 antes de la voz");
	}
	CHECK(!h->bp_v[5], "sin bp 5");

	/* gpe_bridge: flooding 0x31 pristine / 0x71 con BP4; slots 0,4,5 -> BP3,BP0,BP1; slot 6 -> BP4 */
	CHECK(h->br_v[0], "bridge 0");
	CHECK(h->br[0].flooding_bridge_port_enable == (voice ? 0x71 : 0x31), "flooding 0x%x",
	      h->br[0].flooding_bridge_port_enable);
	CHECK(h->br[0].egress_bridge_port_index0 == 3 && h->br[0].egress_bridge_port_index4 == 0 &&
	      h->br[0].egress_bridge_port_index5 == 1 &&
	      h->br[0].egress_bridge_port_index6 == (voice ? 4 : 127) &&
	      h->br[0].egress_bridge_port_index1 == 127 && h->br[0].egress_bridge_port_index2 == 127 &&
	      h->br[0].egress_bridge_port_index3 == 127 && h->br[0].egress_bridge_port_index7 == 127 &&
	      h->br[0].egress_bridge_port_index15 == 127, "slots del bridge");
	CHECK(!h->br_v[1], "sin bridge 1");

	/* gpe_tagg + gpe_vlan: 0x20/0x24, pass_on_match, mask 0x0fff */
	CHECK(h->tf_v[0] && h->tf[0].pass_on_match_enable == 1 && h->tf[0].tagged_drop_enable == 0 &&
	      h->tf[0].tagged_pass_enable == 0 && h->tf[0].untagged_drop_enable == 0 &&
	      h->tf[0].tci_mask == 0x0fff && h->tf[0].vlan_table_index == 0x20, "tagg 0");
	CHECK(h->tf_v[1] && h->tf[1].pass_on_match_enable == 1 && h->tf[1].untagged_drop_enable == 0 &&
	      h->tf[1].tci_mask == 0x0fff && h->tf[1].vlan_table_index == 0x24, "tagg 1");
	CHECK(!h->tf_v[2], "sin tagg 2 (el filtro vacío de la UNI no escribe)");
	CHECK(h->vl[32].valid && h->vl[32].tci == 111 && h->vl[32].end, "vlan 32 = 111");
	CHECK(h->vl[36].valid && h->vl[36].tci == 10 && h->vl[36].end, "vlan 36 = 10");
	CHECK(!h->vl[33].valid && !h->vl[37].valid, "vlan 33/37 libres");

	/* gpe_fidass: 111 y 10 */
	CHECK(h->fid_n == 2 && h->fid[0] == 111 && h->fid[1] == 10, "fid assign");

	/* gpe_usgem / gpe_dsgem */
	CHECK(h->us_v[0] && h->us[0].valid && h->us[0].queue_marking_mode == 1 && h->us[0].egress_queue_index == 7,
	      "us gem 0 -> cola 7");
	CHECK(h->us_v[1] && h->us[1].valid && h->us[1].queue_marking_mode == 1 && h->us[1].egress_queue_index == 18,
	      "us gem 1 -> cola 18");
	CHECK(!h->us_v[2], "gem multicast sin fila US");
	CHECK(h->ds_v[0] && h->ds[0].valid && h->ds[0].bridge_port_index0 == 1 && h->ds[0].ingress_color_marking == 3 &&
	      h->ds[0].interworking_option == 6 && h->ds[0].queue_selection_mode == 1 &&
	      h->ds[0].egress_queue_offset == 7 && h->ds[0].gem_port_type == 0, "ds gem 0 -> BP1");
	CHECK(h->ds_v[1] && h->ds[1].valid && h->ds[1].bridge_port_index0 == 0 && h->ds[1].interworking_option == 6 &&
	      h->ds[1].egress_queue_offset == 7, "ds gem 1 -> BP0");
	CHECK(h->ds_v[2] && h->ds[2].valid && h->ds[2].bridge_port_index0 == 2 && h->ds[2].gem_port_type == 1 &&
	      h->ds[2].queue_selection_mode == 0, "ds gem 2 -> BP2 (multicast)");
	for (i = 0; i < 3; i++)
		CHECK(h->exc_v[i] && h->exc[i].ds_exception_profile == 5 && h->exc[i].us_exception_profile == 5 &&
		      h->ds[i].exception_profile == 5,
		      "exception profile gem %u", i);
	CHECK(h->us[0].exception_profile == 5 && h->us[1].exception_profile == 5,
	      "exception profile en la palabra US");

	/* T-CONT: alloc-id + camino plano (EPN = índice, sbid = 93+índice, 8 colas) */
	CHECK(h->tc_v[0] && h->tc[0].alloc_id == 1024 && h->tc[0].reg_egress_port == 0 &&
	      h->tc[0].pre_egress_port == 127, "tcont 0");
	CHECK(h->tc_v[2] && h->tc[2].alloc_id == 1025 && h->tc[2].reg_egress_port == 2, "tcont 2");
	CHECK(!h->tc_v[1], "tcont 1 sin asignar");
	CHECK(h->path_v[0] && h->path[0].num_ports == 1 && h->path[0].base_epn == 0 &&
	      h->path[0].base_sbid == ONU_GPE_SCHEDULER_INDEX_TCONT && h->path[0].base_qid == 0 &&
	      h->path[0].qid_per_sb == 8, "path tcont 0");
	CHECK(h->path_v[2] && h->path[2].num_ports == 1 && h->path[2].base_epn == 2 &&
	      h->path[2].base_sbid == ONU_GPE_SCHEDULER_INDEX_TCONT + 2 && h->path[2].base_qid == 16 &&
	      h->path[2].qid_per_sb == 8, "path tcont 2");
	CHECK(!h->path_v[1], "sin path tcont 1");
	CHECK(h->path[0].base_epn < ONU_GPE_UNI0_EGRESS_PORT_NUMBER &&
	      h->path[2].base_epn < ONU_GPE_OMCI_EGRESS_PORT &&
	      h->path[0].base_sbid != ONU_GPE_EPN_VUNI1 &&
	      h->path[2].base_sbid < ONU_GPE_SCHEDULER_INDEX_EXCEPTION &&
	      h->path[2].base_qid + 7 < 0x80u &&
	      h->path[0].base_qid != 0xa8u, "path T-CONT no pisa LCT/OMCI/excepción");

	/* gpe_vlanrule / gpe_vlantreatment: ingreso en 0..3, egreso en 64..66 */
	CHECK(h->ev_v[0] && h->ev[0].valid && h->ev[0].vlan_rule_table_pointer == 0 &&
	      h->ev[0].input_tpid == 0x8100 && h->ev[0].output_tpid == 0x8100, "ext vlan 0");
	CHECK(h->ev_v[1] && h->ev[1].vlan_rule_table_pointer == 64, "ext vlan 1");
	CHECK(h->ru[0].valid && !h->ru[0].end && !h->ru[0].def && !h->ru[0].two_enable && h->ru[0].one_enable &&
	      !h->ru[0].zero_enable && !h->ru[0].outer_vid_enable && !h->ru[0].outer_priority_enable, "regla 0");
	CHECK(h->ru[1].valid && !h->ru[1].end && h->ru[1].def && !h->ru[1].two_enable && !h->ru[1].one_enable &&
	      h->ru[1].zero_enable, "regla 1");
	CHECK(h->ru[2].valid && !h->ru[2].end && h->ru[2].def && !h->ru[2].two_enable && h->ru[2].one_enable &&
	      !h->ru[2].zero_enable, "regla 2");
	CHECK(h->ru[3].valid && h->ru[3].end && h->ru[3].def && h->ru[3].two_enable && !h->ru[3].one_enable &&
	      !h->ru[3].zero_enable, "regla 3");
	CHECK(h->tr[0].valid && h->tr[0].discard_enable && h->tr[0].inner_not_generate &&
	      h->tr[0].outer_not_generate && h->tr[0].taga_tpid_treatment == 4 &&
	      h->tr[0].tagb_tpid_treatment == 4 && h->tr[0].tagb_treatment == 15 &&
	      h->tr[0].taga_treatment == 15, "treatment 0");
	CHECK(h->tr[1].valid && !h->tr[1].discard_enable && h->tr[1].inner_not_generate &&
	      h->tr[1].outer_not_generate && h->tr[1].tagb_tpid_treatment == 4 &&
	      h->tr[1].tagb_vid_treatment == 10 && h->tr[1].tagb_treatment == 0 && h->tr[1].taga_treatment == 15,
	      "treatment 1 (agrega VID 10)");
	CHECK(h->tr[2].valid && h->tr[2].inner_not_generate && !h->tr[2].outer_not_generate &&
	      h->tr[2].tagb_treatment == 15 && h->tr[2].taga_treatment == 15, "treatment 2");
	CHECK(h->tr[3].valid && !h->tr[3].inner_not_generate && !h->tr[3].outer_not_generate &&
	      h->tr[3].tagb_treatment == 15 && h->tr[3].taga_treatment == 15 && !h->tr[3].discard_enable,
	      "treatment 3");
	/* egreso: la fila 64 le saca el VID 10 */
	CHECK(h->ru[64].valid && !h->ru[64].end && !h->ru[64].def && h->ru[64].one_enable &&
	      h->ru[64].outer_vid_enable && h->ru[64].outer_vid_filter == 10 &&
	      h->ru[64].outer_priority_enable && h->ru[64].outer_priority_filter == 0, "regla 64");
	CHECK(h->ru[65].valid && !h->ru[65].end && h->ru[65].def && h->ru[65].one_enable, "regla 65");
	CHECK(h->ru[66].valid && h->ru[66].end && h->ru[66].def && h->ru[66].two_enable, "regla 66");
	CHECK(!h->ru[67].valid, "sin regla 67");
	CHECK(h->tr[64].valid && h->tr[64].inner_not_generate && h->tr[64].outer_not_generate &&
	      h->tr[64].tagb_treatment == 15 && h->tr[64].taga_treatment == 15 && !h->tr[64].discard_enable,
	      "treatment 64 = strip VID 10");
	CHECK(h->tr[65].valid && h->tr[65].inner_not_generate && !h->tr[65].outer_not_generate, "treatment 65");
	CHECK(h->tr[66].valid && !h->tr[66].inner_not_generate && !h->tr[66].outer_not_generate, "treatment 66");

	/* lanport 0 */
	CHECK(h->lan[0].ext_vlan_enable_ingress == 1 && h->lan[0].ext_vlan_index_ingress == 0 &&
	      h->lan[0].ext_vlan_enable_egress == 1 && h->lan[0].ext_vlan_index_egress == 1 &&
	      h->lan[0].ext_vlan_incremental_enable == 1, "lan 0");
}

/* Las tablas VLAN / reglas / tratamientos no tienen borrado individual en el driver:
 * quedan entradas sin referencias. Se comparan sin ellas. */
static void hw_strip_stale(struct hw *h)
{
	memset(h->vl, 0, sizeof h->vl);
	memset(h->ru, 0, sizeof h->ru);
	memset(h->tr, 0, sizeof h->tr);
	/* no hay ioctl de borrado del camino plano: queda como las VLAN huérfanas */
	memset(h->path, 0, sizeof h->path);
	memset(h->path_v, 0, sizeof h->path_v);
}

/* El conjunto de FID no tiene orden propio. */
static void hw_sort_fid(struct hw *h)
{
	unsigned i, j;

	for (i = 1; i < h->fid_n; i++)
		for (j = i; j > 0 && h->fid[j - 1] > h->fid[j]; j--) {
			uint32_t t = h->fid[j];

			h->fid[j] = h->fid[j - 1];
			h->fid[j - 1] = t;
		}
}

static void hw_diff(const struct hw *a, const struct hw *b, const char *what)
{
#define D(m) if (memcmp(a->m, b->m, sizeof a->m)) fprintf(stderr, "  %s difiere: %s\n", what, #m)
	D(tc); D(tc_v); D(gem); D(gem_v); D(ds); D(us); D(ds_v); D(us_v); D(exc); D(exc_v); D(pm); D(pm_v);
	D(br); D(br_v); D(bp); D(bp_v); D(tf); D(tf_v); D(vl); D(ev); D(ev_v); D(ru); D(tr); D(lan); D(fid);
	D(path); D(path_v);
#undef D
}

static int hw_same(const struct hw *a, const struct hw *b, int ignore_stale, const char *what)
{
	struct hw x = *a, y = *b;
	int same;

	if (ignore_stale) {
		hw_strip_stale(&x);
		hw_strip_stale(&y);
	}
	hw_sort_fid(&x);
	hw_sort_fid(&y);
	same = memcmp(&x, &y, sizeof x) == 0;
	if (!same)
		hw_diff(&x, &y, what);
	return same;
}

static void hw_init_defaults(struct hw *h)
{
	unsigned i;

	for (i = 0; i < sizeof(h->lan) / sizeof(h->lan[0]); i++) {
		h->lan[i].default_bit30 = 1;
		h->lan[i].dot1_xstate = 1;
		h->lan[i].queue_marking_mode = 3;
	}
}

static void expect_empty(const struct hw *h)
{
	struct hw z;

	memset(&z, 0, sizeof z);
	hw_init_defaults(&z);
	CHECK(hw_same(h, &z, 1, "limpio"), "el GPE quedó limpio tras el desarmado");
}

/* ---------------- entorno ---------------- */
struct env {
	struct fake *f;
	struct omci_mib *m;
	struct omci_gpe *g;
};

static int env_open(struct env *e, const char *ini)
{
	struct gpe_io io;
	char err[128];

	memset(e, 0, sizeof *e);
	e->f = calloc(1, sizeof *e->f);
	if (e->f)
		hw_init_defaults(&e->f->hw);
	e->m = omci_mib_new();
	if (!e->f || !e->m || omci_mib_load_path(e->m, ini, err, sizeof err) != 0) {
		fprintf(stderr, "no se pudo cargar %s: %s\n", ini, err);
		return -1;
	}
	io.ctx = e->f;
	io.xchg = fake_xchg;
	e->g = omci_gpe_new(&io);
	if (!e->g)
		return -1;
	omci_gpe_attach(e->g, e->m);
	return 0;
}

static void env_close(struct env *e)
{
	omci_gpe_free(e->g);
	omci_mib_free(e->m);
	free(e->f);
}

static void forget_log(struct fake *f)
{
	f->nlog = 0;
}

/* capa de un ioctl, para verificar el orden de armado y desarmado */
static int layer_of(const struct logent *l)
{
	if (l->cmd == FIO_GPE_TCONT_SET || l->cmd == FIO_GPE_TCONT_DELETE ||
	    l->cmd == FIO_GPE_FLAT_EGRESS_PATH_CREATE)
		return 0;
	if (l->cmd == FIO_GPE_GEM_PORT_ADD || l->cmd == FIO_GPE_GEM_PORT_DELETE ||
	    l->cmd == FIO_GPE_GEM_PORT_SET || l->cmd == FIO_GPE_GEM_PORT_GET)
		return 1;
	if (l->tid == ONU_GPE_PMAPPER_TABLE_ID)
		return 2;
	if (l->cmd == FIO_GPE_TAGGING_FILTER_SET || l->tid == ONU_GPE_TAGGING_FILTER_TABLE_ID)
		return 3;
	if (l->cmd == FIO_GPE_VLAN_FID_ADD || l->cmd == FIO_GPE_VLAN_FID_DELETE)
		return 4;
	if (l->cmd == FIO_GPE_BRIDGE_PORT_CFG_SET || l->tid == ONU_GPE_BRIDGE_PORT_TABLE_ID)
		return 5;
	if (l->tid == ONU_GPE_BRIDGE_TABLE_ID)
		return 6;
	if (l->tid == ONU_GPE_DS_GEM_PORT_TABLE_ID || l->tid == ONU_GPE_US_GEM_PORT_TABLE_ID ||
	    l->cmd == FIO_GPE_ANI_EXCEPTION_CFG_SET)
		return 7;
	if (l->cmd == FIO_GPE_EXT_VLAN_SET || l->tid == ONU_GPE_EXTENDED_VLAN_TABLE_ID)
		return 8;
	if (l->tid == ONU_GPE_LAN_PORT_TABLE_ID)
		return 9;
	return -1;
}

static void check_order(const struct fake *f, int teardown, const char *what)
{
	int last = teardown ? 99 : -1;
	unsigned i;

	for (i = 0; i < f->nlog; i++) {
		int l;

		if (f->log[i].cmd == FIO_GPE_TABLE_ENTRY_GET || f->log[i].cmd == FIO_GPE_GEM_PORT_GET ||
		    f->log[i].cmd == FIO_GPE_TCONT_GET)
			continue;
		l = layer_of(&f->log[i]);
		/* La escritura del LAN para el BP UNI pertenece a la capa BP. */
		if (l == 9 && f->log[i].cmd == FIO_GPE_TABLE_ENTRY_SET) {
			unsigned j = i;
			while (j > 0 && f->log[j - 1].cmd == FIO_GPE_TABLE_ENTRY_GET)
				j--;
			if (j > 0 && f->log[j - 1].cmd == FIO_GPE_BRIDGE_PORT_CFG_SET)
				l = 5;
			else {
				j = i + 1;
				while (j < f->nlog && f->log[j].cmd == FIO_GPE_TABLE_ENTRY_GET)
					j++;
				if (j < f->nlog && f->log[j].tid == ONU_GPE_BRIDGE_PORT_TABLE_ID)
					l = 5;
			}
		}
		if (l < 0) {
			CHECK(0, "%s: ioctl sin capa (cmd %lx tid %u)", what, f->log[i].cmd, f->log[i].tid);
			continue;
		}
		if (teardown) {
			CHECK(l <= last, "%s: desarmado fuera de orden (capa %d tras %d)", what, l, last);
			last = l;
		} else {
			/* el armado de una sola operación puede mezclar capas entre operaciones;
			 * sólo se usa con un lote completo en orden de dependencia */
			CHECK(l >= last, "%s: armado fuera de orden (capa %d tras %d)", what, l, last);
			last = l;
		}
	}
}

/* ---------------- pruebas ---------------- */
static void test_provision(const char *ini)
{
	struct env e;
	struct hw first;

	if (env_open(&e, ini) != 0) {
		CHECK(0, "entorno");
		return;
	}
	/* 1. pristine (sin voz), como antes de crear BP4 */
	omci_gpe_voice_enable(e.g, 0);
	provision(e.m);
	CHECK(e.f->bad == 0, "ioctl inválidos: %u", e.f->bad);
	expect_provisioned(&e.f->hw, 0);
	CHECK(e.f->noop_writes == 0, "escrituras idénticas durante la provisión: %u", e.f->noop_writes);
	CHECK(!omci_mib_contains(e.m, 47, 259), "47/259 no está en el MIB");

	/* 2. voz: BP4 / LAN4 como estado interno */
	omci_gpe_voice_enable(e.g, 1);
	CHECK(omci_gpe_sync(e.g, e.m) == 0, "sync con voz");
	expect_provisioned(&e.f->hw, 1);
	CHECK(!omci_mib_contains(e.m, 47, 259), "47/259 sigue fuera del MIB");
	first = e.f->hw;

	/* 3. idempotencia: repetir Sets y syncs no escribe nada */
	{
		unsigned w0 = e.f->writes, c0 = e.f->calls;
		struct attrv same[] = { V(0, 1024) };
		struct attrv same_pm[] = { V(9, 1) };

		CHECKOP(setattr(e.m, 262, 0x8000, same, N(same)) == 0, "set idéntico");
		CHECKOP(setattr(e.m, 130, 257, same_pm, N(same_pm)) == 0, "set idéntico mapper");
		CHECK(omci_gpe_sync(e.g, e.m) == 0, "sync idéntico");
		CHECK(e.f->writes == w0, "sin escrituras nuevas (%u -> %u)", w0, e.f->writes);
		CHECK(e.f->calls == c0, "sin ioctl nuevos, ni lecturas (%u -> %u)", c0, e.f->calls);
	}

	/* 4. MIB reset desarma en orden inverso y deja el GPE limpio; la voz no sobrevive sin bridge */
	forget_log(e.f);
	CHECK(mib_reset(e.m) == 0, "mib reset");
	expect_empty(&e.f->hw);
	check_order(e.f, 1, "reset");
	CHECK(e.f->bad == 0 && e.f->noop_writes == 0, "reset sin ioctl inválidos/idénticos");

	/* 5. reprovisionar tras el reset: estado idéntico al primero y la voz se repone sola */
	provision(e.m);
	CHECK(e.f->bad == 0, "ioctl inválidos tras el reset: %u", e.f->bad);
	CHECK(hw_same(&e.f->hw, &first, 0, "reprov"), "reprovisión idéntica a la primera");
	expect_provisioned(&e.f->hw, 1);
	CHECK(!omci_mib_contains(e.m, 47, 259), "47/259 fuera del MIB tras reprovisionar");
	/* el reset no borra el camino (no hay ioctl); al reprovisionar se reescribe igual */
	CHECK(e.f->noop_writes == 2, "sólo los dos caminos T-CONT se reescriben idénticos: %u",
	      e.f->noop_writes);

	/* 6. voz apagada: BP4 y su slot desaparecen */
	omci_gpe_voice_enable(e.g, 0);
	CHECK(omci_gpe_sync(e.g, e.m) == 0, "sync sin voz");
	expect_provisioned(&e.f->hw, 0);
	env_close(&e);
}

static void test_arm_order(const char *ini)
{
	struct env e;

	if (env_open(&e, ini) != 0) {
		CHECK(0, "entorno");
		return;
	}
	omci_gpe_voice_enable(e.g, 1);
	provision(e.m);
	/* tras la provisión, un sync completo desde cero (mismo estado) en orden de dependencia */
	expect_provisioned(&e.f->hw, 1);
	{
		struct env e2;

		if (env_open(&e2, ini) == 0) {
			/* mismo MIB provisionado sin hook, GPE virgen: cargar todo de una vez.
			 * La voz ya no es el default: hay que pedirla, como en el entorno de afuera. */
			omci_gpe_voice_enable(e2.g, 1);
			omci_mib_set_hook(e2.m, NULL);
			provision(e2.m);
			CHECK(e2.f->calls == 0, "sin hook no hay ioctl");
			omci_gpe_attach(e2.g, e2.m);
			CHECK(omci_gpe_sync(e2.g, e2.m) == 0, "sync completo");
			check_order(e2.f, 0, "armado completo");
			expect_provisioned(&e2.f->hw, 1);
			CHECK(e2.f->bad == 0 && e2.f->noop_writes == 0, "armado completo limpio");
			env_close(&e2);
		}
	}
	env_close(&e);
}

/* Orden de creación arbitrario: bridge port antes del bridge, mapper antes que el IW, etc. */
static void test_out_of_order(const char *ini)
{
	struct env e;
	struct env ref;

	if (env_open(&ref, ini) != 0 || env_open(&e, ini) != 0) {
		CHECK(0, "entorno");
		return;
	}
	provision(ref.m);

	/* al revés: ext vlan, filtros, BP, IW, mapper, GEM, T-CONT y recién al final el bridge
	 * (así todas las cadenas se completan juntas y los índices coinciden con la referencia) */
	p_extvlan(e.m);
	CHECK(e.f->bad == 0, "ext vlan sola (la UNI ya existe en el baseline) sin ioctl inválidos");
	p_filter(e.m);
	p_bp(e.m);
	p_map(e.m);
	p_gem(e.m);
	p_tcont(e.m);
	{
		struct attrv i277[] = { V(0, 277), V(1, 5), V(2, 257), V(3, 0), V(6, 0x0fff) };
		struct attrv i276[] = { V(0, 276), V(1, 5), V(2, 258), V(3, 0), V(6, 0x0fff) };

		CHECKOP(create(e.m, 266, 277, i277, N(i277)) == 0, "iw 277");
		CHECKOP(create(e.m, 266, 276, i276, N(i276)) == 0, "iw 276");
	}
	p_bridge(e.m);
	CHECK(e.f->bad == 0, "ioctl inválidos: %u", e.f->bad);
	CHECK(e.f->noop_writes == 0, "escrituras idénticas: %u", e.f->noop_writes);
	/* los gpix dependen del orden de creación de los GEM (aquí el mismo), el resto debe coincidir */
	CHECK(hw_same(&e.f->hw, &ref.f->hw, 0, "orden"), "mismo estado final sin importar el orden");

	/* diferido de verdad: BP de mapper sin el mapper no escribe el BP */
	env_close(&e);
	if (env_open(&e, ini) == 0) {
		unsigned i, bpw = 0;

		p_bridge(e.m);
		p_bp(e.m);
		for (i = 0; i < e.f->nlog; i++)
			if (e.f->log[i].cmd == FIO_GPE_BRIDGE_PORT_CFG_SET)
				bpw++;
		CHECK(bpw == 1, "sólo el BP de la UNI (cadena completa) se escribe; mapper y multicast quedan diferidos (%u)", bpw);
		env_close(&e);
	}
	env_close(&ref);
}

static void test_failures(const char *ini)
{
	struct env e;
	unsigned k, total;
	struct hw before;
	unsigned long saved_calls;

	if (env_open(&e, ini) != 0) {
		CHECK(0, "entorno");
		return;
	}
	omci_gpe_voice_enable(e.g, 0);
	p_tcont(e.m);
	p_gem(e.m);
	p_iw(e.m);
	p_map(e.m);
	p_bridge(e.m);
	p_filter(e.m);
	/* BP 257, 258, 511 y la UNI quedan para provocar fallos en la última pieza */
	{
		struct attrv b257[] = { V(0, 1), V(1, 1), V(2, 3), V(3, 257), V(4, 0), V(5, 1), V(6, 1), V(7, 1) };
		struct attrv b258[] = { V(0, 1), V(1, 2), V(2, 3), V(3, 258), V(4, 0), V(5, 1), V(6, 1), V(7, 1) };
		struct attrv b511[] = { V(0, 1), V(1, 31), V(2, 6), V(3, 4095), V(4, 0), V(5, 1), V(6, 1), V(7, 1) };
		struct attrv b8321[] = { V(0, 1), V(1, 33), V(2, 1), V(3, 257), V(4, 0), V(5, 1), V(6, 1), V(7, 1) };

		CHECKOP(create(e.m, 47, 257, b257, N(b257)) == 0, "bp 257");
		CHECKOP(create(e.m, 47, 258, b258, N(b258)) == 0, "bp 258");
		CHECKOP(create(e.m, 47, 511, b511, N(b511)) == 0, "bp 511");
		before = e.f->hw;
		saved_calls = e.f->calls;
		/* cuántos ioctl cuesta crear la UNI, que arma BP + bridge + ext vlan no hay: sólo BP+bridge */
		CHECKOP(create(e.m, 47, 8321, b8321, N(b8321)) == 0, "bp 8321");
		total = (unsigned)(e.f->calls - saved_calls);
		CHECK(total >= 2, "la UNI cuesta %u ioctl", total);
		CHECKOP(delete_me(e.m, 47, 8321) == 0, "borrar la UNI");
		CHECK(memcmp(&e.f->hw, &before, sizeof before) == 0, "tras borrar la UNI vuelve al estado previo");
		for (k = 1; k <= total; k++) {
			int rc;

			e.f->calls = 0;
			e.f->fail_at = k;
			rc = create(e.m, 47, 8321, b8321, N(b8321));
			e.f->fail_at = 0;
			CHECK(rc != 0, "fallo en el ioctl %u: debe rechazar (rc %d)", k, rc);
			CHECK(!omci_mib_contains(e.m, 47, 8321), "fallo %u: el ME no queda en el MIB", k);
			CHECK(memcmp(&e.f->hw, &before, sizeof before) == 0, "fallo %u: el GPE vuelve al estado previo", k);
			CHECK(e.f->bad == 0, "fallo %u: ioctl inválido", k);
		}
		e.f->calls = 0;
		CHECKOP(create(e.m, 47, 8321, b8321, N(b8321)) == 0, "tras los fallos el Create anda");
	}
	/* fallo a mitad del desarmado del reset: nada queda a medias; el siguiente evento lo repara */
	{
		struct hw full;
		unsigned t2;

		(void)full;
		before = e.f->hw;
		saved_calls = e.f->calls;
		omci_gpe_sync(e.g, e.m);
		CHECK(mib_reset(e.m) == 0, "reset");
		t2 = (unsigned)(e.f->calls - saved_calls);
		expect_empty(&e.f->hw);
		CHECK(t2 > 4, "el reset desarma varias piezas (%u ioctl)", t2);
	}
	env_close(&e);

	/* fallos barriendo el reset completo sobre una provisión entera */
	for (k = 1; k < 80; k++) {
		struct hw full;
		int rc;
		unsigned t;

		if (env_open(&e, ini) != 0)
			return;
		omci_gpe_voice_enable(e.g, 0);
		provision(e.m);
		full = e.f->hw;
		e.f->calls = 0;
		e.f->fail_at = k;
		rc = mib_reset(e.m);
		t = e.f->calls;
		e.f->fail_at = 0;
		CHECK(rc == 0, "reset responde");
		if (t < k) { /* k superó el costo del reset: ya no hay más fallos que barrer */
			expect_empty(&e.f->hw);
			env_close(&e);
			break;
		}
		CHECK(hw_same(&e.f->hw, &full, 0, "reset"), "reset con fallo en %u: el GPE queda como estaba", k);
		CHECK(e.f->bad == 0, "reset con fallo en %u: ioctl inválido", k);
		CHECK(omci_gpe_sync(e.g, e.m) == 0, "el siguiente evento reintenta");
		expect_empty(&e.f->hw);
		env_close(&e);
	}
}

/* Barrido: para cada trama de la provisión y cada ioctl que cuesta, hacerlo fallar.
 * La trama debe rechazarse, el MIB no debe cambiar y el GPE debe quedar como estaba. */
static void test_sweep(const char *ini)
{
	struct env a;
	unsigned costs[256], nops, n, k, tested = 0;

	if (env_open(&a, ini) != 0) {
		CHECK(0, "entorno");
		return;
	}
	omci_gpe_voice_enable(a.g, 1);
	g_f = a.f;
	g_op = 0;
	g_fail_op = ~0u;
	provision(a.m);
	nops = g_op;
	memcpy(costs, g_costs, sizeof costs);
	env_close(&a);
	for (n = 0; n < nops; n++) {
		for (k = 1; k <= costs[n]; k++) {
			struct env e;

			if (env_open(&e, ini) != 0)
				return;
			omci_gpe_voice_enable(e.g, 1);
			g_f = e.f;
			g_op = 0;
			g_fail_op = n;
			g_sweep_op = n;
			g_fail_k = k;
			g_last = n;
			g_fail_seen_rc = -1;
			provision(e.m);
			g_last = ~0u;
			g_sweep_op = ~0u;
			CHECK(g_fail_seen_rc > 0, "trama %u, fallo en ioctl %u: debe rechazarse (rc %d)", n, k,
			      g_fail_seen_rc);
			CHECK(hw_same(&e.f->hw, &g_pre, 1, "barrido"),
			      "trama %u, fallo en ioctl %u: el GPE vuelve al estado previo", n, k);
			CHECK(omci_mib_len(e.m) == g_pre_len, "trama %u, fallo %u: el MIB no cambia", n, k);
			CHECK(e.f->bad == 0, "trama %u, fallo %u: ioctl inválido", n, k);
			tested++;
			env_close(&e);
		}
	}
	g_f = NULL;
	g_fail_op = ~0u;
	g_last = ~0u;
	CHECK(tested > 20, "el barrido recorrió %u casos", tested);
}

static void test_rejections(const char *ini)
{
	struct env e;
	struct hw before;

	if (env_open(&e, ini) != 0) {
		CHECK(0, "entorno");
		return;
	}
	provision(e.m);
	before = e.f->hw;
	{
		struct attrv iw0[] = { V(0, 276), V(1, 0), V(2, 258), V(3, 0), V(6, 0x0fff) };
		struct attrv bad_tp[] = { V(0, 1), V(1, 9), V(2, 7), V(3, 1), V(4, 0), V(5, 1), V(6, 1), V(7, 1) };
		struct attrv bad_gem[] = { V(0, 300), V(1, 0x8000), V(2, 7), V(3, 0x8007), V(4, 0), V(6, 0), V(8, 0) };
		struct attrv bad_op[] = { V(1, 0x55) };

		CHECKOP(create(e.m, 266, 300, iw0, N(iw0)) == OMCI_RC_PARAMETER, "IW opción 0 no soportada");
		CHECKOP(create(e.m, 47, 300, bad_tp, N(bad_tp)) == OMCI_RC_PARAMETER, "TP type 7 no soportado");
		CHECKOP(create(e.m, 268, 300, bad_gem, N(bad_gem)) == OMCI_RC_PARAMETER, "dirección 7");
		CHECKOP(setattr(e.m, 84, 257, bad_op, N(bad_op)) == OMCI_RC_PARAMETER, "operación de filtro 0x55");
		CHECK(!omci_mib_contains(e.m, 266, 300) && !omci_mib_contains(e.m, 47, 300) &&
		      !omci_mib_contains(e.m, 268, 300), "los rechazados no quedan en el MIB");
		{
			size_t len = 0;
			const uint8_t *op = omci_mib_scalar(e.m, 84, 257, 1, &len);

			CHECK(op && op[0] == 0x10, "el Set rechazado se deshizo en el MIB");
		}
	}
	CHECK(memcmp(&e.f->hw, &before, sizeof before) == 0, "los rechazos no tocan el GPE");
	CHECK(e.f->bad == 0, "ioctl inválidos");
	/* borrar un GEM CTP en uso: el mapper deja de estar completo, todo lo dependiente se desarma */
	CHECKOP(delete_me(e.m, 266, 277) == 0, "borrar IW 277");
	CHECK(!e.f->hw.pm_v[0] && !e.f->hw.bp_v[0], "sin IW, el mapper 257 y su BP se retiran");
	CHECK(e.f->hw.pm_v[1] && e.f->hw.bp_v[1], "el otro mapper sigue");
	env_close(&e);
}

/* ---------------- G13: cableado en el daemon, flag y límite de tasa ---------------- */
static int64_t g_clock_ms;
static int64_t fake_now(void *ctx)
{
	(void)ctx;
	return g_clock_ms;
}

static unsigned g_log_degr;
static void count_log(void *ctx, const char *line)
{
	(void)ctx;
	if (strstr(line, "DEGRADED"))
		g_log_degr++;
}

/* Replica el cableado de main.c: gpe_apply=0 no crea ni adjunta el motor. */
static int wire_open(struct env *e, const char *ini, int apply, unsigned max, unsigned win,
		     struct omcid *d, struct omcid_cfg *cfg, struct onu_hw *hw,
		     struct omci_sink *sink)
{
	struct gpe_io io;
	char err[128];

	memset(e, 0, sizeof *e);
	e->f = calloc(1, sizeof *e->f);
	if (e->f)
		hw_init_defaults(&e->f->hw);
	e->m = omci_mib_new();
	if (!e->f || !e->m || omci_mib_load_path(e->m, ini, err, sizeof err) != 0)
		return -1;
	memset(cfg, 0, sizeof *cfg);
	memset(hw, 0, sizeof *hw);
	omcid_init(d, cfg, hw, e->m);
	g_clock_ms = 1000000;
	g_log_degr = 0;
	sink->record = count_log;
	sink->ctx = NULL;
	if (!apply)
		return 0;
	io.ctx = e->f;
	io.xchg = fake_xchg;
	e->g = omci_gpe_new(&io);
	if (!e->g)
		return -1;
	omci_gpe_set_limit(e->g, max, win);
	omci_gpe_set_clock(e->g, fake_now, NULL);
	omci_gpe_set_sink(e->g, sink);
	omci_gpe_attach(e->g, e->m);
	omcid_set_gpe(d, e->g);
	return 0;
}

static void status_of(const struct omcid *d, char *buf, size_t cap)
{
	omcid_status_json(d, buf, cap);
}

static void expect_tcont_path_seq(const struct fake *f, unsigned from, unsigned to, const char *what)
{
	unsigned i, nset = 0, npath = 0;
	int pending = -1;

	for (i = from; i < to && i < f->nlog; i++) {
		if (f->log[i].cmd == FIO_GPE_FLAT_EGRESS_PATH_CREATE) {
			CHECK(pending < 0, "%s: path sin TCONT_SET previo cerrado", what);
			pending = (int)f->log[i].idx;
			CHECK(f->log[i].tid == ONU_GPE_SCHEDULER_INDEX_TCONT + f->log[i].idx,
			      "%s: sbid %u para EPN %u", what, f->log[i].tid, f->log[i].idx);
			npath++;
		} else if (f->log[i].cmd == FIO_GPE_TCONT_SET) {
			CHECK(pending >= 0, "%s: TCONT_SET sin path", what);
			CHECK((unsigned)pending == f->log[i].idx, "%s: path EPN %d / set idx %u", what,
			      pending, f->log[i].idx);
			pending = -1;
			nset++;
		}
	}
	CHECK(pending < 0, "%s: path sin TCONT_SET al final", what);
	CHECK(npath == nset && npath >= 2, "%s: %u paths / %u sets", what, npath, nset);
}

/* --voice-bp y el respawn sin voz. have vacío no alcanza para bajar el BP 4. */
static void test_voice_cfg(const char *ini)
{
	struct env e;
	struct gpe_io io;
	unsigned calls;

	CHECK(omci_gpe_arm(NULL, 1, 1) == -1, "arm sin motor");
	if (env_open(&e, ini) != 0) {
		CHECK(0, "entorno");
		return;
	}
	CHECK(omci_gpe_arm(e.g, 1, 0) == 0, "arm con voz");
	provision(e.m);
	expect_provisioned(&e.f->hw, 1);
	env_close(&e);

	/* El proceso anterior dejó BP 4 y LAN 4. El nuevo objeto no los tiene
	 * en have: un sync no los baja. El arm de respawn escribe valid=0. */
	if (env_open(&e, ini) != 0) {
		CHECK(0, "entorno");
		return;
	}
	omci_gpe_voice_enable(e.g, 1);
	provision(e.m);
	e.f->hw.lan[4].valid = 1;
	e.f->hw.lan[4].exception_profile = 3;
	CHECK(e.f->hw.bp_v[4] && e.f->hw.bp[4].gpe_bridge_port_tbl.valid, "quedó el BP 4");
	omci_gpe_free(e.g);
	io.ctx = e.f;
	io.xchg = fake_xchg;
	e.g = omci_gpe_new(&io);
	CHECK(e.g != NULL, "gpe de respawn");
	omci_gpe_attach(e.g, e.m);
	CHECK(omci_gpe_sync(e.g, e.m) == 0, "sync con have vacío");
	CHECK(e.f->hw.bp_v[4] && e.f->hw.bp[4].gpe_bridge_port_tbl.valid,
	      "have vacío no borra el BP 4");
	CHECK(e.f->hw.lan[4].valid == 1 && e.f->hw.lan[4].exception_profile == 3,
	      "el sync no toca el LAN 4");
	CHECK(omci_gpe_arm(e.g, 0, 1) == 0, "arm de respawn sin voz");
	CHECK(!e.f->hw.bp_v[4] && !e.f->hw.bp[4].gpe_bridge_port_tbl.valid, "BP 4 valid=0");
	CHECK(!e.f->hw.lan[4].valid && e.f->hw.lan[4].exception_profile == 3,
	      "LAN 4 valid=0 y el resto de la fila queda");
	CHECK(e.f->hw.bp_v[0] && e.f->hw.bp[0].gpe_bridge_port_tbl.valid, "el BP 0 sigue");
	env_close(&e);

	/* Respawn con la voz pedida: no se invalida lo heredado. */
	if (env_open(&e, ini) != 0) {
		CHECK(0, "entorno");
		return;
	}
	e.f->hw.bp[4].index = 4;
	e.f->hw.bp[4].gpe_bridge_port_tbl.valid = 1;
	e.f->hw.bp[4].gpe_bridge_port_tbl.tp_pointer = 4;
	e.f->hw.bp_v[4] = 1;
	e.f->hw.lan[4].valid = 1;
	calls = e.f->calls;
	CHECK(omci_gpe_arm(e.g, 1, 1) == 0, "arm con voz en respawn");
	CHECK(e.f->calls == calls, "con voz no se lee ni se escribe el barrido");
	CHECK(e.f->hw.bp_v[4] && e.f->hw.bp[4].gpe_bridge_port_tbl.valid && e.f->hw.lan[4].valid,
	      "la voz pedida conserva BP 4 y LAN 4");
	env_close(&e);

	/* Frío: gpe_init ya vació las tablas. Respawn sin resto: sólo lecturas. */
	if (env_open(&e, ini) != 0) {
		CHECK(0, "entorno");
		return;
	}
	CHECK(omci_gpe_arm(e.g, 0, 0) == 0, "arm en frío");
	CHECK(e.f->calls == 0 && e.f->writes == 0, "frío sin ioctl");
	CHECK(omci_gpe_arm(e.g, 0, 1) == 0, "respawn sin resto de voz");
	CHECK(e.f->writes == 0, "valid ya 0: no se reescribe");
	CHECK(e.f->calls == 2, "se leen BP 4 y LAN 4, hay %u ioctl", e.f->calls);
	env_close(&e);

	/* Un GET fallido del BP no saltea el LAN. */
	if (env_open(&e, ini) != 0) {
		CHECK(0, "entorno");
		return;
	}
	e.f->hw.lan[4].valid = 1;
	e.f->hw.lan[4].exception_profile = 3;
	e.f->fail_at = e.f->calls + 1;
	CHECK(omci_gpe_arm(e.g, 0, 1) != 0, "GET del BP 4 falla");
	CHECK(!e.f->hw.lan[4].valid && e.f->hw.lan[4].exception_profile == 3,
	      "con el GET del BP fallido se baja el LAN 4");
	env_close(&e);

	/* Sin lectura del LAN no se inventa una fila en cero. */
	if (env_open(&e, ini) != 0) {
		CHECK(0, "entorno");
		return;
	}
	e.f->hw.lan[4].valid = 1;
	e.f->hw.lan[4].exception_profile = 3;
	e.f->fail_at = e.f->calls + 2;
	CHECK(omci_gpe_arm(e.g, 0, 1) != 0, "GET del LAN 4 falla");
	CHECK(e.f->hw.lan[4].valid == 1 && e.f->hw.lan[4].exception_profile == 3,
	      "sin GET no se inventa un LAN 4 en cero");
	CHECK(e.f->writes == 0, "el GET fallido no escribe");
	env_close(&e);
}

static void test_tcont_egress(const char *ini)
{
	struct env e;
	struct gpe_io io;
	unsigned n0, i, npath = 0;
	struct hw snap;

	if (env_open(&e, ini) != 0) {
		CHECK(0, "entorno");
		return;
	}
	omci_gpe_voice_enable(e.g, 1);
	provision(e.m);
	expect_provisioned(&e.f->hw, 1);
	expect_tcont_path_seq(e.f, 0, e.f->nlog, "provisión");
	for (i = 0; i < e.f->nlog; i++)
		if (e.f->log[i].cmd == FIO_GPE_FLAT_EGRESS_PATH_CREATE)
			npath++;
	CHECK(npath == 2, "dos caminos (T-CONT 0 y 2), hay %u", npath);
	CHECK(e.f->hw.path[0].base_epn != 64 && e.f->hw.path[0].base_epn != 67 &&
	      e.f->hw.path[0].base_epn != 69 && e.f->hw.path[0].base_sbid != 126 &&
	      e.f->hw.path[0].base_qid != 254 && e.f->hw.path[0].base_qid != 0xa8 &&
	      e.f->hw.path[0].base_qid != 0x80 && e.f->hw.path[0].base_qid != 0x98,
	      "T-CONT 0 no usa números LCT/OMCI");
	CHECK(e.f->hw.us[0].egress_queue_index == 7 && e.f->hw.us[1].egress_queue_index == 18,
	      "GEM US cuelgan de las colas del camino (7 = T-CONT0 hoja7, 18 = T-CONT2 hoja2)");

	/* respawn: have vacío, el GPE ya programado; se reescriben path + TCONT_SET.
	 * El fake de FID_ADD acumula (no es parte de este slice); se comparan T-CONT,
	 * camino y colas US, que son lo que el respawn tiene que dejar igual. */
	snap = e.f->hw;
	n0 = e.f->nlog;
	omci_gpe_free(e.g);
	io.ctx = e.f;
	io.xchg = fake_xchg;
	e.g = omci_gpe_new(&io);
	CHECK(e.g != NULL, "gpe respawn");
	omci_gpe_attach(e.g, e.m);
	CHECK(omci_gpe_sync(e.g, e.m) == 0, "sync respawn");
	CHECK(memcmp(e.f->hw.tc, snap.tc, sizeof snap.tc) == 0 &&
	      memcmp(e.f->hw.tc_v, snap.tc_v, sizeof snap.tc_v) == 0 &&
	      memcmp(e.f->hw.path, snap.path, sizeof snap.path) == 0 &&
	      memcmp(e.f->hw.path_v, snap.path_v, sizeof snap.path_v) == 0 &&
	      memcmp(e.f->hw.us, snap.us, sizeof snap.us) == 0 &&
	      memcmp(e.f->hw.us_v, snap.us_v, sizeof snap.us_v) == 0,
	      "respawn deja T-CONT, camino y colas US iguales");
	expect_tcont_path_seq(e.f, n0, e.f->nlog, "respawn");
	npath = 0;
	for (i = n0; i < e.f->nlog; i++)
		if (e.f->log[i].cmd == FIO_GPE_FLAT_EGRESS_PATH_CREATE)
			npath++;
	CHECK(npath == 2, "respawn reescribe los dos caminos (%u)", npath);
	env_close(&e);
}

static void test_wiring(const char *ini)
{
	struct env e;
	struct omcid d;
	struct omcid_cfg cfg;
	struct onu_hw hw;
	struct omci_sink sink;
	struct omci_gpe_stats st;
	char js[512], want[160];
	unsigned w_full, w_teardown;

	/* flag ON: provisión completa == volcado objetivo */
	CHECK(wire_open(&e, ini, 1, GPE_DEF_MAX_WRITES, GPE_DEF_WINDOW_S, &d, &cfg, &hw, &sink) == 0, "wire on");
	provision(e.m);
	CHECK(e.f->bad == 0 && e.f->noop_writes == 0, "ioctl inválidos/idénticos");
	expect_provisioned(&e.f->hw, 0);
	w_full = e.f->wr_cmds;
	omci_gpe_stats(e.g, &st);
	CHECK(st.writes == e.f->wr_cmds && st.writes > 0 && !st.degraded && st.blocked == 0,
	      "contadores on: %u/%u", st.writes, e.f->wr_cmds);
	status_of(&d, js, sizeof js);
	snprintf(want, sizeof want, "\"gpe_apply\":true,\"gpe_writes\":%u,", w_full);
	CHECK(strstr(js, want) && strstr(js, "\"gpe_degraded\":false"), "status on: %s", js);
	CHECK(strlen(js) < sizeof d.last_json, "status cabe en last_json");
	forget_log(e.f);
	CHECK(mib_reset(e.m) == 0, "reset");
	expect_empty(&e.f->hw);
	check_order(e.f, 1, "reset (cableado)");
	w_teardown = e.f->wr_cmds - w_full;
	provision(e.m);
	expect_provisioned(&e.f->hw, 0);
	/* el límite por defecto cubre provisión + reset + reprovisión con holgura (x2) */
	CHECK(e.f->wr_cmds * 2 <= GPE_DEF_MAX_WRITES,
	      "límite por defecto %u insuficiente para %u escrituras", GPE_DEF_MAX_WRITES, e.f->wr_cmds);
	fprintf(stderr, "G13: provisión=%u escrituras, reset=%u, total=%u (límite def. %u/%u s)\n",
		w_full, w_teardown, e.f->wr_cmds, GPE_DEF_MAX_WRITES, GPE_DEF_WINDOW_S);
	env_close(&e);

	/* flag OFF: cero ioctl GPE, estado sin gpe */
	CHECK(wire_open(&e, ini, 0, 0, 0, &d, &cfg, &hw, &sink) == 0, "wire off");
	provision(e.m);
	CHECK(mib_reset(e.m) == 0, "reset off");
	provision(e.m);
	CHECK(e.f->calls == 0 && e.f->writes == 0, "flag off: %u ioctl GPE", e.f->calls);
	status_of(&d, js, sizeof js);
	CHECK(strstr(js, "\"gpe_apply\":false,\"gpe_writes\":0,\"gpe_ioctls\":0,\"gpe_blocked\":0,"
			 "\"gpe_degraded\":false"), "status off: %s", js);
	env_close(&e);
}

static void test_rate_limit(const char *ini)
{
	struct env e;
	struct omcid d;
	struct omcid_cfg cfg;
	struct onu_hw hw;
	struct omci_sink sink;
	struct omci_gpe_stats st;
	char js[512];
	unsigned w;

	/* exceso: 12 escrituras por ventana de 60 s, la provisión necesita más */
	CHECK(wire_open(&e, ini, 1, 12, 60, &d, &cfg, &hw, &sink) == 0, "wire limit");
	g_sweep_op = 0; /* las tramas rechazadas son lo esperado */
	provision(e.m);
	g_sweep_op = ~0u;
	omci_gpe_stats(e.g, &st);
	CHECK(st.degraded == 1, "debe degradarse");
	CHECK(e.f->wr_cmds == 12 && st.writes == 12, "ninguna escritura sobre el límite: %u", e.f->wr_cmds);
	CHECK(st.blocked > 0, "bloqueadas > 0");
	CHECK(g_log_degr == 1, "un solo log de degradación: %u", g_log_degr);
	status_of(&d, js, sizeof js);
	CHECK(strstr(js, "\"gpe_degraded\":true") && strstr(js, "\"gpe_apply\":true") &&
	      strstr(js, "\"gpe_writes\":12,"), "status degradado: %s", js);
	/* within the same window: still throttled -> PROCESSING_ERROR and zero driver calls */
	w = e.f->calls;
	CHECK(omci_gpe_sync(e.g, e.m) == OMCI_RC_PROCESSING, "sync throttled = PROCESSING");
	CHECK(e.f->calls == w, "throttled: cero ioctl (%u -> %u)", w, e.f->calls);
	omci_gpe_stats(e.g, &st);
	CHECK(st.degraded == 1, "throttled dentro de ventana");
	/* after window elapses: auto-recovers cleanly */
	g_clock_ms += 61 * 1000;
	CHECK(mib_reset(e.m) == 0, "reset tras ventana");
	omci_gpe_stats(e.g, &st);
	CHECK(st.degraded == 0, "recuperado tras vencer la ventana");
	g_sweep_op = ~0u;
	omci_gpe_set_limit(e.g, 0, 60);
	provision(e.m);
	expect_provisioned(&e.f->hw, 0);
	env_close(&e);

	/* la ventana rueda: el mismo ritmo repartido en ventanas no dispara el corte */
	CHECK(wire_open(&e, ini, 1, 40, 10, &d, &cfg, &hw, &sink) == 0, "wire window");
	{
		struct omci_mib *m = e.m;
		p_tcont(m); g_clock_ms += 11000;
		p_gem(m); g_clock_ms += 11000;
		p_iw(m); g_clock_ms += 11000;
		p_map(m); g_clock_ms += 11000;
		p_bridge(m); g_clock_ms += 11000;
		p_bp(m); g_clock_ms += 11000;
		p_filter(m); g_clock_ms += 11000;
		p_extvlan(m);
	}
	omci_gpe_stats(e.g, &st);
	CHECK(!st.degraded && st.blocked == 0, "con ventanas separadas no se degrada");
	expect_provisioned(&e.f->hw, 0);
	env_close(&e);

	/* límite 0 = sin límite */
	CHECK(wire_open(&e, ini, 1, 0, 60, &d, &cfg, &hw, &sink) == 0, "wire nolimit");
	provision(e.m);
	omci_gpe_stats(e.g, &st);
	CHECK(!st.degraded, "sin límite no se degrada");
	expect_provisioned(&e.f->hw, 0);
	env_close(&e);
}

static void seed_tcont(struct hw *h, uint32_t idx, uint32_t alloc, uint32_t reg, uint32_t pre)
{
	memset(&h->tc[idx], 0, sizeof h->tc[idx]);
	h->tc[idx].tcont_idx = idx;
	h->tc[idx].alloc_id = alloc;
	h->tc[idx].reg_egress_port = reg;
	h->tc[idx].pre_egress_port = pre;
	h->tc_v[idx] = 1;
}

/* PLOAM Assign_Alloc-ID ocupa el primer slot libre (0, luego 1) y el canal
 * OMCI vive en el 31 con el ONU-ID. El ME 0x8002 pide el índice 2, pero
 * se adopta el slot 1 sin mover el alloc. El reset no borra ese slot. */
static void test_filter_before_bp(const char *ini)
{
	struct env e;

	if (env_open(&e, ini) != 0) {
		CHECK(0, "entorno");
		return;
	}
	p_filter(e.m);
	CHECK(e.f->hw.tf_v[0] && e.f->hw.tf_v[1] &&
	      e.f->hw.fid_n == 2 && e.f->hw.fid[0] == 111 && e.f->hw.fid[1] == 10,
	      "ME 84 crea filtros y FID 111/10 antes del ME 47");
	CHECK(mib_reset(e.m) == 0, "reset de filtros sin BP");
	expect_empty(&e.f->hw);
	env_close(&e);
}

static void test_tcont_ploam_collision(const char *ini)
{
	struct env e;
	unsigned i, n;

	if (env_open(&e, ini) != 0) {
		CHECK(0, "entorno");
		return;
	}
	seed_tcont(&e.f->hw, 31, 6, 127, 63);
	seed_tcont(&e.f->hw, 0, 1024, 127, 127);
	seed_tcont(&e.f->hw, 1, 1025, 127, 127);
	provision(e.m);
	CHECK(e.f->bad == 0, "colisión: ioctl inválidos");
	CHECK(e.f->hw.tc_v[31] && e.f->hw.tc[31].alloc_id == 6 &&
	      e.f->hw.tc[31].reg_egress_port == 127 && e.f->hw.tc[31].pre_egress_port == 63,
	      "TCIX 31 sigue con el ONU-ID");
	CHECK(e.f->hw.tc_v[1] && e.f->hw.tc[1].alloc_id == 1025 &&
	      e.f->hw.tc[1].reg_egress_port == 2, "se adoptó el slot PLOAM del alloc 1025");
	CHECK(e.f->hw.tc_v[0] && e.f->hw.tc[0].alloc_id == 1024 && e.f->hw.tc[0].reg_egress_port == 0,
	      "T-CONT 0 conserva 1024 en su EPN");
	CHECK(!e.f->hw.tc_v[2], "no se duplicó el alloc en el slot del ME");
	n = 0;
	for (i = 0; i < 32; i++)
		if (e.f->hw.tc_v[i] && e.f->hw.tc[i].alloc_id == 1025)
			n++;
	CHECK(n == 1, "un solo slot con alloc 1025, hay %u", n);
	n = 0;
	for (i = 0; i < 32; i++)
		if (e.f->hw.tc_v[i] && e.f->hw.tc[i].alloc_id == 6)
			n++;
	CHECK(n == 1 && e.f->hw.tc_v[31], "el ONU-ID queda sólo en el 31");
	CHECK(e.f->hw.path_v[0] && e.f->hw.path_v[2] && !e.f->hw.path_v[1],
	      "caminos sólo en los T-CONT del ME");
	CHECK(mib_reset(e.m) == 0, "reset tras adoptar slot PLOAM");
	CHECK(e.f->hw.tc_v[1] && e.f->hw.tc[1].alloc_id == 1025,
	      "teardown conserva el slot PLOAM adoptado");
	env_close(&e);

	if (env_open(&e, ini) != 0) {
		CHECK(0, "entorno");
		return;
	}
	seed_tcont(&e.f->hw, 31, 1024, 127, 63);
	{
		struct attrv a0[] = { V(0, 1024) };

		CHECK(setattr(e.m, 262, 0x8000, a0, N(a0)) == 0, "set del alloc OMCI");
	}
	CHECK(e.f->hw.tc_v[31] && e.f->hw.tc[31].alloc_id == 1024 &&
	      e.f->hw.tc[31].pre_egress_port == 63, "no se mueve el alloc del TCIX 31");
	CHECK(!e.f->hw.tc_v[0] && !e.f->hw.path_v[0], "ese ME no crea T-CONT ni camino");
	CHECK(mib_reset(e.m) == 0, "reset con alloc OMCI");
	CHECK(e.f->hw.tc_v[31] && e.f->hw.tc[31].alloc_id == 1024 &&
	      e.f->hw.tc[31].pre_egress_port == 63, "el reset no borra el T-CONT OMCI");
	env_close(&e);
}

static void test_tcont_ploam_rollback(const char *ini)
{
	struct attrv alloc[] = { V(0, 1025) };
	struct env e;
	unsigned fail;

	/* El slot del ME puede estar ocupado por PLOAM incluso antes del SET. */
	for (fail = 1; fail <= 36; fail++) {
		int rc;

		if (env_open(&e, ini) != 0) {
			CHECK(0, "entorno");
			return;
		}
		seed_tcont(&e.f->hw, 2, 1025, 127, 127);
		e.f->fail_at = fail;
		rc = setattr(e.m, 262, 0x8002, alloc, N(alloc));
		e.f->fail_at = 0;
		if (rc != 0)
			CHECK(e.f->hw.tc_v[2] && e.f->hw.tc[2].alloc_id == 1025,
			      "fallo ioctl %u: slot PLOAM del ME perdido", fail);
		env_close(&e);
	}

	/* Fallos al adoptar el slot no deben perder el alloc de PLOAM. */
	for (fail = 1; fail <= 36; fail++) {
		int rc;

		if (env_open(&e, ini) != 0) {
			CHECK(0, "entorno");
			return;
		}
		seed_tcont(&e.f->hw, 1, 1025, 127, 127);
		e.f->fail_at = fail;
		rc = setattr(e.m, 262, 0x8002, alloc, N(alloc));
		e.f->fail_at = 0;
		if (rc != 0)
			CHECK(e.f->hw.tc_v[1] && e.f->hw.tc[1].alloc_id == 1025,
			      "fallo ioctl %u: alloc PLOAM perdido", fail);
		CHECK(e.f->bad == 0, "fallo ioctl %u: ioctl inválido", fail);
		env_close(&e);
	}
	if (env_open(&e, ini) != 0) {
		CHECK(0, "entorno");
		return;
	}
	seed_tcont(&e.f->hw, 1, 1025, 127, 127);
	omci_gpe_set_limit(e.g, 1, 60);
	CHECK(setattr(e.m, 262, 0x8002, alloc, N(alloc)) != 0, "límite corta la adopción");
	CHECK(e.f->hw.tc_v[1] && e.f->hw.tc[1].alloc_id == 1025,
	      "el límite no impide restaurar el alloc PLOAM");
	env_close(&e);
}

static void test_stock753_parity(const char *ini)
{
	struct env e;
	uint32_t uw[2], bw[4];
	struct attrv gem_mc[] = { V(0, 4094), V(1, 0), V(2, 2), V(3, 0), V(4, 0), V(5, 0), V(6, 0), V(7, 0) };
	struct attrv mciw[] = { V(0, 100) };
	struct attrv br[] = { V(0, 0), V(1, 1), V(2, 0), V(3, 0), V(4, 0), V(5, 0), V(6, 0), V(7, 0), V(8, 0), V(9, 300) };
	struct attrv tf_vid[] = { V(1, 0x10), V(2, 1) };
	struct attrv tf_pcp[] = { V(1, 0x11), V(2, 1) };
	struct attrv tf_pass_vid[] = { V(1, 0x04), V(2, 1) };
	struct attrv tf_pass_pcp[] = { V(1, 0x05), V(2, 1) };
	struct attrv bp_mc[] = { V(0, 1), V(1, 31), V(2, 6), V(3, 200), V(4, 0), V(5, 1), V(6, 1), V(7, 1) };
	struct attrv ev_c[] = { V(0, 2), V(6, 0x0101) };
	struct attrv ev_s[] = { V(2, 0x8100), V(3, 0x8100), V(4, 0) };
	uint8_t lst[24];
	uint8_t evrow[16];
	uint32_t fo, fi, to, ti;

	_Static_assert(sizeof(struct gpe_us_gem_port_table) == 8, "USGEM 64-bit");
	_Static_assert(sizeof(struct gpe_bridge_port_table) == 16, "BP 128-bit");
	_Static_assert(sizeof(struct gpe_ds_gem_port_table) == 16, "DSGEM 128-bit");
	_Static_assert(sizeof(struct gpe_lan_port_table) == 32, "LANPORT 256-bit");

	if (env_open(&e, ini) != 0) {
		CHECK(0, "parity entorno");
		return;
	}
	provision(e.m);

	/* US_GEM_PORT raw 64-bit parity vs MOD1: word0=0x50400007, word1=0x80000000 */
	memcpy(uw, &e.f->hw.us[0], sizeof uw);
	CHECK(uw[0] == 0x50400007u && uw[1] == 0x80000000u,
	      "USGEM raw words %08x %08x != 50400007 80000000", uw[0], uw[1]);

	/* BRIDGE_PORT raw Word 3 parity vs MOD1 (LE hosts put word3 at uw-idx 0; BE puts it at idx 3) */
	memcpy(bw, &e.f->hw.bp[0].gpe_bridge_port_tbl, sizeof bw);
	{
		unsigned w3 = (__BYTE_ORDER == __BIG_ENDIAN) ? 3u : 0u;
		CHECK(bw[w3] == 0x060000c7u, "BP0 raw word3 %08x != 060000c7", bw[w3]);
		memcpy(bw, &e.f->hw.bp[2].gpe_bridge_port_tbl, sizeof bw);
		CHECK(bw[w3] == 0x00000410u, "BP2 (MC) raw word3 %08x != 00000410", bw[w3]);
		memcpy(bw, &e.f->hw.bp[3].gpe_bridge_port_tbl, sizeof bw);
		CHECK(bw[w3] == 0x02000001u, "BP3 (UNI) raw word3 %08x != 02000001", bw[w3]);
	}

	/* ME 84 ops 0x04 / 0x05 / 0x11 & ME 47 tp_type==6 via ME 281 */
	CHECKOP(mib_reset(e.m) == 0, "parity reset");
	CHECKOP(create(e.m, 45, 1, br, N(br)) == 0, "br");
	CHECKOP(create(e.m, 268, 100, gem_mc, N(gem_mc)) == 0, "mc gem");
	CHECKOP(create(e.m, 281, 200, mciw, N(mciw)) == 0, "mc iw");
	CHECKOP(create(e.m, 47, 10, bp_mc, N(bp_mc)) == 0, "bp mc via 281");
	CHECK(e.f->hw.bp_v[0] && e.f->hw.bp[0].gpe_bridge_port_tbl.tp_type == 3 &&
	      e.f->hw.ds[0].gem_port_type == 1, "ME 47 type 6 resolved ME 281");
	memset(lst, 0, sizeof lst);
	lst[0] = 0x00; lst[1] = 100;
	CHECKOP(create(e.m, 84, 10, NULL, 0) == 0, "tf84");
	CHECKOP(setattr(e.m, 84, 10, &(struct attrv){ 0, 0, lst, 24 }, 1) == 0, "tf84 list");
	CHECKOP(setattr(e.m, 84, 10, tf_pass_vid, N(tf_pass_vid)) == 0, "op 0x04");
	CHECK(e.f->hw.tf[0].tci_mask == 0x0fff && e.f->hw.bp[0].gpe_bridge_port_tbl.ingress_untagged_drop == 0,
	      "op 0x04");
	CHECKOP(setattr(e.m, 84, 10, tf_pass_pcp, N(tf_pass_pcp)) == 0, "op 0x05");
	CHECK(e.f->hw.tf[0].tci_mask == 0xe000 && e.f->hw.bp[0].gpe_bridge_port_tbl.ingress_untagged_drop == 0,
	      "op 0x05");
	CHECKOP(setattr(e.m, 84, 10, tf_pcp, N(tf_pcp)) == 0, "op 0x11");
	CHECK(e.f->hw.tf[0].tci_mask == 0xe000 && e.f->hw.bp[0].gpe_bridge_port_tbl.ingress_untagged_drop == 1,
	      "op 0x11");
	CHECKOP(setattr(e.m, 84, 10, tf_vid, N(tf_vid)) == 0, "op 0x10");

	/* ME 171 tp==4/5/6/7 + c==1 tp==2->3 */
	CHECKOP(create(e.m, 171, 50, ev_c, N(ev_c)) == 0, "ev171");
	CHECKOP(setattr(e.m, 171, 50, ev_s, N(ev_s)) == 0, "ev171 mode");
	/* tp=7 DE=1 on inner(one_enable), tp_out=2 -> PE tagb_tpid_treatment=3 */
	fo = 15u << 28;
	fi = (14u << 28) | (100u << 15) | (7u << 12);
	to = (1u << 30) | (15u << 16);
	ti = (8u << 16) | (200u << 3) | 2u;
	omci_put_be32(evrow, fo); omci_put_be32(evrow + 4, fi);
	omci_put_be32(evrow + 8, to); omci_put_be32(evrow + 12, ti);
	{
		struct attrv rowa = { 5, 0, evrow, 16 };
		CHECKOP(setattr(e.m, 171, 50, &rowa, 1) == 0, "ev171 tp=7 & treat tp=2");
	}
	CHECK(e.f->hw.ru[0].outer_input_tpid_enable == 1 && e.f->hw.ru[0].outer_de_enable == 1 &&
	      e.f->hw.ru[0].outer_de_filter == 1 && e.f->hw.tr[0].tagb_tpid_treatment == 3,
	      "ME 171 tp=7 & treat tp=2->3");
	/* tp=4 -> reg_tpid_enable (appended as rule 1 in ME 171 table) */
	fi = (14u << 28) | (100u << 15) | (4u << 12);
	omci_put_be32(evrow + 4, fi);
	{
		struct attrv rowa = { 5, 0, evrow, 16 };
		CHECKOP(setattr(e.m, 171, 50, &rowa, 1) == 0, "ev171 tp=4");
	}
	CHECK(e.f->hw.ru[1].outer_reg_tpid_enable == 1 && e.f->hw.ru[1].outer_input_tpid_enable == 0,
	      "ME 171 tp=4 reg_tpid");

	env_close(&e);
}

int main(int argc, char **argv)
{
	const char *ini = argc > 1 ? argv[1] : "testdata/custom.ini";

	test_provision(ini);
	test_arm_order(ini);
	test_out_of_order(ini);
	test_failures(ini);
	test_sweep(ini);
	test_rejections(ini);
	test_voice_cfg(ini);
	test_tcont_egress(ini);
	test_filter_before_bp(ini);
	test_tcont_ploam_collision(ini);
	test_tcont_ploam_rollback(ini);
	test_wiring(ini);
	test_rate_limit(ini);
	test_stock753_parity(ini);
	if (failures) {
		fprintf(stderr, "phase1b_gpe: %d fallas\n", failures);
		return 1;
	}
	puts("phase1b_gpe: ok");
	return 0;
}
