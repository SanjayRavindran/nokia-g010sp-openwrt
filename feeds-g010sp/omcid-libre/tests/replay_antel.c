/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Replays the carrier OLT's OMCI provisioning against the fake GPE.
 *
 * The dump stays outside the repo (~/Software/ma5671a/re-sip/). If it is missing,
 * the test exits 0. It does not open /dev/onu0: the driver ioctl goes through --wrap and
 * omci_gpe_io_fd. It prints no MAC or serial.
 */
#include "omci.h"
#include "gpe.h"

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/wait.h>
#include <unistd.h>

#include "drv_onu_std_defs.h"
#include "drv_onu_interface.h"
#include "drv_onu_resource.h"
#include "drv_onu_common_interface.h"
#include "drv_onu_gpe_interface.h"
#include "drv_onu_gpe_tables_interface.h"
#include "drv_onu_error.h"

static int g_fail;
static int g_arm;
static int g_factory;
static int g_voice;
static int g_resume;
static const char *g_argv0;
static char g_bin[512];

int __real_ioctl(int fd, unsigned long request, ...);

static void row(const char *campo, const char *fab, const char *ours, const char *clase, int bad)
{
	printf("| %s | %s | %s | %s |\n", campo, fab, ours, clase);
	if (bad) {
		fprintf(stderr, "FALLA %s fabrica=%s nuestro=%s\n", campo, fab, ours);
		g_fail++;
	}
}

static void eq_fmt(const char *campo, const char *fab, const char *ours)
{
	row(campo, fab, ours, strcmp(fab, ours) == 0 ? "same" : "bug", strcmp(fab, ours) != 0);
}

static void eq_u(const char *campo, unsigned fab, unsigned ours)
{
	char a[32], b[32];

	snprintf(a, sizeof a, "%u", fab);
	snprintf(b, sizeof b, "%u", ours);
	eq_fmt(campo, a, b);
}

/* ---------------- driver falso (ioctl envuelto) ---------------- */

struct ev_keep {
	int used;
	uint32_t index, base, n, tpid_in, tpid_out;
	struct gpe_vlan_rule_table r[8];
	struct gpe_vlan_treatment_table t[8];
};

struct tf_keep {
	int used;
	uint32_t index, pass, mask, vlan_index, n, undrop;
	uint16_t tci[12];
};

struct fake {
	struct gpe_gem_port gem[8];
	uint8_t gem_v[8];
	struct gpe_ds_gem_port_table ds[8];
	struct gpe_us_gem_port_table us[8];
	uint8_t ds_v[8], us_v[8];
	struct gpe_ani_exception_cfg exc[8];
	uint8_t exc_v[8];
	struct gpe_pmapper_table pm[4];
	uint8_t pm_v[4];
	struct gpe_bridge_table br[2];
	uint8_t br_v[2];
	struct gpe_bridge_port bp[8];
	uint8_t bp_v[8];
	struct tf_keep tf[4];
	struct {
		int used;
		uint16_t tci;
		int end;
	} vlan[80];
	struct ev_keep ev[4];
	uint16_t fid[8];
	unsigned nfid;
	unsigned fid_exists;
	struct {
		int used;
		uint32_t en_in, idx_in, en_out, idx_out, incr;
		uint32_t valid, interworking, queue;
	} lan[8];
	unsigned ntcont;
	unsigned npath;
	struct gpe_flat_egress_path path[16];
	uint8_t path_v[16];
	struct gpe_tcont tc[32];
	uint8_t tc_v[32];
	unsigned bad;
	unsigned calls;
};

/* Example alloc-ids for the second pass. They are not the carrier's: the dump
 * does not carry them and the baseline stays at 0x00ff. 0x8000 and 0x8002 are the MEs. */
#define ALLOC_EX_0 "32768=1024"
#define ALLOC_EX_2 "32770=1026"

static struct fake g_hw;

static int reject(unsigned long cmd, const char *why)
{
	fprintf(stderr, "replay: ioctl 0x%lx rechazado (%s)\n", cmd, why);
	g_hw.bad++;
	return 1;
}

static int need(unsigned long cmd, size_t got, size_t want)
{
	if (got == want)
		return 0;
	fprintf(stderr, "replay: ioctl 0x%lx largo %zu, esperado %zu\n", cmd, got, want);
	g_hw.bad++;
	return 1;
}

static int gem_slot(uint32_t port, int *free_slot)
{
	unsigned i, hole = 8;

	for (i = 0; i < 8; i++) {
		if (g_hw.gem_v[i] && g_hw.gem[i].gem_port_id == port)
			return (int)i;
		if (hole == 8 && !g_hw.gem_v[i])
			hole = i;
	}
	if (free_slot)
		*free_slot = hole == 8 ? -1 : (int)hole;
	return -1;
}

