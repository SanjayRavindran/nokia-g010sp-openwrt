/* SPDX-License-Identifier: GPL-2.0-only */
/* Software download in dump mode: a synthetic 100-byte image in a
 * window of 4 sections (only the last with AR), file and CRC verified,
 * Activate/Commit rechazados; sin directorio todo sigue NOT_SUPPORTED. */
#include <arpa/inet.h>
#include <netinet/in.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

#include "omci.h"

static int fails;
#define CHECK(c, msg) do { if (!(c)) { fprintf(stderr, "FALLA: %s\n", msg); fails++; } } while (0)

/* Returns 1 and the response contents if the daemon answered. */
static int send_omci_msg(struct omci_mib *m, uint8_t action, int ar, const uint8_t *c, uint8_t *rc)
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
	if (!send_omci_msg(m, OMCI_MT_START_SW_DOWNLOAD, 1, c, rc) || rc[0] != OMCI_RC_SUCCESS)
		return -1;
	for (s = 0; s < nsec; s++) {
		memset(c, 0, sizeof c);
		c[0] = (uint8_t)(s % 4);
		memcpy(c + 1, img + s * 31, len - s * 31 < 31 ? len - s * 31 : 31);
		int last = c[0] == 3 || s == nsec - 1;
		if (send_omci_msg(m, OMCI_MT_DOWNLOAD_SECTION, last, c, rc) != last)
			return -2;
		if (last && (rc[0] != OMCI_RC_SUCCESS || rc[1] != c[0]))
			return -3;
	}
	memset(c, 0, sizeof c);
	omci_put_be32(c, crc);
	omci_put_be32(c + 4, len);
	return send_omci_msg(m, OMCI_MT_END_SW_DOWNLOAD, 1, c, rc) ? 0 : -4;
}

static int read_exact(int fd, void *buf, size_t n)
{
	uint8_t *p = buf;
	size_t off = 0;

	while (off < n) {
		ssize_t r = read(fd, p + off, n - off);
		if (r <= 0)
			return -1;
		off += (size_t)r;
	}
	return 0;
}

