/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Software download (ITU-T G.988 §9.1.4 / A.2.27-A.2.31):
 * - Policy REJECT (default): when --swdl-dir or --swdl-remote is configured,
 *   image sections are captured and CRC-32 (I.363.5) verified, while
 *   ACTIVATE_SW / COMMIT_SW reject without touching MTD flash.
 * - Policy STAGE_ACK: stages & verifies image CRC (streaming over TCP to
 *   --swdl-remote if configured, or local RAM tmpdir fallback), then updates
 *   virtual ME 7 state in RAM and ACKs ACTIVATE_SW / COMMIT_SW without flash writes.
 * - UDP OMCI mutation events: best-effort non-blocking JSON telemetry to --swdl-remote.
 */
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

#include "omci.h"

#define SWDL_SECTION 31u
#define SWDL_MAX (64u * 1024u * 1024u)
#define SWDL_LOCAL_FALLBACK_MAX (12u * 1024u * 1024u)

#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0
#endif

static void swdl_close(struct omci_swdl *s)
{
	if (s->fd >= 0)
		close(s->fd);
	s->fd = -1;
	if (s->sock_fd >= 0)
		close(s->sock_fd);
	s->sock_fd = -1;
}

static int send_all(int fd, const void *buf, size_t len)
{
	const uint8_t *p = buf;
	size_t off = 0;

	while (off < len) {
		ssize_t n = send(fd, p + off, len - off, MSG_NOSIGNAL);

		if (n < 0) {
			if (errno == EINTR)
				continue;
			return -1;
		}
		if (n == 0)
			return -1;
		off += (size_t)n;
	}
	return 0;
}

static int recv_all(int fd, void *buf, size_t len)
{
	uint8_t *p = buf;
	size_t off = 0;

	while (off < len) {
		ssize_t n = recv(fd, p + off, len - off, 0);

		if (n < 0) {
			if (errno == EINTR)
				continue;
			return -1;
		}
		if (n == 0)
			return -1;
		off += (size_t)n;
	}
	return 0;
}

static int tcp_connect_remote(const struct omci_swdl *s, int timeout_ms)
{
	struct sockaddr_in sa;
	struct timeval tv;
	struct pollfd pfd;
	int fd, fl, rc, err = 0;
	socklen_t elen = sizeof err;

	if (!s || !s->remote_host[0] || !s->remote_port || !s->event_addr)
		return -1;

	fd = socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
	if (fd < 0)
		return -1;

	memset(&sa, 0, sizeof sa);
	sa.sin_family = AF_INET;
	sa.sin_port = htons(s->remote_port);
	sa.sin_addr.s_addr = s->event_addr;

	rc = connect(fd, (struct sockaddr *)&sa, sizeof sa);
	if (rc < 0 && errno != EINPROGRESS) {
		close(fd);
		return -1;
	}
	if (rc < 0) {
		pfd.fd = fd;
		pfd.events = POLLOUT;
		pfd.revents = 0;
		rc = poll(&pfd, 1, timeout_ms);
		if (rc <= 0 || !(pfd.revents & POLLOUT)) {
			close(fd);
			return -1;
		}
		if (getsockopt(fd, SOL_SOCKET, SO_ERROR, &err, &elen) < 0 || err != 0) {
			close(fd);
			return -1;
		}
	}

	fl = fcntl(fd, F_GETFL, 0);
	if (fl >= 0)
		(void)fcntl(fd, F_SETFL, fl & ~O_NONBLOCK);

	tv.tv_sec = 1;
	tv.tv_usec = 0;
	(void)setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
	tv.tv_sec = 5;
	tv.tv_usec = 0;
	(void)setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
	return fd;
}

static void tcp_notify_me7(const struct omci_swdl *s, uint8_t kind, uint16_t inst)
{
	uint8_t msg[8];
	int fd;

	if (!s || !s->remote_host[0] || !s->remote_port)
		return;
	fd = tcp_connect_remote(s, 500);
	if (fd < 0)
		return;
	memcpy(msg, "SWDL", 4);
	msg[4] = kind;
	msg[5] = (uint8_t)(inst >> 8);
	msg[6] = (uint8_t)inst;
	msg[7] = s->policy;
	(void)send_all(fd, msg, sizeof msg);
	close(fd);
}

