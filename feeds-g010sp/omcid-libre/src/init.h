/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * ONU start-up (phase 1b-B). All driver access goes through `struct onu_hw`;
 * the tests use a fake hw and init_ioctl.c the real one (/dev/onu0, API 4.5.0).
 *
 * LASER: there is no TX operation in this interface. omcid can only
 * request FIO_ONU_LINE_ENABLE_SET. With enable=1 (only --line-enable and a
 * complete identity) the driver enables the PLOAM FSM; that FSM switches TX on
 * (gtc_tx_enable / optic_tx_enable in drv_onu_ploam.c) when the OLT
 * completes ranging, and the laser configuration lives in gpon-optic-drv.
 * Otherwise enable=0 is requested once: the TMU and LINK request_irq live in
 * that ioctl. The enable=0 branch leaves TX off, for TO0/1/2, and does not run
 * the microcode. enable=0 is not "line on".
 */
#ifndef OMCID_INIT_H
#define OMCID_INIT_H

#include <signal.h>
#include <stddef.h>
#include <stdint.h>

#include "identity.h"
#include "omci.h"

/* Parameters of FIO_GTC_INIT / FIO_GTC_CFG_SET / FIO_GPE_INIT /
 * FIO_GPE_LOW_LEVEL_MODULES_ENABLE. The defaults repeat the stock stick flow
 * (onu.sh: gtci, gpei); see DESIGN.md. */
struct omci_gpe;
struct gpe_ll_mod_sel;

struct init_params {
	uint32_t laser_gap;
	uint32_t laser_offset;
	uint32_t laser_en_end_ext;
	uint32_t laser_en_start_ext;
	uint32_t dlos_enable;
	uint32_t dlos_inversion;
	uint32_t dlos_window_size;
	uint32_t dlos_trigger_threshold;
	uint32_t bip_error_interval;
	uint32_t sf_threshold;
	uint32_t sd_threshold;
	uint32_t onu_response_time;
	uint32_t sn_request_threshold;
	uint32_t rogue_msg_id;
	uint32_t rogue_msg_rpt;
	uint32_t rogue_msg_enable;
	uint32_t ploam_timeout_1;
	uint32_t ploam_timeout_2;
	char gpe_fw[32];          /* nombre bajo /lib/firmware/a2x/ */
	uint32_t gpe_num_pe;
	uint32_t gpe_uni_mask;    /* bit n: LAN port n habilitado en ICTRLL/OCTRLL */
	uint32_t lct_uni;         /* UNI whose ingress goes to the CPU (0..3). 3 = SGMII */
	/* LCT_CAPTURE_MGMT (default) or LCT_CAPTURE_ALL. See the comment on
	 * lct_setup. */
	uint32_t lct_capture;
	int32_t gpe_arb_mode;
};

/* Which ingress of the LCT UNI reaches the CPU.
 * MGMT: ARP (index 16) copied and LOCAL_MAC (index 28) diverted.
 * ALL: mask 0xffffffff and divert all 32 classes (bench, no bridge). */
enum {
	LCT_CAPTURE_MGMT = 0,
	LCT_CAPTURE_ALL = 1
};

void init_params_default(struct init_params *p);

/* Selection of FSQM/IQM/TMU/ICTRL/OCTRL used by FIO_GPE_INIT and
 * FIO_GPE_LOW_LEVEL_MODULES_ENABLE. fsqm, iqm, tmu, ictrlg and octrlg = 1;
 * ictrll[n] and octrll[n] = bit n of gpe_uni_mask. */
void omcid_gpe_ll_mod_fill(struct gpe_ll_mod_sel *sel, const struct init_params *p);

