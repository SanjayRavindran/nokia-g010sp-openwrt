/* SPDX-License-Identifier: GPL-2.0-only */
/* Without --run no node is opened (file modes, phase 1a). With --run it starts
  * the ONU (phase 1b-B); the laser is governed by the driver's PLOAM FSM, never by this
  * file: see init.h. */
#include "init.h"
#include "gpe.h"
#include "omci.h"

#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>
#include "drv_onu_std_defs.h"
#include "drv_onu_interface.h"
#include "drv_onu_common_interface.h"

static int pm_fd_ioctl(void *ctx, unsigned long cmd, void *arg, size_t len)
{
	int fd = *(const int *)ctx;
	struct fio_exchange ex;

	if (fd < 0)
		return -1;
	ex.error = 0;
	ex.length = (uint32_t)len;
	ex.p_data = arg;
	return (ioctl(fd, cmd, &ex) == 0 && ex.error == 0) ? 0 : -1;
}

static volatile sig_atomic_t g_hup;
static volatile sig_atomic_t g_term;

static void on_hup(int sig)
{
	(void)sig;
	g_hup = 1;
}

static void on_term(int sig)
{
	(void)sig;
	g_term = 1;
}

static void log_line(void *ctx, const char *line)
{
	(void)ctx;
	fprintf(stderr, "omcid-libre: %s\n", line ? line : "");
}

static void die_usage(void)
{
	fprintf(stderr,
		"omcid-libre: uso: omcid-libre [--frames ENTRADA SALIDA] [--gpe-apply] [--voice-bp]\n"
		"                         [--gpe-max-writes N] [--gpe-window S] [--device RUTA]\n"
		"                         <custom.ini>\n"
		"             omcid-libre --run [--device RUTA] [--identity RUTA] [--status RUTA]\n"
		"                         [--sip-auth RUTA]\n"
		"                         [--marker RUTA] [--swdl-dir RUTA] [--line-enable] [--force-hw-init]\n"
		"                         [--gpe-apply] [--voice-bp] [--gpe-max-writes N] [--gpe-window S]\n"
		"                         [--gpe-fw NOMBRE] [--pe N] [--uni-mask N] [--lct-uni N]\n"
		"                         [--lct-capture mgmt|all]\n"
		"                         [--laser-gap N] [--laser-offset N] [--laser-end-ext N]\n"
		"                         [--laser-start-ext N] <custom.ini>\n"
		"\n"
		"--force-hw-init repeats ploam/gtc/gpe_init even if the module is already loaded.\n"
		"gpe_init zeroes the PE constants: packet mode (index 0) and\n"
		"LOCALMAC (indexes 11 and 12). Afterwards run 'gpon-lan setup' or\n"
		"restart gpon-lan to restore the MAC. Packet mode does not come back with that\n"
		"setup if the module stays loaded (sgmii_lan_started remains true): mod_onu\n"
		"has to be reloaded. /etc/init.d/omcid, with option force_hw_init 1,\n"
		"arms a one-shot stamp. When gpe_init finishes it creates\n"
		"/var/run/omcid/force-gpe-done and only then does the init restart gpon-lan:\n"
		"if setup runs earlier the GPE is already up, it does not wait, and the later gpe_init\n"
		"zeroes LOCALMAC again. The flag in procd's argv\n"
		"is not used: a respawn would wipe the constants again.\n"
		"--voice-bp creates the voice BP 4 / LAN 4 (host netdev). Without the flag it\n"
		"is not created. Needs --gpe-apply. On a respawn without this flag, if the\n"
		"previous process left those entries valid=1 they are written to 0:\n"
		"gpe_init is not repeated and the new engine does not have them in `have`.\n");
}

static int parse_u32(const char *s, uint32_t *out)
{
	char *end = NULL;
	unsigned long v;

	errno = 0;
	v = strtoul(s, &end, 0);
	if (errno || !end || *end || end == s || v > 0xFFFFFFFFul)
		return -1;
	*out = (uint32_t)v;
	return 0;
}

