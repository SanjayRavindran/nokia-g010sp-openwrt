/* SPDX-License-Identifier: GPL-2.0-only */
#include "omci.h"
#include "gpe.h"
#include "identity.h"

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

#define CHECK(cond, ...)                                                     \
	do {                                                                 \
		if (!(cond)) {                                               \
			fprintf(stderr, "FAIL %s:%d: ", __FILE__, __LINE__); \
			fprintf(stderr, __VA_ARGS__);                        \
			fprintf(stderr, "\n");                               \
			failures++;                                          \
		}                                                            \
	} while (0)

struct hw {
	struct gpe_tcont tc[32];
	uint8_t tc_v[32];
	struct gpe_gem_port gem[256];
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
	struct gpe_flat_egress_path path[32];
	uint8_t path_v[32];
	unsigned bad;
};

static void hw_init(struct hw *h)
{
	unsigned i;

	memset(h, 0, sizeof *h);
	for (i = 0; i < 8; i++) {
		h->lan[i].default_bit30 = 1;
		h->lan[i].dot1_xstate = 1;
	}
}

static int fake_xchg(void *ctx, unsigned long cmd, void *data, size_t len)
{
	struct hw *h = ctx;

	if (cmd == FIO_GPE_TABLE_ENTRY_GET) {
		union gpe_table_entry_u *u = data;
		struct gpe_table_entry out;
		uint32_t id = u->in.id, i = u->in.index;

		if (len != sizeof *u) { h->bad++; return -1; }
		memset(&out, 0, sizeof out);
		out.id = id;
		out.index = i;
		out.instance = u->in.instance;
		if (id == ONU_GPE_PMAPPER_TABLE_ID && i < 32)
			out.data.pmapper = h->pm[i];
		else if (id == ONU_GPE_BRIDGE_TABLE_ID && i < 8)
			out.data.bridge = h->br[i];
		else if (id == ONU_GPE_DS_GEM_PORT_TABLE_ID && i < 256)
			out.data.ds_gem_port = h->ds[i];
		else if (id == ONU_GPE_US_GEM_PORT_TABLE_ID && i < 256)
			out.data.us_gem_port = h->us[i];
		else if (id == ONU_GPE_LAN_PORT_TABLE_ID && i < 8)
			out.data.lan_port = h->lan[i];
		else { h->bad++; return -1; }
		u->out = out;
		return 0;
	}
	if (cmd == FIO_GPE_TABLE_ENTRY_SET) {
		struct gpe_table_entry *e = data;
		uint32_t id = e->id, i = e->index;

		if (len != sizeof *e) { h->bad++; return -1; }
		if (id == ONU_GPE_PMAPPER_TABLE_ID && i < 32) {
			h->pm[i] = e->data.pmapper; h->pm_v[i] = 1;
		} else if (id == ONU_GPE_BRIDGE_TABLE_ID && i < 8) {
			h->br[i] = e->data.bridge; h->br_v[i] = 1;
		} else if (id == ONU_GPE_DS_GEM_PORT_TABLE_ID && i < 256) {
			h->ds[i] = e->data.ds_gem_port; h->ds_v[i] = 1;
		} else if (id == ONU_GPE_US_GEM_PORT_TABLE_ID && i < 256) {
			h->us[i] = e->data.us_gem_port; h->us_v[i] = 1;
		} else if (id == ONU_GPE_LAN_PORT_TABLE_ID && i < 8) {
			h->lan[i] = e->data.lan_port;
		} else { h->bad++; return -1; }
		return 0;
	}
	if (cmd == FIO_GPE_TABLE_ENTRY_DELETE) {
		struct gpe_table_entry *e = data;
		uint32_t id = e->id, i = e->index;

		if (len != sizeof *e) { h->bad++; return -1; }
		if (id == ONU_GPE_PMAPPER_TABLE_ID && i < 32) h->pm_v[i] = 0;
		else if (id == ONU_GPE_BRIDGE_TABLE_ID && i < 8) h->br_v[i] = 0;
		else if (id == ONU_GPE_DS_GEM_PORT_TABLE_ID && i < 256) h->ds_v[i] = 0;
		else if (id == ONU_GPE_US_GEM_PORT_TABLE_ID && i < 256) h->us_v[i] = 0;
		else if (id == ONU_GPE_BRIDGE_PORT_TABLE_ID && i < 64) h->bp_v[i] = 0;
		else if (id == ONU_GPE_TAGGING_FILTER_TABLE_ID && i < 128) h->tf_v[i] = 0;
		else if (id == ONU_GPE_EXTENDED_VLAN_TABLE_ID && i < 128) h->ev_v[i] = 0;
		return 0;
	}
	if (cmd == FIO_GPE_FLAT_EGRESS_PATH_CREATE) {
		struct gpe_flat_egress_path *p = data;

		if (len != sizeof *p || p->num_ports != 1 || p->base_epn >= 32 || p->qid_per_sb == 0) {
			h->bad++;
			return -1;
		}
		h->path[p->base_epn] = *p;
		h->path_v[p->base_epn] = 1;
		return 0;
	}
	if (cmd == FIO_GPE_TCONT_GET) {
		union gpe_tcont_get_u *u = data;

		if (len != sizeof *u || u->in.tcont_idx >= 32) { h->bad++; return -1; }
		if (h->tc_v[u->in.tcont_idx]) {
			u->out = h->tc[u->in.tcont_idx];
		} else {
			memset(&u->out, 0, sizeof u->out);
			u->out.tcont_idx = u->in.tcont_idx;
			u->out.alloc_id = 0xFF;
			u->out.reg_egress_port = 127;
			u->out.pre_egress_port = 127;
		}
		return 0;
	}
	if (cmd == FIO_GPE_TCONT_SET) {
		struct gpe_tcont *t = data;

		if (len != sizeof *t || t->tcont_idx >= 32) { h->bad++; return -1; }
		h->tc[t->tcont_idx] = *t; h->tc_v[t->tcont_idx] = 1;
		return 0;
	}
	if (cmd == FIO_GPE_TCONT_DELETE) {
		struct tcont_index *t = data;

		if (len != sizeof *t || t->tcont_idx >= 32) { h->bad++; return -1; }
		memset(&h->tc[t->tcont_idx], 0, sizeof h->tc[0]);
		h->tc_v[t->tcont_idx] = 0;
		return 0;
	}
	if (cmd == FIO_GPE_GEM_PORT_ADD) {
		struct gpe_gem_port *p = data;
		unsigned i, g;

		if (len != sizeof *p) { h->bad++; return -1; }
		for (i = 0; i < 256; i++)
			if (h->gem_v[i] && h->gem[i].gem_port_id == p->gem_port_id)
				h->gem_v[i] = 0;
		for (g = 0; g < 256 && h->gem_v[g]; g++)
			;
		if (g >= 256) { h->bad++; return -1; }
		h->gem[g] = *p;
		h->gem[g].gem_port_index = g;
		h->gem_v[g] = 1;
		p->gem_port_index = g;
		return 0;
	}
	if (cmd == FIO_GPE_GEM_PORT_SET) {
		struct gpe_gem_port *p = data;

		if (len != sizeof *p || p->gem_port_index >= 256 || !h->gem_v[p->gem_port_index] ||
		    h->gem[p->gem_port_index].gem_port_id != p->gem_port_id) {
			h->bad++;
			return -1;
		}
		h->gem[p->gem_port_index] = *p;
		return 0;
	}
	if (cmd == FIO_GPE_GEM_PORT_GET) {
		union gpe_gem_port_get_u *u = data;
		unsigned i;
		uint32_t id;

		if (len != sizeof *u) { h->bad++; return -1; }
		id = u->in.val;
		for (i = 0; i < 256; i++)
			if (h->gem_v[i] && h->gem[i].gem_port_id == id) {
				u->out = h->gem[i];
				return 0;
			}
		return -1;
	}
	if (cmd == FIO_GPE_GEM_PORT_DELETE) {
		struct gem_port_id *p = data;
		unsigned i;

		if (len != sizeof *p) { h->bad++; return -1; }
		for (i = 0; i < 256; i++)
			if (h->gem_v[i] && h->gem[i].gem_port_id == p->val) {
				h->gem_v[i] = 0;
				memset(&h->gem[i], 0, sizeof h->gem[i]);
				h->ds_v[i] = h->us_v[i] = h->exc_v[i] = 0;
				return 0;
			}
		return -1;
	}
	if (cmd == FIO_GPE_BRIDGE_PORT_CFG_GET) {
		union gpe_bridge_port_cfg_get_u *u = data;

		if (len != sizeof *u || u->in.index >= 64) { h->bad++; return -1; }
		u->out = h->bp[u->in.index];
		u->out.index = u->in.index;
		return 0;
	}
	if (cmd == FIO_GPE_BRIDGE_PORT_CFG_SET) {
		struct gpe_bridge_port *b = data;

		if (len != sizeof *b || b->index >= 64) { h->bad++; return -1; }
		h->bp[b->index] = *b;
		h->bp_v[b->index] = b->gpe_bridge_port_tbl.valid ? 1 : 0;
		return 0;
	}
	if (cmd == FIO_GPE_TAGGING_FILTER_SET) {
		struct gpe_tagging *t = data;

		if (len != sizeof *t || t->index >= 128) { h->bad++; return -1; }
		h->tf[t->index] = t->tagging_filter_tbl;
		h->tf_v[t->index] = 1;
		return 0;
	}
	if (cmd == FIO_GPE_EXT_VLAN_SET) {
		struct gpe_ext_vlan *e = data;

		if (len != sizeof *e || e->index >= 128) { h->bad++; return -1; }
		h->ev[e->index] = e->extended_vlan_tbl;
		h->ev_v[e->index] = 1;
		return 0;
	}
	if (cmd == FIO_GPE_ANI_EXCEPTION_CFG_SET) {
		struct gpe_ani_exception_cfg *x = data;

		if (len != sizeof *x || x->gem_port_index >= 256) { h->bad++; return -1; }
		h->exc[x->gem_port_index] = *x;
		h->exc_v[x->gem_port_index] = 1;
		return 0;
	}
	if (cmd == FIO_GPE_VLAN_FID_ADD || cmd == FIO_GPE_VLAN_FID_DELETE)
		return 0;
	h->bad++;
	return -1;
}