static int fake_cmd(unsigned long cmd, void *data, size_t len)
{
	g_hw.calls++;
	if (cmd == FIO_GPE_GEM_PORT_ADD) {
		struct gpe_gem_port *p = data;
		int slot = -1, prev;

		if (need(cmd, len, sizeof *p))
			return 1;
		prev = gem_slot(p->gem_port_id, &slot);
		if (prev >= 0)
			g_hw.gem_v[prev] = 0;
		if (slot < 0 && prev < 0)
			return reject(cmd, "sin gpix");
		if (slot < 0)
			slot = prev;
		g_hw.gem[slot] = *p;
		g_hw.gem[slot].gem_port_index = (uint32_t)slot;
		g_hw.gem_v[slot] = 1;
		p->gem_port_index = (uint32_t)slot;
		return 0;
	}
	if (cmd == FIO_GPE_GEM_PORT_GET) {
		union gpe_gem_port_get_u *u = data;
		uint32_t id;
		int slot;

		if (need(cmd, len, sizeof *u))
			return 1;
		id = u->in.val;
		slot = gem_slot(id, NULL);
		memset(u, 0, sizeof *u);
		if (slot < 0)
			return reject(cmd, "gem ausente");
		u->out = g_hw.gem[slot];
		return 0;
	}
	if (cmd == FIO_GPE_GEM_PORT_SET || cmd == FIO_GPE_GEM_PORT_DELETE)
		return reject(cmd, "not expected in this provisioning");
	if (cmd == FIO_GPE_TABLE_ENTRY_GET) {
		union gpe_table_entry_u *u = data;
		uint32_t id, idx;
		struct gpe_table_entry out;

		if (need(cmd, len, sizeof *u))
			return 1;
		id = u->in.id;
		idx = u->in.index;
		memset(&out, 0, sizeof out);
		out.id = id;
		out.index = idx;
		if (id == ONU_GPE_DS_GEM_PORT_TABLE_ID && idx < 8)
			out.data.ds_gem_port = g_hw.ds[idx];
		else if (id == ONU_GPE_US_GEM_PORT_TABLE_ID && idx < 8)
			out.data.us_gem_port = g_hw.us[idx];
		else if (id == ONU_GPE_LAN_PORT_TABLE_ID && idx < 8) {
			/* The engine only reads the VLAN enables. There is no MAC to return. */
			out.data.lan_port.ext_vlan_enable_ingress = g_hw.lan[idx].en_in;
			out.data.lan_port.ext_vlan_index_ingress = g_hw.lan[idx].idx_in;
			out.data.lan_port.ext_vlan_enable_egress = g_hw.lan[idx].en_out;
			out.data.lan_port.ext_vlan_index_egress = g_hw.lan[idx].idx_out;
			out.data.lan_port.ext_vlan_incremental_enable = g_hw.lan[idx].incr;
			out.data.lan_port.valid = g_hw.lan[idx].valid;
			out.data.lan_port.interworking_index = g_hw.lan[idx].interworking;
			out.data.lan_port.base_queue_index = g_hw.lan[idx].queue;
		}
		memcpy(u, &out, sizeof out);
		return 0;
	}
	if (cmd == FIO_GPE_TABLE_ENTRY_SET) {
		struct gpe_table_entry *e = data;
		uint32_t id, idx;

		if (need(cmd, len, sizeof *e))
			return 1;
		id = e->id;
		idx = e->index;
		if (id == ONU_GPE_DS_GEM_PORT_TABLE_ID && idx < 8) {
			g_hw.ds[idx] = e->data.ds_gem_port;
			g_hw.ds_v[idx] = 1;
		} else if (id == ONU_GPE_US_GEM_PORT_TABLE_ID && idx < 8) {
			g_hw.us[idx] = e->data.us_gem_port;
			g_hw.us_v[idx] = 1;
		} else if (id == ONU_GPE_PMAPPER_TABLE_ID && idx < 4) {
			g_hw.pm[idx] = e->data.pmapper;
			g_hw.pm_v[idx] = 1;
		} else if (id == ONU_GPE_BRIDGE_TABLE_ID && idx < 2) {
			g_hw.br[idx] = e->data.bridge;
			g_hw.br_v[idx] = 1;
		} else if (id == ONU_GPE_LAN_PORT_TABLE_ID && idx < 8) {
			g_hw.lan[idx].used = 1;
			g_hw.lan[idx].en_in = e->data.lan_port.ext_vlan_enable_ingress;
			g_hw.lan[idx].idx_in = e->data.lan_port.ext_vlan_index_ingress;
			g_hw.lan[idx].en_out = e->data.lan_port.ext_vlan_enable_egress;
			g_hw.lan[idx].idx_out = e->data.lan_port.ext_vlan_index_egress;
			g_hw.lan[idx].incr = e->data.lan_port.ext_vlan_incremental_enable;
			g_hw.lan[idx].valid = e->data.lan_port.valid;
			g_hw.lan[idx].interworking = e->data.lan_port.interworking_index;
			g_hw.lan[idx].queue = e->data.lan_port.base_queue_index;
		} else {
			return reject(cmd, "tabla no seguida");
		}
		return 0;
	}
	if (cmd == FIO_GPE_TABLE_ENTRY_DELETE)
		return 0;
	if (cmd == FIO_GPE_BRIDGE_PORT_CFG_SET) {
		struct gpe_bridge_port *b = data;

		if (need(cmd, len, sizeof *b))
			return 1;
		if (b->index >= 8)
			return reject(cmd, "bp");
		g_hw.bp[b->index] = *b;
		g_hw.bp_v[b->index] = 1;
		return 0;
	}
	if (cmd == FIO_GPE_TAGGING_FILTER_SET) {
		struct gpe_tagging *t = data;
		unsigned k, slot;

		if (need(cmd, len, sizeof *t))
			return 1;
		if (t->index >= 4 || t->num_valid_vlans > 12)
			return reject(cmd, "filtro");
		if (t->tagging_filter_tbl.vlan_table_index + t->num_valid_vlans >= 80)
			return reject(cmd, "vlan");
		for (slot = 0; slot < 4 && g_hw.tf[slot].used && g_hw.tf[slot].index != t->index; slot++)
			;
		if (slot >= 4)
			return reject(cmd, "filtro");
		g_hw.tf[slot].used = 1;
		g_hw.tf[slot].index = t->index;
		g_hw.tf[slot].pass = t->tagging_filter_tbl.pass_on_match_enable;
		g_hw.tf[slot].mask = t->tagging_filter_tbl.tci_mask;
		g_hw.tf[slot].vlan_index = t->tagging_filter_tbl.vlan_table_index;
		g_hw.tf[slot].n = t->num_valid_vlans;
		g_hw.tf[slot].undrop = t->tagging_filter_tbl.untagged_drop_enable;
		for (k = 0; k < t->num_valid_vlans; k++) {
			uint32_t at = t->tagging_filter_tbl.vlan_table_index + k;

			g_hw.tf[slot].tci[k] = (uint16_t)t->vlan_tbl[k].tci;
			g_hw.vlan[at].used = 1;
			g_hw.vlan[at].tci = (uint16_t)t->vlan_tbl[k].tci;
			g_hw.vlan[at].end = k + 1 == t->num_valid_vlans;
		}
		return 0;
	}
	if (cmd == FIO_GPE_EXT_VLAN_SET) {
		struct gpe_ext_vlan *e = data;
		unsigned k, slot;

		if (need(cmd, len, sizeof *e))
			return 1;
		if (e->num_valid_rules > 8)
			return reject(cmd, "demasiadas reglas");
		for (slot = 0; slot < 4 && g_hw.ev[slot].used && g_hw.ev[slot].index != e->index; slot++)
			;
		if (slot >= 4)
			return reject(cmd, "ext vlan");
		g_hw.ev[slot].used = 1;
		g_hw.ev[slot].index = e->index;
		g_hw.ev[slot].base = e->extended_vlan_tbl.vlan_rule_table_pointer;
		g_hw.ev[slot].n = e->num_valid_rules;
		g_hw.ev[slot].tpid_in = e->extended_vlan_tbl.input_tpid;
		g_hw.ev[slot].tpid_out = e->extended_vlan_tbl.output_tpid;
		for (k = 0; k < e->num_valid_rules; k++) {
			g_hw.ev[slot].r[k] = e->vlan_rule_tbl[k];
			g_hw.ev[slot].t[k] = e->vlan_treatment_tbl[k];
		}
		return 0;
	}
	if (cmd == FIO_GPE_VLAN_FID_ADD) {
		union gpe_vlan_fid_u *u = data;
		unsigned i;

		if (need(cmd, len, sizeof *u))
			return 1;
		for (i = 0; i < g_hw.nfid; i++)
			if (g_hw.fid[i] == (u->in.vlan_1 & 0x0fff)) {
				g_hw.fid_exists++;
				return GPE_STATUS_EXISTS;
			}
		if (g_hw.nfid >= 8)
			return reject(cmd, "fid");
		g_hw.fid[g_hw.nfid++] = (uint16_t)(u->in.vlan_1 & 0x0fff);
		return 0;
	}
	if (cmd == FIO_GPE_VLAN_FID_DELETE)
		return 0;
	if (cmd == FIO_GPE_ANI_EXCEPTION_CFG_SET) {
		struct gpe_ani_exception_cfg *x = data;

		if (need(cmd, len, sizeof *x))
			return 1;
		if (x->gem_port_index >= 8)
			return reject(cmd, "exc");
		g_hw.exc[x->gem_port_index] = *x;
		g_hw.exc_v[x->gem_port_index] = 1;
		return 0;
	}
	if (cmd == FIO_GPE_FLAT_EGRESS_PATH_CREATE) {
		struct gpe_flat_egress_path *p = data;

		if (need(cmd, len, sizeof *p))
			return 1;
		if (p->num_ports != 1 || p->base_epn >= 16)
			return reject(cmd, "camino");
		if (!g_hw.path_v[p->base_epn])
			g_hw.npath++;
		g_hw.path[p->base_epn] = *p;
		g_hw.path_v[p->base_epn] = 1;
		return 0;
	}
	if (cmd == FIO_GPE_TCONT_GET) {
		union gpe_tcont_get_u *u = data;
		uint32_t idx;

		if (need(cmd, len, sizeof *u))
			return 1;
		idx = u->in.tcont_idx;
		if (idx >= 32)
			return reject(cmd, "tcont get");
		memset(&u->out, 0, sizeof u->out);
		u->out.tcont_idx = idx;
		if (g_hw.tc_v[idx])
			u->out = g_hw.tc[idx];
		else {
			u->out.alloc_id = 0xFF;
			u->out.reg_egress_port = 127;
			u->out.pre_egress_port = 127;
		}
		return 0;
	}
	if (cmd == FIO_GPE_TCONT_SET) {
		struct gpe_tcont *t = data;

		if (need(cmd, len, sizeof *t))
			return 1;
		if (t->tcont_idx >= 16)
			return reject(cmd, "tcont");
		if (!g_hw.tc_v[t->tcont_idx])
			g_hw.ntcont++;
		g_hw.tc[t->tcont_idx] = *t;
		g_hw.tc_v[t->tcont_idx] = 1;
		return 0;
	}
	if (cmd == FIO_GPE_TCONT_DELETE) {
		struct tcont_index *t = data;

		if (need(cmd, len, sizeof *t))
			return 1;
		if (t->tcont_idx >= 32)
			return reject(cmd, "tcont delete");
		if (g_hw.tc_v[t->tcont_idx])
			g_hw.ntcont--;
		memset(&g_hw.tc[t->tcont_idx], 0, sizeof g_hw.tc[0]);
		g_hw.tc_v[t->tcont_idx] = 0;
		return 0;
	}
	return reject(cmd, "desconocido");
}

int __wrap_ioctl(int fd, unsigned long request, ...)
{
	va_list ap;
	struct fio_exchange *ex;
	int err;

	va_start(ap, request);
	ex = va_arg(ap, struct fio_exchange *);
	va_end(ap);
	if (!g_arm)
		return __real_ioctl(fd, request, ex);
	if (!ex || !ex->p_data) {
		g_hw.bad++;
		return -1;
	}
	err = fake_cmd(request, ex->p_data, ex->length);
	ex->error = err;
	return 0;
}

/* ---------------- tramas ---------------- */

static uint16_t rd16(const uint8_t *p)
{
	return (uint16_t)((p[0] << 8) | p[1]);
}

static int mac_colon(const char *s)
{
	const char *p = s;

	while (*p) {
		int g = 0;

		while (isxdigit((unsigned char)p[0]) && isxdigit((unsigned char)p[1]) && p[2] == ':') {
			g++;
			p += 3;
			if (g == 5 && isxdigit((unsigned char)p[0]) && isxdigit((unsigned char)p[1]))
				return 1;
		}
		p++;
	}
	return 0;
}

static int sensitive_text(const char *s)
{
	return s && (strstr(s, "mac_address") || mac_colon(s));
}

static int tool_path(char *out, size_t n, const char *argv0)
{
	const char *sl = strrchr(argv0 ? argv0 : "", '/');
	char buf[512];

	if (sl) {
		snprintf(buf, sizeof buf, "%.*s/../tools/mib2omci.py", (int)(sl - argv0), argv0);
		if (access(buf, R_OK) == 0) {
			snprintf(out, n, "%s", buf);
			return 0;
		}
	}
	if (access("tools/mib2omci.py", R_OK) == 0) {
		snprintf(out, n, "tools/mib2omci.py");
		return 0;
	}
	return -1;
}

static int ini_path(char *out, size_t n, const char *argv0)
{
	const char *sl = strrchr(argv0 ? argv0 : "", '/');
	char buf[512];

	if (access("testdata/custom.ini", R_OK) == 0) {
		snprintf(out, n, "testdata/custom.ini");
		return 0;
	}
	if (sl) {
		snprintf(buf, sizeof buf, "%.*s/../testdata/custom.ini", (int)(sl - argv0), argv0);
		if (access(buf, R_OK) == 0) {
			snprintf(out, n, "%s", buf);
			return 0;
		}
	}
	return -1;
}

static int run_py(const char *tool, const char *mib, const char *frames,
		  const char *alloc_a, const char *alloc_b, char *err, size_t errn)
{
	int sp[2], st;
	pid_t pid;
	char buf[4096];
	size_t got = 0;

	if (pipe(sp) != 0)
		return -1;
	pid = fork();
	if (pid < 0)
		return -1;
	if (pid == 0) {
		dup2(sp[1], 2);
		close(sp[0]);
		close(sp[1]);
		if (alloc_a && alloc_b)
			execlp("python3", "python3", tool, "--mib", mib, "-o", frames,
			       "--alloc", alloc_a, "--alloc", alloc_b, (char *)NULL);
		else
			execlp("python3", "python3", tool, "--mib", mib, "-o", frames, (char *)NULL);
		_exit(127);
	}
	close(sp[1]);
	while (got + 1 < sizeof buf) {
		ssize_t n = read(sp[0], buf + got, sizeof buf - 1 - got);

		if (n <= 0)
			break;
		got += (size_t)n;
	}
	close(sp[0]);
	buf[got] = 0;
	if (waitpid(pid, &st, 0) < 0)
		return -1;
	if (!WIFEXITED(st))
		return -1;
	if (WEXITSTATUS(st) == 2)
		return 2;
	if (sensitive_text(buf)) {
		snprintf(err, errn, "the converter wrote equipment data; not shown");
		return -1;
	}
	if (got)
		fputs(buf, stderr);
	if (WEXITSTATUS(st) != 0) {
		snprintf(err, errn, "mib2omci exited %d", WEXITSTATUS(st));
		return -1;
	}
	return 0;
}

static int load_file(const char *path, uint8_t **out, size_t *n)
{
	FILE *f = fopen(path, "rb");
	long sz;

	if (!f)
		return -1;
	if (fseek(f, 0, SEEK_END) != 0 || (sz = ftell(f)) < 0 || fseek(f, 0, SEEK_SET) != 0) {
		fclose(f);
		return -1;
	}
	*out = malloc((size_t)sz ? (size_t)sz : 1);
	if (!*out) {
		fclose(f);
		return -1;
	}
	if (sz && fread(*out, 1, (size_t)sz, f) != (size_t)sz) {
		free(*out);
		fclose(f);
		return -1;
	}
	fclose(f);
	*n = (size_t)sz;
	return 0;
}