/* Service mode. Returns the process exit code. */
static int run_daemon(int argc, char **argv)
{
	struct omcid_cfg cfg;
	struct omcid d;
	struct onu_hw hw;
	struct omci_transport transport;
	struct omci_sink sink;
	struct omci_mib *mib;
	struct sigaction sa;
	const char *dev = "/dev/onu0";
	const char *ini = NULL;
	struct omci_gpe *gpe = NULL;
	struct gpe_io gio;
	static int gpe_fd;
	char err[256];
	uint32_t v;
	uint32_t gpe_max = GPE_DEF_MAX_WRITES, gpe_win = GPE_DEF_WINDOW_S;
	int gpe_apply = 0, voice_bp = 0, swdl_policy = OMCI_SWDL_REJECT;
	const char *swdl_dir = NULL, *swdl_remote = NULL;
	static int pm_fd;
	struct omci_pm_io pm_io;
	int i, rc = 1;

	memset(&cfg, 0, sizeof cfg);
	init_params_default(&cfg.params);
	cfg.identity_path = "/var/run/gpon/identity";
	cfg.status_path = "/var/run/omcid/status.json";
	cfg.sip_auth_path = "/var/run/omcid/sip_auth";
	cfg.ploam_marker = "/var/run/omcid/ploam_init";
	cfg.force_gpe_done = "/var/run/omcid/force-gpe-done";
	for (i = 0; i < argc; i++) {
		const char *a = argv[i];
		const char *val = i + 1 < argc ? argv[i + 1] : NULL;

		if (strcmp(a, "--line-enable") == 0) {
			cfg.want_line = 1;
		} else if (strcmp(a, "--gpe-apply") == 0) {
			gpe_apply = 1;
		} else if (strcmp(a, "--voice-bp") == 0) {
			voice_bp = 1;
		} else if (val && (strcmp(a, "--gpe-max-writes") == 0 ||
				   strcmp(a, "--gpe-window") == 0)) {
			if (parse_u32(val, &v) != 0) {
				fprintf(stderr, "omcid-libre: invalid value for %s\n", a);
				return 2;
			}
			if (strcmp(a, "--gpe-window") == 0)
				gpe_win = v ? v : GPE_DEF_WINDOW_S;
			else
				gpe_max = v;
			i++;
		} else if (strcmp(a, "--force-hw-init") == 0) {
			cfg.force_hw_init = 1;
		} else if (val && strcmp(a, "--device") == 0) {
			dev = val;
			i++;
		} else if (val && strcmp(a, "--identity") == 0) {
			cfg.identity_path = val;
			i++;
		} else if (val && strcmp(a, "--status") == 0) {
			cfg.status_path = val;
			i++;
		} else if (val && strcmp(a, "--sip-auth") == 0) {
			cfg.sip_auth_path = val;
			i++;
		} else if (val && strcmp(a, "--marker") == 0) {
			cfg.ploam_marker = val;
			i++;
		} else if (val && strcmp(a, "--swdl-dir") == 0) {
			swdl_dir = val;
			i++;
		} else if (val && strcmp(a, "--swdl-remote") == 0) {
			swdl_remote = val;
			i++;
		} else if (val && strcmp(a, "--swdl-policy") == 0) {
			if (strcmp(val, "stage_ack") == 0)
				swdl_policy = OMCI_SWDL_STAGE_ACK;
			else if (strcmp(val, "reject") == 0)
				swdl_policy = OMCI_SWDL_REJECT;
			else {
				fprintf(stderr, "omcid-libre: --swdl-policy is reject or stage_ack\n");
				return 2;
			}
			i++;
		} else if (val && strcmp(a, "--gpe-fw") == 0) {
			if (strlen(val) >= sizeof cfg.params.gpe_fw) {
				fprintf(stderr, "omcid-libre: --gpe-fw demasiado largo\n");
				return 2;
			}
			snprintf(cfg.params.gpe_fw, sizeof cfg.params.gpe_fw, "%s", val);
			i++;
		} else if (val && strcmp(a, "--lct-uni") == 0) {
			if (parse_u32(val, &v) != 0 || v > 3) {
				fprintf(stderr, "omcid-libre: --lct-uni is 0..3\n");
				return 2;
			}
			cfg.params.lct_uni = v;
			i++;
		} else if (val && strcmp(a, "--lct-capture") == 0) {
			if (strcmp(val, "mgmt") == 0)
				cfg.params.lct_capture = LCT_CAPTURE_MGMT;
			else if (strcmp(val, "all") == 0)
				cfg.params.lct_capture = LCT_CAPTURE_ALL;
			else {
				fprintf(stderr, "omcid-libre: --lct-capture is mgmt or all\n");
				return 2;
			}
			i++;
		} else if (val && strcmp(a, "--gpe-arb-mode") == 0) {
			if (parse_u32(val, &v) != 0 || v > 1) {
				fprintf(stderr, "omcid-libre: --gpe-arb-mode is 0 or 1\n");
				return 2;
			}
			cfg.params.gpe_arb_mode = (int32_t)v;
			i++;
		} else if (val && strcmp(a, "--wait-lan") == 0) {
			cfg.wait_lan_ready = val;
			i++;
		} else if (val && (strcmp(a, "--pe") == 0 || strcmp(a, "--uni-mask") == 0 ||
				   strcmp(a, "--laser-gap") == 0 || strcmp(a, "--laser-offset") == 0 ||
				   strcmp(a, "--laser-end-ext") == 0 ||
				   strcmp(a, "--laser-start-ext") == 0)) {
			if (parse_u32(val, &v) != 0) {
				fprintf(stderr, "omcid-libre: invalid value for %s\n", a);
				return 2;
			}
			if (strcmp(a, "--pe") == 0)
				cfg.params.gpe_num_pe = v;
			else if (strcmp(a, "--uni-mask") == 0)
				cfg.params.gpe_uni_mask = v & 0xF;
			else if (strcmp(a, "--laser-gap") == 0)
				cfg.params.laser_gap = v;
			else if (strcmp(a, "--laser-offset") == 0)
				cfg.params.laser_offset = v;
			else if (strcmp(a, "--laser-end-ext") == 0)
				cfg.params.laser_en_end_ext = v;
			else
				cfg.params.laser_en_start_ext = v;
			i++;
		} else if (a[0] != '-' && !ini) {
			ini = a;
		} else {
			die_usage();
			return 2;
		}
	}
	if (!ini) {
		die_usage();
		return 2;
	}
	sink.record = log_line;
	sink.ctx = NULL;
	mib = omci_mib_new();
	if (!mib) {
		fprintf(stderr, "omcid-libre: out of memory\n");
		return 1;
	}
	err[0] = 0;
	if (omci_mib_load_path(mib, ini, err, sizeof err) != 0) {
		fprintf(stderr, "omcid-libre: %s\n", err[0] ? err : "could not load the ini");
		omci_mib_free(mib);
		return 1;
	}
	cfg.swdl_policy = swdl_policy;
	cfg.swdl_remote = swdl_remote;
	if (swdl_dir)
		omci_mib_set_swdl_dir(mib, swdl_dir);
	if (swdl_remote && omci_mib_set_swdl_remote(mib, swdl_remote) != 0) {
		fprintf(stderr, "omcid-libre: invalid --swdl-remote (expected A.B.C.D:PORT): %s\n",
			swdl_remote);
		omci_mib_free(mib);
		return 2;
	}
	omci_mib_set_swdl_policy(mib, (enum omci_swdl_policy)swdl_policy);
	if (swdl_dir || swdl_remote || swdl_policy == OMCI_SWDL_STAGE_ACK)
		fprintf(stderr,
			"omcid-libre: swdl_policy=%s swdl-dir=%s swdl-remote=%s (flash untouched)\n",
			swdl_policy == OMCI_SWDL_STAGE_ACK ? "stage_ack" : "reject",
			swdl_dir ? swdl_dir : "(auto)",
			swdl_remote ? swdl_remote : "none");
	if (onu_hw_ioctl_open(&hw, dev, err, sizeof err) != 0) {
		fprintf(stderr, "omcid-libre: %s\n", err);
		omci_mib_free(mib);
		return 1;
	}
	/* Same path as omcid_arm_force_stamp in files/omcid.init. It is consumed
	 	 * with the device already open: if /dev/onu0 is missing the stamp stays
	 	 * for when the respawn can start. */
	if (omcid_consume_force_stamp("/var/run/omcid/force-hw-init"))
		cfg.force_hw_init = 1;
	memset(&sa, 0, sizeof sa);
	sigemptyset(&sa.sa_mask);
	sa.sa_handler = on_hup; /* no SA_RESTART: poll() returns with EINTR */
	sigaction(SIGHUP, &sa, NULL);
	sa.sa_handler = on_term;
	sigaction(SIGTERM, &sa, NULL);
	sigaction(SIGINT, &sa, NULL);

	pm_fd = onu_hw_ioctl_fd(&hw);
	pm_io.ioctl_fn = pm_fd_ioctl;
	pm_io.ctx = &pm_fd;
	omci_mib_set_pm_io(mib, &pm_io);
	omcid_init(&d, &cfg, &hw, mib);
	d.hup = &g_hup;
	d.term = &g_term;
	fprintf(stderr, "omcid-libre: phase 1b-B: %zu instances; line %s\n", omci_mib_len(mib),
		cfg.want_line ? "will be requested on (the PLOAM FSM controls TX)" :
				"NOT enabled (no --line-enable)");
	if (omcid_start(&d, &sink) != 0) {
		fprintf(stderr, "omcid-libre: ONU start-up failed\n");
		goto out;
	}
	if (gpe_apply) {
		/* Only after omcid_start (GPE_INIT done). The GPE is programmed with what the
		 		 * OLT asks for; rate limit for safety (see gpe.h). */
		gpe_fd = onu_hw_ioctl_fd(&hw);
		omci_gpe_io_fd(&gio, &gpe_fd);
		gpe = omci_gpe_new(&gio);
		if (!gpe) {
			fprintf(stderr, "omcid-libre: out of memory\n");
			goto out;
		}
		omci_gpe_set_limit(gpe, gpe_max, gpe_win);
		omci_gpe_set_data_lan((int)cfg.params.lct_uni);
		omci_gpe_set_sink(gpe, &sink);
		/* After omcid_start: hw_was_up already says whether gpe_init was skipped. */
		if (omci_gpe_arm(gpe, voice_bp, d.hw_was_up) != 0)
			fprintf(stderr,
				"omcid-libre: could not set valid=0 on the inherited BP 4 / LAN 4\n");
		omci_gpe_attach(gpe, mib);
		pm_io.gpe = gpe;
		omci_mib_set_pm_io(mib, &pm_io);
		omcid_set_gpe(&d, gpe);
		fprintf(stderr,
			"omcid-libre: gpe_apply=1: the OLT programs the GPE (limit %u writes/%u s, voice %s)\n",
			gpe_max, gpe_win, voice_bp ? "BP 4" : "no BP 4");
	} else {
		if (voice_bp)
			fprintf(stderr,
				"omcid-libre: --voice-bp without --gpe-apply: no engine, BP 4 is not created\n");
		fprintf(stderr, "omcid-libre: gpe_apply=0: the OLT does not program the GPE (the LCT was already set up at start)\n");
	}
	if (omci_ioctl_transport_attach(&transport, onu_hw_ioctl_fd(&hw)) != 0) {
		fprintf(stderr, "omcid-libre: out of memory\n");
		goto out;
	}
	rc = omcid_serve(&d, &transport, &sink, &omci_passthrough) == 0 ? 0 : 1;
	omci_ioctl_transport_close(&transport);
out:
	/* SIGTERM does NOT tear down the GPE: traffic stays as it is (omci_gpe_free writes nothing). */
	omcid_stop(&d);
	omci_gpe_free(gpe);
	onu_hw_ioctl_close(&hw);
	omci_mib_free(mib);
	return rc;
}