static void test_remote_stream_and_events(void)
{
	int lfd, ufd;
	struct sockaddr_in sa;
	socklen_t alen = sizeof sa;
	pid_t pid;
	uint8_t img[120], rc[OMCI_CONTENTS_LEN], z[OMCI_CONTENTS_LEN] = { 0 };
	uint32_t want_crc, count = 0, last_b = 0;
	int last_ok = 0;
	char rem[64], evbuf[1024];
	struct omci_mib *m;
	unsigned i;
	int status = 0;

	for (i = 0; i < sizeof img; i++)
		img[i] = (uint8_t)(i * 19 + 5);
	want_crc = omci_aal5_crc32(img, sizeof img);

	lfd = socket(AF_INET, SOCK_STREAM, 0);
	ufd = socket(AF_INET, SOCK_DGRAM, 0);
	CHECK(lfd >= 0 && ufd >= 0, "loopback sockets");
	if (lfd < 0 || ufd < 0)
		return;

	memset(&sa, 0, sizeof sa);
	sa.sin_family = AF_INET;
	sa.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	sa.sin_port = 0;
	CHECK(bind(lfd, (struct sockaddr *)&sa, sizeof sa) == 0 && listen(lfd, 8) == 0, "tcp bind/listen");
	CHECK(getsockname(lfd, (struct sockaddr *)&sa, &alen) == 0, "tcp getsockname");
	/* Bind UDP on the exact same port */
	CHECK(bind(ufd, (struct sockaddr *)&sa, sizeof sa) == 0, "udp bind same port");
	snprintf(rem, sizeof rem, "127.0.0.1:%u", (unsigned)ntohs(sa.sin_port));

	pid = fork();
	CHECK(pid >= 0, "fork mock receiver");
	if (pid == 0) {
		uint8_t recv_img[120];
		uint32_t got_size = 0, got_crc = 0;
		int cfd, seen_a = 0, seen_c = 0, seen_udp = 0;
		ssize_t un;

		memset(recv_img, 0, sizeof recv_img);
		cfd = accept(lfd, NULL, NULL);
		if (cfd < 0)
			_exit(1);
		for (;;) {
			uint8_t hdr[5];
			if (read_exact(cfd, hdr, 5) != 0)
				_exit(2);
			if (memcmp(hdr, "SWDL", 4) != 0)
				_exit(3);
			if (hdr[4] == 'S') {
				uint8_t b[13], ack = 0;
				if (read_exact(cfd, b, 13) != 0)
					_exit(4);
				got_size = omci_be32(b + 2);
				if (write(cfd, &ack, 1) != 1)
					_exit(5);
			} else if (hdr[4] == 'W') {
				uint8_t wh[6];
				uint32_t off;
				uint16_t len;
				if (read_exact(cfd, wh, 6) != 0)
					_exit(6);
				off = omci_be32(wh);
				len = (uint16_t)(((uint16_t)wh[4] << 8) | wh[5]);
				if (off + len > sizeof recv_img || read_exact(cfd, recv_img + off, len) != 0)
					_exit(7);
			} else if (hdr[4] == 'E') {
				uint8_t eb[10], rep[5];
				if (read_exact(cfd, eb, 10) != 0)
					_exit(8);
				got_crc = omci_aal5_crc32(recv_img, got_size);
				omci_put_be32(rep, got_crc);
				rep[4] = (got_size == sizeof img && got_crc == want_crc) ? 1 : 0;
				if (write(cfd, rep, 5) != 5)
					_exit(9);
				break;
			}
		}
		close(cfd);

		for (i = 0; i < 2; i++) {
			uint8_t nb[8];
			cfd = accept(lfd, NULL, NULL);
			if (cfd < 0 || read_exact(cfd, nb, 8) != 0)
				_exit(10);
			if (nb[4] == 'A')
				seen_a = 1;
			if (nb[4] == 'C')
				seen_c = 1;
			close(cfd);
		}
		un = recv(ufd, evbuf, sizeof evbuf - 1, 0);
		if (un > 0) {
			evbuf[un] = 0;
			seen_udp = strstr(evbuf, "\"type\":\"omci_event\"") != NULL;
		}
		close(lfd);
		close(ufd);
		_exit((seen_a && seen_c && seen_udp && memcmp(recv_img, img, sizeof img) == 0) ? 0 : 11);
	}

	close(lfd);
	close(ufd);

	m = omci_mib_new();
	CHECK(omci_mib_set_swdl_remote(m, "bad") != 0, "reject bad remote format");
	CHECK(omci_mib_set_swdl_remote(m, rem) == 0, "accept valid remote ip:port");
	omci_mib_set_swdl_policy(m, OMCI_SWDL_STAGE_ACK);

	CHECK(download(m, img, sizeof img, want_crc, rc) == 0, "remote stream download");
	CHECK(rc[0] == OMCI_RC_SUCCESS && rc[4] == OMCI_RC_SUCCESS, "remote end crc ok");
	CHECK(send_omci_msg(m, OMCI_MT_ACTIVATE_SW, 1, z, rc) && rc[0] == OMCI_RC_SUCCESS, "remote activate stage_ack");
	CHECK(send_omci_msg(m, OMCI_MT_COMMIT_SW, 1, z, rc) && rc[0] == OMCI_RC_SUCCESS, "remote commit stage_ack");
	omci_mib_swdl_stats(m, &count, &last_b, &last_ok);
	CHECK(count == 1 && last_b == sizeof img && last_ok == 1, "swdl stats recorded");

	CHECK(waitpid(pid, &status, 0) == pid && WIFEXITED(status) && WEXITSTATUS(status) == 0,
	      "mock receiver verified TCP SWDL + A/C + UDP event");
	omci_mib_free(m);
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
	CHECK(send_omci_msg(m, OMCI_MT_START_SW_DOWNLOAD, 1, z, rc) && rc[0] == OMCI_RC_NOT_SUPPORTED, "start sin dir");
	CHECK(send_omci_msg(m, OMCI_MT_ACTIVATE_SW, 1, z, rc) && rc[0] == OMCI_RC_NOT_SUPPORTED, "activate sin dir");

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

	CHECK(send_omci_msg(m, OMCI_MT_ACTIVATE_SW, 1, z, rc) && rc[0] == OMCI_RC_PROCESSING, "activate rechazado");
	CHECK(send_omci_msg(m, OMCI_MT_COMMIT_SW, 1, z, rc) && rc[0] == OMCI_RC_PROCESSING, "commit rechazado");

	sleep(1);	/* otro nombre de archivo */
	CHECK(download(m, img, sizeof img, 0xdeadbeef, rc) == 0 && rc[0] == OMCI_RC_PROCESSING,
	      "end con CRC incorrecto da error");

	snprintf(cmd, sizeof cmd, "rm -rf %s", dir);
	if (system(cmd)) {}
	omci_mib_free(m);
	test_remote_stream_and_events();
	if (!fails)
		printf("swdl: OK\n");
	return fails != 0;
}