struct attrv { unsigned idx; uint32_t v; const uint8_t *b; size_t n; };

static int send_msg(struct omci_mib *m, uint8_t act, uint16_t cls, uint16_t me,
		    const struct attrv *av, size_t nav)
{
	struct omci_frame req, out;
	uint8_t raw[OMCI_FRAME_LEN], resp[OMCI_FRAME_LEN];
	const struct omci_class *cl = omci_class_by_id(cls);
	uint16_t mask = 0;
	size_t off = (act == OMCI_MT_SET) ? 2 : 0, i;

	memset(&req, 0, sizeof req);
	req.tci = 1;
	req.message_type = (uint8_t)(act | OMCI_AR);
	req.device_id = OMCI_DEVICE_BASELINE;
	req.class_id = cls;
	req.instance = me;
	for (i = 0; i < nav; i++) {
		const struct omci_attr *a = &cl->attrs[av[i].idx];
		if (act == OMCI_MT_SET)
			mask |= omci_mask_bit(av[i].idx);
		if (av[i].b)
			memcpy(req.contents + off, av[i].b, av[i].n);
		else if (a->size == 1)
			req.contents[off] = (uint8_t)av[i].v;
		else if (a->size == 2)
			omci_put_be16(req.contents + off, (uint16_t)av[i].v);
		else if (a->size == 4)
			omci_put_be32(req.contents + off, av[i].v);
		off += a->size;
	}
	if (act == OMCI_MT_SET)
		omci_put_be16(req.contents, mask);
	omci_encode(&req, &omci_passthrough, raw);
	CHECK(omci_handle_frame(m, raw, sizeof raw, NULL, &omci_passthrough, resp),
	      "no resp cls=%u me=%u", cls, me);
	CHECK(omci_decode(resp, sizeof resp, &out), "bad resp cls=%u", cls);
	CHECK(out.contents[0] == OMCI_RC_SUCCESS, "cls=%u me=%u act=%u rc=%u",
	      cls, me, act, out.contents[0]);
	return out.contents[0];
}

