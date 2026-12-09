/* SPDX-License-Identifier: GPL-2.0-only */
#include "omci.h"
#include "gpe.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include "drv_onu_interface.h"
#include "drv_onu_gpe_interface.h"
#include "drv_onu_gpe_tables_interface.h"
#include "drv_onu_gpe_tables.h"
#include "drv_onu_lan_interface.h"
#include "drv_onu_gtc_interface.h"

static int send_omci(struct omci_mib *m, uint8_t mt, uint16_t cid, uint16_t inst,
		     const uint8_t *c, struct omci_frame *resp)
{
	struct omci_frame req;
	struct omci_sink sink = { 0 };
	uint8_t raw[OMCI_FRAME_LEN], out[OMCI_FRAME_LEN];

	memset(&req, 0, sizeof req);
	req.tci = 0x2233;
	req.message_type = (uint8_t)(mt | OMCI_AR);
	req.device_id = OMCI_DEVICE_BASELINE;
	req.class_id = cid;
	req.instance = inst;
	if (c)
		memcpy(req.contents, c, OMCI_CONTENTS_LEN);
	omci_encode(&req, &omci_passthrough, raw);
	if (!omci_handle_frame(m, raw, sizeof raw, &sink, &omci_passthrough, out))
		return -1;
	if (!omci_decode(out, sizeof out, resp))
		return -1;
	return 0;
}

static int mock_pm_ioctl(void *ctx, unsigned long cmd, void *arg, size_t len)
{
	(void)ctx;
	(void)len;
	if (cmd == FIO_LAN_COUNTER_GET) {
		union lan_counter_get_u *u = arg;
		memset(&u->out, 0, sizeof u->out);
		u->out.val.mac.rx_fcs_err = 7;
		u->out.val.rx.rx_frames = 1234;
		u->out.val.rx.rx_bytes = 987654;
		u->out.val.tx.tx_frames = 4321;
		return 0;
	}
	if (cmd == FIO_GPE_BRIDGE_PORT_COUNTER_GET) {
		union gpe_bridge_port_counter_get_u *u = arg;
		memset(&u->out, 0, sizeof u->out);
		u->out.val.ebp_good = 555;
		u->out.val.ibp_good = 666;
		u->out.val.ibp_discard = 3;
		return 0;
	}
	if (cmd == FIO_GTC_COUNTER_GET) {
		union gtc_counter_get_u *u = arg;
		memset(&u->out, 0, sizeof u->out);
		u->out.val.fec_error_corr = 42;
		u->out.val.fec_words_corr = 11;
		u->out.val.fec_words_uncorr = 1;
		u->out.val.fec_words_total = 999999;
		return 0;
	}
	if (cmd == FIO_GPE_GEM_PORT_GET) {
		union gpe_gem_port_get_u *u = arg;
		u->out.gem_port_index = 9;
		return 0;
	}
	if (cmd == FIO_GPE_GEM_COUNTER_GET) {
		union gpe_gem_counter_get_u *u = arg;
		assert(u->in.gem_port_index == 9);
		memset(&u->out, 0, sizeof u->out);
		u->out.cnt_val.tx.tx_frames = 1001;
		u->out.cnt_val.rx.rx_frames = 2002;
		u->out.cnt_val.rx.rx_bytes = 0x1122334455ULL;
		u->out.cnt_val.tx.tx_bytes = 0x66778899aaULL;
		return 0;
	}
	return -1;
}

struct fake_gpe {
	unsigned meter_creates, meter_sets, meter_dels;
	struct gpe_meter_cfg last_meter;
	int meter_active;
	uint32_t ds_gem_meter_en, ds_gem_meter_id;
	struct gpe_table_entry ds_gem;
	struct gpe_table_entry us_gem;
	struct gpe_table_entry lan_port;
};

