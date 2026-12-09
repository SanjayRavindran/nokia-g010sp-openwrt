/* SPDX-License-Identifier: GPL-2.0-only */
/*
  * Start-up, identity and re-ranging. No log or status message carries
  * a serial, password or MAC: only key names and counters.
  */
#include "init.h"
#include "gpe.h"

#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

void init_params_default(struct init_params *p)
{
	memset(p, 0, sizeof *p);
	/* stock /etc/config/gpon: DLOS off, laser 0/0/0/0. */
	p->bip_error_interval = 0x0036EE80; /* 1 h, the value gtc_ll_init leaves */
	p->sf_threshold = 5;
	p->sd_threshold = 9;
	p->onu_response_time = 0xAA; /* ~35 us, default de drv_onu_gtc_interface.h */
	p->sn_request_threshold = 0xFF; /* 0xFF: power levelling desactivado */
	p->rogue_msg_id = 255;
	p->rogue_msg_rpt = 3;
	p->rogue_msg_enable = 0;
	p->ploam_timeout_1 = 11000; /* stock nT01 */
	p->ploam_timeout_2 = 100;   /* stock nT02 */
	snprintf(p->gpe_fw, sizeof p->gpe_fw, "%s", "falcon_gpe_fw.bin");
	p->gpe_num_pe = 4;
	p->gpe_uni_mask = 0xF;
	p->lct_uni = 3;
	p->lct_capture = LCT_CAPTURE_MGMT;
	p->gpe_arb_mode = 0;
}

static void logf_(struct omci_sink *sink, const char *fmt, ...) __attribute__((format(printf, 2, 3)));

static void logf_(struct omci_sink *sink, const char *fmt, ...)
{
	char buf[200];
	va_list ap;

	if (!sink || !sink->record)
		return;
	va_start(ap, fmt);
	vsnprintf(buf, sizeof buf, fmt, ap);
	va_end(ap);
	sink->record(sink->ctx, buf);
}

