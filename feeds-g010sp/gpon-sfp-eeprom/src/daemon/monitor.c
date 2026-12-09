/* SPDX-License-Identifier: GPL-2.0-only */
#define _DEFAULT_SOURCE
#include "monitor.h"

#include "devio.h"
#include "page_apply.h"
#include "sfp_log.h"

#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <string.h>
#include <unistd.h>
#include <sys/select.h>

static volatile sig_atomic_t g_stop;
static volatile sig_atomic_t g_reload;
static volatile sig_atomic_t g_usr1;
static volatile sig_atomic_t g_usr2;

static void on_stop(int sig)
{
	(void)sig;
	g_stop = 1;
}

static void on_hup(int sig)
{
	(void)sig;
	g_reload = 1;
}

static void on_usr1(int sig)
{
	(void)sig;
	g_usr1 = 1;
}

static void on_usr2(int sig)
{
	(void)sig;
	g_usr2 = 1;
}

static void arm_signals(void)
{
	struct sigaction sa;

	memset(&sa, 0, sizeof sa);
	sigemptyset(&sa.sa_mask);
	sa.sa_handler = on_stop;
	sigaction(SIGINT, &sa, NULL);
	sigaction(SIGTERM, &sa, NULL);
	sigaction(SIGQUIT, &sa, NULL);
	sa.sa_handler = on_hup;
	sigaction(SIGHUP, &sa, NULL);
	sa.sa_handler = on_usr1;
	sigaction(SIGUSR1, &sa, NULL);
	sa.sa_handler = on_usr2;
	sigaction(SIGUSR2, &sa, NULL);
	signal(SIGPIPE, SIG_IGN);
	signal(SIGTRAP, SIG_IGN);
}

struct mon {
	int ee[2];
	int optic;
	int onu;
	int optic_armed;
	int onu_armed;
	int optic_logged;
	int onu_logged;
	int ddm_logged;
	int debug;
	int peek;
	uint8_t cache255;
	struct sff_tx_state tx;
	int tx_noopt_logged;
	uint16_t meas[5];
	uint16_t alarm;
	uint16_t warn;
	struct sfp_cfg cfg;
	const char *confdir;
};

static int open_retry(const char *path, int tries)
{
	int fd;

	for (;;) {
		fd = open(path, O_RDWR);
		if (fd >= 0 || tries-- <= 0)
			return fd;
		usleep(100000);
	}
}

static int program(struct mon *m, int is_reload)
{
	uint8_t a0[SFF_EE_SIZE];
	uint8_t a2[SFF_EE_SIZE];
	uint8_t wp0[SFF_EE_SIZE];
	uint8_t wp1[SFF_EE_SIZE];
	uint8_t cur110 = 0;
	uint8_t cur255 = 0;

	if (sfp_cfg_build(&m->cfg, a0, a2) != 0)
		return -1;
	/* The VPE must not serve a partly replaced image during reload. */
	if (sfp_ee_proc(m->ee[0], 0) != 0)
		return -1;
	/* Let a host transaction already in flight finish (NACK for new ones). */
	if (is_reload)
		usleep(50000);
	if (is_reload) {
		if (sfp_ee_read(m->ee[1], SFF_A2_STATUS, &cur110, 1) != 0 ||
		    sfp_ee_read(m->ee[1], SFF_A2_PAGE, &cur255, 1) != 0)
			return -1;
		sff_preserve_runtime(a2, cur110, cur255);
	}
	if (sfp_ee_set_addr(m->ee[0], (uint8_t)m->cfg.addr[0]) ||
	    sfp_ee_set_addr(m->ee[1], (uint8_t)m->cfg.addr[1])) {
		sfp_log(LOG_ERR, "EEPROM address program failed");
		return -1;
	}
	if (sfp_ee_set_image(m->ee[0], a0) || sfp_ee_set_image(m->ee[1], a2)) {
		sfp_log(LOG_ERR, "EEPROM image program failed");
		return -1;
	}
	sff_wp_build(wp0, wp1, m->cfg.sync_option);
	if (sfp_ee_set_wp(m->ee[0], wp0) || sfp_ee_set_wp(m->ee[1], wp1)) {
		sfp_log(LOG_ERR, "EEPROM write-protect program failed");
		return -1;
	}
	/* A2[110] bit 6 is reconciled by level (reconcile_tx); the image load
	 * neither records nor applies anything about the laser. */
	m->cache255 = a2[SFF_A2_PAGE];
	return 0;
}

