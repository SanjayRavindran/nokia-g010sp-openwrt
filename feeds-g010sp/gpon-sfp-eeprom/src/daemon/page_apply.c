/* SPDX-License-Identifier: GPL-2.0-only */
#include "page_apply.h"

#include "devio.h"

#ifndef LINUX
#define LINUX 1
#endif
#include "drv_onu_gpe_interface.h"
#include "drv_onu_gtc_interface.h"

#include <string.h>

/* onu_io_copy writes table->size_out bytes into the user pointer and
 * ignores the length in the exchange. The factory commands encode 20
 * bytes; these objects are what driver 4.5.0 actually copies.
 *
 * FIO_GPE_CAPABILITY_GET (nr 0x6C) size_out = sizeof(gpe_capability) = 24.
 * FIO_GPE_PORT_INDEX_GET (nr 0x6B) size_in = 8, size_out = 24.
 * The copy_to_user runs even when the handler returns
 * ONU_STATUS_GPE_NOT_INITIALIZED (-4).
 *
 * Factory (FUN_00401d14) reuses one buffer: read, store 0 or 2 at
 * offset 4, write it back. Offset 4 is max_gpix, is_uni and the
 * port-index input's is_uni. */
union sfp_gpe_page {
	struct gpe_capability cap;
	struct gpe_eport_create eport;
	struct gpe_egress_port index;
};

_Static_assert(sizeof(union sfp_gpe_page) == sizeof(struct gpe_capability),
	       "gpe page holds capability");
_Static_assert(sizeof(union sfp_gpe_page) >= sizeof(struct gpe_eport_create),
	       "gpe page holds eport");
_Static_assert(offsetof(struct gpe_capability, max_gpix) == 4, "word +4");
_Static_assert(offsetof(struct gpe_egress_port, is_uni) == 4, "is_uni");
_Static_assert(offsetof(struct gpe_eport_create, is_uni) == 4, "eport is_uni");
_Static_assert(sizeof(struct gtc_dgasp_msg) == 16, "dying gasp");

static void dg_store_words(struct gtc_dgasp_msg *dg, uint32_t w0, uint32_t w1)
{
	memcpy(dg->dying_gasp_msg, &w0, 4);
	memcpy(dg->dying_gasp_msg + 4, &w1, 4);
}

int sfp_dg_get_words(int fd, sfp_ioc_fn ioc, uint32_t w[2])
{
	struct gtc_dgasp_msg dg;

	memset(&dg, 0, sizeof dg);
	if (ioc(fd, SFP_IOC_DG_GET, &dg, sizeof dg) != 0)
		return -1;
	memcpy(&w[0], dg.dying_gasp_msg, 4);
	memcpy(&w[1], dg.dying_gasp_msg + 4, 4);
	return 0;
}

int sfp_a2_page_apply(int onu_fd, const struct sff_page_plan *st, sfp_ioc_fn ioc)
{
	struct gtc_dgasp_msg dg;
	union sfp_gpe_page gpe;
	uint32_t onu15;

	if (st->need_dg_set) {
		memset(&dg, 0, sizeof dg);
		if (ioc(onu_fd, SFP_IOC_DG_GET, &dg, sizeof dg) != 0)
			return -2;
		/* Factory writes the two host words at +0 and +4 and
		 * leaves the rest of the message, including
		 * dying_gasp_auto, as the GET returned it. */
		dg_store_words(&dg, st->dg_word0, st->dg_word1);
		if (ioc(onu_fd, SFP_IOC_DG_SET, &dg, sizeof dg) != 0)
			return -2;
	}
	memset(&gpe, 0, sizeof gpe);
	if (ioc(onu_fd, SFP_IOC_GPE_RD, &gpe, sizeof gpe) != 0)
		return -1;
	gpe.index.is_uni = st->gpe_word1;
	if (ioc(onu_fd, SFP_IOC_GPE_WR, &gpe, sizeof gpe) != 0)
		return -1;
	onu15 = st->onu15;
	if (ioc(onu_fd, SFP_IOC_ONU15, &onu15, sizeof onu15) != 0)
		return -1;
	return 0;
}
