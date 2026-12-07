/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Software download (ITU-T G.988 §9.1.4 / A.2.27-A.2.31):
 * - Policy REJECT (default): when --swdl-dir is configured, image sections are
 *   staged and CRC-32 (I.363.5) verified, while ACTIVATE_SW / COMMIT_SW reject
 *   without touching MTD flash. Without --swdl-dir, returns NOT_SUPPORTED.
 * - Policy STAGE_ACK: stages & verifies image CRC, then updates virtual ME 7
 *   state in RAM and ACKs ACTIVATE_SW / COMMIT_SW without overwriting flash.
 */
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "omci.h"

#define SWDL_SECTION 31u
#define SWDL_MAX (64u * 1024u * 1024u)

static void swdl_close(struct omci_swdl *s)
{
	if (s->fd >= 0)
		close(s->fd);
	s->fd = -1;
}

void omci_swdl_init(struct omci_swdl *s, const char *dir)
{
	uint8_t keep_pol = s->policy;

	if (s->dir[0])
		swdl_close(s);
	memset(s, 0, sizeof *s);
	s->fd = -1;
	s->policy = keep_pol;
	if (dir && *dir)
		snprintf(s->dir, sizeof s->dir, "%s", dir);
	else if (s->policy == OMCI_SWDL_STAGE_ACK)
		snprintf(s->dir, sizeof s->dir, "/tmp/omcid-swdl");
}

void omci_swdl_set_policy(struct omci_swdl *s, enum omci_swdl_policy policy)
{
	if (!s)
		return;
	s->policy = (uint8_t)policy;
	if (s->policy == OMCI_SWDL_STAGE_ACK && !s->dir[0])
		snprintf(s->dir, sizeof s->dir, "/tmp/omcid-swdl");
}

static void start(struct omci_swdl *s, uint16_t inst, const uint8_t *c, uint8_t *out)
{
	uint32_t size = omci_be32(c + 1);

	swdl_close(s);
	if (size == 0 || size > SWDL_MAX) {
		out[0] = OMCI_RC_PARAMETER;
		return;
	}
	(void)mkdir(s->dir, 0755);
	s->started = (uint32_t)time(NULL);
	s->inst = inst;
	s->staged_crc_ok = 0;
	s->size = size;
	s->window = (unsigned)c[0] + 1u;
	s->base = 0;
	s->sections = 0;
	snprintf(s->path, sizeof s->path, "%s/swdl-%u-%04x.bin", s->dir,
		 s->started, inst);
	s->fd = open(s->path, O_CREAT | O_TRUNC | O_RDWR, 0644);
	if (s->fd < 0) {
		fprintf(stderr, "swdl: no pude abrir %s: %s\n", s->path, strerror(errno));
		out[0] = OMCI_RC_PROCESSING;
		return;
	}
	fprintf(stderr, "swdl: started ME 7 inst 0x%04x (%u bytes, window %u -> %s, not applied)\n",
		inst, size, s->window, s->path);
	out[0] = OMCI_RC_SUCCESS;
	out[1] = c[0];
	out[2] = 1;
	out[3] = (uint8_t)(inst >> 8);
	out[4] = (uint8_t)inst;
	out[5] = OMCI_RC_SUCCESS;
}

static int section(struct omci_swdl *s, const uint8_t *c, int ack, uint8_t *out)
{
	uint64_t off = (uint64_t)s->base + (uint64_t)c[0] * SWDL_SECTION;
	size_t n = SWDL_SECTION;
	int ok = s->fd >= 0 && c[0] < s->window && off < s->size;

	if (ok) {
		if (off + n > s->size)
			n = (size_t)(s->size - off);
		ok = pwrite(s->fd, c + 1, n, (off_t)off) == (ssize_t)n;
		s->sections++;
	}
	if (!ack)
		return 0;
	if (ok)
		s->base += ((uint32_t)c[0] + 1u) * SWDL_SECTION;
	out[0] = ok ? OMCI_RC_SUCCESS : OMCI_RC_PROCESSING;
	out[1] = c[0];
	return 1;
}