static void ev_rule(struct omci_mib *m, uint16_t me, uint32_t filt0, uint32_t filt1,
		    uint32_t treat0, uint32_t treat1)
{
	uint8_t row[16];
	struct attrv s[] = { { 5, 0, row, 16 } };

	omci_put_be32(row, filt0);
	omci_put_be32(row + 4, filt1);
	omci_put_be32(row + 8, treat0);
	omci_put_be32(row + 12, treat1);
	send_msg(m, OMCI_MT_SET, 171, me, s, 1);
}

static int bridge_has_tp_lan3_and_types(const struct hw *h)
{
	uint8_t slots[3] = {
		h->br[0].egress_bridge_port_index3,
		h->br[0].egress_bridge_port_index4,
		h->br[0].egress_bridge_port_index5,
	};
	int saw_uni = 0, saw_pmap = 0, saw_gem = 0;
	unsigned i;

	for (i = 0; i < 3; i++) {
		uint8_t bi = slots[i];
		if (bi >= 64 || !h->bp_v[bi])
			continue;
		if (h->bp[bi].gpe_bridge_port_tbl.tp_type == 0 &&
		    h->bp[bi].gpe_bridge_port_tbl.tp_pointer == 3)
			saw_uni = 1;
		else if (h->bp[bi].gpe_bridge_port_tbl.tp_type == 2)
			saw_pmap = 1;
		else if (h->bp[bi].gpe_bridge_port_tbl.tp_type == 3)
			saw_gem = 1;
	}
	return saw_uni && saw_pmap && saw_gem;
}

