/*
 * SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
 * Copyright (c) 2026 Cubicore - Robie Elliz Tizon (@RobieElliz)
 */
#ifndef _PEER_LINK_H
#define _PEER_LINK_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

void peer_link_init( void );

/* Main -> Basic: publish current WiFi credentials to sync to peer */
void peer_link_set_local_wifi_creds( const char* ssid, const char* password );

/* Update local health status reported in heartbeats */
void peer_link_set_local_health( bool wifi_ok, bool lns_ok );

/* Basic: wait until valid WiFi credentials are received from Main (blocks up to timeout_ms, 0 = forever) */
bool peer_link_wait_for_wifi_creds( char* ssid_out, size_t ssid_max, char* pass_out, size_t pass_max,
                                    uint32_t timeout_ms );

/* Main: query whether Basic peer heartbeat has been seen recently */
bool peer_link_is_peer_online( void );

#ifdef __cplusplus
}
#endif

#endif  // _PEER_LINK_H
