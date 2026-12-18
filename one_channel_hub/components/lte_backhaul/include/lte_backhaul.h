/*
 * SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
 * Copyright (c) 2026 Cubicore - Robie Elliz Tizon (@RobieElliz)
 */
#ifndef LTE_BACKHAUL_H
#define LTE_BACKHAUL_H

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"
#include "esp_netif.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum
{
    LTE_STATE_STOPPED = 0,
    LTE_STATE_INIT,
    LTE_STATE_SEARCHING,
    LTE_STATE_DIALING,
    LTE_STATE_CONNECTED,
    LTE_STATE_RECOVERING,
    LTE_STATE_ERROR
} lte_state_t;

typedef void ( *lte_event_cb_t )( void* arg );

typedef struct
{
    int         uart_num;
    int         tx_gpio;
    int         rx_gpio;
    int         baud;
    lte_event_cb_t on_got_ip;
    lte_event_cb_t on_lost_ip;
    void*          cb_arg;
} lte_config_t;

typedef struct
{
    lte_state_t    state;
    bool           connected;
    esp_ip4_addr_t ip;
    esp_ip4_addr_t netmask;
    esp_ip4_addr_t gw;
    char           carrier[48];
    char           band[24];
    char           apn[64];
    char           imei[24];
    char           iccid[24];
    char           imsi[20];
    int            csq;
    int            rssi_dbm;
    int            rsrp_dbm;
    float          rsrq_db;
    int            cereg;
    uint32_t       rx_bytes;
    uint32_t       tx_bytes;
} lte_status_t;

esp_err_t lte_backhaul_init( const lte_config_t* cfg );
void      lte_backhaul_start( void );
void      lte_backhaul_get_status( lte_status_t* out );
bool      lte_backhaul_is_connected( void );
esp_netif_t* lte_backhaul_get_netif( void );
void      lte_backhaul_set_custom_apn( const char* apn );
void      lte_backhaul_request_reconnect( void );

#ifdef __cplusplus
}
#endif

#endif  // LTE_BACKHAUL_H