struct onu_hw {
	void *ctx;
	int (*ploam_init)(void *ctx);
	int (*gpe_init)(void *ctx, const struct init_params *p);
	/* FIO_GPE_LOW_LEVEL_MODULES_ENABLE. Not a TX or laser control. */
	int (*gpe_ll_enable)(void *ctx, const struct init_params *p);
	/* LCT UNI ingress to the CPU and flat egress of that LAN towards the host.
	 * Independent of OMCI and gpe_apply. Not a laser control.
	 * uni outside 0..3, or a capture other than LCT_CAPTURE_*, is an error
	 * and issues no ioctl. */
	int (*lct_setup)(void *ctx, uint32_t uni, uint32_t capture);
	int (*gtc_init)(void *ctx, const struct init_params *p);
	int (*omci_enable)(void *ctx);
	int (*serial_set)(void *ctx, const uint8_t serial[8]);
	int (*password_set)(void *ctx, const uint8_t password[10]);
	int (*cfg_set)(void *ctx, const struct init_params *p, const uint8_t password[10]);
	int (*line_enable)(void *ctx, int on);
	int (*line_get)(void *ctx, int *on);
	/* 0 ok; 1 the driver answers "GPE not initialised" (hw untouched); -1 error */
	int (*ploam_state)(void *ctx, int *state);
	int (*onu_id)(void *ctx, int *id);
};

struct omcid_cfg {
	const char *identity_path;
	const char *status_path;   /* NULL: no escribe estado */
	const char *sip_auth_path; /* NULL: no escribe las credenciales SIP (ME 148), 0600 */
	const char *ploam_marker;  /* NULL: siempre hace FIO_PLOAM_INIT */
	/* Ignores the marker and the probe and repeats ploam/gtc/gpe_init. With the
	 * module already loaded, gpe_init zeroes the PE constants (packet
	 * mode and LOCALMAC). See DESIGN.md: gpon-lan setup is needed. */
	int force_hw_init;
	/* If force_hw_init and gpe_init succeeded, this file is created.
	 * NULL writes nothing. The init waits for that file before gpon-lan:
	 * with the GPE already up, setup does not wait and would write the MAC
	 * before the wipe. */
	const char *force_gpe_done;
	const char *wait_lan_ready;
	int want_line;             /* pedir FIO_ONU_LINE_ENABLE_SET(1) */
	int swdl_policy;           /* OMCI_SWDL_REJECT | OMCI_SWDL_STAGE_ACK */
	const char *swdl_remote;   /* NULL or "ip:port" for remote SWDL/event capture */
	struct init_params params;
};

struct omcid {
	struct omcid_cfg cfg;
	struct onu_hw *hw;
	struct omci_mib *mib;
	volatile sig_atomic_t *hup;
	volatile sig_atomic_t *term;
	struct identity applied;   /* what is programmed in hardware (SECRET) */
	int id_state;              /* IDENT_* of the last load */
	int pon_programmed;        /* serial and password in the GTC */
	int hw_was_up;             /* the driver was already initialised at start */
	int line_on;
	int upload_done;
	/* LCT_CAP_*: result of the last lct_setup. unknown until it runs,
	 * and also if the failure does not say whether the UNI profile changed. */
	int lct_capture_state;
	unsigned reranges;
	int last_state;            /* estado PLOAM publicado, -1 desconocido */
	int last_onu_id;
	int64_t id_mtime;
	int64_t last_tick_ms;
	struct omci_gpe *gpe;      /* NULL: gpe_apply off (the GPE is not written) */
	char last_json[768];
	char last_auth[128];       /* ultimo contenido escrito en sip_auth_path */
};

void omcid_init(struct omcid *d, const struct omcid_cfg *cfg, struct onu_hw *hw,
		struct omci_mib *mib);

/* lct_setup. 0: the requested mask was written.
 * LCT_SETUP_ERR: not written. It does not say whether the UNI profile ended at 0
 * (a later step failed after switching it off) or whether there was no ioctl
 * (invalid UNI or capture).
 * LCT_SETUP_PREV_MAY_REMAIN: clearing the UNI's own profile failed
 * on the retry too. A previous capture may still be there. */
enum {
	LCT_SETUP_ERR = -1,
	LCT_SETUP_PREV_MAY_REMAIN = -2
};

/* Published in status.json as lct_capture_state. */
enum {
	LCT_CAP_UNKNOWN = 0,
	LCT_CAP_APPLIED = 1,
	LCT_CAP_PREV_MAY_REMAIN = 2
};

