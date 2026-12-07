/* SPDX-License-Identifier: GPL-2.0-only */
/*
  * The only path that opens a device. The tests do not call it.
  * The structs and ioctl numbers come from the feed's dual BSD/GPL
  * 4.5.0 headers. There are no hand-made copies.
  *
  * gpe_omci_send transmits param->length and the comment on
  * gpe_omci_msg says the CRC does not fit. 4 is subtracted. Who appends
  * the trailer has not been measured (PORT-TODO).
  */
#include "omci.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include "drv_onu_std_defs.h"
#include "drv_onu_interface.h"
#include "drv_onu_resource.h"
#include "drv_onu_common_interface.h"
#include "drv_onu_ploam_interface.h"
#include "drv_onu_gpe_interface.h"
#include "drv_onu_gtc_interface.h"
#include "drv_onu_event_interface.h"

_Static_assert(ONU_GPE_MAX_OMCI_FRAME_LENGTH == 1980, "OMCI header limit");
_Static_assert(sizeof(struct gpe_omci_msg) == 4u + ONU_GPE_MAX_OMCI_FRAME_LENGTH,
	       "gpe_omci_msg");
_Static_assert(offsetof(struct gpe_omci_msg, length) == 0, "length");
_Static_assert(offsetof(struct gpe_omci_msg, message) == 4, "message");
_Static_assert(sizeof(struct onu_fifo_header) == 8, "fifo header");
_Static_assert(offsetof(struct onu_fifo_header, id) == 0, "fifo id");
_Static_assert(offsetof(struct onu_fifo_header, len) == 4, "fifo len");
_Static_assert(sizeof(struct onu_event_mask) == 4, "event mask");
_Static_assert(offsetof(struct onu_event_mask, val) == 0, "mask val");
_Static_assert(sizeof(union onu_fifo_opt_data) >= sizeof(struct gpe_omci_msg),
	       "the FIFO union covers the OMCI");
_Static_assert(offsetof(struct onu_fifo_data, data) == sizeof(struct onu_fifo_header),
	       "payload right after the header");
_Static_assert(offsetof(struct fio_exchange, error) == 0, "ex.error");
_Static_assert(offsetof(struct fio_exchange, length) == 4, "ex.length");
_Static_assert(offsetof(struct fio_exchange, p_data) == 8, "ex.p_data");
_Static_assert(sizeof(struct fio_exchange) == 8u + sizeof(void *), "fio_exchange");
_Static_assert(ONU_EVENT_OMCI_RECEIVE == 4, "evento OMCI");
_Static_assert(GPE_MAGIC == 4, "GPE magic");
_Static_assert(ONU_EVENT_MAGIC == 2, "event magic");
_Static_assert(FIO_GPE_OMCI_SEND == _IOW(GPE_MAGIC, 0x2A, struct gpe_omci_msg),
	       "FIO_GPE_OMCI_SEND");
_Static_assert(FIO_ONU_EVENT_FIFO == _IOR(ONU_EVENT_MAGIC, 200, struct onu_fifo_header),
	       "FIO_ONU_EVENT_FIFO");
_Static_assert(FIO_ONU_EVENT_ENABLE_SET == _IOW(ONU_EVENT_MAGIC, 201, struct onu_event_mask),
	       "FIO_ONU_EVENT_ENABLE_SET");
_Static_assert(FIO_ONU_EVENT_ENABLE_GET == _IOR(ONU_EVENT_MAGIC, 202, struct onu_event_mask),
	       "FIO_ONU_EVENT_ENABLE_GET");

struct ioctl_ctx {
	int fd;
	int owns_fd;
};

static void set_err(char *err, size_t errlen, const char *msg)
{
	if (!err || errlen == 0)
		return;
	snprintf(err, errlen, "%s", msg ? msg : "error");
}

static int exchange(int fd, unsigned long cmd, void *data, size_t len,
		    int *error, uint32_t *copied)
{
	struct fio_exchange ex;

	if (len > UINT32_MAX)
		return -1;
	memset(&ex, 0, sizeof ex);
	ex.length = (uint32_t)len;
	ex.p_data = data;
	if (ioctl(fd, cmd, &ex) < 0)
		return -1;
	if (error)
		*error = ex.error;
	if (copied)
		*copied = ex.length;
	return 0;
}

static int enable_omci(int fd, char *err, size_t errlen)
{
	struct onu_event_mask mask;
	int error = 0;

	memset(&mask, 0, sizeof mask);
	mask.val = 1u << ONU_EVENT_OMCI_RECEIVE;
	if (exchange(fd, FIO_ONU_EVENT_ENABLE_SET, &mask, sizeof mask, &error, NULL) != 0) {
		set_err(err, errlen, "the OMCI FIFO enable ioctl failed");
		return -1;
	}
	if (error != 0) {
		set_err(err, errlen, "the driver rejected the OMCI FIFO");
		return -1;
	}
	return 0;
}

/* 0 readable; 2 no events (timeout or signal: the caller looks at its flags);
  * -1 error. */