static int sibling_bin(char *out, size_t n, const char *argv0)
{
	const char *sl = strrchr(argv0 ? argv0 : "", '/');

	if (sl) {
		snprintf(out, n, "%.*s/omcid-libre", (int)(sl - argv0), argv0);
		if (access(out, X_OK) == 0)
			return 0;
	}
	if (access("build/omcid-libre", X_OK) == 0) {
		snprintf(out, n, "build/omcid-libre");
		return 0;
	}
	return -1;
}

static int exec_quiet(const char *bin, char *const av[], int *status)
{
	pid_t pid;
	int st, fd;

	pid = fork();
	if (pid < 0)
		return -1;
	if (pid == 0) {
		fd = open("/dev/null", O_WRONLY);
		if (fd >= 0) {
			dup2(fd, 1);
			dup2(fd, 2);
			if (fd > 2)
				close(fd);
		}
		execv(bin, av);
		_exit(127);
	}
	if (waitpid(pid, &st, 0) < 0 || !WIFEXITED(st))
		return -1;
	*status = WEXITSTATUS(st);
	return 0;
}

static int frame_rcs(const char *path, int *n, int *bad)
{
	uint8_t *buf = NULL;
	size_t len = 0, i;

	*n = 0;
	*bad = 0;
	if (load_file(path, &buf, &len) != 0 || len == 0 || len % 48)
		return -1;
	*n = (int)(len / 48);
	for (i = 0; i < len; i += 48)
		if (buf[i + 8] != 0)
			(*bad)++;
	free(buf);
	return 0;
}

/* The binary, not a test shortcut. Without --gpe-apply the responses are success
 * and there is no ioctl. With --gpe-apply the process exits 0, but with no device the
 * ioctl fails and some OMCI response stops being success: that proves the
 * flag hooked the GPE. */
static void check_cli_gpe(const char *frames, const char *ini, const char *dir)
{
	char off[160], on[160];
	char *av_off[6], *av_on[12];
	int st = 0, n = 0, bad = 0;

	snprintf(off, sizeof off, "%s/resp-off", dir);
	snprintf(on, sizeof on, "%s/resp-on", dir);
	if (!g_bin[0]) {
		row("cli --frames", "binario", "ausente", "bug", 1);
		return;
	}
	av_off[0] = g_bin;
	av_off[1] = "--frames";
	av_off[2] = (char *)frames;
	av_off[3] = off;
	av_off[4] = (char *)ini;
	av_off[5] = NULL;
	if (exec_quiet(g_bin, av_off, &st) != 0 || st != 0 || frame_rcs(off, &n, &bad) != 0 || n == 0 ||
	    bad)
		row("cli --frames", "respuestas ok y sin GPE", "no", "bug", 1);
	av_on[0] = g_bin;
	av_on[1] = "--frames";
	av_on[2] = (char *)frames;
	av_on[3] = on;
	av_on[4] = "--gpe-apply";
	av_on[5] = "--gpe-max-writes";
	av_on[6] = "256";
	av_on[7] = "--gpe-window";
	av_on[8] = "60";
	av_on[9] = (char *)ini;
	av_on[10] = NULL;
	st = n = bad = 0;
	if (exec_quiet(g_bin, av_on, &st) != 0 || st != 0 || frame_rcs(on, &n, &bad) != 0 || n == 0 ||
	    bad == 0)
		row("cli --frames --gpe-apply", "sale 0 y el GPE intenta ioctl", "no", "bug", 1);
	unlink(off);
	unlink(on);
}

static const uint8_t c11_sz[15] = { 1, 1, 1, 1, 1, 1, 1, 2, 1, 2, 1, 1, 1, 1, 1 };

static void check_iphost(const uint8_t *req, size_t nreq);

static void check_frames(const uint8_t *req, size_t nreq, int with_alloc)
{
	size_t i, n = nreq / 48;
	int seen[16];
	unsigned pos[16];
	static const uint16_t order[] = { 45, 268, 266, 130, 84, 47, 171, 11 };
	char seq[512];
	size_t used = 0;
	int have11 = 0;
	int n262 = 0, saw8000 = 0, saw8002 = 0;
	unsigned pos262 = 0;

	memset(seen, 0, sizeof seen);
	seq[0] = 0;
	if (n == 0 || nreq % 48) {
		row("tramas", "multiplo de 48", "no", "bug", 1);
		return;
	}
	for (i = 0; i < n; i++) {
		const uint8_t *f = req + i * 48;
		uint16_t cls = rd16(f + 4), inst = rd16(f + 6);
		unsigned mt = f[2] & 0x1f;
		size_t k;

		/* The baseline length is a u32 at offset 40 (0x00000028), not a u16. */
		if (f[3] != OMCI_DEVICE_BASELINE || (f[2] & OMCI_AR) == 0 ||
		    omci_be32(f + 40) != OMCI_BASELINE_LENGTH)
			row("trama", "baseline AR", "mal formada", "bug", 1);
		if (cls == 262) {
			if (n262 == 0)
				pos262 = (unsigned)i;
			n262++;
			if (inst == 0x8000)
				saw8000 = 1;
			if (inst == 0x8002)
				saw8002 = 1;
			if (mt != OMCI_MT_SET)
				row("tcont.mt", "set", "otro", "bug", 1);
		}
		if (i == 0 && (mt != 15 || cls != 2 || inst != 0))
			row("primera trama", "MIB reset 2/0", "otra", "bug", 1);
		used += (size_t)snprintf(seq + used, sizeof seq - used, "%s%u", i ? " " : "", cls);
		if (used >= sizeof seq)
			used = sizeof seq - 1;
		for (k = 0; k < 8; k++)
			if (!seen[k] && cls == order[k]) {
				seen[k] = 1;
				pos[k] = (unsigned)i;
			}
		if (cls == 11 && mt == 8) {
			uint16_t mask = rd16(f + 8);
			unsigned off = 2;
			unsigned a;

			have11 = 1;
			for (a = 0; a < 15; a++) {
				unsigned val = 0, b;

				if ((mask & (uint16_t)(1u << (15 - a))) == 0)
					continue;
				if (off + c11_sz[a] > 32) {
					row("set PPTP", "cabe", "no", "bug", 1);
					break;
				}
				for (b = 0; b < c11_sz[a]; b++)
					val = (val << 8) | f[8 + off + b];
				if (a == 7)
					eq_u("pptp.max_frame", 0x0660, val);
				if (a == 10)
					eq_u("pptp.modo", 2, val);
				off += c11_sz[a];
			}
			if ((mask & (uint16_t)(1u << (15 - 10))) == 0)
				row("pptp.attr10", "in the Set", "absent", "bug", 1);
		}
	}
	printf("orden: %s\n", seq);
	for (i = 1; i < 8; i++)
		if (!seen[i] || !seen[i - 1] || pos[i] < pos[i - 1])
			row("orden OLT", "45 268 266 130 84 47 171 11", "roto", "bug", 1);
	if (!have11)
		row("set PPTP", "presente", "ausente", "bug", 1);
	if (with_alloc) {
		if (n262 != 2 || !saw8000 || !saw8002 || !seen[0] || pos262 >= pos[0])
			row("tcont.tramas", "dos Set 262 antes del bridge", "no", "bug", 1);
	} else if (n262) {
		row("tcont.tramas", "ausentes", "presentes", "bug", 1);
	}
	(void)have11;
	check_iphost(req, nreq);
}

/* ME 134 of the dump is emitted as a Set of what the codec accepts to write.
 * In that dump the writable ones are zero. The MAC (attribute 1) is read-only
 * in the codec: it never goes into the frame and is not compared by value. */
static void check_iphost(const uint8_t *req, size_t nreq)
{
	static const unsigned want[] = { 0, 2, 3, 4, 5, 6, 7 };
	static const uint8_t sz[16] = { 1, 6, 25, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 25, 25, 2 };
	uint8_t body[16][32];
	uint8_t blen[16];
	uint16_t union_mask = 0;
	int nset = 0, saw = 0;
	unsigned pos134 = 0, pos11 = 0;
	size_t i;

	memset(blen, 0, sizeof blen);
	for (i = 0; i < nreq / 48; i++) {
		const uint8_t *f = req + i * 48;
		uint16_t cls = rd16(f + 4), inst = rd16(f + 6);
		uint16_t mask;
		unsigned off, a;

		if (cls == 11)
			pos11 = (unsigned)i;
		if (cls != 134 || (f[2] & 0x1f) != OMCI_MT_SET)
			continue;
		if (!saw) {
			saw = 1;
			pos134 = (unsigned)i;
		}
		if (inst != 0)
			row("clase 134.inst", "0", "otra", "bug", 1);
		nset++;
		mask = rd16(f + 8);
		union_mask = (uint16_t)(union_mask | mask);
		off = 2;
		for (a = 0; a < 16; a++) {
			if ((mask & (uint16_t)(1u << (15 - a))) == 0)
				continue;
			if (off + sz[a] > 32) {
				row("set 134", "cabe", "no", "bug", 1);
				break;
			}
			if (blen[a] == 0) {
				memcpy(body[a], f + 8 + off, sz[a]);
				blen[a] = sz[a];
			}
			off += sz[a];
		}
	}
	if (!nset || !saw || pos134 < pos11)
		row("clase 134", "set despues del PPTP", "no", "bug", 1);
	if (union_mask & (uint16_t)(1u << (15 - 1)))
		row("clase 134.mac", "fuera del set", "presente", "bug", 1);
	for (i = 8; i < 16; i++) {
		if (union_mask & (uint16_t)(1u << (15 - (unsigned)i)))
			row("clase 134.solo_lectura", "fuera del set", "presente", "bug", 1);
	}
	for (i = 0; i < sizeof want / sizeof want[0]; i++) {
		unsigned a = want[i], b;
		int z = 1;
		char name[32];

		if (!blen[a]) {
			snprintf(name, sizeof name, "clase 134.attr%u", a);
			row(name, "in the set", "absent", "bug", 1);
			continue;
		}
		for (b = 0; b < blen[a]; b++)
			if (body[a][b])
				z = 0;
		snprintf(name, sizeof name, "clase 134.attr%u", a);
		eq_u(name, 1, (unsigned)z);
	}
}

