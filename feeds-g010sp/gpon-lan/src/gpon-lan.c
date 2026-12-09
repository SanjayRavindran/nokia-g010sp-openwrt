/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * gpon-lan: brings the SGMII host link of the SFP stick up, with the 4.5.0
 * LAN ioctl API of mod_onu (/dev/onu0). Replaces the LAN part of the factory
 * onu.sh / lan.sh / lct.sh (onu lani, lancs, lanpcs, lanpe, gpe_sce_mac_set).
 *
 * It must run AFTER the GPE has been initialised (FIO_GPE_INIT, done by
 * omcid-libre): the driver answers every command outside a short pre-init
 * list with ONU_STATUS_GPE_NOT_INITIALIZED until then, and that answer is
 * also what this tool polls on. It never touches the PON side: no PLOAM
 * command, no line enable, nothing in the optic driver.
 *
 * Idempotent: lan_cfg_set is accepted only once per driver instance, so an
 * already configured multiplexer is kept (and FIO_LAN_INIT, which would
 * deactivate every LAN module, is not repeated).
 */
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>

#include "drv_onu_std_defs.h"
#include "drv_onu_interface.h"
#include "drv_onu_resource.h"
#include "drv_onu_common_interface.h"
#include "drv_onu_gpe_interface.h"
#include "drv_onu_gpe_tables_interface.h"
#include "drv_onu_lan_interface.h"
#include "drv_onu_error.h"

#ifndef GPON_LAN_TEST
#define XCHG xchg
#endif

#define EX_GPE_NOT_INIT 1	/* the driver says "GPE not initialised" */

struct opts {
	const char *dev;	/* /dev/onu0 */
	const char *netdev;	/* netdev whose MAC goes to the GPE */
	unsigned int uni;	/* LAN port of the SGMII link (3 in the 4.5.0 mux model) */
	unsigned int max_frame;
	unsigned int wait_s;	/* wait for the GPE init */
	int shared_buffer;	/* program the factory shared buffer thresholds */
	unsigned int speed;	/* SGMII rate in Mbps: 1000 or 2500 */
};

static void say(const char *fmt, ...) __attribute__((format(printf, 1, 2)));

#include <stdarg.h>
static void say(const char *fmt, ...)
{
	va_list ap;

	fprintf(stderr, "gpon-lan: ");
	va_start(ap, fmt);
	vfprintf(stderr, fmt, ap);
	va_end(ap);
	fputc('\n', stderr);
}

/* 0 ok; EX_GPE_NOT_INIT; -1 error (reported) */
#ifdef GPON_LAN_TEST
int xchg(int fd, unsigned long cmd, void *data, size_t len);
#define XCHG xchg
#else
static int xchg(int fd, unsigned long cmd, void *data, size_t len)
{
	struct fio_exchange ex;

	memset(&ex, 0, sizeof ex);
	ex.length = (uint32_t)len;
	ex.p_data = data;
	if (ioctl(fd, cmd, &ex) < 0) {
		say("ioctl 0x%lx: %s", cmd, strerror(errno));
		return -1;
	}
	if (ex.error == ONU_STATUS_GPE_NOT_INITIALIZED)
		return EX_GPE_NOT_INIT;
	if (ex.error != 0) {
		say("ioctl 0x%lx: driver error %d", cmd, (int)ex.error);
		return -1;
	}
	return 0;
}
#endif

static void msleep(unsigned int ms)
{
	struct timespec ts = { ms / 1000, (long)(ms % 1000) * 1000000L };

	nanosleep(&ts, NULL);
}

/* Wait until mod_onu accepts LAN commands (GPE initialised). */
static int wait_gpe(int fd, unsigned int wait_s, struct lan_cfg *cfg)
{
	unsigned int tries = wait_s * 10 + 1, i;
	int rc = EX_GPE_NOT_INIT;

	for (i = 0; i < tries; i++) {
		memset(cfg, 0, sizeof *cfg);
		rc = XCHG(fd, FIO_LAN_CFG_GET, cfg, sizeof *cfg);
		if (rc != EX_GPE_NOT_INIT)
			break;
		msleep(100);
	}
	if (rc == EX_GPE_NOT_INIT)
		say("the GPE was not initialised within %u s (is omcid-libre running?)", wait_s);
	return rc == 0 ? 0 : -1;
}