static void try_optic(struct mon *m)
{
	uint32_t on = 1;

	/* /dev/optic0 appears when mod_optic probes. gpon-optic is START=60
	 * and this daemon is START=62, but procd can overlap them, so a
	 * failed open or a failed arm is retried. The vivo log opened the
	 * node and still failed the ioctl: the driver wants the 12-byte
	 * exchange, and length was not sizeof(enum optic_activation). */
	if (m->optic < 0) {
		m->optic = open(SFP_DEV_OPTIC, O_RDWR);
		if (m->optic < 0) {
			if (!m->optic_logged) {
				sfp_log(LOG_WARNING,
					"cannot open %s, DDM not updated",
					SFP_DEV_OPTIC);
				m->optic_logged = 1;
			}
			return;
		}
		/* The open warning must not swallow a later ioctl failure. */
		m->optic_logged = 0;
	}
	if (m->optic_armed)
		return;
	if (sfp_dev_ioctl(m->optic, SFP_IOC_OPTIC_SET, &on, sizeof on) != 0) {
		if (!m->optic_logged) {
			sfp_log(LOG_WARNING, "FIO_OPTIC_EVENT_SET failed");
			m->optic_logged = 1;
		}
		return;
	}
	m->optic_armed = 1;
	m->optic_logged = 0;
}

static void try_onu(struct mon *m)
{
	uint32_t mask = SFP_ONU_EVENT_TOD;
	uint8_t page = 0;
	uint32_t dg[2];

	if (m->onu < 0) {
		m->onu = open(SFP_DEV_ONU, O_RDWR);
		if (m->onu < 0)
			return;
	}
	if (m->onu_armed)
		return;
	/* FIO_ONU_EVENT_ENABLE_SET copies only when length equals
	 * sizeof(struct onu_event_mask), which is one uint32_t. A longer
	 * buffer is rejected with -EINVAL and nothing is copied. */
	if (sfp_dev_ioctl(m->onu, SFP_IOC_ONU_ENABLE, &mask, sizeof mask) != 0) {
		if (!m->onu_logged) {
			sfp_log(LOG_WARNING, "ONU event enable failed");
			m->onu_logged = 1;
		}
		return;
	}
	m->onu_armed = 1;
	m->onu_logged = 0;
	if (sfp_ee_read(m->ee[1], SFF_A2_PAGE, &page, 1) != 0)
		page = 0;
	if (sfp_dg_get_words(m->onu, sfp_dev_ioctl, dg) == 0)
		sff_dg_merge(&page, dg);
	else
		sfp_log(LOG_WARNING, "dying gasp get failed");
	if (sfp_ee_write(m->ee[1], SFF_A2_PAGE, &page, 1) != 0)
		sfp_log(LOG_ERR, "EEPROM 0xA2 location 0xFF update failed");
	m->cache255 = page;
}