static int serve_frames(const char *ini, const char *in_path, const char *out_path, char *err, size_t errn)
{
	char *av[12];
	unsigned before;
	int rc;

	/* Same omcid_main as the binary, with the ioctl wrapped. */
	av[0] = "omcid-libre";
	av[1] = "--frames";
	av[2] = (char *)in_path;
	av[3] = (char *)out_path;
	av[4] = "--gpe-apply";
	av[5] = "--gpe-max-writes";
	av[6] = "256";
	av[7] = "--gpe-window";
	av[8] = "60";
	av[9] = g_voice ? "--voice-bp" : (char *)ini;
	av[10] = g_voice ? (char *)ini : NULL;
	av[11] = NULL;
	before = g_hw.calls;
	g_arm = 1;
	rc = omcid_main(g_voice ? 11 : 10, av);
	g_arm = 0;
	printf("gpe ioctl_envueltos=%u rechazados=%u\n", g_hw.calls - before, g_hw.bad);
	if (g_hw.calls == before)
		row("gpe-apply", "ioctl", "ninguno", "bug", 1);
	if (rc != 0)
		snprintf(err, errn, "omcid_main --frames --gpe-apply exited %d", rc);
	return rc == 0 ? 0 : -1;
}

static void check_responses(const uint8_t *req, size_t nreq, const uint8_t *resp, size_t nresp)
{
	size_t i, n = nreq / 48;

	if (nresp != nreq) {
		char a[32], b[32];

		snprintf(a, sizeof a, "%zu", n);
		snprintf(b, sizeof b, "%zu", nresp / 48);
		row("respuestas", a, b, "bug", 1);
		return;
	}
	for (i = 0; i < n; i++) {
		const uint8_t *q = req + i * 48;
		const uint8_t *r = resp + i * 48;

		if (rd16(r) != rd16(q) || rd16(r + 4) != rd16(q + 4) || rd16(r + 6) != rd16(q + 6) ||
		    r[8] != 0) {
			fprintf(stderr,
				"FALLA respuesta tci=%u clase=%u inst=%u mt=%u rc=%u mascara=%u\n",
				rd16(q), rd16(q + 4), rd16(q + 6), q[2] & 0x1f, r[8], rd16(r + 9));
			g_fail++;
		}
	}
}

/* ---------------- stock capture ---------------- */

struct lines {
	char **v;
	size_t n;
};

static void lines_free(struct lines *t)
{
	size_t i;

	if (!t)
		return;
	for (i = 0; i < t->n; i++)
		free(t->v[i]);
	free(t->v);
	t->v = NULL;
	t->n = 0;
}

static int lines_load(const char *path, struct lines *t)
{
	FILE *f = fopen(path, "r");
	char *line = NULL;
	size_t cap = 0;

	memset(t, 0, sizeof *t);
	if (!f)
		return -1;
	while (getline(&line, &cap, f) >= 0) {
		char *keep;

		if (sensitive_text(line)) {
			free(line);
			line = NULL;
			cap = 0;
			continue;
		}
		keep = line;
		line = NULL;
		cap = 0;
		t->v = realloc(t->v, (t->n + 1) * sizeof *t->v);
		if (!t->v) {
			free(keep);
			fclose(f);
			return -1;
		}
		t->v[t->n++] = keep;
	}
	free(line);
	fclose(f);
	return 0;
}

static void split_semi(const char *in, char out[][48], int max, int *n)
{
	int k = 0;
	const char *p = in;

	*n = 0;
	while (k < max) {
		const char *sc = strchr(p, ';');
		size_t len = sc ? (size_t)(sc - p) : strlen(p);

		while (len && (p[0] == ' ' || p[0] == '\t')) {
			p++;
			len--;
		}
		while (len && (p[len - 1] == ' ' || p[len - 1] == '\t' || p[len - 1] == '\r' ||
			       p[len - 1] == '\n'))
			len--;
		if (len >= sizeof out[0])
			len = sizeof out[0] - 1;
		memcpy(out[k], p, len);
		out[k][len] = 0;
		k++;
		if (!sc)
			break;
		p = sc + 1;
	}
	*n = k;
}

static int col_by(char names[][48], int n, const char *want)
{
	int i;

	for (i = 0; i < n; i++)
		if (strcmp(names[i], want) == 0)
			return i;
	return -1;
}

static int cell_u(char cells[][48], int n, int col, unsigned *out)
{
	char *end;

	if (col < 0 || col >= n)
		return 0;
	if (cells[col][0] == 0) {
		*out = 0;
		return 1;
	}
	*out = (unsigned)strtoul(cells[col], &end, 0);
	return end != cells[col];
}

static int find_prefix(const struct lines *t, const char *pfx, size_t from)
{
	size_t i, n = strlen(pfx);

	for (i = from; i < t->n; i++)
		if (strncmp(t->v[i], pfx, n) == 0)
			return (int)i;
	return -1;
}

static int kv_long(const char *line, const char *key, long *out)
{
	size_t klen = strlen(key);
	const char *p = line;

	while ((p = strstr(p, key)) != NULL) {
		if ((p == line || p[-1] == ' ' || p[-1] == '\t') && p[klen] == '=') {
			*out = strtol(p + klen + 1, NULL, 0);
			return 1;
		}
		p += klen;
	}
	return 0;
}

struct fac_bp {
	int have;
	long valid, tp, ptr, learn, limit, tfi, tfe, tfie, tfee;
	long br, color, umc, uuc, local, und_in, und_eg, umc6, assoc;
};

struct fac {
	int have_gpe, have_fwd;
	struct fac_bp bp[6];
	unsigned ds_bp[4], ds_valid[4], ds_iw[4], ds_mc[4], ds_qsel[4], ds_qoff[4], ds_color[4], ds_exc[4];
	int ds_n;
	unsigned proc_bp[4], proc_color[4], proc_iw[4], proc_mc[4], proc_qsel[4], proc_qoff[4], proc_exc[4];
	int proc_n;
	unsigned us_q[2], us_mark[2], us_exc[2];
	int us_n;
	unsigned gem_id[4], gem_idx[4], gem_dir[4], gem_mc[4], gem_en[4], gem_enc[4];
	int gem_n;
	unsigned br_slot[16], br_flood;
	int br_have;
	unsigned fid_vid[4], fid_idx[4];
	int fid_n;
	unsigned vlan_idx[4], vlan_vid[4], vlan_end[4];
	int vlan_n;
	unsigned tag_idx[4], tag_pass[4], tag_mask[4], tag_base[4];
	int tag_n;
	unsigned rule_idx[16];
	int rule_n;
	unsigned lan_in, lan_idx_in, lan_out, lan_idx_out, lan_incr;
	int lan_have;
};

static void parse_gpe(const struct lines *t, struct fac *f)
{
	size_t i;
	int sect = 0;

	for (i = 0; i < t->n; i++) {
		const char *s = t->v[i];

		if (strncmp(s, "###", 3) == 0) {
			if (strstr(s, "DS GEM"))
				sect = 1;
			else if (strstr(s, "BP cfg"))
				sect = 2;
			else if (strstr(s, "gem cfg"))
				sect = 3;
			else
				sect = 0;
			continue;
		}
		if (sect == 1 && strstr(s, "data=")) {
			unsigned w3, w2, w1, w0;

			{
				const char *p = strstr(s, "data=");
				if (sscanf(p, "data=%x %x %x %x", &w3, &w2, &w1, &w0) == 4 && f->ds_n < 4) {
					f->ds_valid[f->ds_n] = (w3 >> 31) & 1;
					f->ds_qsel[f->ds_n] = (w3 >> 21) & 1;
					f->ds_mc[f->ds_n] = (w3 >> 20) & 1;
					f->ds_qoff[f->ds_n] = (w3 >> 3) & 7;
					f->ds_iw[f->ds_n] = w3 & 7;
					f->ds_color[f->ds_n] = (w2 >> 26) & 7;
					f->ds_exc[f->ds_n] = (w2 >> 21) & 7;
					f->ds_bp[f->ds_n] = w0 & 0x7f;
					f->ds_n++;
				}
			}
		} else if (sect == 2 && strstr(s, "tp_type=")) {
			struct fac_bp *b;
			long idx = -1;

			if (!kv_long(s, "index", &idx) || idx < 0 || idx >= 6)
				continue;
			b = &f->bp[idx];
			b->have = 1;
			kv_long(s, "valid", &b->valid);
			kv_long(s, "tp_type", &b->tp);
			kv_long(s, "tp_pointer", &b->ptr);
			kv_long(s, "learning_enable", &b->learn);
			kv_long(s, "learning_limit", &b->limit);
			kv_long(s, "tagging_filter_ingress", &b->tfi);
			kv_long(s, "tagging_filter_egress", &b->tfe);
			kv_long(s, "tagging_filter_ingress_enable", &b->tfie);
			kv_long(s, "tagging_filter_egress_enable", &b->tfee);
			kv_long(s, "bridge_index", &b->br);
			kv_long(s, "ingress_color_marking", &b->color);
			kv_long(s, "umc_flood_disable", &b->umc);
			kv_long(s, "uuc_flood_disable", &b->uuc);
			kv_long(s, "local_switching_enable", &b->local);
			kv_long(s, "ingress_untagged_drop", &b->und_in);
			kv_long(s, "egress_untagged_drop", &b->und_eg);
			kv_long(s, "umc_flood_disable_ipv6", &b->umc6);
			kv_long(s, "association_count", &b->assoc);
		} else if (sect == 3 && strstr(s, "gem_port_id=")) {
			long id, idx, dir, mc, en, enc;

			if (f->gem_n >= 4)
				continue;
			if (!kv_long(s, "gem_port_id", &id) || !kv_long(s, "gem_port_index", &idx))
				continue;
			kv_long(s, "data_direction", &dir);
			kv_long(s, "gem_port_is_mc", &mc);
			kv_long(s, "gem_port_enable", &en);
			kv_long(s, "encryption_enable", &enc);
			f->gem_id[f->gem_n] = (unsigned)id;
			f->gem_idx[f->gem_n] = (unsigned)idx;
			f->gem_dir[f->gem_n] = (unsigned)dir;
			f->gem_mc[f->gem_n] = (unsigned)mc;
			f->gem_en[f->gem_n] = (unsigned)en;
			f->gem_enc[f->gem_n] = (unsigned)enc;
			f->gem_n++;
		}
	}
}

