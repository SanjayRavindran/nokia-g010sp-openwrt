/* SPDX-License-Identifier: GPL-2.0-only */
/* File and memory transport. The ioctl one is in ioctl_xport.c
  * and is not opened from here. */
#include "omci.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct file_ctx {
	FILE *in;
	FILE *out;
};

struct mem_ctx {
	const uint8_t *in;
	size_t in_len;
	size_t in_pos;
	uint8_t *out;
	size_t out_cap;
	size_t *out_len;
};

static void set_err(char *err, size_t errlen, const char *msg)
{
	if (!err || errlen == 0)
		return;
	snprintf(err, errlen, "%s", msg ? msg : "error");
}

static int read_exact(FILE *fp, uint8_t *buf, size_t n)
{
	size_t got = 0;

	while (got < n) {
		size_t r = fread(buf + got, 1, n - got, fp);

		if (r == 0) {
			if (feof(fp))
				return 1;
			return -1;
		}
		got += r;
	}
	return 0;
}

static int file_recv(struct omci_transport *t, uint8_t *buf, size_t cap, size_t *n)
{
	struct file_ctx *c;
	int rc;

	if (!t || !t->ctx || !buf || !n)
		return -1;
	if (cap < OMCI_FRAME_LEN)
		return -1;
	c = t->ctx;
	rc = read_exact(c->in, buf, OMCI_FRAME_LEN);
	if (rc != 0)
		return rc;
	*n = OMCI_FRAME_LEN;
	return 0;
}

static int file_send(struct omci_transport *t, const uint8_t *frame, size_t n)
{
	struct file_ctx *c;

	if (!t || !t->ctx || !frame)
		return -1;
	c = t->ctx;
	if (fwrite(frame, 1, n, c->out) != n)
		return -1;
	if (fflush(c->out) != 0)
		return -1;
	return 0;
}

int omci_file_transport_open(struct omci_transport *t, const char *in_path,
			     const char *out_path, char *err, size_t errlen)
{
	struct file_ctx *c;

	if (!t || !in_path || !out_path) {
		set_err(err, errlen, "empty frames path");
		return -1;
	}
	memset(t, 0, sizeof *t);
	c = calloc(1, sizeof *c);
	if (!c) {
		set_err(err, errlen, "out of memory");
		return -1;
	}
	c->in = fopen(in_path, "rb");
	if (!c->in) {
		set_err(err, errlen, "could not open the input");
		free(c);
		return -1;
	}
	c->out = fopen(out_path, "wb");
	if (!c->out) {
		set_err(err, errlen, "could not open the output");
		fclose(c->in);
		free(c);
		return -1;
	}
	t->recv = file_recv;
	t->send = file_send;
	t->ctx = c;
	return 0;
}

void omci_file_transport_close(struct omci_transport *t)
{
	struct file_ctx *c;

	if (!t || !t->ctx)
		return;
	c = t->ctx;
	if (c->in)
		fclose(c->in);
	if (c->out)
		fclose(c->out);
	free(c);
	t->ctx = NULL;
	t->recv = NULL;
	t->send = NULL;
}

static int mem_recv(struct omci_transport *t, uint8_t *buf, size_t cap, size_t *n)
{
	struct mem_ctx *c;

	if (!t || !t->ctx || !buf || !n)
		return -1;
	if (cap < OMCI_FRAME_LEN)
		return -1;
	c = t->ctx;
	if (c->in_pos >= c->in_len || c->in_len - c->in_pos < OMCI_FRAME_LEN)
		return 1;
	memcpy(buf, c->in + c->in_pos, OMCI_FRAME_LEN);
	c->in_pos += OMCI_FRAME_LEN;
	*n = OMCI_FRAME_LEN;
	return 0;
}

static int mem_send(struct omci_transport *t, const uint8_t *frame, size_t n)
{
	struct mem_ctx *c;
	size_t have;

	if (!t || !t->ctx || !frame)
		return -1;
	c = t->ctx;
	have = c->out_len ? *c->out_len : 0;
	if (!c->out || have > c->out_cap || n > c->out_cap - have)
		return -1;
	memcpy(c->out + have, frame, n);
	if (c->out_len)
		*c->out_len = have + n;
	return 0;
}

void omci_mem_transport_init(struct omci_transport *t, const uint8_t *in, size_t in_len,
			     uint8_t *out, size_t out_cap, size_t *out_len)
{
	struct mem_ctx *c;

	if (!t)
		return;
	memset(t, 0, sizeof *t);
	c = calloc(1, sizeof *c);
	if (!c)
		return;
	c->in = in;
	c->in_len = in ? in_len : 0;
	c->out = out;
	c->out_cap = out_cap;
	c->out_len = out_len;
	if (out_len)
		*out_len = 0;
	t->recv = mem_recv;
	t->send = mem_send;
	t->ctx = c;
}

static void mem_transport_close(struct omci_transport *t)
{
	if (!t || !t->ctx)
		return;
	free(t->ctx);
	t->ctx = NULL;
	t->recv = NULL;
	t->send = NULL;
}

int omci_serve(struct omci_mib *m, struct omci_transport *transport,
	       struct omci_sink *sink, const struct omci_integrity *ig)
{
	uint8_t inbuf[OMCI_RX_MAX];
	uint8_t out[OMCI_FRAME_LEN];

	if (!m || !transport || !transport->recv || !transport->send || !ig)
		return -1;
	for (;;) {
		size_t n = 0;
		int rc = transport->recv(transport, inbuf, sizeof inbuf, &n);

		if (rc == 1)
			return 0;
		if (rc == 2) /* no events (ioctl with timeout) */
			continue;
		if (rc != 0)
			return -1;
		if (n == 0)
			continue;
		if (!omci_handle_frame(m, inbuf, n, sink, ig, out))
			continue;
		if (transport->send(transport, out, OMCI_FRAME_LEN) != 0)
			return -1;
	}
}

void omci_mem_transport_close(struct omci_transport *t)
{
	mem_transport_close(t);
}
