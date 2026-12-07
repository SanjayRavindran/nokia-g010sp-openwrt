/* SPDX-License-Identifier: GPL-2.0-only OR BSD-2-Clause */
/*
 * Kernel 6.12 publishes this header as <falcon_irq.h>
 * (arch/mips/include/asm/mach-lantiq/falcon/falcon_irq.h).
 * It does not define FALCON_IRQ_PMA_*. The driver does not use those
 * hwirqs: probe stores the virq from platform_get_irq_byname.
 * See PORT_NOTES.md.
 */
#ifndef OPTIC_FALCON_FALCON_IRQ_H
#define OPTIC_FALCON_FALCON_IRQ_H

#include <falcon_irq.h>

#endif