/* getline leaves the \\n: a blank line does not have [0]==0. */
static int row_stop(const char *s)
{
	if (!s)
		return 1;
	while (*s == ' ' || *s == '\t' || *s == '\r' || *s == '\n')
		s++;
	return *s == 0 || *s == '#';
}

static int header_row(const struct lines *t, const char *pfx, char names[][48], int *nn, int *at)
{
	int i = find_prefix(t, pfx, 0);

	if (i < 0)
		return -1;
	split_semi(t->v[i], names, 32, nn);
	*at = i;
	return 0;
}

static void parse_fwd(const struct lines *t, struct fac *f)
{
	char names[32][48], cells[32][48];
	int nn = 0, at = 0, cn, i, c;

	if (header_row(t, "no;flooding_bridge_port_enable", names, &nn, &at) == 0 &&
	    at + 1 < (int)t->n) {
		unsigned flood = 0;

		split_semi(t->v[at + 1], cells, 32, &cn);
		c = col_by(names, nn, "flooding_bridge_port_enable");
		if (cell_u(cells, cn, c, &flood)) {
			f->br_flood = flood;
			f->br_have = 1;
			for (i = 0; i < 16; i++) {
				char key[8];
				unsigned v = 127;

				snprintf(key, sizeof key, "bp%d", i);
				c = col_by(names, nn, key);
				if (!cell_u(cells, cn, c, &v))
					f->br_have = 0;
				f->br_slot[i] = v;
			}
		}
	}
	if (header_row(t, "no;bridge port index0", names, &nn, &at) == 0) {
		for (i = 1; i <= 3 && at + i < (int)t->n && f->proc_n < 3; i++) {
			unsigned bp, color, iw, mc, qsel, qoff, exc;

			split_semi(t->v[at + i], cells, 32, &cn);
			if (!cell_u(cells, cn, 0, &bp))
				break;
			cell_u(cells, cn, col_by(names, nn, "bridge port index0"), &bp);
			cell_u(cells, cn, col_by(names, nn, "ingress color marking"), &color);
			cell_u(cells, cn, col_by(names, nn, "interworking option"), &iw);
			cell_u(cells, cn, col_by(names, nn, "gem port type"), &mc);
			cell_u(cells, cn, col_by(names, nn, "queue selection mode"), &qsel);
			cell_u(cells, cn, col_by(names, nn, "egress queue offset"), &qoff);
			cell_u(cells, cn, col_by(names, nn, "exception_profile"), &exc);
			f->proc_bp[f->proc_n] = bp;
			f->proc_color[f->proc_n] = color;
			f->proc_iw[f->proc_n] = iw;
			f->proc_mc[f->proc_n] = mc;
			f->proc_qsel[f->proc_n] = qsel;
			f->proc_qoff[f->proc_n] = qoff;
			f->proc_exc[f->proc_n] = exc;
			f->proc_n++;
			(void)bp;
		}
	}
	if (header_row(t, "no;dscp_table_pointer", names, &nn, &at) == 0) {
		for (i = 1; i <= 2 && at + i < (int)t->n && f->us_n < 2; i++) {
			split_semi(t->v[at + i], cells, 32, &cn);
			cell_u(cells, cn, col_by(names, nn, "queue marking mode"), &f->us_mark[f->us_n]);
			cell_u(cells, cn, col_by(names, nn, "egress queue index"), &f->us_q[f->us_n]);
			cell_u(cells, cn, col_by(names, nn, "exception_profile"), &f->us_exc[f->us_n]);
			f->us_n++;
		}
	}
	if (header_row(t, "no;vid_outer", names, &nn, &at) == 0) {
		for (i = 1; at + i < (int)t->n && f->fid_n < 4; i++) {
			unsigned no, vid;

			if (row_stop(t->v[at + i]))
				break;
			split_semi(t->v[at + i], cells, 32, &cn);
			if (!cell_u(cells, cn, 0, &no))
				break;
			if (!cell_u(cells, cn, col_by(names, nn, "vid_outer"), &vid) || vid == 0)
				continue;
			f->fid_idx[f->fid_n] = no;
			f->fid_vid[f->fid_n] = vid;
			f->fid_n++;
		}
	}
	if (header_row(t, "no;pcp;dei;vid", names, &nn, &at) == 0) {
		for (i = 1; at + i < (int)t->n && f->vlan_n < 4; i++) {
			unsigned no, vid, end;

			if (row_stop(t->v[at + i]))
				break;
			split_semi(t->v[at + i], cells, 32, &cn);
			if (!cell_u(cells, cn, 0, &no))
				break;
			cell_u(cells, cn, col_by(names, nn, "vid"), &vid);
			cell_u(cells, cn, col_by(names, nn, "end"), &end);
			if (vid == 0)
				continue;
			f->vlan_idx[f->vlan_n] = no;
			f->vlan_vid[f->vlan_n] = vid;
			f->vlan_end[f->vlan_n] = end;
			f->vlan_n++;
		}
	}
	if (header_row(t, "no;pass_on_match_enable", names, &nn, &at) == 0) {
		for (i = 1; at + i < (int)t->n && f->tag_n < 4; i++) {
			if (row_stop(t->v[at + i]))
				break;
			split_semi(t->v[at + i], cells, 32, &cn);
			if (!cell_u(cells, cn, 0, &f->tag_idx[f->tag_n]))
				break;
			cell_u(cells, cn, col_by(names, nn, "pass_on_match_enable"), &f->tag_pass[f->tag_n]);
			cell_u(cells, cn, col_by(names, nn, "tci_mask"), &f->tag_mask[f->tag_n]);
			cell_u(cells, cn, col_by(names, nn, "vlan_table_index"), &f->tag_base[f->tag_n]);
			f->tag_n++;
		}
	}
	if (header_row(t, "no;end;def", names, &nn, &at) == 0) {
		for (i = 1; at + i < (int)t->n && f->rule_n < 16; i++) {
			unsigned no;

			if (row_stop(t->v[at + i]))
				break;
			split_semi(t->v[at + i], cells, 32, &cn);
			if (!cell_u(cells, cn, 0, &no))
				break;
			f->rule_idx[f->rule_n++] = no;
		}
	}
	if (header_row(t, "no;ext_vlan_enable_ingress", names, &nn, &at) == 0) {
		for (i = 1; at + i < (int)t->n; i++) {
			unsigned no = 99;

			if (row_stop(t->v[at + i]))
				break;
			split_semi(t->v[at + i], cells, 32, &cn);
			if (!cell_u(cells, cn, 0, &no))
				break;
			if (no != 0)
				continue;
			cell_u(cells, cn, col_by(names, nn, "ext_vlan_enable_ingress"), &f->lan_in);
			cell_u(cells, cn, col_by(names, nn, "ext_vlan_index_ingress"), &f->lan_idx_in);
			cell_u(cells, cn, col_by(names, nn, "ext_vlan_enable_egress"), &f->lan_out);
			cell_u(cells, cn, col_by(names, nn, "ext_vlan_index_egress"), &f->lan_idx_out);
			cell_u(cells, cn, col_by(names, nn, "ext_vlan_incremental_enable"), &f->lan_incr);
			f->lan_have = 1;
			break;
		}
	}
}

/* ---------------- comparison ---------------- */

static unsigned slot_of(const struct gpe_bridge_table *t, unsigned s)
{
	switch (s) {
	case 0: return t->egress_bridge_port_index0;
	case 1: return t->egress_bridge_port_index1;
	case 2: return t->egress_bridge_port_index2;
	case 3: return t->egress_bridge_port_index3;
	case 4: return t->egress_bridge_port_index4;
	case 5: return t->egress_bridge_port_index5;
	case 6: return t->egress_bridge_port_index6;
	case 7: return t->egress_bridge_port_index7;
	case 8: return t->egress_bridge_port_index8;
	case 9: return t->egress_bridge_port_index9;
	case 10: return t->egress_bridge_port_index10;
	case 11: return t->egress_bridge_port_index11;
	case 12: return t->egress_bridge_port_index12;
	case 13: return t->egress_bridge_port_index13;
	case 14: return t->egress_bridge_port_index14;
	case 15: return t->egress_bridge_port_index15;
	default: return 127;
	}
}

static unsigned itp_of(const struct gpe_pmapper_table *t, unsigned k)
{
	switch (k) {
	case 0: return t->itp_id0;
	case 1: return t->itp_id1;
	case 2: return t->itp_id2;
	case 3: return t->itp_id3;
	case 4: return t->itp_id4;
	case 5: return t->itp_id5;
	case 6: return t->itp_id6;
	case 7: return t->itp_id7;
	default: return 0xff;
	}
}

static const struct gpe_gem_port *gem_of(uint32_t id)
{
	unsigned i;

	for (i = 0; i < 8; i++)
		if (g_hw.gem_v[i] && g_hw.gem[i].gem_port_id == id)
			return &g_hw.gem[i];
	return NULL;
}

static const struct ev_keep *ev_base(uint32_t base)
{
	unsigned i;

	for (i = 0; i < 4; i++)
		if (g_hw.ev[i].used && g_hw.ev[i].base == base)
			return &g_hw.ev[i];
	return NULL;
}

static void join_u(char *out, size_t n, const unsigned *v, int c)
{
	int i;
	size_t u = 0;

	out[0] = 0;
	for (i = 0; i < c; i++)
		u += (size_t)snprintf(out + u, n - u, "%s%u", i ? "," : "", v[i]);
}