static void ddm_once(struct mon *m)
{
	struct sff_ddm_in in;
	struct sff_ddm_out out;
	uint8_t a2_thr[40];
	uint8_t ddm[10];
	uint8_t flags[4];
	uint8_t ploam[12];
	int i;

	if (m->optic < 0)
		return;
	memset(&in, 0, sizeof in);
	in.temp_rc = -1;
	in.vcc_rc = -1;
	in.tx_rc = -1;
	in.bert_rc = -1;
	in.rx_rc = -1;
	in.ploam_rc = -1;

	{
		uint8_t rawb[2];
		uint16_t raw;

		in.temp_rc = sfp_dev_ioctl(m->optic, SFP_IOC_LASER_TEMP, rawb,
					  sizeof rawb);
		if (in.temp_rc == 0) {
			memcpy(&raw, rawb, sizeof raw);
			in.temp_raw = (int16_t)raw;
		}
	}
	in.vcc_rc = sff_vcc_status(sfp_dev_ioctl(m->optic, SFP_IOC_VCC,
						 in.vcc_buf, sizeof in.vcc_buf));
	in.tx_rc = sfp_dev_ioctl(m->optic, SFP_IOC_TX_STATUS, in.tx_buf,
				 sizeof in.tx_buf);
	in.bert_rc = sfp_dev_ioctl(m->optic, SFP_IOC_BERT_STATUS, in.bert_buf,
				   sizeof in.bert_buf);
	in.rx_rc = sfp_dev_ioctl(m->optic, SFP_IOC_RX_STATUS, in.rx_buf,
				 sizeof in.rx_buf);
	if (m->onu >= 0) {
		memset(ploam, 0, sizeof ploam);
		in.ploam_rc = sfp_dev_ioctl(m->onu, SFP_IOC_PLOAM_STATE, ploam,
					    sizeof ploam);
		if (in.ploam_rc == 0)
			memcpy(&in.ploam_state, ploam, sizeof in.ploam_state);
	}
	sff_adapt_driver_status(&in);
	sff_ddm_convert(&in, &out);
	if (!sff_ddm_live(&in)) {
		/* Factory leaves the programmed A2 bytes. With goi_init=0
		 * the laser word is 0xFFFF and the status is an underrun;
		 * writing it is the -18 C sample. */
		if (!m->ddm_logged) {
			sfp_log(LOG_WARNING,
				"DDM not published (temp=%d raw=%d vcc=%d tx=%d bert=%d rx=%d)",
				in.temp_rc, (int)in.temp_raw, in.vcc_rc,
				in.tx_rc, in.bert_rc, in.rx_rc);
			m->ddm_logged = 1;
		}
		return;
	}
	m->ddm_logged = 0;
	if (sfp_ee_read(m->ee[1], 0, a2_thr, sizeof a2_thr) != 0)
		return;
	sff_alarm_flags(a2_thr, out.meas, &m->alarm, &m->warn);
	for (i = 0; i < 5; i++) {
		m->meas[i] = out.meas[i];
		sff_pack_u16be(ddm + i * 2, out.meas[i]);
	}
	if (sfp_ee_write(m->ee[1], SFF_A2_DDM, ddm, sizeof ddm) != 0)
		sfp_log(LOG_WARNING, "DDM write failed");
	sff_pack_u16be(flags, m->alarm);
	sff_pack_u16be(flags + 2, m->warn);
	if (sfp_ee_write(m->ee[1], SFF_A2_ALARM, flags, 2) != 0 ||
	    sfp_ee_write(m->ee[1], SFF_A2_WARN, flags + 2, 2) != 0)
		sfp_log(LOG_WARNING, "alarm flag write failed");
	/* Clears Data_Ready_Bar only. Mask 0x01 does not touch bit 6. */
	if (out.clear_data_ready_bar &&
	    sfp_ee_masked(m->ee[1], SFF_A2_STATUS, 0, SFF_DATA_READY_BAR) != 0)
		sfp_log(LOG_DEBUG, "Data_Ready_Bar clear failed");
	if (m->debug || m->peek > 0) {
		sfp_log(m->debug ? LOG_DEBUG : LOG_INFO,
			"DDM t=%u v=%u b=%u tx=%u rx=%u alarm=%04x warn=%04x",
			out.meas[0], out.meas[1], out.meas[2], out.meas[3],
			out.meas[4], m->alarm, m->warn);
		if (m->peek > 0)
			m->peek--;
	}
}

/*
 * Compare the host's soft TX_DISABLE (bit 6 of the current A2[110]) with
 * what was applied to the laser and fix the difference. Called every pass
 * of the loop and after every host write to A2[110], so a missed wr_seen,
 * a reload, a closed optic0 or a failed ioctl cannot lose a disable.
 */
static void reconcile_tx(struct mon *m)
{
	enum sff_tx_act act;
	uint8_t b110 = 0, opt = 0;
	int rc;

	if (sfp_ee_read(m->ee[1], SFF_A2_STATUS, &b110, 1) != 0)
		return;
	/* Not advertised in A0[93]: a set bit is bus garbage, not the host. */
	if (sfp_ee_read(m->ee[0], SFF_A0_ENH_OPTIONS, &opt, 1) != 0 ||
	    !(opt & SFF_ENH_SOFT_TX_DISABLE))
		b110 &= (uint8_t)~SFF_SOFT_TX_DISABLE;
	if (m->optic < 0) {
		/* Cannot act. Do not consume an enable; keep trying a disable. */
		if ((b110 & SFF_SOFT_TX_DISABLE) && !m->tx.applied_dis &&
		    !m->tx_noopt_logged) {
			sfp_log(LOG_ERR, "soft TX_DISABLE set but optic0 is closed");
			m->tx_noopt_logged = 1;
		}
		return;
	}
	m->tx_noopt_logged = 0;
	act = sff_tx_plan(&m->tx, b110);
	if (act == SFF_TX_NONE)
		return;
	if (act == SFF_TX_DISABLE)
		rc = sfp_dev_ioctl(m->optic, SFP_IOC_TX_DISABLE, NULL, 0);
	else
		rc = sfp_dev_ioctl(m->optic, SFP_IOC_TX_ENABLE, NULL, 0);
	sff_tx_done(&m->tx, act, rc);
	if (rc != 0)
		sfp_log(LOG_ERR, "%s failed (%d)%s",
			act == SFF_TX_DISABLE ? "TX disable" : "TX enable", rc,
			act == SFF_TX_DISABLE ? ", will retry" : "");
}

