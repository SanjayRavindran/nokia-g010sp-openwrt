/* SPDX-License-Identifier: GPL-2.0-only */
/* Host test: gpon-lan against a fake driver. Checks the exact ioctl sequence
 * and the structures sent, for a cold start, a repeat run and a GPE that never
 * comes up. No device is opened: open() on /dev/null stands in for /dev/onu0. */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/types.h>

#include "drv_onu_std_defs.h"
#include "drv_onu_interface.h"
#include "drv_onu_resource.h"
#include "drv_onu_common_interface.h"
#include "drv_onu_gpe_interface.h"
#include "drv_onu_gpe_tables_interface.h"
#include "drv_onu_lan_interface.h"
#include "drv_onu_error.h"

int gpon_lan_main(int argc, char **argv);

static unsigned long seq[32];
static int nseq;
static int gpe_ready_after;	/* CFG_GET calls answered "not initialised" first */
static int mux_now;		/* what the fake driver reports */
static struct lan_cfg last_cfg;
static struct lan_port_cfg last_pc;
static struct lan_port_index last_en;

int xchg(int fd, unsigned long cmd, void *data, size_t len)
{
	(void)fd;
	if (cmd == FIO_LAN_CFG_GET) {
		struct lan_cfg *c = data;

		if (gpe_ready_after-- > 0)
			return 1;
		memset(c, 0, len);
		c->mux_mode = (enum lan_interface_mux_mode)mux_now;
		return 0;
	}
	assert(nseq < 32);
	seq[nseq++] = cmd;
	if (cmd == FIO_LAN_CFG_SET) {
		memcpy(&last_cfg, data, sizeof last_cfg);
		mux_now = last_cfg.mux_mode;
	} else if (cmd == FIO_LAN_PORT_CFG_SET) {
		memcpy(&last_pc, data, sizeof last_pc);
	} else if (cmd == FIO_LAN_PORT_ENABLE) {
		memcpy(&last_en, data, sizeof last_en);
	}
	return 0;
}

static void reset(int ready_after, int mux)
{
	nseq = 0;
	gpe_ready_after = ready_after;
	mux_now = mux;
	memset(&last_cfg, 0, sizeof last_cfg);
	memset(&last_pc, 0, sizeof last_pc);
	memset(&last_en, 0, sizeof last_en);
}

int main(void)
{
	char *a1[] = { "gpon-lan", "setup", "--device", "/dev/null", "--wait", "5", NULL };
	char *a2[] = { "gpon-lan", "setup", "--device", "/dev/null", "--wait", "0", NULL };
	int i;

	/* cold start, GPE ready after 2 probes */
	reset(2, LAN_MUX_UNDEFINED);
	assert(gpon_lan_main(6, a1) == 0);
	assert(nseq == 5);
	assert(seq[0] == FIO_LAN_INIT);
	assert(seq[1] == FIO_LAN_CFG_SET);
	assert(seq[2] == FIO_GPE_SHARED_BUFFER_CFG_SET);
	assert(seq[3] == FIO_LAN_PORT_CFG_SET);
	assert(seq[4] == FIO_LAN_PORT_ENABLE);
	assert(last_cfg.mux_mode == LAN_MUX_RGMII2_SGMII);
	for (i = 0; i < 4; i++)
		assert(last_cfg.mdio_dev_addr[i] == ONU_LAN_MDIO_ADDR_NULL);
	assert(last_cfg.mdio_en == 0);
	assert(last_pc.index == 3);
	assert(last_pc.uni_port_en == 0);
	assert(last_pc.mode == LAN_MODE_SGMII_SLOW);
	assert(last_pc.duplex_mode == LAN_PHY_MODE_DUPLEX_FULL);
	assert(last_pc.flow_control_mode == LAN_FLOW_CONTROL_MODE_NONE);
	assert(last_pc.speed_mode == LAN_MODE_SPEED_1000);
	assert(last_pc.max_frame_size == 1518);
	assert(last_en.index == 3);

	/* repeat run: multiplexer already set, FIO_LAN_INIT must not repeat */
	reset(0, LAN_MUX_RGMII2_SGMII);
	assert(gpon_lan_main(6, a1) == 0);
	assert(nseq == 3);
	assert(seq[0] == FIO_GPE_SHARED_BUFFER_CFG_SET);
	assert(seq[1] == FIO_LAN_PORT_CFG_SET);
	assert(seq[2] == FIO_LAN_PORT_ENABLE);

	/* 2.5G HSGMII speed */
	{
		char *a25[] = { "gpon-lan", "setup", "--device", "/dev/null", "--speed", "2500", "--wait", "0", NULL };
		char *abad[] = { "gpon-lan", "setup", "--device", "/dev/null", "--speed", "500", NULL };

		reset(0, LAN_MUX_RGMII2_SGMII);
		assert(gpon_lan_main(8, a25) == 0);
		assert(last_pc.mode == LAN_MODE_SGMII_FAST);
		assert(last_pc.speed_mode == LAN_MODE_SPEED_2500);
		assert(gpon_lan_main(6, abad) == 2);
	}

	/* GPE never initialised: nothing is configured, non-zero exit */
	reset(1000, LAN_MUX_UNDEFINED);
	assert(gpon_lan_main(6, a2) == 1);
	assert(nseq == 0);

	puts("test_lan: ok");
	return 0;
}
