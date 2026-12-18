/*
 * SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
 * Copyright (c) 2026 Cubicore - Robie Elliz Tizon (@RobieElliz)
 */
/*!
 * @file      rak3112_sx1262.h
 *
 * @brief     Interface specific to RAK3112 (Cubicore Devboard) ESP32-S3 + SX1262 module.
 */
#ifndef RAK3112_SX1262_H
#define RAK3112_SX1262_H

#ifdef __cplusplus
extern "C" {
#endif

/*
 * -----------------------------------------------------------------------------
 * --- DEPENDENCIES ------------------------------------------------------------
 */

#include <stdbool.h>
#include <stdint.h>
#include "smtc_shield_sx126x_types.h"

/*
 * -----------------------------------------------------------------------------
 * --- PUBLIC MACROS -----------------------------------------------------------
 */

#define RAK3112_SX1262_INSTANTIATE                                                              \
    {                                                                                           \
        .get_pa_pwr_cfg           = rak3112_sx1262_get_pa_pwr_cfg,                              \
        .is_dio2_set_as_rf_switch = rak3112_sx1262_is_dio2_set_as_rf_switch,                    \
        .get_reg_mode             = rak3112_sx1262_get_reg_mode,                                \
        .get_xosc_cfg             = rak3112_sx1262_get_xosc_cfg,                                \
        .get_pinout               = rak3112_sx1262_get_pinout,                                  \
        .get_capabilities         = rak3112_sx1262_get_capabilities,                            \
    }

/*
 * -----------------------------------------------------------------------------
 * --- PUBLIC FUNCTIONS PROTOTYPES ---------------------------------------------
 */

const smtc_shield_sx126x_pa_pwr_cfg_t* rak3112_sx1262_get_pa_pwr_cfg( const uint32_t rf_freq_in_hz,
                                                                      int8_t         expected_output_pwr_in_dbm );

bool rak3112_sx1262_is_dio2_set_as_rf_switch( void );

sx126x_reg_mod_t rak3112_sx1262_get_reg_mode( void );

const smtc_shield_sx126x_xosc_cfg_t* rak3112_sx1262_get_xosc_cfg( void );

const smtc_shield_sx126x_pinout_t* rak3112_sx1262_get_pinout( void );

const smtc_shield_sx126x_capabilities_t* rak3112_sx1262_get_capabilities( void );

#ifdef __cplusplus
}
#endif

#endif  // RAK3112_SX1262_H