static void check_hw(const struct fac *f)
{
	static const unsigned want_gem[] = { 276, 277, 4095 };
	static const unsigned want_dir[] = { 3, 3, 2 };
	static const unsigned want_mc[] = { 0, 0, 1 };
	static const unsigned want_bp_tp[] = { 2, 2, 3, 0 };
	static const unsigned want_bp_ptr[] = { 0, 1, 2, 0 };
	static const unsigned want_learn[] = { 1, 1, 0, 1 };
	static const unsigned want_color[] = { 3, 3, 0, 1 };
	static const unsigned want_umc[] = { 1, 1, 1, 0 };
	static const unsigned want_tf[] = { 0, 1, 0, 0 };
	static const unsigned want_tfen[] = { 1, 1, 0, 0 };
	static const unsigned want_ds_bp[] = { 1, 0, 2 };
	static const unsigned want_qsel[] = { 1, 1, 0 };
	static const unsigned want_qoff[] = { 7, 7, 0 };
	/* Without voice: slot 6 stays empty and the flood is 0x31. The stock proc
	 * still has slot6=4 and flood 113 (leftover of the manual script). */
	static const unsigned want_slot[] = { 3, 127, 127, 127, 0, 1, 127 };
	unsigned i, k;
	const struct gpe_bridge_port_table *t;
	char fab[96], ours[96];

	if (!g_factory)
		printf("comparison with stock: skipped\n");
	printf("| campo | %s | nuestro | clase |\n", g_factory ? "fabrica" : "modelo");
	for (i = 0; i < 3; i++) {
		const struct gpe_gem_port *g = gem_of(want_gem[i]);
		char name[32];

		snprintf(name, sizeof name, "gem %u.indice", want_gem[i]);
		if (!g) {
			row(name, "0..2", "ausente", "bug", 1);
			continue;
		}
		eq_u(name, f->have_gpe && (int)i < f->gem_n ? f->gem_idx[i] : i, g->gem_port_index);
		snprintf(name, sizeof name, "gem %u.dir", want_gem[i]);
		eq_u(name, f->have_gpe && (int)i < f->gem_n ? f->gem_dir[i] : want_dir[i],
		     (unsigned)g->data_direction);
		snprintf(name, sizeof name, "gem %u.mc", want_gem[i]);
		eq_u(name, f->have_gpe && (int)i < f->gem_n ? f->gem_mc[i] : want_mc[i], g->gem_port_is_mc);
		snprintf(name, sizeof name, "gem %u.enable", want_gem[i]);
		eq_u(name, 1, g->gem_port_enable);
		snprintf(name, sizeof name, "gem %u.enc", want_gem[i]);
		eq_u(name, 0, g->encryption_enable);
		if ((unsigned)g->data_direction != want_dir[i] || g->gem_port_is_mc != want_mc[i] ||
		    g->gem_port_index != i)
			row("modelo gem", "276/0 277/1 4095/2", "otro", "bug", 1);
	}
	for (i = 0; i < 4; i++) {
		char name[40];

		if (!g_hw.bp_v[i]) {
			row("bp", "0..3", "ausente", "bug", 1);
			break;
		}
		t = &g_hw.bp[i].gpe_bridge_port_tbl;
		snprintf(name, sizeof name, "bp%u.tp_type", i);
		eq_u(name, f->bp[i].have ? (unsigned)f->bp[i].tp : want_bp_tp[i], t->tp_type);
		snprintf(name, sizeof name, "bp%u.tp_pointer", i);
		eq_u(name, g_voice && i == 3 ? 3 : f->bp[i].have ? (unsigned)f->bp[i].ptr : want_bp_ptr[i],
		     t->tp_pointer);
		snprintf(name, sizeof name, "bp%u.learning", i);
		eq_u(name, f->bp[i].have ? (unsigned)f->bp[i].learn : want_learn[i], t->learning_enable);
		snprintf(name, sizeof name, "bp%u.learning_limit", i);
		eq_u(name, f->bp[i].have ? (unsigned)f->bp[i].limit : 1023,
		     g_hw.bp[i].gpe_learning_limitation_tbl.learning_limit);
		snprintf(name, sizeof name, "bp%u.color", i);
		eq_u(name, f->bp[i].have ? (unsigned)f->bp[i].color : want_color[i], t->ingress_color_marking);
		snprintf(name, sizeof name, "bp%u.umc_flood_disable", i);
		eq_u(name, f->bp[i].have ? (unsigned)f->bp[i].umc : want_umc[i], t->umc_flood_disable);
		snprintf(name, sizeof name, "bp%u.local_switching", i);
		eq_u(name, f->bp[i].have ? (unsigned)f->bp[i].local : 1, t->local_switching_enable);
		snprintf(name, sizeof name, "bp%u.bridge", i);
		eq_u(name, f->bp[i].have ? (unsigned)f->bp[i].br : 0, t->bridge_index);
		snprintf(name, sizeof name, "bp%u.filtro", i);
		eq_u(name, f->bp[i].have ? (unsigned)f->bp[i].tfi : want_tf[i], t->tagging_filter_ingress);
		snprintf(name, sizeof name, "bp%u.filtro_en", i);
		eq_u(name, f->bp[i].have ? (unsigned)f->bp[i].tfie : want_tfen[i],
		     t->tagging_filter_ingress_enable);
		snprintf(name, sizeof name, "bp%u.filtro_eg", i);
		eq_u(name, f->bp[i].have ? (unsigned)f->bp[i].tfe : want_tf[i], t->tagging_filter_egress);
		snprintf(name, sizeof name, "bp%u.filtro_eg_en", i);
		eq_u(name, f->bp[i].have ? (unsigned)f->bp[i].tfee : want_tfen[i],
		     t->tagging_filter_egress_enable);
		if (t->tp_type != want_bp_tp[i] || t->tp_pointer != (g_voice && i == 3 ? 3u : want_bp_ptr[i]))
			row("modelo bp", "tipos 2,2,3,0", "otro", "bug", 1);
	}
	if (g_voice) {
		eq_u("bp4.valid", 1, g_hw.bp_v[4] && g_hw.bp[4].gpe_bridge_port_tbl.valid);
		eq_u("bp4.lan", 4, g_hw.bp[4].gpe_bridge_port_tbl.tp_pointer);
		eq_u("lan3.bridge", 3, g_hw.lan[3].interworking);
		eq_u("lan3.queue", 0x98, g_hw.lan[3].queue);
		eq_u("lan4.valid", 1, g_hw.lan[4].valid);
		eq_u("lan4.bridge", 4, g_hw.lan[4].interworking);
		eq_u("lan4.queue", 0xa0, g_hw.lan[4].queue);
	} else if (g_hw.bp_v[4]) {
		t = &g_hw.bp[4].gpe_bridge_port_tbl;
		snprintf(ours, sizeof ours, "valid=1 tp=%u ptr=%u learning=%u", t->tp_type, t->tp_pointer,
			 t->learning_enable);
		row("bp4 voz interna", "valid=0", ours, "bug", 1);
	} else {
		row("bp4 voz interna", "valid=0", "ausente", "same", 0);
	}
	if (f->bp[0].have) {
		unsigned u0 = 9, u1 = 9;
		int drop_bad;

		for (k = 0; k < 4; k++) {
			if (!g_hw.tf[k].used)
				continue;
			if (g_hw.tf[k].index == 0)
				u0 = g_hw.tf[k].undrop;
			if (g_hw.tf[k].index == 1)
				u1 = g_hw.tf[k].undrop;
		}
		drop_bad = u0 != 1 || u1 != 1;
		snprintf(fab, sizeof fab, "%ld,%ld,%ld,%ld", f->bp[0].und_in, f->bp[1].und_in, f->bp[2].und_in,
			 f->bp[3].und_in);
		snprintf(ours, sizeof ours, "filtro %u,%u", u0, u1);
		row("bp.ingress_untagged_drop", fab, ours, drop_bad ? "bug" : "mapeado", drop_bad);
		{
			unsigned e0 = 9, en0 = 9, e1 = 9, en1 = 9;
			int eg_bad = drop_bad;

			/* The bit lives in the filter. The BP has to point to it on
			 * egress and have that filter enabled: otherwise the frame leaves. */
			if (g_hw.bp_v[0]) {
				e0 = g_hw.bp[0].gpe_bridge_port_tbl.tagging_filter_egress;
				en0 = g_hw.bp[0].gpe_bridge_port_tbl.tagging_filter_egress_enable;
			}
			if (g_hw.bp_v[1]) {
				e1 = g_hw.bp[1].gpe_bridge_port_tbl.tagging_filter_egress;
				en1 = g_hw.bp[1].gpe_bridge_port_tbl.tagging_filter_egress_enable;
			}
			if (e0 != 0 || en0 != 1 || e1 != 1 || en1 != 1)
				eg_bad = 1;
			snprintf(fab, sizeof fab, "%ld,%ld,%ld,%ld", f->bp[0].und_eg, f->bp[1].und_eg,
				 f->bp[2].und_eg, f->bp[3].und_eg);
			snprintf(ours, sizeof ours, "filter %u,%u eg %u/%u,%u/%u", u0, u1, e0, en0, e1, en1);
			row("bp.egress_untagged_drop", fab, ours, eg_bad ? "bug" : "mapeado", eg_bad);
		}
		snprintf(fab, sizeof fab, "%ld,%ld,%ld,%ld", f->bp[0].umc6, f->bp[1].umc6, f->bp[2].umc6,
			 f->bp[3].umc6);
		row("bp.umc_flood_disable_ipv6", fab, "no field in 4.5.0", "unmapped", 0);
		snprintf(fab, sizeof fab, "%ld,%ld,%ld,%ld", f->bp[0].assoc, f->bp[1].assoc, f->bp[2].assoc,
			 f->bp[3].assoc);
		row("bp.association_count", fab, "0 (not programmed)", "expected", 0);
	}
	for (i = 0; i < 3; i++) {
		char name[40];
		unsigned bp = g_hw.ds_v[i] ? g_hw.ds[i].bridge_port_index0 : 99;
		unsigned fab_bp = f->ds_n > (int)i ? f->ds_bp[i] : want_ds_bp[i];

		snprintf(name, sizeof name, "ds[%u].bp0", i);
		eq_u(name, fab_bp, bp);
		snprintf(name, sizeof name, "ds[%u].iw", i);
		eq_u(name, f->ds_n > (int)i ? f->ds_iw[i] : 6, g_hw.ds_v[i] ? g_hw.ds[i].interworking_option : 0);
		snprintf(name, sizeof name, "ds[%u].mc", i);
		eq_u(name, f->ds_n > (int)i ? f->ds_mc[i] : want_mc[i],
		     g_hw.ds_v[i] ? g_hw.ds[i].gem_port_type : 0);
		snprintf(name, sizeof name, "ds[%u].qsel", i);
		eq_u(name, f->ds_n > (int)i ? f->ds_qsel[i] : want_qsel[i],
		     g_hw.ds_v[i] ? g_hw.ds[i].queue_selection_mode : 0);
		snprintf(name, sizeof name, "ds[%u].qoff", i);
		eq_u(name, f->ds_n > (int)i ? f->ds_qoff[i] : want_qoff[i],
		     g_hw.ds_v[i] ? g_hw.ds[i].egress_queue_offset : 0);
		snprintf(name, sizeof name, "ds[%u].color", i);
		eq_u(name, f->ds_n > (int)i ? f->ds_color[i] : 1,
		     g_hw.ds_v[i] ? g_hw.ds[i].ingress_color_marking : 0);
		if (bp != want_ds_bp[i])
			row("modelo ds", "bp 1,0,2", "otro", "bug", 1);
	}
	if (f->proc_n >= 2) {
		snprintf(fab, sizeof fab, "%u", f->proc_bp[1]);
		snprintf(ours, sizeof ours, "%u", g_hw.ds_v[1] ? g_hw.ds[1].bridge_port_index0 : 99);
		row("ds.proc[1].bp0", fab, ours, "expected",
		    f->proc_bp[1] != 4 || (g_hw.ds_v[1] && g_hw.ds[1].bridge_port_index0 != 0));
	}
	{
		unsigned oexc[3], aexc[3];

		for (i = 0; i < 3; i++) {
			oexc[i] = g_hw.ds_v[i] ? g_hw.ds[i].exception_profile : 9;
			aexc[i] = g_hw.exc_v[i] ? g_hw.exc[i].ds_exception_profile : 9;
		}
		snprintf(fab, sizeof fab, "5,5,5");
		snprintf(ours, sizeof ours, "%u,%u,%u (ANI %u,%u,%u)", oexc[0], oexc[1], oexc[2], aexc[0],
			 aexc[1], aexc[2]);
		row("ds.exception_profile", fab, ours,
		    (oexc[0] == 5 && oexc[1] == 5 && oexc[2] == 5 && aexc[0] == 5 && aexc[1] == 5 &&
		     aexc[2] == 5) ?
			    "same" :
			    "bug",
		    oexc[0] != 5 || oexc[1] != 5 || oexc[2] != 5 || aexc[0] != 5 || aexc[1] != 5 ||
			    aexc[2] != 5);
	}
	eq_u("us[0].cola", f->us_n > 0 ? f->us_q[0] : 7, g_hw.us_v[0] ? g_hw.us[0].egress_queue_index : 0);
	eq_u("us[1].cola", f->us_n > 1 ? f->us_q[1] : 18, g_hw.us_v[1] ? g_hw.us[1].egress_queue_index : 0);
	eq_u("us[0].marking", f->us_n > 0 ? f->us_mark[0] : 1,
	     g_hw.us_v[0] ? g_hw.us[0].queue_marking_mode : 0);
	eq_u("us[2].ausente", 1, g_hw.us_v[2] ? 0 : 1);
	{
		unsigned u0 = g_hw.us_v[0] ? g_hw.us[0].exception_profile : 9;
		unsigned u1 = g_hw.us_v[1] ? g_hw.us[1].exception_profile : 9;
		int bad = u0 != 5 || u1 != 5;

		snprintf(ours, sizeof ours, "%u,%u", u0, u1);
		row("us.exception_profile", "5,5", ours, bad ? "bug" : "same", bad);
	}
	if (g_hw.br_v[0]) {
		for (i = 0; i < 7; i++) {
			char name[24];
			unsigned got = slot_of(&g_hw.br[0], i);

			snprintf(name, sizeof name, "bridge.slot%u", i);
			eq_u(name, g_voice ? (i == 0 ? 127 : i == 3 ? 3 : i == 6 ? 4 : want_slot[i]) :
			     want_slot[i], got);
		}
		eq_u("bridge.flood", g_voice ? 120 : 49, g_hw.br[0].flooding_bridge_port_enable);
		if (f->br_have && (f->br_slot[6] != 127 || f->br_flood != 49)) {
			snprintf(fab, sizeof fab, "slot6=%u flood=%u", f->br_slot[6], f->br_flood);
			row("bridge.proc.resto", fab, "not reproduced (manual voice script)", "documented",
			    0);
		}
	} else {
		row("bridge", "presente", "ausente", "bug", 1);
	}
	{
		unsigned vids[2];

		vids[0] = g_hw.nfid > 0 ? g_hw.fid[0] : 0;
		vids[1] = g_hw.nfid > 1 ? g_hw.fid[1] : 0;
		join_u(ours, sizeof ours, vids, 2);
		if (f->fid_n >= 2)
			join_u(fab, sizeof fab, f->fid_vid, f->fid_n);
		else
			snprintf(fab, sizeof fab, "111,10");
		eq_fmt("fid.vid", fab, ours);
		if (f->fid_n >= 2) {
			snprintf(fab, sizeof fab, "%u,%u", f->fid_idx[0], f->fid_idx[1]);
			row("fid.indice", fab, "creation order, no driver index", "expected", 0);
		}
	}
	eq_u("vlan[32].vid", f->vlan_n > 0 ? f->vlan_vid[0] : 111,
	     g_hw.vlan[32].used ? (unsigned)(g_hw.vlan[32].tci & 0x0fff) : 0);
	eq_u("vlan[36].vid", f->vlan_n > 1 ? f->vlan_vid[1] : 10,
	     g_hw.vlan[36].used ? (unsigned)(g_hw.vlan[36].tci & 0x0fff) : 0);
	for (i = 0; i < 2; i++) {
		char name[32];
		unsigned pass = 0, mask = 0, base = 0;

		for (k = 0; k < 4; k++)
			if (g_hw.tf[k].used && g_hw.tf[k].index == i) {
				pass = g_hw.tf[k].pass;
				mask = g_hw.tf[k].mask;
				base = g_hw.tf[k].vlan_index;
			}
		snprintf(name, sizeof name, "tag[%u].pass", i);
		eq_u(name, 1, pass);
		snprintf(name, sizeof name, "tag[%u].mask", i);
		eq_u(name, 0x0fff, mask);
		snprintf(name, sizeof name, "tag[%u].vlan", i);
		eq_u(name, i == 0 ? 32 : 36, base);
		(void)f;
	}
	{
		const struct ev_keep *us = ev_base(0), *ds = ev_base(64);
		int saw10 = 0;

		eq_u("extv.us.reglas", 4, us ? us->n : 0);
		eq_u("extv.ds.reglas", 3, ds ? ds->n : 0);
		eq_u("extv.us.tpid", 0x8100, us ? us->tpid_in : 0);
		if (ds) {
			for (k = 0; k < ds->n; k++)
				if (ds->r[k].outer_vid_enable && ds->r[k].outer_vid_filter == 10)
					saw10 = 1;
		}
		eq_u("extv.ds.vid10", 1, (unsigned)saw10);
		if (f->rule_n) {
			static const unsigned want_r[] = { 0, 1, 2, 3, 64, 65, 66 };
			int same = f->rule_n == 7;

			for (k = 0; same && k < 7; k++)
				if (f->rule_idx[k] != want_r[k])
					same = 0;
			join_u(fab, sizeof fab, f->rule_idx, f->rule_n);
			row("vlan.rule.indices", fab, "0,1,2,3,64,65,66", same ? "same" : "bug", !same);
		}
	}
	eq_u("lan.ext_in", f->lan_have ? f->lan_in : 1, g_hw.lan[g_voice ? 3 : 0].en_in);
	eq_u("lan.idx_in", f->lan_have ? f->lan_idx_in : 0, g_hw.lan[g_voice ? 3 : 0].idx_in);
	eq_u("lan.ext_out", f->lan_have ? f->lan_out : 1, g_hw.lan[g_voice ? 3 : 0].en_out);
	eq_u("lan.idx_out", f->lan_have ? f->lan_idx_out : 1, g_hw.lan[g_voice ? 3 : 0].idx_out);
	eq_u("lan.incr", f->lan_have ? f->lan_incr : 1, g_hw.lan[g_voice ? 3 : 0].incr);
	if (g_hw.pm_v[0] && g_hw.pm_v[1]) {
		unsigned p0[8], p1[8];

		for (k = 0; k < 8; k++) {
			p0[k] = itp_of(&g_hw.pm[0], k);
			p1[k] = itp_of(&g_hw.pm[1], k);
		}
		eq_u("pmap0.prio5", 1, p0[5]);
		eq_u("pmap1.prio0", 0, p1[0]);
		eq_u("pmap0.unmarked", 1, g_hw.pm[0].unmarked_frame_option);
		for (k = 0; k < 8; k++) {
			if (k != 5 && p0[k] != 0xff)
				row("pmap0.vacio", "0xff", "ocupado", "bug", 1);
			if (k != 0 && p1[k] != 0xff)
				row("pmap1.vacio", "0xff", "ocupado", "bug", 1);
		}
	} else {
		row("pmapper", "2", "ausente", "bug", 1);
	}
	eq_u("tcont.escritos", 0, g_hw.ntcont);
	eq_u("tcont.caminos", 0, g_hw.npath);
	eq_u("ioctl.rechazados", 0, g_hw.bad);
	printf("note: ME 134: set of writable attributes; the MAC is not emitted. Baseline without --alloc, alloc-id 0x00ff. "
	       "Queues 277 are not in the dump; US uses 0x8007 and 0x8012 from the baseline.\n");
}