/* Sequence (the stock one, with the identity from the file): ploam_init, serial,
 * gtc_init, cfg_set (the password goes in gtc_cfg; that ioctl is allowed
 * before the GPE), gpe_init, password_set, gpe_ll_enable, lct_setup and, if the
 * line is not enabled, line_enable(0). FIO_GTC_PASSWORD_SET is not in
 * PRE_GPE_INIT_COMMANDS: before gpe_init the driver answers
 * GPE_NOT_INITIALIZED and does not look at the 10 bytes. Then omci_enable and, only if
 * cfg.want_line and the identity got programmed, line_enable(1).
 * serial_set, cfg_set and password_set do not abort: if any of them fails,
 * pon_programmed stays 0 (no ranging) and management goes on. ploam_init,
 * gtc_init, gpe_init and omci_enable do abort.
 * gpe_ll_enable comes after a successful gpe_init and also on respawn:
 * gpe_init does not set onu_is_initialized() and there is no ioctl that reads it. If the
 * ioctl fails it is logged and start-up goes on; "already enabled" (-3009) is
 * success. lct_setup runs on both paths, right after, even if the enable
 * failed, and ignores gpe_apply: with no OLT there is no bridge, the LCT UNI
 * ingress still has to reach the CPU and the LAN egress still has to
 * have a queue. gpe.c does not create that path. If it fails it is logged and we go on.
 * Clearing the UNI's own profile is retried once. If it still
 * fails, the log says the previous capture may still be active and
 * lct_capture_state stays previous_may_remain. A -1 does not claim that the
 * mask ended at 0.
 * line_enable(0) installs the TMU and LINK IRQs and does not set line_on.
 * It runs on a cold start when the line is not enabled, and on respawn whenever
 * want_line=0 (the inherited line is switched off even if line_get fails), or if
 * pon_programmed is 0 and line_get says it is off or on
 * (incomplete identity or a failed identity step). That ioctl reads
 * ploam_fsm_enable, which is 0 both if never called and if enable=0 already
 * ran. onu_irq_enable does not re-request an IRQ that is already installed. If the ioctl
 * fails it is logged and we go on. If line_get fails with want_line=1, no
 * enable is sent: enable=0 would switch off a requested line and enable=1
 * would switch it on without knowing whether it already is.
 * On respawn ploam/gtc/gpe_init are not repeated; serial,
 * password and cfg are reprogrammed, and only their success sets pon_programmed. If line_get sees the
 * line on and want_line=1, enable=1 is not resent (SIGKILL:
 * omcid_stop did not run). If it sees it off, want_line is set and
 * pon_programmed, line_enable(1) is sent after OMCI:
 * the previous process's stop switched it off with gpe_init already done. */
int omcid_start(struct omcid *d, struct omci_sink *sink);

/* 1 if path existed (and removes it). 0 if there is no path or it does not exist. The
 * service creates it once; procd's respawn never sees it again. */
int omcid_consume_force_stamp(const char *path);

/* Registers the GPE engine (not owned) for the published state. NULL = gpe_apply
 * off. */
void omcid_set_gpe(struct omcid *d, struct omci_gpe *g);

/* Re-reads the identity. If the serial or password changed: GTC off, reprogram, on. */
int omcid_reload(struct omcid *d, struct omci_sink *sink);

/* Puts the line back off (the FSM drops TX). */
void omcid_stop(struct omcid *d);

/* Publishes the state if it changed. No secrets. */
void omcid_tick(struct omcid *d, struct omci_sink *sink);

int omcid_status_json(const struct omcid *d, char *buf, size_t cap);

/* Single-thread loop. transport->recv returns 2 when there were no events. */
int omcid_serve(struct omcid *d, struct omci_transport *t, struct omci_sink *sink,
		const struct omci_integrity *ig);

/* ioctl_xport.c: transport over an already open fd (does not close it). */
int omci_ioctl_transport_attach(struct omci_transport *t, int fd);

/* init_ioctl.c: real hw over the device. fd < 0 on error. */
int onu_hw_ioctl_open(struct onu_hw *hw, const char *path, char *err, size_t errlen);
void onu_hw_ioctl_close(struct onu_hw *hw);
int onu_hw_ioctl_fd(const struct onu_hw *hw);

#endif