/* --frames does not open the laser. --gpe-apply hooks the engine: without --device the
  * ioctl goes to fd -1 (the test wraps it); with --device it uses that node. */
static int frames_mode(int argc, char **argv)
{
	const char *pos[3];
	const char *in_path, *out_path, *ini, *dev_path = NULL;
	struct omci_mib *mib;
	struct omci_sink sink;
	struct omci_transport transport;
	struct omci_gpe *gpe = NULL;
	struct gpe_io gio;
	char err[256];
	uint32_t gpe_max = GPE_DEF_MAX_WRITES, gpe_win = GPE_DEF_WINDOW_S, v;
	int npos = 0, gpe_apply = 0, voice_bp = 0, lct_uni = -1, i, gpe_fd = -1, devfd = -1;

	memset(&transport, 0, sizeof transport);
	for (i = 2; i < argc; i++) {
		const char *a = argv[i];

		if (strcmp(a, "--gpe-apply") == 0) {
			gpe_apply = 1;
		} else if (strcmp(a, "--voice-bp") == 0) {
			voice_bp = 1;
		} else if (strcmp(a, "--gpe-max-writes") == 0 || strcmp(a, "--gpe-window") == 0) {
			if (i + 1 >= argc || parse_u32(argv[i + 1], &v) != 0) {
				fprintf(stderr, "omcid-libre: invalid value for %s\n", a);
				return 2;
			}
			if (strcmp(a, "--gpe-window") == 0)
				gpe_win = v ? v : GPE_DEF_WINDOW_S;
			else
				gpe_max = v;
			i++;
		} else if (strcmp(a, "--device") == 0) {
			if (i + 1 >= argc || argv[i + 1][0] == '-') {
				fprintf(stderr, "omcid-libre: --device needs a path\n");
				return 2;
			}
			dev_path = argv[++i];
		} else if (strcmp(a, "--lct-uni") == 0) {
			if (i + 1 >= argc || parse_u32(argv[i + 1], &v) != 0 || v > 3) {
				fprintf(stderr, "omcid-libre: invalid --lct-uni\n");
				return 2;
			}
			lct_uni = (int)v;
			i++;
		} else if (a[0] == '-') {
			die_usage();
			return 1;
		} else if (npos < 3) {
			pos[npos++] = a;
		} else {
			die_usage();
			return 1;
		}
	}
	if (npos != 3) {
		die_usage();
		return 1;
	}
	in_path = pos[0];
	out_path = pos[1];
	ini = pos[2];
	mib = omci_mib_new();
	if (!mib) {
		fprintf(stderr, "omcid-libre: out of memory\n");
		return 1;
	}
	err[0] = 0;
	if (omci_mib_load_path(mib, ini, err, sizeof err) != 0) {
		fprintf(stderr, "omcid-libre: %s\n", err[0] ? err : "could not load the ini");
		omci_mib_free(mib);
		return 1;
	}
	sink.record = log_line;
	sink.ctx = NULL;
	fprintf(stderr,
		"omcid-libre: phase 1a: %zu instances; frames from %s to %s; the laser is not touched\n",
		omci_mib_len(mib), in_path, out_path);
	if (gpe_apply) {
		if (dev_path) {
			devfd = open(dev_path, O_RDWR);
			if (devfd < 0) {
				fprintf(stderr, "omcid-libre: could not open %s: %s\n", dev_path,
					strerror(errno));
				omci_mib_free(mib);
				return 1;
			}
			gpe_fd = devfd;
		}
		omci_gpe_io_fd(&gio, &gpe_fd);
		gpe = omci_gpe_new(&gio);
		if (!gpe) {
			fprintf(stderr, "omcid-libre: out of memory\n");
			if (devfd >= 0)
				close(devfd);
			omci_mib_free(mib);
			return 1;
		}
		omci_gpe_set_limit(gpe, gpe_max, gpe_win);
		if (lct_uni >= 0)
			omci_gpe_set_data_lan(lct_uni);
		omci_gpe_set_sink(gpe, &sink);
		/* --frames is not a respawn: there is no earlier gpe_init to keep. */
		omci_gpe_arm(gpe, voice_bp, 0);
		omci_gpe_attach(gpe, mib);
		fprintf(stderr,
			"omcid-libre: --frames --gpe-apply (limit %u writes/%u s%s%s)\n", gpe_max,
			gpe_win, voice_bp ? ", voz BP 4" : "", dev_path ? "" : "; no device");
	} else if (voice_bp) {
		fprintf(stderr, "omcid-libre: --voice-bp without --gpe-apply: no engine, BP 4 is not created\n");
	}
	if (omci_file_transport_open(&transport, in_path, out_path, err, sizeof err) != 0) {
		fprintf(stderr, "omcid-libre: %s\n", err[0] ? err : "transporte");
		omci_gpe_free(gpe);
		if (devfd >= 0)
			close(devfd);
		omci_mib_free(mib);
		return 1;
	}
	if (omci_serve(mib, &transport, &sink, &omci_passthrough) != 0) {
		fprintf(stderr, "omcid-libre: frame transport failed\n");
		omci_file_transport_close(&transport);
		omci_gpe_free(gpe);
		if (devfd >= 0)
			close(devfd);
		omci_mib_free(mib);
		return 1;
	}
	omci_file_transport_close(&transport);
	omci_gpe_free(gpe);
	if (devfd >= 0)
		close(devfd);
	omci_mib_free(mib);
	return 0;
}