void omci_swdl_init(struct omci_swdl *s, const char *dir)
{
	int first = !s->dir[0] && !s->remote_host[0];
	uint8_t keep_pol = s->policy;
	char keep_host[64];
	uint16_t keep_port = s->remote_port;
	int keep_evfd = first ? -1 : s->event_fd;
	uint32_t keep_evaddr = s->event_addr;
	uint32_t keep_cnt = s->completed_count;
	uint32_t keep_last_bytes = s->last_bytes;
	int keep_last_ok = s->last_crc_ok;

	snprintf(keep_host, sizeof keep_host, "%s", s->remote_host);
	if (!first)
		swdl_close(s);
	memset(s, 0, sizeof *s);
	s->fd = -1;
	s->sock_fd = -1;
	s->policy = keep_pol;
	snprintf(s->remote_host, sizeof s->remote_host, "%s", keep_host);
	s->remote_port = keep_port;
	s->event_fd = keep_evfd;
	s->event_addr = keep_evaddr;
	s->completed_count = keep_cnt;
	s->last_bytes = keep_last_bytes;
	s->last_crc_ok = keep_last_ok;
	if (dir && *dir)
		snprintf(s->dir, sizeof s->dir, "%s", dir);
	else if (s->policy == OMCI_SWDL_STAGE_ACK && !s->remote_host[0])
		snprintf(s->dir, sizeof s->dir, "/tmp/omcid-swdl");
}

void omci_swdl_set_policy(struct omci_swdl *s, enum omci_swdl_policy policy)
{
	if (!s)
		return;
	s->policy = (uint8_t)policy;
	if (s->policy == OMCI_SWDL_STAGE_ACK && !s->dir[0] && !s->remote_host[0])
		snprintf(s->dir, sizeof s->dir, "/tmp/omcid-swdl");
}

int omci_swdl_set_remote(struct omci_swdl *s, const char *host_port)
{
	const char *colon;
	char host[64];
	size_t hlen;
	unsigned long port;
	char *end = NULL;
	struct in_addr ina;

	if (!s)
		return -1;
	if (s->event_fd >= 0) {
		close(s->event_fd);
		s->event_fd = -1;
	}
	if (!host_port || !*host_port) {
		s->remote_host[0] = 0;
		s->remote_port = 0;
		s->event_addr = 0;
		return 0;
	}
	colon = strchr(host_port, ':');
	if (!colon || colon == host_port)
		return -1;
	hlen = (size_t)(colon - host_port);
	if (hlen >= sizeof host)
		return -1;
	memcpy(host, host_port, hlen);
	host[hlen] = 0;
	if (inet_pton(AF_INET, host, &ina) != 1)
		return -1;
	errno = 0;
	port = strtoul(colon + 1, &end, 10);
	if (errno || !end || *end || port == 0 || port > 65535ul)
		return -1;
	snprintf(s->remote_host, sizeof s->remote_host, "%s", host);
	s->remote_port = (uint16_t)port;
	s->event_addr = ina.s_addr;
	if (s->policy == OMCI_SWDL_STAGE_ACK && strcmp(s->dir, "/tmp/omcid-swdl") == 0)
		s->dir[0] = 0;
	return 0;
}