/* "aa:bb:cc:dd:ee:ff" -> 6 bytes; 0 ok */
static int parse_mac(const char *s, uint8_t mac[6])
{
	unsigned int v[6];
	int i;

	if (sscanf(s, "%x:%x:%x:%x:%x:%x", &v[0], &v[1], &v[2], &v[3], &v[4], &v[5]) != 6)
		return -1;
	for (i = 0; i < 6; i++) {
		if (v[i] > 0xff)
			return -1;
		mac[i] = (uint8_t)v[i];
	}
	return 0;
}

static int netdev_mac(const char *netdev, uint8_t mac[6])
{
	char path[128], buf[64];
	FILE *f;
	int rc = -1;
	size_t n;

	snprintf(path, sizeof path, "/sys/class/net/%s/address", netdev);
	f = fopen(path, "r");
	if (!f)
		return -1;
	n = fread(buf, 1, sizeof buf - 1, f);
	buf[n] = '\0';
	fclose(f);
	if (parse_mac(buf, mac) == 0)
		rc = 0;
	return rc;
}

static int do_setup(const struct opts *o)
{
	struct lan_cfg cfg;
	struct lan_port_cfg pc;
	struct lan_port_index idx;
	struct gpe_sce_mac sm;
	struct gpe_shared_buffer_cfg sb;
	int fd, rc, i;

	fd = open(o->dev, O_RDWR | O_CLOEXEC);
	if (fd < 0) {
		say("cannot open %s: %s", o->dev, strerror(errno));
		return 1;
	}
	if (wait_gpe(fd, o->wait_s, &cfg) != 0) {
		close(fd);
		return 1;
	}

	if (cfg.mux_mode == LAN_MUX_UNDEFINED) {
		/* RGMII2 + SGMII: no internal GPHY, no GMII; the SGMII port is
		   UNI 3. No PHY on the MDIO bus (-1 = none), MDIO at 2.5 MHz. */
		if (XCHG(fd, FIO_LAN_INIT, NULL, 0) != 0)
			goto fail;
		memset(&cfg, 0, sizeof cfg);
		cfg.mux_mode = LAN_MUX_RGMII2_SGMII;
		for (i = 0; i < 4; i++)
			cfg.mdio_dev_addr[i] = ONU_LAN_MDIO_ADDR_NULL;
		cfg.mdio_data_rate = MDIO_MODE_SPEED_2M5;
		cfg.mdio_short_preamble_en = 0;
		cfg.mdio_en = 0;
		if (XCHG(fd, FIO_LAN_CFG_SET, &cfg, sizeof cfg) != 0)
			goto fail;
		say("lan mux configured (rgmii2+sgmii)");
	} else {
		say("lan mux already configured (%d), keeping it", (int)cfg.mux_mode);
	}

	if (o->shared_buffer) {
		/* Tail-drop thresholds of the ingress/egress queue managers, as the
		   factory onu.sh programs them right after the GPE init (the
		   default of its TMU global thresholds, 3000 segments). */
		memset(&sb, 0, sizeof sb);
		sb.iqm_global_segments_max = 576;
		sb.tmu_global_segments_max = 3000;
		sb.tmu_global_segments_green = 3000;
		sb.tmu_global_segments_yellow = 3000;
		sb.tmu_global_segments_red = 3000;
		if (XCHG(fd, FIO_GPE_SHARED_BUFFER_CFG_SET, &sb, sizeof sb) != 0)
			goto fail;
	}

	memset(&pc, 0, sizeof pc);
	pc.index = o->uni;
	pc.uni_port_en = 0;		/* enabled below, as the 4.5.0 lan.sh does */
	pc.mode = o->speed == 2500 ? LAN_MODE_SGMII_FAST : LAN_MODE_SGMII_SLOW;
	pc.duplex_mode = LAN_PHY_MODE_DUPLEX_FULL;
	pc.flow_control_mode = LAN_FLOW_CONTROL_MODE_NONE;
	pc.speed_mode = o->speed == 2500 ? LAN_MODE_SPEED_2500 : LAN_MODE_SPEED_1000;
	pc.tx_clk_dly = 0;
	pc.rx_clk_dly = 0;
	pc.max_frame_size = (uint16_t)o->max_frame;
	pc.lpi_enable = 0;
	pc.autoneg_mode = SGMII_MAC_ANEG;	/* ignored by 4.5.0; see sgmii_pcs in mod_onu */
	if (XCHG(fd, FIO_LAN_PORT_CFG_SET, &pc, sizeof pc) != 0)
		goto fail;

	memset(&idx, 0, sizeof idx);
	idx.index = o->uni;
	if (XCHG(fd, FIO_LAN_PORT_ENABLE, &idx, sizeof idx) != 0)
		goto fail;
	say("lan port %u enabled (%s, %u full)", o->uni,
	    o->speed == 2500 ? "hsgmii" : "sgmii", o->speed);

	/* local CPU MAC of the GPE (frames to it are delivered to the netdev) */
	if (o->netdev && netdev_mac(o->netdev, sm.local_cpu_mac) == 0) {
		for (rc = 0, i = 0; i < 6; i++)
			rc |= sm.local_cpu_mac[i];
		if (rc) {
			if (XCHG(fd, FIO_GPE_SCE_MAC_SET, &sm, sizeof sm) != 0)
				goto fail;
			say("GPE local MAC taken from %s", o->netdev);
		}
	} else if (o->netdev) {
		say("no MAC for %s; GPE local MAC not set", o->netdev);
	}
	close(fd);
	return 0;
fail:
	close(fd);
	return 1;
}