static void test_veip_multi_olt(void)
{
	struct hw h;
	struct gpe_io io = { &h, fake_xchg };
	struct omci_mib *m = omci_mib_new();
	struct omci_gpe *g = omci_gpe_new(&io);
	struct identity id;
	char err[128] = {0};

	hw_init(&h);
	memset(&id, 0, sizeof id);
	CHECK(omci_mib_load_path(m, "testdata/veip.ini", err, sizeof err) == 0, "load veip.ini: %s", err);
	CHECK(omci_mib_contains(m, 264, 0x0101), "VEIP UNI-G 264/0x0101 missing");
	snprintf(id.vendor_id, sizeof id.vendor_id, "SROT");
	id.have = IDK_VENDOR;
	identity_apply_mib(m, &id);
	{
		size_t sz = 0;
		const uint8_t *v1 = omci_mib_scalar(m, 6, 0x0101, 4, &sz);
		const uint8_t *v0 = omci_mib_scalar(m, 6, 0x0180, 4, &sz);
		CHECK(v1 && sz == 4 && memcmp(v1, "SROT", 4) == 0, "ME 6 0x0101 vendor_id updated");
		CHECK(v0 && sz == 4 && memcmp(v0, "SROT", 4) == 0, "ME 6 0x0180 vendor_id updated");
	}

	omci_gpe_set_data_lan(3);
	omci_gpe_attach(g, m);

	/* T-CONT 0 (ME 0x8000) <- Alloc-ID 1024 */
	{ struct attrv s[] = { { 0, 1024, NULL, 0 } }; send_msg(m, OMCI_MT_SET, 262, 0x8000, s, 1); }

	/* GEM 201 (PPPoE VLAN 100 via 802.1p mapper) & GEM 202 (VOIP VLAN 660 direct GEM iw_opt=1) */
	{ struct attrv c[] = { { 0, 201, NULL, 0 }, { 1, 0x8000, NULL, 0 }, { 2, 3, NULL, 0 },
			       { 3, 0x8000, NULL, 0 }, { 6, 0x8000, NULL, 0 }, { 9, 0, NULL, 0 } };
	  send_msg(m, OMCI_MT_CREATE, 268, 10, c, 6); }
	{ struct attrv c[] = { { 0, 202, NULL, 0 }, { 1, 0x8000, NULL, 0 }, { 2, 3, NULL, 0 },
			       { 3, 0x8001, NULL, 0 }, { 6, 0x8001, NULL, 0 }, { 9, 0, NULL, 0 } };
	  send_msg(m, OMCI_MT_CREATE, 268, 11, c, 6); }

	/* 802.1p mapper 1 & IW TP 1 (opt=5 -> mapper 1) */
	{ struct attrv c[] = { { 1, 0xffff, NULL, 0 }, { 9, 0, NULL, 0 }, { 11, 0, NULL, 0 } };
	  send_msg(m, OMCI_MT_CREATE, 130, 1, c, 3); }
	{ struct attrv c[] = { { 0, 10, NULL, 0 }, { 1, 5, NULL, 0 }, { 2, 1, NULL, 0 }, { 5, 1, NULL, 0 } };
	  send_msg(m, OMCI_MT_CREATE, 266, 1, c, 4); }
	{ struct attrv s[] = { { 1, 1, NULL, 0 }, { 2, 1, NULL, 0 }, { 3, 1, NULL, 0 }, { 4, 1, NULL, 0 },
			       { 5, 1, NULL, 0 }, { 6, 1, NULL, 0 }, { 7, 1, NULL, 0 }, { 8, 1, NULL, 0 } };
	  send_msg(m, OMCI_MT_SET, 130, 1, s, 8); }

	/* Direct GEM IW TP 2 (opt=1 MAC Bridge LAN, pointing straight to GEM 11) */
	{ struct attrv c[] = { { 0, 11, NULL, 0 }, { 1, 1, NULL, 0 }, { 2, 1, NULL, 0 }, { 5, 1, NULL, 0 } };
	  send_msg(m, OMCI_MT_CREATE, 266, 2, c, 4); }

	/* MAC Bridge 1 + BPs: VEIP (tp_type=11), Mapper (tp_type=3), Direct GEM IW (tp_type=5) */
	{ struct attrv c[] = { { 0, 1, NULL, 0 }, { 1, 1, NULL, 0 }, { 2, 1, NULL, 0 },
			       { 3, 0, NULL, 0 }, { 4, 1, NULL, 0 }, { 5, 300, NULL, 0 },
			       { 6, 1, NULL, 0 }, { 7, 1, NULL, 0 } };
	  send_msg(m, OMCI_MT_CREATE, 45, 1, c, 8); }
	{ struct attrv c[] = { { 0, 1, NULL, 0 }, { 1, 1, NULL, 0 }, { 2, 11, NULL, 0 },
			       { 3, 0x0101, NULL, 0 }, { 12, 0, NULL, 0 } };
	  send_msg(m, OMCI_MT_CREATE, 47, 1, c, 5); }
	{ struct attrv c[] = { { 0, 1, NULL, 0 }, { 1, 2, NULL, 0 }, { 2, 3, NULL, 0 },
			       { 3, 1, NULL, 0 }, { 12, 0, NULL, 0 } };
	  send_msg(m, OMCI_MT_CREATE, 47, 2, c, 5); }
	{ struct attrv c[] = { { 0, 1, NULL, 0 }, { 1, 3, NULL, 0 }, { 2, 5, NULL, 0 },
			       { 3, 2, NULL, 0 }, { 12, 0, NULL, 0 } };
	  send_msg(m, OMCI_MT_CREATE, 47, 3, c, 5); }

	/* Multicast MEs pushed by Huawei/Nokia OLTs: 309, 310, 311, 281 */
	{ struct attrv c[] = { { 0, 2, NULL, 0 }, { 1, 0, NULL, 0 }, { 2, 1, NULL, 0 },
			       { 9, 2, NULL, 0 }, { 14, 0, NULL, 0 } };
	  send_msg(m, OMCI_MT_CREATE, 309, 1, c, 5); }
	{ struct attrv c[] = { { 0, 0, NULL, 0 }, { 1, 1, NULL, 0 }, { 2, 8, NULL, 0 } };
	  send_msg(m, OMCI_MT_CREATE, 310, 1, c, 3); }
	{ struct attrv c[] = { { 0, 0, NULL, 0 } };
	  send_msg(m, OMCI_MT_CREATE, 311, 1, c, 1); }

	/* Extended VLAN (ME 171): assoc=10 (VEIP 0x0101) */
	{ struct attrv c[] = { { 0, 10, NULL, 0 }, { 6, 0x0101, NULL, 0 } };
	  send_msg(m, OMCI_MT_CREATE, 171, 1, c, 2); }
	{ struct attrv s[] = { { 2, 0x8100, NULL, 0 }, { 3, 0x8100, NULL, 0 }, { 4, 0, NULL, 0 } };
	  send_msg(m, OMCI_MT_SET, 171, 1, s, 3); }
	/* Transparent pass rule for single-tagged frames (VLAN 100 / 660) */
	ev_rule(m, 1, 0xf8000000u, 0x88000000u, 0x000f0000u, 0x000f0000u);

	/* ZTE style ME 171 assoc=0 pointing to UNI BP 1 and ANI BP 2 (both clean) */
	{ struct attrv c[] = { { 0, 0, NULL, 0 }, { 6, 1, NULL, 0 } };
	  send_msg(m, OMCI_MT_CREATE, 171, 2, c, 2); }
	{ struct attrv c[] = { { 0, 0, NULL, 0 }, { 6, 2, NULL, 0 } };
	  send_msg(m, OMCI_MT_CREATE, 171, 3, c, 2); }

	CHECK(h.bad == 0, "unexpected bad ioctl (%u)", h.bad);
	CHECK(h.lan[3].base_queue_index == 0x98, "LAN 3 base_queue_index=0x%x (expected 0x98)",
	      h.lan[3].base_queue_index);
	CHECK(h.lan[3].dot1_xstate == 1 && h.lan[3].default_bit30 == 1, "LAN 3 802.1x bits missing");
	CHECK(h.lan[3].ext_vlan_enable_ingress == 1, "LAN 3 ExtVLAN ingress not enabled");
	CHECK(h.br_v[0] == 1 && bridge_has_tp_lan3_and_types(&h),
	      "VEIP bridge missing UNI LAN3, p-mapper (tp_type 2), or direct GEM (tp_type 3)");
	CHECK(h.br[0].flooding_bridge_port_enable == 0x38u, "bridge flood mask=0x%x",
	      h.br[0].flooding_bridge_port_enable);

	omci_gpe_free(g);
	omci_mib_free(m);
}

