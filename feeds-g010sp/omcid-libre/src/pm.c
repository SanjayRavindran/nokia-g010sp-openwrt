/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * ITU-T G.988 Performance Monitoring (PM) hardware counter reader.
 * Bridges OMCI GET / GET_CURRENT_DATA for PM MEs (24, 50, 51, 89, 296, 312,
 * 321, 322, 334, 341) directly to Lantiq Falcon /dev/onu0 counter ioctls.
 */
#include "omci.h"
#include "gpe.h"

#include <string.h>
#include <sys/ioctl.h>

#include "drv_onu_interface.h"
#include "drv_onu_gpe_interface.h"
#include "drv_onu_lan_interface.h"
#include "drv_onu_gtc_interface.h"

static void put_u32_attr(struct omci_mib *m, uint16_t cid, uint16_t me,
			 unsigned idx, uint64_t val)
{
	uint8_t b[4];
	uint32_t v = val > 0xffffffffULL ? 0xffffffffu : (uint32_t)val;

	omci_put_be32(b, v);
	(void)omci_mib_set_scalar_ro(m, cid, me, idx, b, 4);
}

static void put_u16_attr(struct omci_mib *m, uint16_t cid, uint16_t me,
			 unsigned idx, uint64_t val)
{
	uint8_t b[2];
	uint16_t v = val > 0xffffULL ? 0xffffu : (uint16_t)val;

	omci_put_be16(b, v);
	(void)omci_mib_set_scalar_ro(m, cid, me, idx, b, 2);
}

static void put_u64_attr(struct omci_mib *m, uint16_t cid, uint16_t me,
			 unsigned idx, uint64_t val)
{
	uint8_t b[8];

	omci_put_be32(b, (uint32_t)(val >> 32));
	omci_put_be32(b + 4, (uint32_t)(val & 0xffffffffu));
	(void)omci_mib_set_scalar_ro(m, cid, me, idx, b, 8);
}

static uint32_t resolve_lan_port(uint16_t me_id)
{
	int dlan = omci_gpe_data_lan();

	if (dlan >= 0 && dlan <= 3 && (me_id == 0x0101u || me_id == 0u || me_id == 3u))
		return (uint32_t)dlan;
	return (uint32_t)(me_id & 0x3u);
}

int omci_pm_is_pm_class(uint16_t class_id)
{
	switch (class_id) {
	case 24:
	case 51:
	case 52:
	case 89:
	case 292:
	case 296:
	case 312:
	case 321:
	case 322:
	case 334:
	case 341:
	case 425:
		return 1;
	default:
		return 0;
	}
}

