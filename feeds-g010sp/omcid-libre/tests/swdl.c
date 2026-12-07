/* SPDX-License-Identifier: GPL-2.0-only */
/* Software download in dump mode: a synthetic 100-byte image in a
 * window of 4 sections (only the last with AR), file and CRC verified,
 * Activate/Commit rechazados; sin directorio todo sigue NOT_SUPPORTED. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "omci.h"

static int fails;
#define CHECK(c, msg) do { if (!(c)) { fprintf(stderr, "FALLA: %s\n", msg); fails++; } } while (0)

/* Returns 1 and the response contents if the daemon answered. */
static int send(struct omci_mib *m, uint8_t action, int ar, const uint8_t *c, uint8_t *rc)
{
	struct omci_frame req, resp;
	struct omci_sink sink = { 0 };
	uint8_t raw[OMCI_FRAME_LEN], out[OMCI_FRAME_LEN];

	memset(&req, 0, sizeof req);
	req.tci = 0x1234;
	req.message_type = (uint8_t)(action | (ar ? OMCI_AR : 0));
	req.device_id = OMCI_DEVICE_BASELINE;
	req.class_id = 7;
	req.instance = 0x0001;
	memcpy(req.contents, c, OMCI_CONTENTS_LEN);
	omci_encode(&req, &omci_passthrough, raw);
	if (!omci_handle_frame(m, raw, sizeof raw, &sink, &omci_passthrough, out))
		return 0;
	if (!omci_decode(out, sizeof out, &resp))
		return 0;
	memcpy(rc, resp.contents, OMCI_CONTENTS_LEN);
	return 1;
}

static int download(struct omci_mib *m, const uint8_t *img, uint32_t len, uint32_t crc, uint8_t *rc)
{
	uint8_t c[OMCI_CONTENTS_LEN] = { 0 };
	unsigned nsec = (len + 30) / 31, s;

	c[0] = 3;			/* window = 4 sections */
	omci_put_be32(c + 1, len);
	if (!send(m, OMCI_MT_START_SW_DOWNLOAD, 1, c, rc) || rc[0] != OMCI_RC_SUCCESS)
		return -1;
	for (s = 0; s < nsec; s++) {
		memset(c, 0, sizeof c);
		c[0] = (uint8_t)(s % 4);
		memcpy(c + 1, img + s * 31, len - s * 31 < 31 ? len - s * 31 : 31);
		int last = c[0] == 3 || s == nsec - 1;
		if (send(m, OMCI_MT_DOWNLOAD_SECTION, last, c, rc) != last)
			return -2;
		if (last && (rc[0] != OMCI_RC_SUCCESS || rc[1] != c[0]))
			return -3;
	}
	memset(c, 0, sizeof c);
	omci_put_be32(c, crc);
	omci_put_be32(c + 4, len);
	return send(m, OMCI_MT_END_SW_DOWNLOAD, 1, c, rc) ? 0 : -4;
}

int main(void)
{
	char dir[] = "/tmp/swdl-test-XXXXXX", path[300], cmd[400];
	uint8_t img[100], rc[OMCI_CONTENTS_LEN], z[OMCI_CONTENTS_LEN] = { 0 }, got[100];
	struct omci_mib *m = omci_mib_new();
	FILE *f;
	unsigned i;

	for (i = 0; i < sizeof img; i++)
		img[i] = (uint8_t)(i * 37 + 11);

	/* Sin directorio: comportamiento previo. */
	CHECK(send(m, OMCI_MT_START_SW_DOWNLOAD, 1, z, rc) && rc[0] == OMCI_RC_NOT_SUPPORTED, "start sin dir");
	CHECK(send(m, OMCI_MT_ACTIVATE_SW, 1, z, rc) && rc[0] == OMCI_RC_NOT_SUPPORTED, "activate sin dir");

	CHECK(mkdtemp(dir) != NULL, "mkdtemp");
	omci_mib_set_swdl_dir(m, dir);

	CHECK(download(m, img, sizeof img, omci_aal5_crc32(img, sizeof img), rc) == 0, "descarga");
	CHECK(rc[0] == OMCI_RC_SUCCESS && rc[1] == 1 && rc[4] == OMCI_RC_SUCCESS, "end con CRC correcto");
	snprintf(cmd, sizeof cmd, "ls %s/*.bin", dir);
	f = popen(cmd, "r");
	CHECK(f && fgets(path, sizeof path, f), "archivo .bin creado");
	if (f) pclose(f);
	path[strcspn(path, "\n")] = 0;
	f = fopen(path, "rb");
	CHECK(f && fread(got, 1, sizeof got, f) == sizeof got && fgetc(f) == EOF &&
	      !memcmp(got, img, sizeof img), "contenido del volcado == imagen");
	if (f) fclose(f);
	snprintf(cmd, sizeof cmd, "grep -q '\"crc_ok\": true' %.*s.json", (int)strlen(path) - 4, path);
	CHECK(system(cmd) == 0, "json con crc_ok true");

	CHECK(send(m, OMCI_MT_ACTIVATE_SW, 1, z, rc) && rc[0] == OMCI_RC_PROCESSING, "activate rechazado");
	CHECK(send(m, OMCI_MT_COMMIT_SW, 1, z, rc) && rc[0] == OMCI_RC_PROCESSING, "commit rechazado");

	sleep(1);	/* otro nombre de archivo */
	CHECK(download(m, img, sizeof img, 0xdeadbeef, rc) == 0 && rc[0] == OMCI_RC_PROCESSING,
	      "end con CRC incorrecto da error");

	snprintf(cmd, sizeof cmd, "rm -rf %s", dir);
	if (system(cmd)) {}
	omci_mib_free(m);
	if (!fails)
		printf("swdl: OK\n");
	return fails != 0;
}
