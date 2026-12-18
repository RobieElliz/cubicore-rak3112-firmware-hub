/*
 * SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
 * Copyright (c) 2026 Cubicore - Robie Elliz Tizon (@RobieElliz)
 */
#ifndef _STATUS_LED_H
#define _STATUS_LED_H

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum
{
    STATUS_LED_OFF = 0,
    STATUS_LED_BOOT,
    STATUS_LED_WIFI_CONNECTING,
    STATUS_LED_PROVISIONING,
    STATUS_LED_SYNCING_PEER,
    STATUS_LED_OPERATIONAL,
    STATUS_LED_OPERATIONAL_FALLBACK,
    STATUS_LED_ERROR,
} status_led_state_t;

void status_led_init( void );
void status_led_set_state( status_led_state_t state );
void status_led_set_peer_online( bool online );
void status_led_pulse_activity( void );

#ifdef __cplusplus
}
#endif

#endif  // _STATUS_LED_H
