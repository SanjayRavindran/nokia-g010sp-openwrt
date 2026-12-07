/******************************************************************************

                               Copyright (c) 2011
                            Lantiq Deutschland GmbH

  For licensing information, see the file 'LICENSE' in the root folder of
  this software module.

******************************************************************************/

/** \file
   Device Driver, GPIO Module - Implementation
*/

/** \addtogroup MAPI_REFERENCE_GOI_INTERNAL Optical Interface API Reference - Internal
   @{
*/

/** \defgroup OPTIC_GPIO_INTERNAL GPIO Module - Internal
   @{
*/

#include "drv_optic_api.h"
#include "drv_optic_register.h"
#include "drv_optic_ll_gpio.h"

/*
 * The stick DT has no signal-detect-gpios. The 4.5.0 port number is
 * bank*100+pin and is not a gpiolib number. Do not request it.
 * PORT-TODO: signal-detect stays unavailable; this does not enable TX.
 * SFP tx-disable / tx-fault / los are claimed in probe with gpiod.
 */
enum optic_errorcode optic_ll_gpio_init ( const uint8_t signal_detect_port,
					  uint8_t *signal_detect_irq )
{
	(void)signal_detect_port;

	if (signal_detect_irq == NULL)
		return OPTIC_STATUS_ERR;

	*signal_detect_irq = 0;
	return OPTIC_STATUS_INIT_FAIL;
}

enum optic_errorcode optic_ll_gpio_exit ( const uint8_t signal_detect_port )
{
	(void)signal_detect_port;

	return OPTIC_STATUS_OK;
}

enum optic_errorcode optic_ll_gpio_signaldetect_get ( const uint8_t
						      signal_detect_port,
                                                      bool *sd )
{
	(void)signal_detect_port;

	if (sd == NULL)
		return OPTIC_STATUS_ERR;

	/* No pin: do not report signal-detect as present. */
	*sd = false;
	return OPTIC_STATUS_INIT_FAIL;
}


/*! @} */
/*! @} */