static int fake_gpe_xchg(void *ctx, unsigned long cmd, void *data, size_t len)
{
	struct fake_gpe *f = ctx;
	(void)len;

	switch (cmd) {
	case FIO_GPE_TCONT_GET: {
		union gpe_tcont_get_u *u = data;
		u->out.alloc_id = 0xFFu;
		return 0;
	}
	case FIO_GPE_FLAT_EGRESS_PATH_CREATE:
	case FIO_GPE_TCONT_SET:
	case FIO_GPE_TCONT_DELETE:
	case FIO_GPE_GEM_PORT_ADD:
	case FIO_GPE_GEM_PORT_SET:
	case FIO_GPE_GEM_PORT_DELETE:
	case FIO_GPE_BRIDGE_PORT_CFG_SET:
	case FIO_GPE_TAGGING_FILTER_SET:
	case FIO_GPE_ANI_EXCEPTION_CFG_SET:
		return 0;
	case FIO_GPE_GEM_PORT_GET: {
		union gpe_gem_port_get_u *u = data;
		u->out.gem_port_index = 12;
		return 0;
	}
	case FIO_GPE_METER_CREATE: {
		struct gpe_meter *m = data;
		m->index = 4; /* even Falcon TBM index */
		f->meter_creates++;
		f->meter_active = 1;
		return 0;
	}
	case FIO_GPE_METER_CFG_SET: {
		const struct gpe_meter_cfg *cfg = data;
		f->meter_sets++;
		f->last_meter = *cfg;
		return 0;
	}
	case FIO_GPE_METER_DELETE: {
		f->meter_dels++;
		f->meter_active = 0;
		return 0;
	}
	case FIO_GPE_TABLE_ENTRY_GET: {
		union gpe_table_entry_u *u = data;
		memset(&u->out, 0, sizeof u->out);
		u->out.id = u->in.id;
		u->out.index = u->in.index;
		if (u->in.id == ONU_GPE_DS_GEM_PORT_TABLE_ID)
			u->out.data.ds_gem_port = f->ds_gem.data.ds_gem_port;
		else if (u->in.id == ONU_GPE_US_GEM_PORT_TABLE_ID)
			u->out.data.us_gem_port = f->us_gem.data.us_gem_port;
		else if (u->in.id == ONU_GPE_LAN_PORT_TABLE_ID)
			u->out.data.lan_port = f->lan_port.data.lan_port;
		return 0;
	}
	case FIO_GPE_TABLE_ENTRY_SET: {
		const struct gpe_table_entry *e = data;
		if (e->id == ONU_GPE_DS_GEM_PORT_TABLE_ID) {
			f->ds_gem = *e;
			f->ds_gem_meter_en = e->data.ds_gem_port.ds_gem_meter_enable;
			f->ds_gem_meter_id = e->data.ds_gem_port.ds_gem_meter_id;
		} else if (e->id == ONU_GPE_US_GEM_PORT_TABLE_ID) {
			f->us_gem = *e;
		} else if (e->id == ONU_GPE_LAN_PORT_TABLE_ID) {
			f->lan_port = *e;
		}
		return 0;
	}
	case FIO_GPE_TABLE_ENTRY_DELETE: {
		const struct gpe_table_entry *e = data;
		if (e->id == ONU_GPE_DS_GEM_PORT_TABLE_ID) {
			memset(&f->ds_gem, 0, sizeof f->ds_gem);
			f->ds_gem_meter_en = 0;
			f->ds_gem_meter_id = 0;
		}
		return 0;
	}
	default:
		return 0;
	}
}

static void test_pm_and_catalog(void)
{
	struct omci_mib *m;
	struct omci_pm_io pio = { mock_pm_ioctl, NULL, NULL };
	struct omci_frame resp;
	uint8_t c[OMCI_CONTENTS_LEN] = {0};
	char err[128] = {0};

	assert(omci_classes_consistent() == 1);
	m = omci_mib_new();
	assert(m != NULL);
	assert(omci_mib_parse(m, "11 0x0101\n268 1 256 0 3 0 0 0 0 0 0\n", err, sizeof err) == 0);
	omci_mib_set_pm_io(m, &pio);

	/* Create ME 312 (FEC PM) & ME 341 (GEM CTP PM) */
	omci_put_be16(c, 0x0001);
	assert(send_omci(m, OMCI_MT_CREATE, 312, 0x0001, c, &resp) == 0);
	assert(resp.contents[0] == OMCI_RC_SUCCESS);

	assert(send_omci(m, OMCI_MT_CREATE, 341, 1, c, &resp) == 0);
	assert(resp.contents[0] == OMCI_RC_SUCCESS);

	/* GET_CURRENT_DATA on ME 312 attr 2 (corrected bytes = 42, bit 13 -> 0x2000) */
	memset(c, 0, sizeof c);
	omci_put_be16(c, 0x2000);
	assert(send_omci(m, OMCI_MT_GET_CURRENT, 312, 0x0001, c, &resp) == 0);
	assert(resp.contents[0] == OMCI_RC_SUCCESS);
	assert(omci_be32(resp.contents + 3) == 42u);

	/* GET_CURRENT_DATA on ME 341 attr 4 (rx payload bytes 64-bit, bit 11 -> 0x0800) */
	memset(c, 0, sizeof c);
	omci_put_be16(c, 0x0800);
	assert(send_omci(m, OMCI_MT_GET_CURRENT, 341, 1, c, &resp) == 0);
	assert(resp.contents[0] == OMCI_RC_SUCCESS);
	assert(omci_be32(resp.contents + 3) == 0x11u);
	assert(omci_be32(resp.contents + 7) == 0x22334455u);

	/* GET_CURRENT_DATA on non-PM ME returns NOT_SUPPORTED */
	memset(c, 0, sizeof c);
	omci_put_be16(c, 0x8000);
	assert(send_omci(m, OMCI_MT_GET_CURRENT, 11, 0x0101, c, &resp) == 0);
	assert(resp.contents[0] == OMCI_RC_NOT_SUPPORTED);

	omci_mib_free(m);
}

