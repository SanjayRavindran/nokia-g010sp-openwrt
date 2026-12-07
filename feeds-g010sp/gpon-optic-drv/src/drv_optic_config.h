/******************************************************************************

                               Copyright (c) 2011
                            Lantiq Deutschland GmbH

  For licensing information, see the file 'LICENSE' in the root folder of
  this software module.

******************************************************************************/
#ifndef _GPON_OPTIC_CONFIG_H
#define _GPON_OPTIC_CONFIG_H

/*
 * Hand-written stand-in for the autoconf header. Flags match the 4.5.0
 * OpenWrt package defaults: CLI, procfs and debug on; no remote ONU, no
 * event logger, no userspace library, no register simulation.
 * CONFIG_WITH_FALCON_A2X, LINUX and HAVE_CONFIG_H come from Kbuild.
 */

/* compile for linux kernel */
#define ENABLE_LINUX

/* Command Line Interface */
#define INCLUDE_CLI_SUPPORT

/* Debug Support */
#define INCLUDE_DEBUG_SUPPORT

/* proc filesystem */
#define INCLUDE_PROCFS_SUPPORT

/* Name of package */
#define PACKAGE "gpon_optic_drv"

/* Version number of package */
#define PACKAGE_VERSION "4.5.0"
#define VERSION "4.5.0"

#endif /* _GPON_OPTIC_CONFIG_H */
