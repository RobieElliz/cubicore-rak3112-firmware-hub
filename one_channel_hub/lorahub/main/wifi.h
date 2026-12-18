/*______                              _
 / _____)             _              | |
( (____  _____ ____ _| |_ _____  ____| |__
 \____ \| ___ |    (_   _) ___ |/ ___)  _ \
 _____) ) ____| | | || |_| ____( (___| | | |
(______/|_____)_|_|_| \__)_____)\____)_| |_|
  (C)2024 Semtech

Description:
    LoRaHub Packet Forwarder WiFi helpers definitions

License: Revised BSD License, see LICENSE.TXT file include in the project
*/

#ifndef _PKTFWD_WIFI_H
#define _PKTFWD_WIFI_H

/* -------------------------------------------------------------------------- */
/* --- DEPENDENCIES --------------------------------------------------------- */

#include <stdint.h>  /* C99 types */
#include <stdbool.h> /* bool type */
#include "esp_err.h"
#include "esp_netif.h"

/* -------------------------------------------------------------------------- */
/* --- PUBLIC MACROS -------------------------------------------------------- */

/* -------------------------------------------------------------------------- */
/* --- PUBLIC CONSTANTS ----------------------------------------------------- */

/* -------------------------------------------------------------------------- */
/* --- PUBLIC TYPES --------------------------------------------------------- */

typedef enum
{
    WIFI_STATUS_UNKNOWN,
    WIFI_STATUS_CONNECTED,
    WIFI_STATUS_DISCONNECTED
} wifi_status_t;

/* -------------------------------------------------------------------------- */
/* --- PUBLIC FUNCTIONS PROTOTYPES ------------------------------------------ */

int wifi_sta_init( bool reset_provisioning );

int wifi_get_mac_address( uint8_t mac_address[6] );

wifi_status_t wifi_get_status( void );

#if defined( CONFIG_CUBICORE_WAN_LTE )
typedef void ( *wifi_fb_event_cb_t )( bool connected );

void         wifi_fb_init( void );
bool         wifi_fb_has_stored_creds( void );
esp_err_t    wifi_fb_connect( void );
void         wifi_fb_disconnect( void );
bool         wifi_fb_is_connected( void );
void         wifi_fb_start_provisioning( bool reset_provisioning );
bool         wifi_fb_is_provisioning( void );
esp_netif_t* wifi_fb_get_netif( void );
void         wifi_fb_set_event_cb( wifi_fb_event_cb_t cb );
#endif

#endif  // _PKTFWD_WIFI_H

/* --- EOF ------------------------------------------------------------------ */