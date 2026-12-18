/*
 * SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
 * Copyright (c) 2026 Cubicore - Robie Elliz Tizon (@RobieElliz)
 */
#ifndef WAN_MGR_H
#define WAN_MGR_H

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"
#include "lte_backhaul.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum
{
    WAN_ACTIVE_NONE = 0,
    WAN_ACTIVE_LTE,
    WAN_ACTIVE_WIFI
} wan_active_t;

typedef struct
{
    wan_active_t active;
    bool         lte_connected;
    bool         wifi_connected;
    bool         provisioning;
} wan_mgr_status_t;

void         wan_mgr_init( void );
void         wan_mgr_set_prov_request( bool reset_provisioning );
void         wan_mgr_start( void );
bool         wan_mgr_wait_ready( uint32_t timeout_ms );
wan_active_t wan_mgr_get_active( void );
void         wan_mgr_get_status( wan_mgr_status_t* out );
void         wan_mgr_set_custom_apn( const char* apn );

#ifdef __cplusplus
}
#endif

#endif  // WAN_MGR_H