static int do_status(const struct opts *o)
{
	union lan_port_status_get_u u;
	int fd, rc;

	fd = open(o->dev, O_RDWR | O_CLOEXEC);
	if (fd < 0) {
		say("cannot open %s: %s", o->dev, strerror(errno));
		return 1;
	}
	memset(&u, 0, sizeof u);
	u.in.index = o->uni;
	rc = XCHG(fd, FIO_LAN_PORT_STATUS_GET, &u, sizeof u);
	close(fd);
	if (rc == EX_GPE_NOT_INIT) {
		printf("gpe=down\n");
		return 2;
	}
	if (rc != 0)
		return 1;
	printf("port=%u enabled=%u link_status=%d mode=%d\n", o->uni,
	       (unsigned)u.out.uni_port_en, (int)u.out.link_status,
	       (int)u.out.mode);
	return 0;
}

static int num(const char *s, unsigned int max, unsigned int *out)
{
	char *end = NULL;
	unsigned long v;

	errno = 0;
	v = strtoul(s, &end, 0);
	if (errno || !end || *end || end == s || v > max)
		return -1;
	*out = (unsigned int)v;
	return 0;
}

#ifdef GPON_LAN_TEST
#define main gpon_lan_main
#endif
int main(int argc, char **argv)
{
	struct opts o = { "/dev/onu0", NULL, 3, 2000, 120, 1, 1000 };
	const char *cmd = NULL;
	int i;

	for (i = 1; i < argc; i++) {
		const char *a = argv[i];
		const char *v = i + 1 < argc ? argv[i + 1] : NULL;

		if (!strcmp(a, "setup") || !strcmp(a, "status")) {
			cmd = a;
		} else if (v && !strcmp(a, "--device")) {
			o.dev = v;
			i++;
		} else if (v && !strcmp(a, "--netdev")) {
			o.netdev = v;
			i++;
		} else if (v && !strcmp(a, "--uni")) {
			if (num(v, 3, &o.uni))
				goto usage;
			i++;
		} else if (v && !strcmp(a, "--max-frame")) {
			if (num(v, 9000, &o.max_frame) || o.max_frame < 64)
				goto usage;
			i++;
		} else if (!strcmp(a, "--no-shared-buffer")) {
			o.shared_buffer = 0;
		} else if (v && !strcmp(a, "--wait")) {
			if (num(v, 3600, &o.wait_s))
				goto usage;
			i++;
		} else if (v && !strcmp(a, "--speed")) {
			if (num(v, 2500, &o.speed) || (o.speed != 1000 && o.speed != 2500))
				goto usage;
			i++;
		} else {
			goto usage;
		}
	}
	if (!cmd)
		goto usage;
	return !strcmp(cmd, "setup") ? do_setup(&o) : do_status(&o);
usage:
	fprintf(stderr,
		"usage: gpon-lan setup|status [--device DEV] [--netdev IF] [--uni N]\n"
		"                [--max-frame N] [--wait SECONDS] [--speed 1000|2500]\n"
		"                [--no-shared-buffer]\n");
	return 2;
}