int omci_pm_refresh(struct omci_mib *m, uint16_t class_id, uint16_t me_id,
		    const struct omci_pm_io *io)
{
	if (!m || !io || !io->ioctl_fn)
		return 0; /* Offline test MIB without hardware ioctl hook: keep stored values */

	switch (class_id) {
	case 24:
	case 89:
	case 296: {
		union lan_counter_get_u lu;

		memset(&lu, 0, sizeof(lu));
		lu.in.index = resolve_lan_port(me_id);
		lu.in.curr = 1;
		if (io->ioctl_fn(io->ctx, FIO_LAN_COUNTER_GET, &lu, sizeof(lu)) != 0)
			return -1;
		if (class_id == 24) {
			struct lan_cnt_val lv = lu.out.val;
			const struct lan_cnt_val *v = &lv;
			put_u32_attr(m, class_id, me_id, 2, v->mac.rx_fcs_err);
			put_u32_attr(m, class_id, me_id, 3, v->mac.exc_col);
			put_u32_attr(m, class_id, me_id, 4, v->mac.late_col);
			put_u32_attr(m, class_id, me_id, 5, v->rx.rx_oversized_frames);
			put_u32_attr(m, class_id, me_id, 6, v->mac.rx_buff_overflow_events + v->rx.buffer_overflow);
			put_u32_attr(m, class_id, me_id, 7, v->mac.tx_buff_overflow_events);
			put_u32_attr(m, class_id, me_id, 8, v->mac.sgl_col);
			put_u32_attr(m, class_id, me_id, 9, v->mac.mul_col);
			put_u32_attr(m, class_id, me_id, 10, v->mac.sqe_test);
			put_u32_attr(m, class_id, me_id, 11, v->mac.def_trans);
			put_u32_attr(m, class_id, me_id, 12, v->mac.tx_mac_err);
			put_u32_attr(m, class_id, me_id, 13, v->mac.carrier_sense_err);
			put_u32_attr(m, class_id, me_id, 14, v->mac.algn_err);
			put_u32_attr(m, class_id, me_id, 15, v->rx.mac_error);
		} else if (class_id == 89) {
			put_u32_attr(m, class_id, me_id, 2, lu.out.val.sce.rx_non_pppoe_frames);
		} else {
			struct lan_cnt_val lv = lu.out.val;
			const struct lan_cnt_val *v = &lv;
			put_u32_attr(m, class_id, me_id, 2, v->mac.tx_drop_events);
			put_u32_attr(m, class_id, me_id, 3, v->rx.rx_bytes + v->tx.tx_bytes);
			put_u32_attr(m, class_id, me_id, 4, v->rx.rx_frames + v->tx.tx_frames);
			put_u32_attr(m, class_id, me_id, 5, v->sce.rx_bc_frames);
			put_u32_attr(m, class_id, me_id, 6, v->sce.rx_mc_frames);
			put_u32_attr(m, class_id, me_id, 7, v->rx.rx_undersized_frames);
			put_u32_attr(m, class_id, me_id, 8, v->mac.rx_frag + v->mac.tx_frag);
			put_u32_attr(m, class_id, me_id, 9, v->mac.tx_jabber_frames);
			put_u32_attr(m, class_id, me_id, 10, v->rx.rx64 + v->tx.tx64);
			put_u32_attr(m, class_id, me_id, 11, v->rx.rx65 + v->tx.tx65);
			put_u32_attr(m, class_id, me_id, 12, v->rx.rx128 + v->tx.tx128);
			put_u32_attr(m, class_id, me_id, 13, v->rx.rx256 + v->tx.tx256);
			put_u32_attr(m, class_id, me_id, 14, v->rx.rx512 + v->tx.tx512);
			put_u32_attr(m, class_id, me_id, 15, v->rx.rx1024 + v->tx.tx1024);
		}
		return 0;
	}
	case 51: {
		union gpe_bridge_counter_get_u bu;
		uint32_t bidx = (uint32_t)(me_id & 0x7u);

		(void)omci_gpe_bridge_idx(io->gpe, me_id, &bidx);
		memset(&bu, 0, sizeof(bu));
		bu.in.bridge_index = bidx;
		bu.in.curr = 1;
		if (io->ioctl_fn(io->ctx, FIO_GPE_BRIDGE_COUNTER_GET, &bu, sizeof(bu)) != 0)
			return -1;
		put_u32_attr(m, class_id, me_id, 2, bu.out.cnt_val.learning_discard);
		return 0;
	}
	case 52: {
		union gpe_bridge_port_counter_get_u bpu;
		uint32_t bpidx = (uint32_t)(me_id & 0x3fu);

		(void)omci_gpe_bp_idx(io->gpe, me_id, &bpidx);
		memset(&bpu, 0, sizeof(bpu));
		bpu.in.index = bpidx;
		bpu.in.curr = 1;
		if (io->ioctl_fn(io->ctx, FIO_GPE_BRIDGE_PORT_COUNTER_GET, &bpu, sizeof(bpu)) != 0)
			return -1;
		put_u32_attr(m, class_id, me_id, 2, bpu.out.val.ebp_good);
		put_u32_attr(m, class_id, me_id, 3, 0);
		put_u32_attr(m, class_id, me_id, 4, 0);
		put_u32_attr(m, class_id, me_id, 5, bpu.out.val.ibp_good + bpu.out.val.ibp_discard);
		put_u32_attr(m, class_id, me_id, 6, bpu.out.val.ibp_discard + bpu.out.val.ebp_discard);
		return 0;
	}
	case 425: {
		union lan_counter_get_u lu;

		memset(&lu, 0, sizeof(lu));
		lu.in.index = resolve_lan_port(me_id);
		lu.in.curr = 1;
		if (io->ioctl_fn(io->ctx, FIO_LAN_COUNTER_GET, &lu, sizeof(lu)) != 0)
			return -1;
		{
			struct lan_cnt_val lv = lu.out.val;
			const struct ictrll_counter *rx = &lv.rx;
			put_u64_attr(m, class_id, me_id, 2, rx->buffer_overflow);
			put_u64_attr(m, class_id, me_id, 3, rx->rx_bytes);
			put_u64_attr(m, class_id, me_id, 4, rx->rx_frames);
			put_u64_attr(m, class_id, me_id, 5, lv.sce.rx_bc_frames);
			put_u64_attr(m, class_id, me_id, 6, lv.sce.rx_mc_frames);
			put_u64_attr(m, class_id, me_id, 7, lv.mac.rx_fcs_err);
			put_u64_attr(m, class_id, me_id, 8, rx->rx_undersized_frames);
			put_u64_attr(m, class_id, me_id, 9, rx->rx_oversized_frames);
			put_u64_attr(m, class_id, me_id, 10, rx->rx64);
			put_u64_attr(m, class_id, me_id, 11, rx->rx65);
			put_u64_attr(m, class_id, me_id, 12, rx->rx128);
			put_u64_attr(m, class_id, me_id, 13, rx->rx256);
			put_u64_attr(m, class_id, me_id, 14, rx->rx512);
			put_u64_attr(m, class_id, me_id, 15, rx->rx1024);
		}
		return 0;
	}
	case 321:
	case 322:
	case 334: {
		union lan_counter_get_u lu;

		memset(&lu, 0, sizeof(lu));
		lu.in.index = resolve_lan_port(me_id);
		lu.in.curr = 1;
		if (io->ioctl_fn(io->ctx, FIO_LAN_COUNTER_GET, &lu, sizeof(lu)) != 0)
			return -1;
		if (class_id == 321) {
			struct lan_cnt_val lv = lu.out.val;
			const struct octrll_counter *tx = &lv.tx;
			put_u32_attr(m, class_id, me_id, 2, lv.mac.tx_drop_events);
			put_u32_attr(m, class_id, me_id, 3, tx->tx_bytes);
			put_u32_attr(m, class_id, me_id, 4, tx->tx_frames);
			put_u32_attr(m, class_id, me_id, 5, 0);
			put_u32_attr(m, class_id, me_id, 6, 0);
			put_u32_attr(m, class_id, me_id, 7, lv.mac.rx_fcs_err);
			put_u32_attr(m, class_id, me_id, 8, 0);
			put_u32_attr(m, class_id, me_id, 9, lv.mac.tx_jabber_frames);
			put_u32_attr(m, class_id, me_id, 10, tx->tx64);
			put_u32_attr(m, class_id, me_id, 11, tx->tx65);
			put_u32_attr(m, class_id, me_id, 12, tx->tx128);
			put_u32_attr(m, class_id, me_id, 13, tx->tx256);
			put_u32_attr(m, class_id, me_id, 14, tx->tx512);
			put_u32_attr(m, class_id, me_id, 15, tx->tx1024);
		} else {
			struct lan_cnt_val lv = lu.out.val;
			const struct ictrll_counter *rx = &lv.rx;
			put_u32_attr(m, class_id, me_id, 2, rx->buffer_overflow);
			put_u32_attr(m, class_id, me_id, 3, rx->rx_bytes);
			put_u32_attr(m, class_id, me_id, 4, rx->rx_frames);
			put_u32_attr(m, class_id, me_id, 5, lv.sce.rx_bc_frames);
			put_u32_attr(m, class_id, me_id, 6, lv.sce.rx_mc_frames);
			put_u32_attr(m, class_id, me_id, 7, lv.mac.rx_fcs_err);
			put_u32_attr(m, class_id, me_id, 8, rx->rx_undersized_frames);
			put_u32_attr(m, class_id, me_id, 9, rx->rx_oversized_frames);
			put_u32_attr(m, class_id, me_id, 10, rx->rx64);
			put_u32_attr(m, class_id, me_id, 11, rx->rx65);
			put_u32_attr(m, class_id, me_id, 12, rx->rx128);
			put_u32_attr(m, class_id, me_id, 13, rx->rx256);
			put_u32_attr(m, class_id, me_id, 14, rx->rx512);
			put_u32_attr(m, class_id, me_id, 15, rx->rx1024);
		}
		return 0;
	}
	case 312: {
		union gtc_counter_get_u gu;

		memset(&gu, 0, sizeof(gu));
		gu.in.curr = 1;
		if (io->ioctl_fn(io->ctx, FIO_GTC_COUNTER_GET, &gu, sizeof(gu)) != 0)
			return -1;
		put_u32_attr(m, class_id, me_id, 2, gu.out.val.fec_error_corr);
		put_u32_attr(m, class_id, me_id, 3, gu.out.val.fec_words_corr);
		put_u32_attr(m, class_id, me_id, 4, gu.out.val.fec_words_uncorr);
		put_u32_attr(m, class_id, me_id, 5, gu.out.val.fec_words_total);
		put_u16_attr(m, class_id, me_id, 6, gu.out.val.fec_words_corr > 0 ? 1u : 0u);
		return 0;
	}
	case 292:
		return 0;
	case 341: {
		union gpe_gem_counter_get_u gcu;
		union gpe_gem_port_get_u gpu;
		size_t plen = 0;
		const uint8_t *p = omci_mib_scalar(m, 268, me_id, 0, &plen);
		uint32_t gpix = (uint32_t)(me_id & 0xffu);

		if (p && plen == 2) {
			memset(&gpu, 0, sizeof(gpu));
			gpu.in.val = omci_be16(p);
			if (io->ioctl_fn(io->ctx, FIO_GPE_GEM_PORT_GET, &gpu, sizeof(gpu)) == 0)
				gpix = gpu.out.gem_port_index;
		}
		memset(&gcu, 0, sizeof(gcu));
		gcu.in.gem_port_index = gpix;
		gcu.in.curr = 1;
		if (io->ioctl_fn(io->ctx, FIO_GPE_GEM_COUNTER_GET, &gcu, sizeof(gcu)) != 0)
			return -1;
		put_u32_attr(m, class_id, me_id, 2, gcu.out.cnt_val.tx.tx_frames);
		put_u32_attr(m, class_id, me_id, 3, gcu.out.cnt_val.rx.rx_frames);
		put_u64_attr(m, class_id, me_id, 4, gcu.out.cnt_val.rx.rx_bytes);
		put_u64_attr(m, class_id, me_id, 5, gcu.out.cnt_val.tx.tx_bytes);
		put_u32_attr(m, class_id, me_id, 6, 0);
		return 0;
	}
	default:
		return 0;
	}
}