static int on_page(struct mon *m, uint8_t byte)
{
	struct sff_page_plan st;
	int rc;

	if (m->onu < 0) {
		sfp_log(LOG_ERR, "A2[255] write but onu0 is closed");
		return -1;
	}
	sff_page255_plan(m->cache255, byte, &st);
	rc = sfp_a2_page_apply(m->onu, &st, sfp_dev_ioctl);
	if (rc == -2)
		sfp_log(LOG_ERR, "Dying Gasp cfg update failed");
	if (rc != 0)
		return -1;
	m->cache255 = byte;
	return 0;
}

static void on_eeprom(struct mon *m, int inst)
{
	uint8_t wr[SFF_EE_SIZE];
	uint8_t rd[SFF_EE_SIZE];
	int i;
	int any = 0;

	if (sfp_ee_seen(m->ee[inst], 1, wr) != 0)
		return;
	if (sfp_ee_seen(m->ee[inst], 0, rd) != 0)
		memset(rd, 0, sizeof rd);
	(void)rd;
	for (i = 0; i < SFF_EE_SIZE; i++) {
		uint8_t byte;

		if (!wr[i])
			continue;
		/* F4: A2[110] (TX control) and A2[255] (page select) are
		 * runtime state; do not rewrite the flash overlay for them. */
		if (inst != 1 || (i != SFF_A2_STATUS && i != SFF_A2_PAGE))
			any = 1;
		if (inst != 1)
			continue;
		if (sfp_ee_read(m->ee[1], (uint16_t)i, &byte, 1) != 0)
			continue;
		if (i == SFF_A2_STATUS)
			reconcile_tx(m);
		else if (i == SFF_A2_PAGE)
			on_page(m, byte);
	}
	if (any && m->cfg.sync_option != 0) {
		uint8_t a0[SFF_EE_SIZE];
		uint8_t a2[SFF_EE_SIZE];

		if (sfp_ee_get_image(m->ee[0], a0) == 0 &&
		    sfp_ee_get_image(m->ee[1], a2) == 0)
			sfp_cfg_store_images(m->confdir, a0, a2);
	}
}

static void on_optic_fd(struct mon *m)
{
	uint8_t buf[16];
	uint32_t id;
	uint32_t len;
	uint32_t d0;
	uint32_t d1 = 0;
	struct sff_optic_bits bits;
	int rc;

	if (m->optic < 0)
		return;
	memset(buf, 0, sizeof buf);
	rc = sfp_dev_ioctl(m->optic, SFP_IOC_OPTIC_FIFO, buf, sizeof buf);
	if (rc != 0)
		return;
	memcpy(&id, buf, 4);
	memcpy(&len, buf + 4, 4);
	memcpy(&d0, buf + 8, 4);
	if (len >= 8)
		memcpy(&d1, buf + 12, 4);
	bits = sff_optic_event(id, d0, d1);
	if (!bits.apply)
		return;
	/* Status bits 3/2/1 only. Bit 6 is not in these masks. */
	if (sfp_ee_masked(m->ee[1], SFF_A2_STATUS, bits.value, bits.mask) != 0)
		sfp_log(LOG_WARNING, "A2[110] status bit update failed");
}

static void on_onu_fd(struct mon *m)
{
	uint8_t buf[SFP_ONU_FIFO_BYTES];
	uint32_t id;
	uint8_t tod[40];
	int rc;

	if (m->onu < 0)
		return;
	memset(buf, 0, sizeof buf);
	rc = sfp_dev_ioctl(m->onu, SFP_IOC_ONU_FIFO, buf, sizeof buf);
	if (rc != 0)
		return;
	memcpy(&id, buf, 4);
	if (id != 0x13)
		return;
	if (sff_tod_pack(buf, sizeof buf, tod) != 0)
		return;
	if (sfp_ee_write(m->ee[1], SFF_A2_TOD, tod, sizeof tod) != 0)
		sfp_log(LOG_WARNING, "ToD write failed");
}