/* Second pass: example alloc-ids. Queue 7 falls in T-CONT 0 (EPN 0,
 * scheduler 93, colas 0..7) y la 18 en el T-CONT 2 (EPN 2, scheduler 95,
 * colas 16..23). */
static void check_tcont(void)
{
	const struct gpe_flat_egress_path *p0 = g_hw.path_v[0] ? &g_hw.path[0] : NULL;
	const struct gpe_flat_egress_path *p2 = g_hw.path_v[2] ? &g_hw.path[2] : NULL;
	const struct gpe_tcont *t0 = g_hw.tc_v[0] ? &g_hw.tc[0] : NULL;
	const struct gpe_tcont *t2 = g_hw.tc_v[2] ? &g_hw.tc[2] : NULL;
	unsigned q276 = g_hw.us_v[0] ? g_hw.us[0].egress_queue_index : 99;
	unsigned q277 = g_hw.us_v[1] ? g_hw.us[1].egress_queue_index : 99;

	printf("| campo | fabrica | nuestro | clase |\n");
	eq_u("alloc.tcont0.alloc_id", 1024, t0 ? t0->alloc_id : 0);
	eq_u("alloc.tcont0.epn", 0, p0 ? p0->base_epn : 99);
	eq_u("alloc.tcont0.reg", 0, t0 ? t0->reg_egress_port : 99);
	eq_u("alloc.tcont0.pre", 127, t0 ? t0->pre_egress_port : 0);
	eq_u("alloc.tcont0.sbid", ONU_GPE_SCHEDULER_INDEX_TCONT, p0 ? p0->base_sbid : 0);
	eq_u("alloc.tcont0.base_qid", 0, p0 ? p0->base_qid : 99);
	eq_u("alloc.tcont0.qid_per_sb", 8, p0 ? p0->qid_per_sb : 0);
	eq_u("alloc.gem276.cola", 7, q276);
	eq_u("alloc.gem276.en_camino", 1,
	     p0 && p0->qid_per_sb && q276 >= p0->base_qid && q276 < p0->base_qid + p0->qid_per_sb);
	eq_u("alloc.tcont2.alloc_id", 1026, t2 ? t2->alloc_id : 0);
	eq_u("alloc.tcont2.epn", 2, p2 ? p2->base_epn : 99);
	eq_u("alloc.tcont2.reg", 2, t2 ? t2->reg_egress_port : 99);
	eq_u("alloc.tcont2.sbid", ONU_GPE_SCHEDULER_INDEX_TCONT + 2, p2 ? p2->base_sbid : 0);
	eq_u("alloc.tcont2.base_qid", 16, p2 ? p2->base_qid : 99);
	eq_u("alloc.tcont2.qid_per_sb", 8, p2 ? p2->qid_per_sb : 0);
	eq_u("alloc.gem277.cola", 18, q277);
	eq_u("alloc.gem277.en_camino", 1,
	     p2 && p2->qid_per_sb && q277 >= p2->base_qid && q277 < p2->base_qid + p2->qid_per_sb);
	eq_u("alloc.escritos", 2, g_hw.ntcont);
	eq_u("alloc.caminos", 2, g_hw.npath);
	eq_u("alloc.sin_tcont1", 0, g_hw.path_v[1] || g_hw.tc_v[1]);
	eq_u("ioctl.rechazados", 0, g_hw.bad);
	printf("note: alloc-ids 1024 and 1026 are examples, not the carrier's.\n");
}