static int wait_readable(int fd)
{
	struct pollfd pfd;
	int rc;

	memset(&pfd, 0, sizeof pfd);
	pfd.fd = fd;
	pfd.events = POLLIN;
	rc = poll(&pfd, 1, 1000);
	if (rc < 0)
		return errno == EINTR ? 2 : -1;
	if (rc == 0)
		return 2;
	return (pfd.revents & POLLIN) ? 0 : 2;
}

static int read_omci(int fd, uint8_t *buf, size_t cap, size_t *n)
{
	struct onu_fifo_data fifo;
	int error = 0;
	uint32_t copied = 0;

	for (;;) {
		uint32_t msg_len = 0;
		size_t available;
		size_t take;
		const uint8_t *message;

		memset(&fifo, 0, sizeof fifo);
		if (exchange(fd, FIO_ONU_EVENT_FIFO, &fifo, sizeof fifo, &error, &copied) != 0)
			return -1;
		/* -1: FIFO empty. 1: overflow, but the element was copied. */
		if (error < 0) {
			int w = wait_readable(fd);

			if (w == 2) {
				*n = 0;
				return 2;
			}
			if (w != 0)
				return -1;
			continue;
		}
		if (error != 0 && error != 1)
			return -1;
		if (copied < sizeof(struct onu_fifo_header) || copied > sizeof fifo)
			return -1;
		if (fifo.header.id != ONU_EVENT_OMCI_RECEIVE)
			continue;
		available = (size_t)copied - sizeof(struct onu_fifo_header);
		take = fifo.header.len;
		if (take > available)
			take = available;
		if (take < sizeof(uint32_t))
			continue;
		/* length is gpe_omci_msg's native u32 (not big-endian). */
		memcpy(&msg_len,
		       (const uint8_t *)&fifo + offsetof(struct onu_fifo_data, data),
		       sizeof msg_len);
		message = (const uint8_t *)&fifo + offsetof(struct onu_fifo_data, data) +
			  sizeof msg_len;
		take -= sizeof msg_len;
		if ((size_t)msg_len < take)
			take = msg_len;
		if (take > cap)
			take = cap;
		if (take && buf)
			memcpy(buf, message, take);
		*n = take;
		return 0;
	}
}

static int ioctl_recv(struct omci_transport *t, uint8_t *buf, size_t cap, size_t *n)
{
	struct ioctl_ctx *c;

	if (!t || !t->ctx || !buf || !n)
		return -1;
	c = t->ctx;
	return read_omci(c->fd, buf, cap, n);
}

static int ioctl_send(struct omci_transport *t, const uint8_t *frame, size_t n)
{
	struct ioctl_ctx *c;
	struct gpe_omci_msg msg;
	size_t copy_len;
	int error = 0;

	if (!t || !t->ctx || !frame)
		return -1;
	c = t->ctx;
	memset(&msg, 0, sizeof msg);
	copy_len = n;
	if (copy_len > ONU_GPE_MAX_OMCI_FRAME_LENGTH)
		copy_len = ONU_GPE_MAX_OMCI_FRAME_LENGTH;
	if (copy_len)
		memcpy(msg.message, frame, copy_len);
	msg.length = (uint32_t)(copy_len >= 4 ? copy_len - 4 : 0);
	if (exchange(c->fd, FIO_GPE_OMCI_SEND, &msg, sizeof msg, &error, NULL) != 0)
		return -1;
	if (error != 0)
		return -1;
	return 0;
}

int omci_ioctl_transport_open(struct omci_transport *t, const char *path,
			      char *err, size_t errlen)
{
	struct ioctl_ctx *c;
	int fd;

	if (!t || !path || path[0] == '\0') {
		set_err(err, errlen, "device path missing");
		return -1;
	}
	memset(t, 0, sizeof *t);
	fd = open(path, O_RDWR | O_CLOEXEC);
	if (fd < 0) {
		set_err(err, errlen, "could not open the device");
		return -1;
	}
	if (enable_omci(fd, err, errlen) != 0) {
		close(fd);
		return -1;
	}
	c = calloc(1, sizeof *c);
	if (!c) {
		close(fd);
		set_err(err, errlen, "out of memory");
		return -1;
	}
	c->fd = fd;
	c->owns_fd = 1;
	t->recv = ioctl_recv;
	t->send = ioctl_send;
	t->ctx = c;
	return 0;
}

/* Uses an already open fd (and already enabled for OMCI by init_ioctl.c). The fd
  * still belongs to whoever opened it. */
int omci_ioctl_transport_attach(struct omci_transport *t, int fd)
{
	struct ioctl_ctx *c;

	if (!t || fd < 0)
		return -1;
	memset(t, 0, sizeof *t);
	c = calloc(1, sizeof *c);
	if (!c)
		return -1;
	c->fd = fd;
	t->recv = ioctl_recv;
	t->send = ioctl_send;
	t->ctx = c;
	return 0;
}

void omci_ioctl_transport_close(struct omci_transport *t)
{
	struct ioctl_ctx *c;

	if (!t || !t->ctx)
		return;
	c = t->ctx;
	if (c->fd >= 0 && c->owns_fd)
		close(c->fd);
	free(c);
	t->ctx = NULL;
	t->recv = NULL;
	t->send = NULL;
}