static void log_addrs(struct mon *m)
{
	uint8_t a0 = 0;
	uint8_t a1 = 0;

	sfp_ee_get_addr(m->ee[0], &a0);
	sfp_ee_get_addr(m->ee[1], &a1);
	sfp_log(LOG_INFO, "eeprom0 addr 0x%02x, eeprom1 addr 0x%02x", a0, a1);
}

static int reload_cfg(struct mon *m)
{
	struct sfp_cfg fresh;

	sfp_cfg_init(&fresh);
	if (sfp_cfg_load(&fresh, m->confdir) != 0)
		return -1;
	m->cfg = fresh;
	if (program(m, 1) != 0)
		return -1;
	if (sfp_ee_proc(m->ee[0], 1) != 0)
		return -1;
	sfp_log(LOG_INFO, "reloaded UCI");
	return 0;
}

static int monitor_loop(struct mon *m)
{
	arm_signals();
	log_addrs(m);
	while (!g_stop) {
		fd_set rfds;
		struct timeval tv;
		int maxfd = 0;
		int rc;
		int i;

		if (g_reload) {
			g_reload = 0;
			if (reload_cfg(m) != 0)
				return -1;
		}
		if (g_usr1) {
			g_usr1 = 0;
			m->debug = !m->debug;
		}
		if (g_usr2) {
			g_usr2 = 0;
			m->peek = 10;
		}
		try_optic(m);
		try_onu(m);
		ddm_once(m);
		reconcile_tx(m);

		FD_ZERO(&rfds);
		for (i = 0; i < 2; i++) {
			FD_SET(m->ee[i], &rfds);
			if (m->ee[i] > maxfd)
				maxfd = m->ee[i];
		}
		if (m->optic >= 0) {
			FD_SET(m->optic, &rfds);
			if (m->optic > maxfd)
				maxfd = m->optic;
		}
		if (m->onu >= 0) {
			FD_SET(m->onu, &rfds);
			if (m->onu > maxfd)
				maxfd = m->onu;
		}
		tv.tv_sec = 1;
		tv.tv_usec = 0;
		rc = select(maxfd + 1, &rfds, NULL, NULL, &tv);
		if (rc < 0) {
			if (errno == EINTR)
				continue;
			sfp_log(LOG_ERR, "select: %s", strerror(errno));
			return -1;
		}
		if (rc == 0)
			continue;
		if (m->onu >= 0 && FD_ISSET(m->onu, &rfds))
			on_onu_fd(m);
		if (m->optic >= 0 && FD_ISSET(m->optic, &rfds))
			on_optic_fd(m);
		for (i = 0; i < 2; i++) {
			if (FD_ISSET(m->ee[i], &rfds))
				on_eeprom(m, i);
		}
	}
	return 0;
}

int sfp_service(struct sfp_cfg *cfg, const char *confdir, int do_monitor,
		int proc_on)
{
	struct mon m;
	const char *paths[2] = { SFP_EEPROM_DEV0, SFP_EEPROM_DEV1 };
	int i;

	memset(&m, 0, sizeof m);
	m.optic = -1;
	m.onu = -1;
	m.cfg = *cfg;
	m.confdir = confdir;
	for (i = 0; i < 2; i++) {
		m.ee[i] = open_retry(paths[i], 50);
		if (m.ee[i] < 0) {
			sfp_log(LOG_ERR, "cannot open %s: %s", paths[i],
				strerror(errno));
			while (--i >= 0)
				close(m.ee[i]);
			return 1;
		}
	}
	if (program(&m, 0) != 0) {
		close(m.ee[0]);
		close(m.ee[1]);
		return 1;
	}
	/* Bus stays down until the image, the addresses and the WP are in. */
	if (proc_on) {
		if (sfp_ee_proc(m.ee[0], 1) != 0) {
			sfp_log(LOG_ERR, "processing enable failed");
			close(m.ee[0]);
			close(m.ee[1]);
			return 1;
		}
	}
	if (!do_monitor) {
		if (m.cfg.sync_option != 0) {
			uint8_t a0[SFF_EE_SIZE];
			uint8_t a2[SFF_EE_SIZE];

			if (sfp_ee_get_image(m.ee[0], a0) == 0 &&
			    sfp_ee_get_image(m.ee[1], a2) == 0)
				sfp_cfg_store_images(confdir, a0, a2);
		}
		close(m.ee[0]);
		close(m.ee[1]);
		return 0;
	}
	i = monitor_loop(&m);
	close(m.ee[0]);
	close(m.ee[1]);
	if (m.optic >= 0)
		close(m.optic);
	if (m.onu >= 0)
		close(m.onu);
	return i == 0 ? 0 : 1;
}