int omcid_main(int argc, char **argv)
{
	const char *ini = NULL;
	const char *dev = NULL;
	struct omci_mib *mib;
	struct omci_sink sink;
	struct omci_transport transport;
	char err[256];
	int i;

	memset(&transport, 0, sizeof transport);
	if (argc >= 2 && strcmp(argv[1], "--run") == 0)
		return run_daemon(argc - 2, argv + 2);
	if (argc >= 2 && strcmp(argv[1], "--frames") == 0)
		return frames_mode(argc, argv);
	if (argc < 2) {
		die_usage();
		return 1;
	}
	for (i = 1; i < argc; i++) {
		if (strcmp(argv[i], "-h") == 0 || strcmp(argv[i], "--help") == 0) {
			die_usage();
			return 1;
		}
	}
	if (argc == 2) {
		ini = argv[1];
	} else if (argc == 4 && strcmp(argv[1], "--device") == 0) {
		dev = argv[2];
		ini = argv[3];
	} else {
		die_usage();
		return 1;
	}

	mib = omci_mib_new();
	if (!mib) {
		fprintf(stderr, "omcid-libre: out of memory\n");
		return 1;
	}
	err[0] = 0;
	if (omci_mib_load_path(mib, ini, err, sizeof err) != 0) {
		fprintf(stderr, "omcid-libre: %s\n", err[0] ? err : "could not load the ini");
		omci_mib_free(mib);
		return 1;
	}
	sink.record = log_line;
	sink.ctx = NULL;

	if (!dev) {
		fprintf(stderr,
			"omcid-libre: phase 1a: loaded %zu instances from %s; /dev/onu0 not opened and the laser is not touched\n",
			omci_mib_len(mib), ini);
		omci_mib_free(mib);
		return 0;
	}

	fprintf(stderr,
		"omcid-libre: phase 1a: %zu instances; event FIFO at %s; the laser is not touched\n",
		omci_mib_len(mib), dev);
	if (omci_ioctl_transport_open(&transport, dev, err, sizeof err) != 0) {
		fprintf(stderr, "omcid-libre: %s\n", err[0] ? err : "ioctl");
		omci_mib_free(mib);
		return 1;
	}
	if (omci_serve(mib, &transport, &sink, &omci_passthrough) != 0) {
		fprintf(stderr, "omcid-libre: the OMCI FIFO failed\n");
		omci_ioctl_transport_close(&transport);
		omci_mib_free(mib);
		return 1;
	}
	omci_ioctl_transport_close(&transport);
	omci_mib_free(mib);
	return 0;
}

#ifndef OMCID_NO_MAIN
int main(int argc, char **argv)
{
	return omcid_main(argc, argv);
}
#endif