static void test_metering_and_swdl_stage_ack(void)
{
	struct fake_gpe fg;
	struct gpe_io io = { &fg, fake_gpe_xchg };
	struct omci_gpe *g;
	struct omci_mib *m;
	struct omci_frame resp;
	uint8_t c[OMCI_CONTENTS_LEN] = {0};
	char dir[] = "/tmp/g988-swdl-XXXXXX";
	uint8_t img[62];
	uint32_t crc;
	char err[128] = {0};
	size_t len = 0;
	const uint8_t *val;

	memset(&fg, 0, sizeof fg);
	m = omci_mib_new();
	assert(omci_mib_parse(m,
		"7 0\n7 1\n11 0x0101\n262 0x8000 256\n277 0x0001\n277 0x8001\n"
		"45 1\n47 1 1 1 1 0x0101 0\n47 2 1 2 3 130 0\n"
		"130 130 0 0xffff 0xffff 0xffff 0xffff 0xffff 0xffff 0xffff 0xffff 0 0xffff\n"
		"266 1 1 1 130\n268 1 200 0x8000 3 1 0 0 0x8001 0 0 0\n",
		err, sizeof err) == 0);

	g = omci_gpe_new(&io);
	omci_gpe_set_data_lan(3);
	omci_gpe_attach(g, m);
	assert(omci_gpe_sync(g, m) == 0);

	/* Create ME 280 Traffic Descriptor: CIR=1MB/s, PIR=2MB/s, CBS=64KB, PBS=128KB, RFC 2698 */
	memset(c, 0, sizeof c);
	omci_put_be32(c, 1000000);
	omci_put_be32(c + 4, 2000000);
	omci_put_be32(c + 8, 65536);
	omci_put_be32(c + 12, 131072);
	c[16] = 1; /* colour aware */
	c[19] = 2; /* RFC 2698 */
	assert(send_omci(m, OMCI_MT_CREATE, 280, 10, c, &resp) == 0);
	assert(resp.contents[0] == OMCI_RC_SUCCESS);
	assert(fg.meter_creates == 1 && fg.meter_sets == 1);
	assert(fg.last_meter.mode == GPE_METER_RFC2698);
	assert(fg.last_meter.cir == 1000000);
	assert(fg.last_meter.pir == 2000000);

	/* Link ME 268 attr 8 (DS traffic descriptor ptr = 10) via SET */
	memset(c, 0, sizeof c);
	omci_put_be16(c, omci_mask_bit(8));
	omci_put_be16(c + 2, 10);
	assert(send_omci(m, OMCI_MT_SET, 268, 1, c, &resp) == 0);
	assert(resp.contents[0] == OMCI_RC_SUCCESS);
	assert(fg.ds_gem_meter_en == 1 && fg.ds_gem_meter_id == 4);

	/* Delete ME 280 -> L_GEMTAB unbinds first, then L_METER deletes */
	memset(c, 0, sizeof c);
	assert(send_omci(m, OMCI_MT_DELETE, 280, 10, c, &resp) == 0);
	assert(resp.contents[0] == OMCI_RC_SUCCESS);
	assert(fg.ds_gem_meter_en == 0 && fg.meter_dels == 1 && !fg.meter_active);

	/* SWDL stage_ack test */
	assert(mkdtemp(dir) != NULL);
	omci_mib_set_swdl_dir(m, dir);
	omci_mib_set_swdl_policy(m, OMCI_SWDL_STAGE_ACK);
	for (unsigned i = 0; i < sizeof img; i++)
		img[i] = (uint8_t)(i * 7 + 3);
	crc = omci_aal5_crc32(img, sizeof img);

	memset(c, 0, sizeof c);
	c[0] = 1;
	omci_put_be32(c + 1, sizeof img);
	assert(send_omci(m, OMCI_MT_START_SW_DOWNLOAD, 7, 1, c, &resp) == 0 && resp.contents[0] == 0);
	for (unsigned s = 0; s < 2; s++) {
		memset(c, 0, sizeof c);
		c[0] = 0;
		memcpy(c + 1, img + s * 31, 31);
		assert(send_omci(m, OMCI_MT_DOWNLOAD_SECTION, 7, 1, c, &resp) == 0 && resp.contents[0] == 0);
	}
	memset(c, 0, sizeof c);
	omci_put_be32(c, crc);
	omci_put_be32(c + 4, sizeof img);
	assert(send_omci(m, OMCI_MT_END_SW_DOWNLOAD, 7, 1, c, &resp) == 0 && resp.contents[0] == 0);
	assert(send_omci(m, OMCI_MT_ACTIVATE_SW, 7, 1, NULL, &resp) == 0 && resp.contents[0] == 0);
	assert(send_omci(m, OMCI_MT_COMMIT_SW, 7, 1, NULL, &resp) == 0 && resp.contents[0] == 0);

	val = omci_mib_scalar(m, 7, 1, 2, &len); /* is_active */
	assert(val && len == 1 && val[0] == 1);
	val = omci_mib_scalar(m, 7, 1, 1, &len); /* is_committed */
	assert(val && len == 1 && val[0] == 1);

	omci_gpe_free(g);
	omci_mib_free(m);
}

