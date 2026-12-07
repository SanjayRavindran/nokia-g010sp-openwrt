/* SPDX-License-Identifier: GPL-2.0-only OR BSD-2-Clause */
#ifndef OPTIC_APPLY_H
#define OPTIC_APPLY_H

struct cfgdb;

struct optic_apply_opts {
	const char *defaults;	/* default /etc/config/goi_defaults */
	const char *config;	/* default /etc/config/goi_config */
	const char *age;	/* laser age file, NULL: 0 */
	int tables;		/* also push the temperature tables */
	int init;		/* require all tables for worker-driven GOI init */
};

/* executes one optic command (cmd without arguments, args with a leading space) */
typedef int (*optic_exec_fn)(void *ctx, const char *cmd, const char *args);

struct cfgdb *optic_cfg_new(void);
int optic_cfg_load(struct cfgdb *db, const char *path);

/* 0 ok, 1 failure. Validates everything before the first command. */
int optic_config_apply(const struct optic_apply_opts *o, optic_exec_fn exec, void *ctx);

#endif
