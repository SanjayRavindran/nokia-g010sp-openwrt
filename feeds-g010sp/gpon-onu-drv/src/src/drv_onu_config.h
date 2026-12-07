/******************************************************************************

                               Copyright (c) 2012
                            Lantiq Deutschland GmbH

  For licensing information, see the file 'LICENSE' in the root folder of
  this software module.

******************************************************************************/
#ifndef _GPON_ONU_CONFIG_H
#define _GPON_ONU_CONFIG_H

/*
 * Hand-written stand-in for the autoconf header. Flags match the 4.5.0
 * OpenWrt package defaults (config/Config.in): CLI, CLI dump, procfs,
 * debug, COP debug and SCE debug on; device PSB98030 (configure.in
 * automatic default, Falcon A2x); four LAN UNI. No remote ONU, no event
 * logger (that needs el_log_macros.h), no userspace library, no
 * simulation, no TOD-on-ASC1, no debug symbol export.
 * CONFIG_WITH_FALCON_A2X, LINUX and HAVE_CONFIG_H come from Kbuild.
 */

/* compile for linux kernel */
#define ENABLE_LINUX

/* Command Line Interface */
#define INCLUDE_CLI_SUPPORT

/* Command Line Interface Dump */
#define INCLUDE_CLI_DUMP_SUPPORT

/* Debug Support */
#define INCLUDE_DEBUG_SUPPORT

/* COP debug */
#define INCLUDE_COP_DEBUG

/* SCE debug */
#define INCLUDE_SCE_DEBUG

/* proc filesystem */
#define INCLUDE_PROCFS_SUPPORT

/* Selected device type */
#define ONU_DEVICE_PSB980xx ONU_DEVICE_PSB98030

/* Maximum number of supported LAN ports */
#define ONU_MAX_ETH_UNI 4

/* Name of package */
#define PACKAGE "gpon_onu_drv"

/* Version number of package */
#define PACKAGE_VERSION "4.5.0"
#define VERSION "4.5.0"

#endif /* _GPON_ONU_CONFIG_H */