static void start(struct omci_swdl *s, uint16_t inst, const uint8_t *c, uint8_t *out)
{
	uint32_t size = omci_be32(c + 1);
	uint8_t msg[18], ackb = 0xff;
	int rfd;

	swdl_close(s);
	if (size == 0 || size > SWDL_MAX) {
		out[0] = OMCI_RC_PARAMETER;
		return;
	}
	s->started = (uint32_t)time(NULL);
	s->inst = inst;
	s->staged_crc_ok = 0;
	s->size = size;
	s->window = (unsigned)c[0] + 1u;
	s->base = 0;
	s->sections = 0;

	if (s->remote_host[0]) {
		rfd = tcp_connect_remote(s, 1000);
		if (rfd >= 0) {
			memcpy(msg, "SWDL", 4);
			msg[4] = 'S';
			msg[5] = (uint8_t)(inst >> 8);
			msg[6] = (uint8_t)inst;
			omci_put_be32(msg + 7, size);
			msg[11] = (uint8_t)(s->window >> 8);
			msg[12] = (uint8_t)s->window;
			omci_put_be32(msg + 13, s->started);
			msg[17] = s->policy;
			if (send_all(rfd, msg, sizeof msg) == 0 &&
			    recv_all(rfd, &ackb, 1) == 0 && ackb == 0) {
				s->sock_fd = rfd;
				fprintf(stderr,
					"swdl: streaming ME 7 inst 0x%04x (%u bytes, window %u -> tcp://%s:%u, not applied)\n",
					inst, size, s->window, s->remote_host, s->remote_port);
				goto ok_reply;
			}
			close(rfd);
		}
		fprintf(stderr, "swdl: remote tcp://%s:%u unavailable; checking local fallback\n",
			s->remote_host, s->remote_port);
	}

	if (!s->dir[0] || size > SWDL_LOCAL_FALLBACK_MAX) {
		out[0] = OMCI_RC_PROCESSING;
		return;
	}
	(void)mkdir(s->dir, 0755);
	snprintf(s->path, sizeof s->path, "%s/swdl-%u-%04x.bin", s->dir,
		 s->started, inst);
	s->fd = open(s->path, O_CREAT | O_TRUNC | O_RDWR, 0644);
	if (s->fd < 0) {
		fprintf(stderr, "swdl: cannot open %s: %s\n", s->path, strerror(errno));
		out[0] = OMCI_RC_PROCESSING;
		return;
	}
	fprintf(stderr, "swdl: started ME 7 inst 0x%04x (%u bytes, window %u -> %s, not applied)\n",
		inst, size, s->window, s->path);

ok_reply:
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
	int active = (s->sock_fd >= 0 || s->fd >= 0);
	int ok = active && c[0] < s->window && off < s->size;

	if (ok) {
		if (off + n > s->size)
			n = (size_t)(s->size - off);
		if (s->sock_fd >= 0) {
			uint8_t pkt[11 + SWDL_SECTION];

			memcpy(pkt, "SWDL", 4);
			pkt[4] = 'W';
			omci_put_be32(pkt + 5, (uint32_t)off);
			pkt[9] = (uint8_t)(n >> 8);
			pkt[10] = (uint8_t)n;
			memcpy(pkt + 11, c + 1, n);
			ok = send_all(s->sock_fd, pkt, 11 + n) == 0;
			if (!ok) {
				close(s->sock_fd);
				s->sock_fd = -1;
			}
		} else {
			ok = pwrite(s->fd, c + 1, n, (off_t)off) == (ssize_t)n;
		}
		if (ok)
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
	uint8_t buf[4096];
	char meta[sizeof s->path + 8];
	FILE *f;
	int ok = 0;

	if (s->sock_fd >= 0 && size == s->size) {
		uint8_t msg[15], rep[5];

		memcpy(msg, "SWDL", 4);
		msg[4] = 'E';
		msg[5] = (uint8_t)(inst >> 8);
		msg[6] = (uint8_t)inst;
		omci_put_be32(msg + 7, want);
		omci_put_be32(msg + 11, size);
		if (send_all(s->sock_fd, msg, sizeof msg) == 0 &&
		    recv_all(s->sock_fd, rep, sizeof rep) == 0) {
			crc = omci_be32(rep);
			ok = (rep[4] == 1 && crc == want);
		}
		fprintf(stderr,
			"swdl: remote stream finished tcp://%s:%u ME 7 0x%04x: %u bytes, OLT CRC %08x remote %08x (%s)\n",
			s->remote_host, s->remote_port, inst, size, want, crc, ok ? "OK" : "FAIL");
		s->completed_count++;
		s->last_bytes = size;
		s->last_crc_ok = ok ? 1 : 0;
	} else if (s->fd >= 0 && size == s->size) {
		uint32_t acc = omci_aal5_crc32_init();
		uint32_t off = 0;

		ok = 1;
		while (off < size) {
			size_t want_n = size - off;
			ssize_t got;

			if (want_n > sizeof buf)
				want_n = sizeof buf;
			got = pread(s->fd, buf, want_n, (off_t)off);
			if (got != (ssize_t)want_n) {
				ok = 0;
				break;
			}
			acc = omci_aal5_crc32_update(acc, buf, (size_t)got);
			off += (uint32_t)got;
		}
		if (ok)
			crc = omci_aal5_crc32_final(acc);
		ok = ok && (crc == want);

		snprintf(meta, sizeof meta, "%.*s.json", (int)(strlen(s->path) - 4), s->path);
		f = fopen(meta, "w");
		if (f) {
			fprintf(f, "{\"me7_instance\": %u, \"size\": %u, \"window\": %u, "
				"\"sections\": %u, \"crc_olt\": \"%08x\", \"crc_local\": \"%08x\", "
				"\"crc_ok\": %s, \"started\": %u, \"ended\": %u, \"applied\": false, "
				"\"policy\": \"%s\"}\n",
				s->inst, s->size, s->window, s->sections, want, crc,
				ok ? "true" : "false", s->started,
				(unsigned)time(NULL),
				s->policy == OMCI_SWDL_STAGE_ACK ? "stage_ack" : "reject");
			fclose(f);
		}
		fprintf(stderr, "swdl: download finished %s: %u bytes, OLT CRC %08x local %08x (%s)\n",
			s->path, s->size, want, crc, ok ? "OK" : "CRC mismatch");
		s->completed_count++;
		s->last_bytes = size;
		s->last_crc_ok = ok ? 1 : 0;
	}

	if (ok) {
		s->staged_crc_ok = 1;
		s->staged_inst = inst;
	}
	swdl_close(s);
	out[0] = ok ? OMCI_RC_SUCCESS : OMCI_RC_PROCESSING;
	out[1] = 1;
	out[2] = (uint8_t)(inst >> 8);
	out[3] = (uint8_t)inst;
	out[4] = out[0];
}

int omci_swdl_handle(struct omci_swdl *s, uint8_t action, uint16_t inst, int ack,
		     const uint8_t *c, uint8_t *out)
{
	if (!s->dir[0] && !s->remote_host[0]) {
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
		tcp_notify_me7(s, 'A', inst);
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
		fprintf(stderr, "swdl: OLT requests ACTIVATE ME 7 inst 0x%04x: rejected\n",
			inst);
		out[0] = OMCI_RC_PROCESSING;
		return 1;
	case OMCI_MT_COMMIT_SW:
		tcp_notify_me7(s, 'C', inst);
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
		fprintf(stderr, "swdl: OLT requests COMMIT ME 7 inst 0x%04x: rejected\n",
			inst);
		out[0] = OMCI_RC_PROCESSING;
		return 1;
	}
	return 0;
}

static void hex32(const uint8_t in[32], char out[65])
{
	static const char hx[] = "0123456789abcdef";
	size_t i;

	for (i = 0; i < 32; i++) {
		out[i * 2] = hx[in[i] >> 4];
		out[i * 2 + 1] = hx[in[i] & 0x0f];
	}
	out[64] = 0;
}

void omci_swdl_emit_event(struct omci_swdl *s, uint8_t action, uint16_t class_id,
			  uint16_t inst, uint16_t tci, uint8_t rc,
			  const uint8_t req_contents[32],
			  const uint8_t resp_contents[32])
{
	struct sockaddr_in sa;
	char req_h[65], resp_h[65], buf[400];
	int n;

	if (!s || !s->remote_host[0] || !s->remote_port || !s->event_addr)
		return;
	if (s->event_fd < 0) {
		s->event_fd = socket(AF_INET, SOCK_DGRAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
		if (s->event_fd < 0)
			return;
	}
	hex32(req_contents, req_h);
	hex32(resp_contents, resp_h);
	n = snprintf(buf, sizeof buf,
		     "{\"type\":\"omci_event\",\"ts\":%lu,\"action\":%u,"
		     "\"class_id\":%u,\"instance\":%u,\"tci\":%u,\"rc\":%u,"
		     "\"req_hex\":\"%s\",\"resp_hex\":\"%s\"}\n",
		     (unsigned long)time(NULL), (unsigned)action,
		     (unsigned)class_id, (unsigned)inst, (unsigned)tci,
		     (unsigned)rc, req_h, resp_h);
	if (n <= 0 || n >= (int)sizeof buf)
		return;
	memset(&sa, 0, sizeof sa);
	sa.sin_family = AF_INET;
	sa.sin_port = htons(s->remote_port);
	sa.sin_addr.s_addr = s->event_addr;
	(void)sendto(s->event_fd, buf, (size_t)n, MSG_DONTWAIT | MSG_NOSIGNAL,
		     (struct sockaddr *)&sa, sizeof sa);
}