/* Re-runs the binary itself with those two capture paths. It has to exit
 * 0 and say skipped. An ok against the fixed model does not count as a comparison.
 * empty: the files open but carry no rows (/dev/null). */
static void probe_captures(const char *mib, const char *gpe, const char *fwd, int empty)
{
	int sp[2], st;
	pid_t pid;
	FILE *fp;
	char line[1024];
	int saw_skip = 0, saw_ok = 0, saw_empty = 0;

	if (!g_argv0 || !mib || getenv("REPLAY_NO_PROBE"))
		return;
	if (pipe(sp) != 0) {
		g_fail++;
		return;
	}
	pid = fork();
	if (pid < 0) {
		g_fail++;
		return;
	}
	if (pid == 0) {
		dup2(sp[1], 1);
		dup2(sp[1], 2);
		close(sp[0]);
		close(sp[1]);
		setenv("REPLAY_NO_PROBE", "1", 1);
		execl(g_argv0, g_argv0, mib, gpe, fwd, (char *)NULL);
		_exit(127);
	}
	close(sp[1]);
	fp = fdopen(sp[0], "r");
	if (!fp) {
		g_fail++;
		return;
	}
	while (fgets(line, sizeof line, fp)) {
		if (strstr(line, "replay_antel: skipped"))
			saw_skip = 1;
		if (strstr(line, "replay_antel: ok"))
			saw_ok = 1;
		if (strstr(line, "incomplete"))
			saw_empty = 1;
	}
	fclose(fp);
	if (waitpid(pid, &st, 0) < 0 || !WIFEXITED(st) || WEXITSTATUS(st) != 0 || !saw_skip || saw_ok ||
	    (empty && !saw_empty) || (!empty && saw_empty)) {
		fprintf(stderr, "FAIL captures %s: exit=%d skipped=%d ok=%d incomplete=%d\n",
			empty ? "empty" : "absent", WIFEXITED(st) ? WEXITSTATUS(st) : -1, saw_skip, saw_ok,
			saw_empty);
		g_fail++;
	}
}

/* Both captures opened and carry the rows the report compares.
 * Opening /dev/null leaves have_* at 1 and zero rows: that is not stock. */
static int factory_usable(const struct fac *f)
{
	int i;

	if (!f->have_gpe || !f->have_fwd || f->gem_n < 3 || f->ds_n < 1 || f->us_n < 1)
		return 0;
	for (i = 0; i < 4; i++)
		if (!f->bp[i].have)
			return 0;
	return 1;
}

static char *home_path(const char *tail)
{
	const char *home = getenv("HOME");
	char *p;
	size_t n;

	if (!home)
		home = "";
	n = strlen(home) + strlen(tail) + 1;
	p = malloc(n);
	if (p)
		snprintf(p, n, "%s%s", home, tail);
	return p;
}

static int replay_pass(const char *title, const char *tool, const char *mib, const char *ini,
		      const char *alloc_a, const char *alloc_b, const struct fac *fac)
{
	char dir[] = "/tmp/omcid-replay-XXXXXX";
	char frames[128], resp[128], err[256];
	uint8_t *req = NULL, *ans = NULL;
	size_t nreq = 0, nans = 0;
	int py, keep = 0, before = g_fail;

	printf("\n## %s\n", title);
	if (!g_resume)
		memset(&g_hw, 0, sizeof g_hw);
	err[0] = 0;
	if (!mkdtemp(dir)) {
		fprintf(stderr, "replay_antel: mkdtemp: %s\n", strerror(errno));
		g_fail++;
		return -1;
	}
	snprintf(frames, sizeof frames, "%s/frames", dir);
	snprintf(resp, sizeof resp, "%s/resp", dir);
	py = run_py(tool, mib, frames, alloc_a, alloc_b, err, sizeof err);
	if (py == 2) {
		printf("replay_antel: the dump is missing; skipped\n");
		rmdir(dir);
		return 2;
	}
	if (py != 0) {
		fprintf(stderr, "replay_antel: %s\n", err);
		printf("replay_antel: se deja %s\n", dir);
		g_fail++;
		return -1;
	}
	if (load_file(frames, &req, &nreq) != 0) {
		fprintf(stderr, "replay_antel: the frames could not be read\n");
		g_fail++;
		return -1;
	}
	check_frames(req, nreq, alloc_a != NULL);
	check_cli_gpe(frames, ini, dir);
	omci_gpe_set_data_lan(g_voice ? 3 : -1);
	if (serve_frames(ini, frames, resp, err, sizeof err) != 0) {
		fprintf(stderr, "replay_antel: %s\n", err);
		keep = 1;
	} else if (load_file(resp, &ans, &nans) != 0) {
		fprintf(stderr, "replay_antel: sin respuestas\n");
		keep = 1;
	} else {
		check_responses(req, nreq, ans, nans);
	}
	if (alloc_a)
		check_tcont();
	else
		check_hw(fac);
	free(req);
	free(ans);
	if (g_fail != before)
		keep = 1;
	if (keep)
		printf("replay_antel: se deja %s\n", dir);
	else {
		unlink(frames);
		unlink(resp);
		rmdir(dir);
	}
	return 0;
}

int main(int argc, char **argv)
{
	char *mib, *gpe_path, *fwd_path, tool[512], ini[512];
	struct lines lg, lf;
	struct fac fac;
	const char *ini_use;
	int rc;

	memset(&lg, 0, sizeof lg);
	memset(&lf, 0, sizeof lf);
	memset(&fac, 0, sizeof fac);
	if (argc > 1 && strcmp(argv[argc - 1], "--voice-bp") == 0) {
		g_voice = 1;
		argc--;
	}
	mib = argc > 1 ? argv[1] : home_path("/Software/ma5671a/re-sip/mib_2026-09-28.txt");
	gpe_path = argc > 2 ? argv[2] : home_path("/Software/ma5671a/re-sip/estado_gpe_2026-09-28.txt");
	fwd_path = argc > 3 ? argv[3] : home_path("/Software/ma5671a/re-sip/estado_forwarding_2026-09-28.txt");
	if (!mib || access(mib, R_OK) != 0) {
		printf("replay_antel: the dump is missing; skipped\n");
		if (argc <= 1)
			free(mib);
		if (argc <= 2)
			free(gpe_path);
		if (argc <= 3)
			free(fwd_path);
		return 0;
	}
	if (tool_path(tool, sizeof tool, argv[0]) != 0 || ini_path(ini, sizeof ini, argv[0]) != 0) {
		fprintf(stderr, "replay_antel: falta tools/mib2omci.py o testdata/custom.ini\n");
		return 1;
	}
	g_argv0 = argv[0];
	if (sibling_bin(g_bin, sizeof g_bin, argv[0]) != 0)
		g_bin[0] = 0;
	ini_use = argc > 4 ? argv[4] : ini;
	if (gpe_path && lines_load(gpe_path, &lg) == 0) {
		fac.have_gpe = 1;
		parse_gpe(&lg, &fac);
	}
	if (fwd_path && lines_load(fwd_path, &lf) == 0) {
		fac.have_fwd = 1;
		parse_fwd(&lf, &fac);
	}
	g_factory = factory_usable(&fac);
	rc = replay_pass("baseline", tool, mib, ini_use, NULL, NULL, &fac);
	if (rc == 0 && g_voice) {
		g_resume = 1;
		rc = replay_pass("respawn con FID presentes", tool, mib, ini_use, NULL, NULL, &fac);
		g_resume = 0;
		if (rc == 0 && g_hw.fid_exists < 2)
			row("respawn FID", "dos GPE_STATUS_EXISTS", "sin duplicados", "bug", 1);
	}
	if (rc == 0)
		rc = replay_pass("alloc de ejemplo", tool, mib, ini_use, ALLOC_EX_0, ALLOC_EX_2, &fac);
	lines_free(&lg);
	lines_free(&lf);
	if (rc != 2 && !getenv("REPLAY_NO_PROBE")) {
		probe_captures(mib, "/no/such/estado_gpe", "/no/such/estado_forwarding", 0);
		probe_captures(mib, "/dev/null", "/dev/null", 1);
	}
	if (argc <= 1)
		free(mib);
	if (argc <= 2)
		free(gpe_path);
	if (argc <= 3)
		free(fwd_path);
	if (rc == 2)
		return 0;
	if (!g_factory) {
		if (fac.have_gpe && fac.have_fwd)
			printf("replay_antel: skipped (stock capture empty or incomplete, %d engine failures)\n",
			       g_fail);
		else
			printf("replay_antel: skipped (no stock capture, %d engine failures)\n", g_fail);
	} else
		printf("replay_antel: %s (%d failures)\n", g_fail ? "FAIL" : "ok", g_fail);
	return g_fail || rc != 0 ? 1 : 0;
}