static void test_pptp_sfu(void)
{
	struct hw h;
	struct gpe_io io = { &h, fake_xchg };
	struct omci_mib *m = omci_mib_new();
	struct omci_gpe *g = omci_gpe_new(&io);
	char err[128] = {0};

	hw_init(&h);
	CHECK(omci_mib_load_path(m, "testdata/pptp.ini", err, sizeof err) == 0, "load pptp.ini: %s", err);
	{
		size_t sz = 0;
		const uint8_t *mf = omci_mib_scalar(m, 11, 0x0101, 7, &sz);
		CHECK(mf && sz == 2 && omci_be16(mf) == 2000, "PPTP 0x0101 max frame 2000");
	}
	omci_gpe_set_data_lan(3);
	omci_gpe_attach(g, m);

	{ struct attrv s[] = { { 0, 1025, NULL, 0 } }; send_msg(m, OMCI_MT_SET, 262, 0x8000, s, 1); }
	{ struct attrv c[] = { { 0, 301, NULL, 0 }, { 1, 0x8000, NULL, 0 }, { 2, 3, NULL, 0 },
			       { 3, 0x8000, NULL, 0 }, { 6, 0x8000, NULL, 0 }, { 9, 0, NULL, 0 } };
	  send_msg(m, OMCI_MT_CREATE, 268, 10, c, 6); }
	{ struct attrv c[] = { { 1, 0xffff, NULL, 0 }, { 9, 0, NULL, 0 }, { 11, 0, NULL, 0 } };
	  send_msg(m, OMCI_MT_CREATE, 130, 1, c, 3); }
	{ struct attrv c[] = { { 0, 10, NULL, 0 }, { 1, 5, NULL, 0 }, { 2, 1, NULL, 0 }, { 5, 1, NULL, 0 } };
	  send_msg(m, OMCI_MT_CREATE, 266, 1, c, 4); }
	{ struct attrv s[] = { { 1, 1, NULL, 0 } }; send_msg(m, OMCI_MT_SET, 130, 1, s, 1); }
	{ struct attrv c[] = { { 0, 1, NULL, 0 }, { 1, 1, NULL, 0 }, { 2, 1, NULL, 0 },
			       { 3, 0, NULL, 0 }, { 4, 1, NULL, 0 }, { 5, 300, NULL, 0 },
			       { 6, 1, NULL, 0 }, { 7, 1, NULL, 0 } };
	  send_msg(m, OMCI_MT_CREATE, 45, 1, c, 8); }
	{ struct attrv c[] = { { 0, 1, NULL, 0 }, { 1, 1, NULL, 0 }, { 2, 1, NULL, 0 },
			       { 3, 0x0101, NULL, 0 }, { 12, 0, NULL, 0 } };
	  send_msg(m, OMCI_MT_CREATE, 47, 1, c, 5); }
	{ struct attrv c[] = { { 0, 1, NULL, 0 }, { 1, 2, NULL, 0 }, { 2, 3, NULL, 0 },
			       { 3, 1, NULL, 0 }, { 12, 0, NULL, 0 } };
	  send_msg(m, OMCI_MT_CREATE, 47, 2, c, 5); }
	{ struct attrv c[] = { { 0, 2, NULL, 0 }, { 6, 0x0101, NULL, 0 } };
	  send_msg(m, OMCI_MT_CREATE, 171, 1, c, 2); }
	ev_rule(m, 1, 0xf8000000u, 0x88000000u, 0x000f0000u, 0x000f0000u);

	CHECK(h.bad == 0, "pptp bad ioctl");
	CHECK(h.lan[3].base_queue_index == 0x98, "pptp LAN 3 base_queue_index=0x%x",
	      h.lan[3].base_queue_index);
	CHECK(h.lan[3].dot1_xstate == 1 && h.lan[3].default_bit30 == 1, "pptp LAN3 bits");
	CHECK(h.lan[3].ext_vlan_enable_ingress == 1, "pptp ExtVLAN ingress");

	omci_gpe_free(g);
	omci_mib_free(m);
}