static int64_t mono_ms(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static int64_t file_mtime(const char *path)
{
	struct stat st;

	if (!path || stat(path, &st) != 0)
		return -1;
	return (int64_t)st.st_mtim.tv_sec * 1000000000 + st.st_mtim.tv_nsec;
}

void omcid_init(struct omcid *d, const struct omcid_cfg *cfg, struct onu_hw *hw,
		struct omci_mib *mib)
{
	memset(d, 0, sizeof *d);
	d->cfg = *cfg;
	d->hw = hw;
	d->mib = mib;
	d->last_state = -1;
	d->last_onu_id = -1;
	d->id_state = IDENT_ABSENT;
	d->id_mtime = -1;
	d->applied.sw_active = d->applied.sw_committed = -1;
}

#define HW(d, op, ...) ((d)->hw->op ? (d)->hw->op((d)->hw->ctx, ##__VA_ARGS__) : -1)

static int hw_step(struct omci_sink *sink, const char *name, int rc)
{
	if (rc != 0) {
		logf_(sink, "init: %s failed", name);
		return -1;
	}
	return 0;
}

static int program_pon(struct omcid *d, struct omci_sink *sink)
{
	if (hw_step(sink, "serial_set", HW(d, serial_set, d->applied.serial)) ||
	    hw_step(sink, "password_set", HW(d, password_set, d->applied.password)) ||
	    hw_step(sink, "cfg_set",
		    HW(d, cfg_set, &d->cfg.params, d->applied.password)))
		return -1;
	return 0;
}

static int have_pon(const struct identity *id)
{
	return (id->have & IDK_SERIAL) && (id->have & IDK_PLOAM);
}

/* gpe_init does not set onu_is_initialized() and there is no ioctl or proc that reads it,
  * so the enable also runs on respawn. It does not abort: OMCI and the line
  * go on. If the modules were already up, the hw returns 0 (the driver's -3009). */
static void gpe_ll_enable_step(struct omcid *d, struct omci_sink *sink)
{
	(void)hw_step(sink, "gpe_ll_enable", HW(d, gpe_ll_enable, &d->cfg.params));
}

static const char *lct_cap_json(int st)
{
	if (st == LCT_CAP_APPLIED)
		return "applied";
	if (st == LCT_CAP_PREV_MAY_REMAIN)
		return "previous_may_remain";
	return "unknown";
}

/* After gpe_ll_enable, cold and on respawn. It does not abort: OMCI goes on.
  * A non-zero return does not claim the mask ended at 0:
  * an invalid UNI or capture returns without an ioctl. Only PREV_MAY_REMAIN says
  * the UNI's own clear did not go in. */
static void lct_setup_step(struct omcid *d, struct omci_sink *sink)
{
	uint32_t cap = d->cfg.params.lct_capture;
	const char *name = cap == LCT_CAPTURE_ALL ? "all" : "mgmt";
	int rc = HW(d, lct_setup, d->cfg.params.lct_uni, cap);

	if (rc == 0) {
		d->lct_capture_state = LCT_CAP_APPLIED;
		logf_(sink, "init: lct UNI %u capture %s: LAN ingress to the CPU, LAN egress",
		      d->cfg.params.lct_uni, name);
		return;
	}
	logf_(sink, "init: lct_setup failed");
	if (rc == LCT_SETUP_PREV_MAY_REMAIN) {
		d->lct_capture_state = LCT_CAP_PREV_MAY_REMAIN;
		logf_(sink, "init: lct UNI %u captura %s: captura anterior puede seguir activa",
		      d->cfg.params.lct_uni, name);
		return;
	}
	d->lct_capture_state = LCT_CAP_UNKNOWN;
	logf_(sink, "init: lct UNI %u capture %s: the requested mask was not written",
	      d->cfg.params.lct_uni, name);
}

/* The caller already checked want_line and pon_programmed. -1 if the ioctl fails. */
static int line_enable_on_step(struct omcid *d, struct omci_sink *sink)
{
	if (hw_step(sink, "line_enable", HW(d, line_enable, 1)))
		return -1;
	d->line_on = 1;
	logf_(sink, "init: line enabled; the driver's PLOAM FSM controls TX");
	return 0;
}

static void log_identity(struct omcid *d, struct omci_sink *sink, const struct identity *id)
{
	static const char *const names[] = { "ok", "absent", "invalid" };
	int i = d->id_state == IDENT_OK ? 0 : d->id_state == IDENT_ABSENT ? 1 : 2;

	logf_(sink, "identidad: %s (claves rechazadas 0x%x)%s", names[i], id->rejected,
	      id->loose_mode ? "; the file is readable by others" : "");
}

static void mark_ploam_init(const char *marker)
{
	int fd;

	if (!marker)
		return;
	fd = open(marker, O_WRONLY | O_CREAT | O_CLOEXEC | O_NOFOLLOW, 0600);
	if (fd >= 0)
		close(fd);
}

int omcid_start(struct omcid *d, struct omci_sink *sink)
{
	struct identity id;
	int up = 0, rc, st, ret = -1;
	int complete;
	int serial_ok = 0, cfg_ok = 0, pw_ok = 0;

	d->id_state = identity_load(d->cfg.identity_path, &id);
	d->id_mtime = file_mtime(d->cfg.identity_path);
	log_identity(d, sink, &id);
	if (d->id_state == IDENT_OK) {
		int n = identity_apply_mib(d->mib, &id);

		logf_(sink, "identity: %d MIB attributes (ME 256/257/7)", n);
	}
	complete = d->id_state == IDENT_OK && have_pon(&id);
	if (d->id_state == IDENT_OK)
		identity_merge(&d->applied, &id);

	if (!d->cfg.force_hw_init) {
		rc = HW(d, ploam_state, &st);
		if (rc < 0) {
			logf_(sink, "init: could not probe the driver");
			goto out;
		}
		up = rc == 0;
	}
	if (up) {
		int on = 0;
		int line_known_off = 0;
		int line_get_rc;

		/* Respawn: the driver keeps GTC/PLOAM/gpe_init. Do not repeat them.
		 		 * The low-level modules enable does run: an old gpe_init (or an enable
		 		 * that failed and left init false) cannot be told apart from here.
		 		 * line_get reads ploam_fsm_enable. enable=0 and "never called"
		 		 * both return 0: it does not say whether the TMU IRQ exists. If
		 		 * it is off and the line is not requested, enable=0 is resent.
		 		 * If it is off, was requested and the identity was reprogrammed,
		 		 * enable=1 is resent (the previous stop brought it down). onu_irq_enable
		 		 * does not re-request an IRQ that is already installed. If line_get failed,
		 		 * the line is switched off because it might have been left on. */
		d->hw_was_up = 1;
		line_get_rc = HW(d, line_get, &on);
		if (line_get_rc == 0) {
			d->line_on = on != 0;
			line_known_off = on == 0;
		}
		/* The whole file does not prove that the previous process's ioctls
		 		 * worked; reprogram on this driver before enable=1. */
		d->pon_programmed = complete && program_pon(d, sink) == 0;
		if (complete && !d->pon_programmed)
			logf_(sink, "init: PON identity not programmed; ranging postponed");
		logf_(sink, "init: driver already initialised; resending gpe_ll_enable (line %s)",
		      d->line_on ? "habilitada" : "deshabilitada");
		gpe_ll_enable_step(d, sink);
		lct_setup_step(d, sink);
		/* No request, failed identity or failed probe: switch off.
		 		 * Off, requested and with a programmed identity: enable=1 below.
		 		 * The previous process's stop (SIGTERM) left it at 0 with
		 		 * gpe_init already done. On without a request: switch off the inherited one. */
		if (d->line_on && !d->cfg.want_line)
			logf_(sink, "init: inherited line is on; requesting it off (line_enable=0)");
		if (!d->cfg.want_line || !d->pon_programmed || line_get_rc != 0) {
			if (hw_step(sink, "line_enable(0)", HW(d, line_enable, 0)) == 0)
				d->line_on = 0;
		}
		if (hw_step(sink, "omci_enable", HW(d, omci_enable)))
			goto out;
		if (line_known_off && d->pon_programmed && d->cfg.want_line &&
		    line_enable_on_step(d, sink))
			goto out;
		ret = 0;
		goto out;
	}

	if (d->cfg.force_hw_init || !d->cfg.ploam_marker || access(d->cfg.ploam_marker, F_OK) != 0) {
		if (hw_step(sink, "ploam_init", HW(d, ploam_init)))
			goto out;
		mark_ploam_init(d->cfg.ploam_marker);
	}
	/* serial_set, cfg_set and password_set do not abort start-up. A failure
	 	 * leaves pon_programmed=0: no ranging, but gpe_init, the low-level
	 	 * modules, the LCT and line_enable(0) go on. */
	if ((id.have & IDK_SERIAL) && d->id_state == IDENT_OK) {
		if (hw_step(sink, "serial_set", HW(d, serial_set, d->applied.serial)) == 0)
			serial_ok = 1;
	}
	if (hw_step(sink, "gtc_init", HW(d, gtc_init, &d->cfg.params)))
		goto out;
	if (complete) {
		/* gtc_cfg_set is in PRE_GPE_INIT_COMMANDS and copies the 10
		 		 * password bytes into ploam_ctx, like the stock firmware (gtccs).
		 		 * It validates neither length nor content: ten 0x00 bytes go in too. */
		if (hw_step(sink, "cfg_set",
			    HW(d, cfg_set, &d->cfg.params, d->applied.password)) == 0)
			cfg_ok = 1;
	} else {
		logf_(sink, "init: identidad incompleta (serial y ploam_password); ranging pospuesto");
	}
	if (hw_step(sink, "gpe_init", HW(d, gpe_init, &d->cfg.params)))
		goto out;
	/* FIO_GTC_PASSWORD_SET is not in PRE_GPE_INIT_COMMANDS. Before
	 	 * gpe_init the driver answers ONU_STATUS_GPE_NOT_INITIALIZED and does not
	 	 * reach gtc_password_set. That function only copies 10 bytes
	 	 * (sizeof struct gtc_password, the ioctl's size_in) and returns OK:
	 	 * it checks neither zeros nor the GTC state. The stock firmware does not call it; the
	 	 * password travels inside gtccs. Here it is sent after gpe_init,
	 	 * once the gate lets it through. */
	if (complete) {
		if (hw_step(sink, "password_set",
			    HW(d, password_set, d->applied.password)) == 0)
			pw_ok = 1;
		d->pon_programmed = serial_ok && cfg_ok && pw_ok;
		if (!d->pon_programmed)
			logf_(sink, "init: PON identity not programmed; ranging postponed");
	}
	/* The OpenWrt init waits for this file and only then runs
	 	 * gpon-lan. setup, if the GPE was already up, does not wait: it would set
	 	 * LOCALMAC and this gpe_init would zero it again. */
	if (d->cfg.force_hw_init)
		mark_ploam_init(d->cfg.force_gpe_done);
	gpe_ll_enable_step(d, sink);
	lct_setup_step(d, sink);
	if (d->pon_programmed && d->cfg.want_line &&
	    d->cfg.wait_lan_ready && d->cfg.wait_lan_ready[0]) {
		int waited = 0;
		struct timespec ts = { 0, 100000000L }; /* 100 ms */
		while (access(d->cfg.wait_lan_ready, F_OK) != 0 && waited < 50) {
			nanosleep(&ts, NULL);
			waited++;
		}
		if (access(d->cfg.wait_lan_ready, F_OK) == 0)
			logf_(sink, "init: LAN ready (%d ms) before PON line_enable", waited * 100);
		else
			logf_(sink, "init: LAN ready timeout (5000 ms); continuing with line_enable");
	}
	/* The TMU request_irq is in onu_line_enable_set. enable=1 already does
	 	 * it. enable=0 installs TMU+LINK, switches TX off and stops TO0/1/2: it does not
	 	 * switch on the FSM or the laser, and it is not line_on. If it fails it is logged and
	 	 * start-up goes on. On respawn it also switches off if the probe or the
	 	 * identity programming failed. */
	if (!(d->pon_programmed && d->cfg.want_line)) {
		if (!d->cfg.want_line)
			logf_(sink, "init: requesting any inherited line off (line_enable=0)");
		(void)hw_step(sink, "line_enable(0)", HW(d, line_enable, 0));
	}
	if (hw_step(sink, "omci_enable", HW(d, omci_enable)))
		goto out;
	if (d->pon_programmed && d->cfg.want_line) {
		if (line_enable_on_step(d, sink))
			goto out;
	} else if (d->pon_programmed) {
		logf_(sink, "init: line NOT enabled (missing --line-enable / line_enable option)");
	}
	ret = 0;
out:
	identity_wipe(&id);
	return ret;
}

int omcid_reload(struct omcid *d, struct omci_sink *sink)
{
	struct identity fresh, merged;
	char names[48] = "";
	int ret = 0;
	int was_on, had;

	d->id_state = identity_load(d->cfg.identity_path, &fresh);
	d->id_mtime = file_mtime(d->cfg.identity_path);
	log_identity(d, sink, &fresh);
	if (d->id_state != IDENT_OK) {
		/* Absent or invalid: nothing in the hardware or the MIB is overwritten. */
		identity_wipe(&fresh);
		return 0;
	}
	identity_apply_mib(d->mib, &fresh);
	if (identity_pon_changed(&d->applied, &fresh)) {
		if ((fresh.have & IDK_SERIAL) && (!(d->applied.have & IDK_SERIAL) ||
		    memcmp(d->applied.serial, fresh.serial, 8)))
			strcat(names, "serial");
		if ((fresh.have & IDK_PLOAM) && (!(d->applied.have & IDK_PLOAM) ||
		    memcmp(d->applied.password, fresh.password, 10)))
			strcat(names, names[0] ? " ploam_password" : "ploam_password");
		merged = d->applied;
		identity_merge(&merged, &fresh);
		was_on = d->line_on;
		had = d->pon_programmed;
		logf_(sink, "re-ranging: %s changed", names);
		if (was_on) {
			if (hw_step(sink, "line_enable(0)", HW(d, line_enable, 0)))
				ret = -1;
			else
				d->line_on = 0;
		}
		if (ret == 0) {
			d->applied = merged;
			if (have_pon(&merged)) {
				if (program_pon(d, sink) != 0) {
					d->pon_programmed = 0;
					ret = -1;
				} else {
					d->pon_programmed = 1;
					if (had)
						d->reranges++;
					if (d->cfg.want_line && (was_on || !had)) {
						if (hw_step(sink, "line_enable(1)",
							    HW(d, line_enable, 1)))
							ret = -1;
						else
							d->line_on = 1;
					}
				}
			}
		}
		identity_wipe(&merged);
	}
	identity_wipe(&fresh);
	return ret;
}

void omcid_stop(struct omcid *d)
{
	if (d->line_on && d->hw && d->hw->line_enable)
		d->hw->line_enable(d->hw->ctx, 0);
	d->line_on = 0;
	identity_wipe(&d->applied);
}

/* host of the "host[:port]" string held in ME 157 instance LS, port stripped; 0 when it is not a plain hostname (e.g. a URL) */
static int me157_host(const struct omci_mib *m, uint16_t ls, char *out, size_t cap)
{
	const uint8_t *s;
	char str[15 * 25 + 1];
	size_t len, o = 0, k, hl = 0;
	unsigned parts, n;

	s = omci_mib_scalar(m, 157, ls, 0, &len);
	if (!s || len < 1 || s[0] < 1 || s[0] > 15)
		return 0;
	parts = s[0];
	for (n = 1; n <= parts; n++) {
		const uint8_t *q = omci_mib_scalar(m, 157, ls, n, &len);

		for (k = 0; q && k < len && q[k]; k++)
			str[o++] = (char)q[k];
		if (!q || k < len)
			break;
	}
	str[o] = '\0';
	for (k = 0; str[k] && (str[k] == '.' || str[k] == '-' ||
	     (str[k] >= '0' && str[k] <= '9') || (str[k] >= 'a' && str[k] <= 'z') ||
	     (str[k] >= 'A' && str[k] <= 'Z')); k++)
		hl++;
	if (hl < 3 || hl >= cap || !memchr(str, '.', hl))
		return 0;
	if (str[hl] == ':') {
		for (k = hl + 1; str[k] >= '0' && str[k] <= '9'; k++)
			;
		if (k == hl + 1 || str[k])
			return 0;
	} else if (str[hl]) {
		return 0;
	}
	memcpy(out, str, hl);
	out[hl] = '\0';
	return 1;
}

/*
 * SIP registrar host the OLT provisioned, for status.json: ME 137 (network address) -> address pointer -> ME 157
 * (large string) -> "host[:port]". Empty when absent or not a plain hostname. Only the host: never ME 148
 * (credentials), the numbers or other ME 157 strings.
 */
static void sip_server(const struct omci_mib *m, char *out, size_t cap)
{
	uint16_t c, id;
	size_t i;
	int pass;

	if (cap)
		out[0] = '\0';
	/* pass 0: only a 137 whose security pointer reaches a real ME 148 (the SIP one); pass 1: any 137 */
	for (pass = 0; pass < 2; pass++)
	for (i = 0; cap >= 64 && omci_mib_at(m, i, &c, &id); i++) {
		const uint8_t *p;
		size_t len;

		if (c != 137)
			continue;
		if (pass == 0) {
			const uint8_t *sp = omci_mib_scalar(m, 137, id, 0, &len);

			if (!sp || len < 2 || !omci_mib_scalar(m, 148, omci_be16(sp), 1, &len))
				continue;
		}
		p = omci_mib_scalar(m, 137, id, 1, &len);
		if (p && len >= 2 && me157_host(m, omci_be16(p), out, cap))
			return;
	}
}

/*
 * SIP credentials the OLT provisioned (ME 148), for the 0600 sip_auth file ONLY:
 * never status.json, never the log. User = attr 1 (+ attr 4 when attr 1 is full,
 * G.988 "username 2"), password = attr 2. Printable ASCII or nothing.
 */
static int auth_fields(const struct omci_mib *m, uint16_t id, char *user, size_t ucap,
		       char *pass, size_t pcap)
{
	const uint8_t *a[5] = { 0 };
	size_t l[5] = { 0 }, o = 0, k;
	unsigned i;

	for (i = 1; i <= 4; i++)
		a[i] = omci_mib_scalar(m, 148, id, i, &l[i]);
	if (!a[1] || !a[2] || !a[4])
		return 0;
	for (i = 1; i <= 4; i += 3) {
		for (k = 0; k < l[i] && a[i][k]; k++) {
			if (a[i][k] < 0x20 || a[i][k] > 0x7e || o + 1 >= ucap)
				return 0;
			user[o++] = (char)a[i][k];
		}
		if (k < l[i])
			break;
	}
	user[o] = '\0';
	for (o = 0, k = 0; k < l[2] && a[2][k]; k++) {
		if (a[2][k] < 0x20 || a[2][k] > 0x7e || o + 1 >= pcap)
			return 0;
		pass[o++] = (char)a[2][k];
	}
	pass[o] = '\0';
	return user[0] != '\0';
}

/*
 * Which ME 148 is the SIP one. A real OLT provisions several (instance 1 = TR-069 ACS login, instance 2 =
 * SIP digest). G.988 links them through ME 153 (SIP user data), which omcid-libre does not store, so:
 *  1. the security pointer of the ME 137 that points at the SIP server (when the OLT left it linked);
 *  2. else a ME 148 whose user looks like a SIP identity (user@domain);
 *  3. else the ONLY ME 148;
 * anything ambiguous returns nothing: showing the ACS login as the SIP login would be wrong.
 */
static int sip_auth(const struct omci_mib *m, char *user, size_t ucap, char *pass, size_t pcap)
{
	uint16_t c, id;
	size_t i;
	unsigned n148 = 0;

	for (i = 0; omci_mib_at(m, i, &c, &id); i++) {
		size_t len;
		const uint8_t *p;

		char host[64];

		if (c != 137)
			continue;
		/* only the 137 that points at the SIP server (a hostname); the ACS one points at a URL */
		p = omci_mib_scalar(m, 137, id, 1, &len);
		if (!p || len < 2 || !me157_host(m, omci_be16(p), host, sizeof host))
			continue;
		p = omci_mib_scalar(m, 137, id, 0, &len);
		if (p && len >= 2 && auth_fields(m, omci_be16(p), user, ucap, pass, pcap))
			return 1;
	}
	for (i = 0; omci_mib_at(m, i, &c, &id); i++) {
		if (c != 148)
			continue;
		n148++;
		if (auth_fields(m, id, user, ucap, pass, pcap) && strchr(user, '@'))
			return 1;
	}
	if (n148 == 1)
		for (i = 0; omci_mib_at(m, i, &c, &id); i++)
			if (c == 148)
				return auth_fields(m, id, user, ucap, pass, pcap);
	return 0;
}

static void olt_vendor(const struct omci_mib *m, char *out, size_t cap)
{
	size_t len = 0, i, w = 0;
	const uint8_t *v;

	if (!out || !cap)
		return;
	out[0] = 0;
	if (!m)
		return;
	v = omci_mib_scalar(m, 131, 0, 0, &len);
	if (!v || !len)
		return;
	for (i = 0; i < len && w + 1 < cap; i++) {
		uint8_t c = v[i];
		if ((c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') ||
		    (c >= 'a' && c <= 'z') || c == '_' || c == '-')
			out[w++] = (char)c;
	}
	out[w] = 0;
}

int omcid_status_json(const struct omcid *d, char *buf, size_t cap)
{
	char ploam[8], onu[8], sip[64], olt[16];
	struct omci_gpe_stats gs;
	uint32_t scnt = 0, slast = 0;
	int slok = 0;
	const char *srem = d->cfg.swdl_remote ? d->cfg.swdl_remote : "";
	const char *ids = d->id_state == IDENT_OK ? "ok" :
			  d->id_state == IDENT_ABSENT ? "absent" : "invalid";

	if (d->last_state >= 0 && d->last_state <= 7)
		snprintf(ploam, sizeof ploam, "\"O%d\"", d->last_state);
	else
		snprintf(ploam, sizeof ploam, "null");
	if (d->last_onu_id >= 0 && d->last_onu_id <= 254)
		snprintf(onu, sizeof onu, "%d", d->last_onu_id);
	else
		snprintf(onu, sizeof onu, "null");
	memset(&gs, 0, sizeof gs);
	if (d->gpe)
		omci_gpe_stats(d->gpe, &gs);
	if (d->mib)
		omci_mib_swdl_stats(d->mib, &scnt, &slast, &slok);
	sip_server(d->mib, sip, sizeof sip);
	olt_vendor(d->mib, olt, sizeof olt);
	return snprintf(buf, cap,
			"{\"omcid\":\"running\",\"ploam\":%s,\"onu_id\":%s,\"line_enabled\":%s,"
			"\"identity\":\"%s\",\"pon_programmed\":%s,\"upload_done\":%s,"
			"\"me_count\":%zu,\"reranges\":%u,"
			"\"gpe_apply\":%s,\"gpe_writes\":%u,\"gpe_ioctls\":%u,"
			"\"gpe_blocked\":%u,\"gpe_degraded\":%s,"
			"\"swdl_policy\":\"%s\",\"swdl_remote\":\"%s\","
			"\"swdl_count\":%u,\"swdl_last_bytes\":%u,\"swdl_last_crc_ok\":%s,"
			"\"lct_capture_state\":\"%s\","
			"\"sip_server\":\"%s\",\"olt_vendor\":\"%s\"}\n",
			ploam, onu, d->line_on ? "true" : "false", ids,
			d->pon_programmed ? "true" : "false",
			d->upload_done ? "true" : "false", omci_mib_len(d->mib), d->reranges,
			d->gpe ? "true" : "false", gs.writes, gs.ioctls, gs.blocked,
			gs.degraded ? "true" : "false",
			d->cfg.swdl_policy == OMCI_SWDL_STAGE_ACK ? "stage_ack" : "reject",
			srem, scnt, slast, slok ? "true" : "false",
			lct_cap_json(d->lct_capture_state), sip, olt);
}

int omcid_consume_force_stamp(const char *path)
{
	if (!path || access(path, F_OK) != 0)
		return 0;
	unlink(path);
	return 1;
}

void omcid_set_gpe(struct omcid *d, struct omci_gpe *g)
{
	d->gpe = g;
}

/* 1 when the file was written and renamed into place (or there is no path), 0 otherwise. */
static int write_file(const char *path, const char *json, mode_t mode)
{
	char tmp[256];
	size_t n = strlen(json);
	int fd;

	if (!path)
		return 1;
	if (snprintf(tmp, sizeof tmp, "%s.tmp", path) >= (int)sizeof tmp)
		return 0;
	unlink(tmp); /* a leftover (any mode, even a symlink) must not decide the permissions */
	fd = open(tmp, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW, mode);
	if (fd < 0)
		return 0;
	if (fchmod(fd, mode) != 0 || write(fd, json, n) != (ssize_t)n) {
		close(fd);
		unlink(tmp);
		return 0;
	}
	if (close(fd) != 0 || rename(tmp, path) != 0) {
		unlink(tmp);
		return 0;
	}
	return 1;
}

void omcid_tick(struct omcid *d, struct omci_sink *sink)
{
	char json[sizeof d->last_json];
	int st = -1, id = -1, rc;

	if (d->cfg.identity_path && file_mtime(d->cfg.identity_path) != d->id_mtime)
		omcid_reload(d, sink);
	rc = HW(d, ploam_state, &st);
	d->last_state = rc == 0 ? st : -1;
	rc = HW(d, onu_id, &id);
	d->last_onu_id = rc == 0 ? id : -1;
	omcid_status_json(d, json, sizeof json);
	if (strcmp(json, d->last_json) != 0 && write_file(d->cfg.status_path, json, 0644))
		memcpy(d->last_json, json, sizeof json); /* a failed write is retried on the next tick */
	if (d->cfg.sip_auth_path) {
		char user[51], pass[26], auth[sizeof d->last_auth] = "";

		if (sip_auth(d->mib, user, sizeof user, pass, sizeof pass))
			snprintf(auth, sizeof auth, "user=%s\npassword=%s\n", user, pass);
		if (strcmp(auth, d->last_auth) != 0) {
			if (!auth[0]) {
				/* the old secret must really be gone: a failed unlink is retried */
				if (unlink(d->cfg.sip_auth_path) == 0 || errno == ENOENT)
					memcpy(d->last_auth, auth, sizeof auth);
			} else if (write_file(d->cfg.sip_auth_path, auth, 0600)) {
				memcpy(d->last_auth, auth, sizeof auth);
			}
		}
	}
}

int omcid_serve(struct omcid *d, struct omci_transport *t, struct omci_sink *sink,
		const struct omci_integrity *ig)
{
	uint8_t inbuf[OMCI_RX_MAX];
	uint8_t out[OMCI_FRAME_LEN];

	if (!d || !t || !t->recv || !t->send || !ig)
		return -1;
	omcid_tick(d, sink);
	d->last_tick_ms = mono_ms();
	for (;;) {
		size_t n = 0;
		int rc;

		if (d->term && *d->term)
			return 0;
		if (d->hup && *d->hup) {
			*d->hup = 0;
			omcid_reload(d, sink);
		}
		rc = t->recv(t, inbuf, sizeof inbuf, &n);
		if (rc == 1) {
			omcid_tick(d, sink);
			return 0;
		}
		if (rc != 0 && rc != 2)
			return -1;
		if (rc == 0 && n > 0) {
			if (n > 3 && inbuf[3] == OMCI_DEVICE_BASELINE) {
				uint8_t act = omci_action(inbuf[2]);

				if (act == OMCI_MT_MIB_RESET)
					d->upload_done = 0;
				else if (act == OMCI_MT_MIB_UPLOAD)
					d->upload_done = 1;
			}
			if (omci_handle_frame(d->mib, inbuf, n, sink, ig, out)) {
				uint8_t ract = omci_action(out[2]);
				if (ract != OMCI_MT_MIB_UPLOAD && ract != OMCI_MT_MIB_UPLOAD_NEXT &&
				    ract != OMCI_MT_GET_ALL_ALARMS && ract != OMCI_MT_GET_ALL_ALARMS_NEXT &&
				    out[8] != OMCI_RC_SUCCESS) {
					fprintf(stderr, "omcid-libre: omci rc=%u mt=%u cls=%u me=0x%04x\n",
						(unsigned)out[8], (unsigned)ract,
						(unsigned)omci_be16(out + 4), (unsigned)omci_be16(out + 6));
				}
				if (t->send(t, out, OMCI_FRAME_LEN) != 0)
					return -1;
			}
		}
		if (rc == 2 || mono_ms() - d->last_tick_ms >= 1000) {
			omcid_tick(d, sink);
			d->last_tick_ms = mono_ms();
		}
	}
}