static void test_me79_and_me292(void)
{
	struct omci_mib *m;
	struct omci_frame resp;
	uint8_t c[OMCI_CONTENTS_LEN] = {0};

	m = omci_mib_new();
	assert(m != NULL);

	/* Creating ME 47 auto-creates paired ME 79 */
	assert(send_omci(m, OMCI_MT_CREATE, 47, 0x0001, c, &resp) == 0);
	assert(resp.contents[0] == OMCI_RC_SUCCESS);
	memset(c, 0, sizeof c);
	omci_put_be16(c, omci_mask_bit(0)); /* attr 0 */
	c[2] = 1;
	assert(send_omci(m, OMCI_MT_SET, 79, 0x0001, c, &resp) == 0);
	assert(resp.contents[0] == OMCI_RC_SUCCESS);
	memset(c, 0, sizeof c);
	assert(send_omci(m, OMCI_MT_DELETE, 47, 0x0001, c, &resp) == 0);
	assert(resp.contents[0] == OMCI_RC_SUCCESS);
	omci_put_be16(c, omci_mask_bit(0));
	c[2] = 1;
	assert(send_omci(m, OMCI_MT_SET, 79, 0x0001, c, &resp) == 0);
	assert(resp.contents[0] == OMCI_RC_UNKNOWN_INSTANCE);

	/* ME 292 CREATE / GET / GET_CURRENT / DELETE */
	memset(c, 0, sizeof c);
	omci_put_be16(c, 0x0001); /* threshold data ID */
	assert(send_omci(m, OMCI_MT_CREATE, 292, 0x0101, c, &resp) == 0);
	assert(resp.contents[0] == OMCI_RC_SUCCESS);
	memset(c, 0, sizeof c);
	omci_put_be16(c, omci_mask_bit(1)); /* threshold data ID attr 1 */
	assert(send_omci(m, OMCI_MT_GET, 292, 0x0101, c, &resp) == 0);
	assert(resp.contents[0] == OMCI_RC_SUCCESS);
	memset(c, 0, sizeof c);
	omci_put_be16(c, omci_mask_bit(2)); /* EAPOL frames RX counter */
	assert(send_omci(m, OMCI_MT_GET_CURRENT, 292, 0x0101, c, &resp) == 0);
	assert(resp.contents[0] == OMCI_RC_SUCCESS);
	memset(c, 0, sizeof c);
	assert(send_omci(m, OMCI_MT_DELETE, 292, 0x0101, c, &resp) == 0);
	assert(resp.contents[0] == OMCI_RC_SUCCESS);

	omci_mib_free(m);
}

int main(void)
{
	test_pm_and_catalog();
	test_metering_and_swdl_stage_ack();
	test_me79_and_me292();
	printf("g988_full: ok\n");
	return 0;
}