static void run_airtel_huawei_sequence(const char *ini_path, unsigned assoc_type,
				       unsigned uni_bp_type)
{
	struct hw h;
	struct gpe_io io = { &h, fake_xchg };
	struct omci_mib *m = omci_mib_new();
	struct omci_gpe *g = omci_gpe_new(&io);
	char err[128] = {0};
	static const uint8_t mc_row[12] = {
		0x0f, 0xff, 0x00, 0x00, 0xe0, 0x00, 0x01, 0x00, 0xef, 0xff, 0xff, 0xff
	};

	hw_init(&h);
	CHECK(omci_mib_load_path(m, ini_path, err, sizeof err) == 0, "load %s: %s", ini_path, err);
	omci_gpe_set_data_lan(3);
	omci_gpe_attach(g, m);

	/* 1. ME 272 (GAL Ethernet profile #1 & #5 = 1600) + ME 273/274 Threshold data */
	{ struct attrv c[] = { { 0, 1600, NULL, 0 } };
	  send_msg(m, OMCI_MT_CREATE, 272, 1, c, 1);
	  send_msg(m, OMCI_MT_CREATE, 272, 5, c, 1); }
	{ struct attrv c[] = { { 0, 0, NULL, 0 }, { 1, 0, NULL, 0 }, { 2, 0, NULL, 0 },
			       { 3, 0, NULL, 0 }, { 4, 0, NULL, 0 }, { 5, 0, NULL, 0 },
			       { 6, 0, NULL, 0 } };
	  send_msg(m, OMCI_MT_CREATE, 273, 1, c, 7);
	  send_msg(m, OMCI_MT_CREATE, 274, 2, c, 7); }

	/* 2. T-CONT 0x8000 <- Alloc-ID 521 (0x209) */
	{ struct attrv s[] = { { 0, 521, NULL, 0 } }; send_msg(m, OMCI_MT_SET, 262, 0x8000, s, 1); }

	/* 3. Multicast GEM 4095 (ME 268 #1) + ME 281 #1 with 12-byte IPv4 MC row */
	{ struct attrv c[] = { { 0, 4095, NULL, 0 }, { 1, 0, NULL, 0 }, { 2, 2, NULL, 0 },
			       { 3, 0, NULL, 0 }, { 6, 0, NULL, 0 }, { 9, 0, NULL, 0 } };
	  send_msg(m, OMCI_MT_CREATE, 268, 1, c, 6); }
	{ struct attrv c[] = { { 0, 1, NULL, 0 }, { 1, 0, NULL, 0 }, { 2, 0, NULL, 0 },
			       { 3, 0, NULL, 0 }, { 6, 0, NULL, 0 }, { 7, 0, NULL, 0 } };
	  send_msg(m, OMCI_MT_CREATE, 281, 1, c, 6); }
	{ struct attrv s[] = { { 8, 0, mc_row, sizeof mc_row } };
	  send_msg(m, OMCI_MT_SET, 281, 1, s, 1); }

	/* 4. Unicast GEMs 3963 (Internet VID 100) & 3962 (VoIP VID 660) */
	{ struct attrv c[] = { { 0, 3963, NULL, 0 }, { 1, 0x8000, NULL, 0 }, { 2, 3, NULL, 0 },
			       { 3, 0x8007, NULL, 0 }, { 6, 0, NULL, 0 }, { 9, 0, NULL, 0 } };
	  send_msg(m, OMCI_MT_CREATE, 268, 2, c, 6); }
	{ struct attrv c[] = { { 0, 3962, NULL, 0 }, { 1, 0x8000, NULL, 0 }, { 2, 3, NULL, 0 },
			       { 3, 0x8007, NULL, 0 }, { 6, 0, NULL, 0 }, { 9, 0, NULL, 0 } };
	  send_msg(m, OMCI_MT_CREATE, 268, 3, c, 6); }

	/* 5. 802.1p mappers (ME 130 #1, #2) + GEM IW TP (ME 266 #1, #2 pointing to GAL 272 #5) */
	{ struct attrv c[] = { { 1, 0xffff, NULL, 0 }, { 9, 1, NULL, 0 }, { 11, 0, NULL, 0 } };
	  send_msg(m, OMCI_MT_CREATE, 130, 1, c, 3);
	  send_msg(m, OMCI_MT_CREATE, 130, 2, c, 3); }
	{ struct attrv c[] = { { 0, 2, NULL, 0 }, { 1, 5, NULL, 0 }, { 2, 1, NULL, 0 },
			       { 3, 0, NULL, 0 }, { 6, 5, NULL, 0 } };
	  send_msg(m, OMCI_MT_CREATE, 266, 1, c, 5); }
	{ struct attrv c[] = { { 0, 3, NULL, 0 }, { 1, 5, NULL, 0 }, { 2, 2, NULL, 0 },
			       { 3, 0, NULL, 0 }, { 6, 5, NULL, 0 } };
	  send_msg(m, OMCI_MT_CREATE, 266, 2, c, 5); }
	{ struct attrv s[] = { { 1, 1, NULL, 0 }, { 2, 1, NULL, 0 }, { 3, 1, NULL, 0 }, { 4, 1, NULL, 0 },
			       { 5, 1, NULL, 0 }, { 6, 1, NULL, 0 }, { 7, 1, NULL, 0 }, { 8, 1, NULL, 0 } };
	  send_msg(m, OMCI_MT_SET, 130, 1, s, 8); }
	{ struct attrv s[] = { { 1, 2, NULL, 0 }, { 2, 2, NULL, 0 }, { 3, 2, NULL, 0 }, { 4, 2, NULL, 0 },
			       { 5, 2, NULL, 0 }, { 6, 2, NULL, 0 }, { 7, 2, NULL, 0 }, { 8, 2, NULL, 0 } };
	  send_msg(m, OMCI_MT_SET, 130, 2, s, 8); }

	/* 6. MAC Bridge 45/1 + BPs (UNI, mapper 1, mapper 2, multicast) + VLAN filters (84 #2, #3) */
	{ struct attrv c[] = { { 0, 1, NULL, 0 }, { 1, 1, NULL, 0 }, { 2, 1, NULL, 0 },
			       { 3, 0, NULL, 0 }, { 4, 1, NULL, 0 }, { 5, 300, NULL, 0 },
			       { 6, 1, NULL, 0 }, { 7, 1, NULL, 0 } };
	  send_msg(m, OMCI_MT_CREATE, 45, 1, c, 8); }
	{ struct attrv c[] = { { 0, 1, NULL, 0 }, { 1, 1, NULL, 0 }, { 2, uni_bp_type, NULL, 0 },
			       { 3, 0x0101, NULL, 0 }, { 12, 0, NULL, 0 } };
	  send_msg(m, OMCI_MT_CREATE, 47, 1, c, 5); }
	{ struct attrv c[] = { { 0, 1, NULL, 0 }, { 1, 2, NULL, 0 }, { 2, 3, NULL, 0 },
			       { 3, 1, NULL, 0 }, { 12, 0, NULL, 0 } };
	  send_msg(m, OMCI_MT_CREATE, 47, 2, c, 5); }
	{ struct attrv c[] = { { 0, 1, NULL, 0 }, { 1, 3, NULL, 0 }, { 2, 3, NULL, 0 },
			       { 3, 2, NULL, 0 }, { 12, 0, NULL, 0 } };
	  send_msg(m, OMCI_MT_CREATE, 47, 3, c, 5); }
	{ struct attrv c[] = { { 0, 1, NULL, 0 }, { 1, 0xff, NULL, 0 }, { 2, 6, NULL, 0 },
			       { 3, 1, NULL, 0 }, { 12, 0, NULL, 0 } };
	  send_msg(m, OMCI_MT_CREATE, 47, 65535, c, 5); }
	{ uint8_t vf100[24] = { 0x00, 0x64 };
	  uint8_t vf660[24] = { 0x02, 0x94 };
	  struct attrv c2[] = { { 0, 0, vf100, 24 }, { 1, 0x10, NULL, 0 }, { 2, 1, NULL, 0 } };
	  struct attrv c3[] = { { 0, 0, vf660, 24 }, { 1, 0x10, NULL, 0 }, { 2, 1, NULL, 0 } };
	  send_msg(m, OMCI_MT_CREATE, 84, 2, c2, 3);
	  send_msg(m, OMCI_MT_CREATE, 84, 3, c3, 3); }

	/* 7. PM MEs created by Airtel Huawei OLT: 51, 52, 425 */
	{ struct attrv c[] = { { 1, 0, NULL, 0 } };
	  send_msg(m, OMCI_MT_CREATE, 51, 1, c, 1);
	  send_msg(m, OMCI_MT_CREATE, 52, 1, c, 1); }
	{ uint8_t ctrl[16] = { 0x00, 0x00, 0x00, 0x0b, 0x01, 0x01 };
	  struct attrv c[] = { { 1, 0, ctrl, sizeof ctrl } };
	  send_msg(m, OMCI_MT_CREATE, 425, 1, c, 1); }

	/* 8. Extended VLAN 171 with Airtel's exact 5 rules */
	{ struct attrv c[] = { { 0, assoc_type, NULL, 0 }, { 6, 0x0101, NULL, 0 } };
	  send_msg(m, OMCI_MT_CREATE, 171, 1, c, 2); }
	{ struct attrv s[] = { { 2, 0x8100, NULL, 0 }, { 3, 0x8100, NULL, 0 }, { 4, 0, NULL, 0 } };
	  send_msg(m, OMCI_MT_SET, 171, 1, s, 3); }
	ev_rule(m, 1, 0xf8000000u, 0xf8000000u, 0xc00f0000u, 0x000f0000u);
	ev_rule(m, 1, 0xf8000000u, 0x814a0000u, 0x400f0000u, 0x000814a0u);
	ev_rule(m, 1, 0xf8000000u, 0x80320000u, 0x400f0000u, 0x00080320u);
	ev_rule(m, 1, 0xe8000000u, 0xe8000000u, 0x000f0000u, 0x000f0000u);
	ev_rule(m, 1, 0xf8000000u, 0xe8000000u, 0x000f0000u, 0x000f0000u);

	CHECK(h.bad == 0, "airtel replay (%s) bad ioctl (%u)", ini_path, h.bad);
	CHECK(h.br_v[0] == 1 && h.pm_v[0] == 1 && h.pm_v[1] == 1,
	      "airtel replay (%s) bridge/pmapper missing", ini_path);
	CHECK(h.tf_v[0] == 1 && h.tf_v[1] == 1, "airtel replay (%s) tagging filters missing", ini_path);
	CHECK(h.ev_v[0] == 1 && h.ev_v[1] == 1, "airtel replay (%s) US/DS extvlan missing", ini_path);
	CHECK(h.lan[3].ext_vlan_enable_ingress == 1 && h.lan[3].ext_vlan_enable_egress == 1,
	      "airtel replay (%s) LAN3 extvlan not enabled", ini_path);
	CHECK(h.ds_v[1] == 1 && h.ds_v[2] == 1 && h.us_v[1] == 1 && h.us_v[2] == 1,
	      "airtel replay (%s) DS/US GEM tables missing", ini_path);

	omci_gpe_free(g);
	omci_mib_free(m);
}