static void end(struct omci_swdl *s, uint16_t inst, const uint8_t *c, uint8_t *out)
{
	uint32_t want = omci_be32(c), size = omci_be32(c + 4), crc = 0;
	uint8_t *img = NULL;
	char meta[sizeof s->path + 8];
	FILE *f;
	int ok = s->fd >= 0 && size == s->size;

	if (ok && (img = malloc(size)) && pread(s->fd, img, size, 0) == (ssize_t)size)
		crc = omci_aal5_crc32(img, size);
	else
		ok = 0;
	free(img);
	if (ok && crc == want) {
		s->staged_crc_ok = 1;
		s->staged_inst = inst;
	}
	if (s->fd >= 0) {
		snprintf(meta, sizeof meta, "%.*s.json", (int)(strlen(s->path) - 4), s->path);
		f = fopen(meta, "w");
		if (f) {
			fprintf(f, "{\"me7_instance\": %u, \"size\": %u, \"window\": %u, "
				"\"sections\": %u, \"crc_olt\": \"%08x\", \"crc_local\": \"%08x\", "
				"\"crc_ok\": %s, \"started\": %u, \"ended\": %u, \"applied\": false, "
				"\"policy\": \"%s\"}\n",
				s->inst, s->size, s->window, s->sections, want, crc,
				ok && crc == want ? "true" : "false", s->started,
				(unsigned)time(NULL),
				s->policy == OMCI_SWDL_STAGE_ACK ? "stage_ack" : "reject");
			fclose(f);
		}
		fprintf(stderr, "swdl: download finished %s: %u bytes, OLT CRC %08x local %08x (%s)\n",
			s->path, s->size, want, crc, ok && crc == want ? "OK" : "NO coincide");
	}
	swdl_close(s);
	out[0] = ok && crc == want ? OMCI_RC_SUCCESS : OMCI_RC_PROCESSING;
	out[1] = 1;
	out[2] = (uint8_t)(inst >> 8);
	out[3] = (uint8_t)inst;
	out[4] = out[0];
}

int omci_swdl_handle(struct omci_swdl *s, uint8_t action, uint16_t inst, int ack,
		     const uint8_t *c, uint8_t *out)
{
	if (!s->dir[0]) {
		out[0] = OMCI_RC_NOT_SUPPORTED;
		return ack;
	}
	switch (action) {
	case OMCI_MT_START_SW_DOWNLOAD:
		start(s, inst, c, out);
		return 1;
	case OMCI_MT_DOWNLOAD_SECTION:
		return section(s, c, ack, out);
	case OMCI_MT_END_SW_DOWNLOAD:
		end(s, inst, c, out);
		return 1;
	case OMCI_MT_ACTIVATE_SW:
		if (s->policy == OMCI_SWDL_STAGE_ACK) {
			if (!s->staged_crc_ok || s->staged_inst != inst) {
				out[0] = OMCI_RC_PARAMETER;
				return 1;
			}
			fprintf(stderr,
				"swdl: stage_ack activated virtual ME 7 inst 0x%04x (flash untouched)\n",
				inst);
			out[0] = OMCI_RC_SUCCESS;
			return 1;
		}
		fprintf(stderr, "swdl: the OLT asks to activar the image ME 7 inst 0x%04x: rejected\n",
			inst);
		out[0] = OMCI_RC_PROCESSING;
		return 1;
	case OMCI_MT_COMMIT_SW:
		if (s->policy == OMCI_SWDL_STAGE_ACK) {
			if (inst > 1) {
				out[0] = OMCI_RC_PARAMETER;
				return 1;
			}
			fprintf(stderr,
				"swdl: stage_ack committed virtual ME 7 inst 0x%04x (flash untouched)\n",
				inst);
			out[0] = OMCI_RC_SUCCESS;
			return 1;
		}
		fprintf(stderr, "swdl: the OLT asks to confirmar the image ME 7 inst 0x%04x: rejected\n",
			inst);
		out[0] = OMCI_RC_PROCESSING;
		return 1;
	}
	return 0;
}
