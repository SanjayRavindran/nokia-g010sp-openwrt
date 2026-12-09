/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Phase 1b-A (G12a): ME -> GPE tables through the 4.5.0 driver ioctls.
 *
 * The engine reconciles: every event (Create/Set/Delete/MIB reset) re-derives the
 * desired GPE state from the MIB and compares it with what was already written.
 * Only the differences are emitted, in dependency order (and reversed when
 * tearing down). If a step fails, the earlier ones of the same reconciliation are undone.
 * MEs whose pointer chain is not complete are deferred.
 *
 * All driver access goes through `struct gpe_io`; the tests use a fake driver.
 */
#ifndef OMCID_GPE_H
#define OMCID_GPE_H

#include <stddef.h>
#include <stdint.h>

#include "omci.h"

struct gpe_io {
	void *ctx;
	/* One driver ioctl: `cmd` is the FIO_GPE_*, `data`/`len` the structure.
	 * 0 ok, -1 error (errno or driver error). */
	int (*xchg)(void *ctx, unsigned long cmd, void *data, size_t len);
};

struct omci_gpe;

struct omci_gpe *omci_gpe_new(const struct gpe_io *io);
/* Does not tear down the hardware. */
void omci_gpe_free(struct omci_gpe *g);

/* Installs the engine as the MIB hook (Create/Set/Delete/MIB reset). */
void omci_gpe_attach(struct omci_gpe *g, struct omci_mib *m);

/* Reconciles the GPE with the MIB. Returns an OMCI result code (0 = success). */
int omci_gpe_sync(struct omci_gpe *g, const struct omci_mib *m);

/* Enables/disables the internal voice port 47/259 (host BP, LAN 4).
 * Off by default: the engine does not create BP 4 unless this is 1 before
 * the reconciliation. If it stays on, it is materialised when provisioning
 * completes and restored after every MIB reset. */
void omci_gpe_voice_enable(struct omci_gpe *g, int on);

/* What the daemon calls when it creates the engine.
 * voice_on: --voice-bp (UCI omcid.main.voice_bp or gpon_voice.settings.voice_bp).
 * drop_stale: the driver was already up (respawn: gpe_init was not repeated) and
 * voice is off. `have` starts empty, so the reconciliation does not see the
 * previous process's BP 4 / LAN 4. They are read and, if valid is 1, valid=0 is
 * written. With voice on they are left alone. On a cold start (drop_stale=0)
 * nothing is read: gpe_init already left the entries empty.
 * 0 ok, -1 if an ioctl of that sweep failed. */
int omci_gpe_arm(struct omci_gpe *g, int voice_on, int drop_stale);

/* Counters for tests and the log. */
struct omci_gpe_stats {
	unsigned ioctls;
	unsigned syncs;
	unsigned failures;
	unsigned undone;
	unsigned items;
	unsigned writes;   /* write ioctls issued to the driver (total) */
	unsigned blocked;  /* writes/reconciliations skipped because of the limit */
	int degraded;      /* 1: limit exceeded, the engine no longer applies anything */
};
void omci_gpe_stats(const struct omci_gpe *g, struct omci_gpe_stats *s);

/* Write rate limit (safety: repeated writes hung the SGMII).
 * More than `max_writes` write ioctls inside a window of `window_s`
 * seconds temporarily blocks further writes until the window elapses:
 * the offending write returns PROCESSING_ERROR and recovers cleanly on the
 * next window once `window_s` seconds have passed. max_writes = 0 disables. */
#define GPE_DEF_MAX_WRITES 256
#define GPE_DEF_WINDOW_S 60
/* Physical LAN of PPTP UNI 0x0101 (-1 = instance - 1, as the stock firmware does). */
void omci_gpe_set_data_lan(int lan);
int omci_gpe_data_lan(void);
void omci_gpe_set_limit(struct omci_gpe *g, unsigned max_writes, unsigned window_s);
/* Monotonic clock in ms (CLOCK_MONOTONIC by default); injectable for tests. */
void omci_gpe_set_clock(struct omci_gpe *g, int64_t (*now_ms)(void *), void *ctx);
/* Engine event log line (degradation). */
void omci_gpe_set_sink(struct omci_gpe *g, struct omci_sink *sink);

/* Pool-index lookup helpers for PM counters (returns 0 on hit, -1 if absent). */
int omci_gpe_bridge_idx(const struct omci_gpe *g, uint16_t me_id, uint32_t *out);
int omci_gpe_bp_idx(const struct omci_gpe *g, uint16_t me_id, uint32_t *out);

/* Real transport: ioctl on an already open fd (/dev/onu0). Every ioctl goes through
 * struct fio_exchange (the driver always reads one). Does not close the fd. */
void omci_gpe_io_fd(struct gpe_io *io, int *fd_slot);

#endif