static void test_airtel_huawei_live_replay(void)
{
	run_airtel_huawei_sequence("testdata/veip.ini", 10, 11);
	run_airtel_huawei_sequence("testdata/pptp.ini", 2, 1);
}

static void test_me171_delete_and_huawei_pptp(void)
{
	/* Subtest A: G.988 ME 171 row deletion (bytes 8..15 == 0xFF) must not leave discard rules */
	{
		struct hw h;
		struct gpe_io io = { &h, fake_xchg };
		struct omci_mib *m = omci_mib_new();
		struct omci_gpe *g = omci_gpe_new(&io);
		char err[128] = {0};
		uint8_t rows[4 * 16];

		hw_init(&h);
		CHECK(omci_mib_load_path(m, "testdata/veip.ini", err, sizeof err) == 0,
		      "load veip.ini: %s", err);
		omci_gpe_set_data_lan(3);
		omci_gpe_attach(g, m);

		{ struct attrv c[] = { { 0, 10, NULL, 0 }, { 6, 0x0101, NULL, 0 } };
		  send_msg(m, OMCI_MT_CREATE, 171, 1, c, 2); }
		/* OLT deletes default 1-tag and 2-tag rules from an empty table */
		ev_rule(m, 1, 0xf8000000u, 0xe8000000u, 0xffffffffu, 0xffffffffu);
		ev_rule(m, 1, 0xe8000000u, 0xe8000000u, 0xffffffffu, 0xffffffffu);
		CHECK(omci_mib_table(m, 171, 1, 5, rows, sizeof rows) == 0,
		      "ME 171 attr 5 should remain empty after deleting absent defaults");
		CHECK(h.lan[3].ext_vlan_enable_ingress == 0 && h.lan[3].ext_vlan_enable_egress == 0,
		      "ExtVLAN must not be enabled with bogus discard rules");

		/* Add rule then delete it via 0xFFFFFFFF 0xFFFFFFFF */
		ev_rule(m, 1, 0xf8000000u, 0x80320000u, 0x400f0000u, 0x00080320u);
		CHECK(omci_mib_table(m, 171, 1, 5, rows, sizeof rows) == 16,
		      "ME 171 should contain 1 rule after add");
		CHECK(h.lan[3].ext_vlan_enable_ingress == 1,
		      "ExtVLAN ingress should be enabled after add");
		ev_rule(m, 1, 0xf8000000u, 0x80320000u, 0xffffffffu, 0xffffffffu);
		CHECK(omci_mib_table(m, 171, 1, 5, rows, sizeof rows) == 0,
		      "ME 171 should be empty after deleting added rule");
		CHECK(h.lan[3].ext_vlan_enable_ingress == 0 && h.lan[3].ext_vlan_enable_egress == 0,
		      "ExtVLAN should disable cleanly after rule deletion");

		omci_gpe_free(g);
		omci_mib_free(m);
	}

	/* Subtest B: Live Airtel Huawei PPTP 5-row sequence after default deletions */
	{
		struct hw h;
		struct gpe_io io = { &h, fake_xchg };
		struct omci_mib *m = omci_mib_new();
		struct omci_gpe *g = omci_gpe_new(&io);
		char err[128] = {0};
		uint8_t rows[8 * 16];

		hw_init(&h);
		CHECK(omci_mib_load_path(m, "testdata/pptp.ini", err, sizeof err) == 0,
		      "load pptp.ini: %s", err);
		omci_gpe_set_data_lan(3);
		omci_gpe_attach(g, m);

		{ struct attrv c[] = { { 0, 2, NULL, 0 }, { 6, 0x0101, NULL, 0 } };
		  send_msg(m, OMCI_MT_CREATE, 171, 1, c, 2); }
		{ struct attrv s[] = { { 2, 0x8100, NULL, 0 }, { 3, 0x8100, NULL, 0 }, { 4, 0, NULL, 0 } };
		  send_msg(m, OMCI_MT_SET, 171, 1, s, 3); }
		ev_rule(m, 1, 0xf8000000u, 0xe8000000u, 0xffffffffu, 0xffffffffu);
		ev_rule(m, 1, 0xe8000000u, 0xe8000000u, 0xffffffffu, 0xffffffffu);
		ev_rule(m, 1, 0xf8000000u, 0xf8000000u, 0xc00f0000u, 0x000f0000u);
		ev_rule(m, 1, 0xf8000000u, 0x814a0000u, 0x400f0000u, 0x000814a0u);
		ev_rule(m, 1, 0xf8000000u, 0x80320000u, 0x400f0000u, 0x00080320u);
		ev_rule(m, 1, 0xe8000000u, 0xe8000000u, 0x000f0000u, 0x000f0000u);
		ev_rule(m, 1, 0xf8000000u, 0xe8000000u, 0x000f0000u, 0x000f0000u);

		CHECK(omci_mib_table(m, 171, 1, 5, rows, sizeof rows) == 5 * 16,
		      "ME 171 should hold exact 5 live Huawei rows");
		CHECK(h.lan[3].ext_vlan_enable_ingress == 1 && h.lan[3].ext_vlan_enable_egress == 1,
		      "LAN 3 ExtVLAN ingress+egress must both be enabled");
		CHECK(h.bad == 0, "unexpected bad ioctl (%u)", h.bad);

		omci_gpe_free(g);
		omci_mib_free(m);
	}
}

int main(void)
{
	test_veip_multi_olt();
	test_pptp_sfu();
	test_airtel_huawei_live_replay();
	test_me171_delete_and_huawei_pptp();
	if (failures) {
		fprintf(stderr, "airtel_veip: %d failure(s)\n", failures);
		return 1;
	}
	printf("airtel_veip: ok\n");
	return 0;
}
