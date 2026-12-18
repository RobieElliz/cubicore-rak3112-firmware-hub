/*
 * SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
 * Copyright (c) 2026 Cubicore - Robie Elliz Tizon (@RobieElliz)
 */
/**
 * @file wifi_fb.c
 * @brief Non-blocking Wi-Fi STA fallback + BLE provisioning for the RAK3112 Single Channel LTE hub.
 *
 * Only compiled when CONFIG_CUBICORE_WAN_LTE is enabled (replaces wifi.c for that target).
 */

#include "sdkconfig.h"
#include "wifi.h"

#if defined( CONFIG_CUBICORE_WAN_LTE )

#include <string.h>

#include <freertos/FreeRTOS.h>
#include <freertos/event_groups.h>
#include <freertos/task.h>

#include <esp_event.h>
#include <esp_log.h>
#include <esp_mac.h>
#include <esp_netif.h>
#include <esp_wifi.h>

#if CONFIG_WIFI_PROV_OVER_BLE
#include <wifi_provisioning/manager.h>
#include <wifi_provisioning/scheme_ble.h>
#endif

#include "status_led.h"

#define TAG_WIFI_FB "wifi_fb"

#if CONFIG_WIFI_PROV_OVER_BLE
#define EXAMPLE_PROV_SEC2_USERNAME "wifiprov"
#define EXAMPLE_PROV_SEC2_PWD      "abcd1234"

static const char sec2_salt[] = { 0x03, 0x6e, 0xe0, 0xc7, 0xbc, 0xb9, 0xed, 0xa8,
                                  0x4c, 0x9e, 0xac, 0x97, 0xd9, 0x3d, 0xec, 0xf4 };

static const char sec2_verifier[] = {
    0x7c, 0x7c, 0x85, 0x47, 0x65, 0x08, 0x94, 0x6d, 0xd6, 0x36, 0xaf, 0x37, 0xd7, 0xe8, 0x91, 0x43, 0x78, 0xcf, 0xfd,
    0x61, 0x6c, 0x59, 0xd2, 0xf8, 0x39, 0x08, 0x12, 0x72, 0x38, 0xde, 0x9e, 0x24, 0xa4, 0x70, 0x26, 0x1c, 0xdf, 0xa9,
    0x03, 0xc2, 0xb2, 0x70, 0xe7, 0xb1, 0x32, 0x24, 0xda, 0x11, 0x1d, 0x97, 0x18, 0xdc, 0x60, 0x72, 0x08, 0xcc, 0x9a,
    0xc9, 0x0c, 0x48, 0x27, 0xe2, 0xae, 0x89, 0xaa, 0x16, 0x25, 0xb8, 0x04, 0xd2, 0x1a, 0x9b, 0x3a, 0x8f, 0x37, 0xf6,
    0xe4, 0x3a, 0x71, 0x2e, 0xe1, 0x27, 0x86, 0x6e, 0xad, 0xce, 0x28, 0xff, 0x54, 0x46, 0x60, 0x1f, 0xb9, 0x96, 0x87,
    0xdc, 0x57, 0x40, 0xa7, 0xd4, 0x6c, 0xc9, 0x77, 0x54, 0xdc, 0x16, 0x82, 0xf0, 0xed, 0x35, 0x6a, 0xc4, 0x70, 0xad,
    0x3d, 0x90, 0xb5, 0x81, 0x94, 0x70, 0xd7, 0xbc, 0x65, 0xb2, 0xd5, 0x18, 0xe0, 0x2e, 0xc3, 0xa5, 0xf9, 0x68, 0xdd,
    0x64, 0x7b, 0xb8, 0xb7, 0x3c, 0x9c, 0xfc, 0x00, 0xd8, 0x71, 0x7e, 0xb7, 0x9a, 0x7c, 0xb1, 0xb7, 0xc2, 0xc3, 0x18,
    0x34, 0x29, 0x32, 0x43, 0x3e, 0x00, 0x99, 0xe9, 0x82, 0x94, 0xe3, 0xd8, 0x2a, 0xb0, 0x96, 0x29, 0xb7, 0xdf, 0x0e,
    0x5f, 0x08, 0x33, 0x40, 0x76, 0x52, 0x91, 0x32, 0x00, 0x9f, 0x97, 0x2c, 0x89, 0x6c, 0x39, 0x1e, 0xc8, 0x28, 0x05,
    0x44, 0x17, 0x3f, 0x68, 0x02, 0x8a, 0x9f, 0x44, 0x61, 0xd1, 0xf5, 0xa1, 0x7e, 0x5a, 0x70, 0xd2, 0xc7, 0x23, 0x81,
    0xcb, 0x38, 0x68, 0xe4, 0x2c, 0x20, 0xbc, 0x40, 0x57, 0x76, 0x17, 0xbd, 0x08, 0xb8, 0x96, 0xbc, 0x26, 0xeb, 0x32,
    0x46, 0x69, 0x35, 0x05, 0x8c, 0x15, 0x70, 0xd9, 0x1b, 0xe9, 0xbe, 0xcc, 0xa9, 0x38, 0xa6, 0x67, 0xf0, 0xad, 0x50,
    0x13, 0x19, 0x72, 0x64, 0xbf, 0x52, 0xc2, 0x34, 0xe2, 0x1b, 0x11, 0x79, 0x74, 0x72, 0xbd, 0x34, 0x5b, 0xb1, 0xe2,
    0xfd, 0x66, 0x73, 0xfe, 0x71, 0x64, 0x74, 0xd0, 0x4e, 0xbc, 0x51, 0x24, 0x19, 0x40, 0x87, 0x0e, 0x92, 0x40, 0xe6,
    0x21, 0xe7, 0x2d, 0x4e, 0x37, 0x76, 0x2f, 0x2e, 0xe2, 0x68, 0xc7, 0x89, 0xe8, 0x32, 0x13, 0x42, 0x06, 0x84, 0x84,
    0x53, 0x4a, 0xb3, 0x0c, 0x1b, 0x4c, 0x8d, 0x1c, 0x51, 0x97, 0x19, 0xab, 0xae, 0x77, 0xff, 0xdb, 0xec, 0xf0, 0x10,
    0x95, 0x34, 0x33, 0x6b, 0xcb, 0x3e, 0x84, 0x0f, 0xb9, 0xd8, 0x5f, 0xb8, 0xa0, 0xb8, 0x55, 0x53, 0x3e, 0x70, 0xf7,
    0x18, 0xf5, 0xce, 0x7b, 0x4e, 0xbf, 0x27, 0xce, 0xce, 0xa8, 0xb3, 0xbe, 0x40, 0xc5, 0xc5, 0x32, 0x29, 0x3e, 0x71,
    0x64, 0x9e, 0xde, 0x8c, 0xf6, 0x75, 0xa1, 0xe6, 0xf6, 0x53, 0xc8, 0x31, 0xa8, 0x78, 0xde, 0x50, 0x40, 0xf7, 0x62,
    0xde, 0x36, 0xb2, 0xba
};
#endif  // CONFIG_WIFI_PROV_OVER_BLE

static esp_netif_t*     s_sta_netif     = NULL;
static wifi_status_t    s_fb_status     = WIFI_STATUS_UNKNOWN;
static wifi_fb_event_cb_t s_fb_cb       = NULL;
static bool             s_fb_inited     = false;
static bool             s_fb_started    = false;
static bool             s_connect_req   = false;
static bool             s_prov_active   = false;
static bool             s_prov_mgr_inited = false;
static bool             s_prov_finished = false;
static int              s_retry_num     = 0;

#if CONFIG_WIFI_PROV_OVER_BLE
static void get_device_service_name( char* service_name, size_t max )
{
    uint8_t     eth_mac[6];
    const char* ssid_prefix = "LRHB_";
    esp_wifi_get_mac( WIFI_IF_STA, eth_mac );
    snprintf( service_name, max, "%s%02X%02X%02X", ssid_prefix, eth_mac[3], eth_mac[4], eth_mac[5] );
}

static esp_err_t custom_prov_data_handler( uint32_t session_id, const uint8_t* inbuf, ssize_t inlen, uint8_t** outbuf,
                                           ssize_t* outlen, void* priv_data )
{
    ( void ) session_id;
    ( void ) priv_data;
    if( inbuf )
        ESP_LOGI( TAG_WIFI_FB, "Prov custom data: %.*s", ( int ) inlen, ( const char* ) inbuf );
    char response[] = "SUCCESS";
    *outbuf         = ( uint8_t* ) strdup( response );
    if( *outbuf == NULL )
        return ESP_ERR_NO_MEM;
    *outlen = strlen( response ) + 1;
    return ESP_OK;
}

static void get_sec2_salt( const char** salt, uint16_t* salt_len )
{
    *salt     = sec2_salt;
    *salt_len = sizeof( sec2_salt );
}

static void get_sec2_verifier( const char** verifier, uint16_t* verifier_len )
{
    *verifier     = sec2_verifier;
    *verifier_len = sizeof( sec2_verifier );
}
#endif

static void fb_notify( bool connected )
{
    if( s_fb_cb )
        s_fb_cb( connected );
}

static void fb_event_handler( void* arg, esp_event_base_t event_base, int32_t event_id, void* event_data )
{
    ( void ) arg;
    if( event_base == WIFI_EVENT && event_id == WIFI_EVENT_STA_START )
    {
        if( s_connect_req )
            esp_wifi_connect( );
    }
    else if( event_base == WIFI_EVENT && event_id == WIFI_EVENT_STA_DISCONNECTED )
    {
        wifi_event_sta_disconnected_t* ev = ( wifi_event_sta_disconnected_t* ) event_data;
        ESP_LOGW( TAG_WIFI_FB, "Wi-Fi disconnected (reason %u)", ev ? ev->reason : 0 );
        s_fb_status = WIFI_STATUS_DISCONNECTED;
        if( s_connect_req && s_retry_num < CONFIG_WIFI_CONNECT_MAXIMUM_RETRY )
        {
            s_retry_num++;
            ESP_LOGI( TAG_WIFI_FB, "Wi-Fi reconnect retry %d/%d", s_retry_num, CONFIG_WIFI_CONNECT_MAXIMUM_RETRY );
            esp_wifi_connect( );
        }
        else if( s_connect_req )
        {
            s_connect_req = false;
            s_fb_status   = WIFI_STATUS_DISCONNECTED;
            fb_notify( false );
        }
    }
    else if( event_base == WIFI_EVENT && event_id == WIFI_EVENT_STA_CONNECTED )
    {
        ESP_LOGI( TAG_WIFI_FB, "Wi-Fi STA associated" );
    }
    else if( event_base == IP_EVENT && event_id == IP_EVENT_STA_GOT_IP )
    {
        ip_event_got_ip_t* ev = ( ip_event_got_ip_t* ) event_data;
        s_retry_num   = 0;
        s_fb_status   = WIFI_STATUS_CONNECTED;
        ESP_LOGI( TAG_WIFI_FB, "Wi-Fi fallback got IP: " IPSTR, IP2STR( &ev->ip_info.ip ) );
        fb_notify( true );
    }
#if CONFIG_WIFI_PROV_OVER_BLE
    else if( event_base == WIFI_PROV_EVENT )
    {
        switch( event_id )
        {
        case WIFI_PROV_START:
            ESP_LOGI( TAG_WIFI_FB, "BLE provisioning started" );
            status_led_set_state( STATUS_LED_PROVISIONING );
            break;
        case WIFI_PROV_CRED_RECV:
            ESP_LOGI( TAG_WIFI_FB, "Received fallback Wi-Fi credentials" );
            status_led_set_state( STATUS_LED_WIFI_CONNECTING );
            break;
        case WIFI_PROV_CRED_FAIL:
            ESP_LOGE( TAG_WIFI_FB, "Provisioning failed; resetting state machine" );
            wifi_prov_mgr_reset_sm_state_on_failure( );
            status_led_set_state( STATUS_LED_PROVISIONING );
            break;
        case WIFI_PROV_CRED_SUCCESS:
            ESP_LOGI( TAG_WIFI_FB, "Provisioning successful" );
            break;
        case WIFI_PROV_END:
            wifi_prov_mgr_deinit( );
            s_prov_mgr_inited = false;
            s_prov_active     = false;
            s_prov_finished   = true;
            ESP_LOGI( TAG_WIFI_FB, "Provisioning ended" );
            break;
        default:
            break;
        }
    }
    else if( event_base == PROTOCOMM_TRANSPORT_BLE_EVENT )
    {
        if( event_id == PROTOCOMM_TRANSPORT_BLE_CONNECTED )
            ESP_LOGI( TAG_WIFI_FB, "BLE transport connected" );
        else if( event_id == PROTOCOMM_TRANSPORT_BLE_DISCONNECTED )
            ESP_LOGI( TAG_WIFI_FB, "BLE transport disconnected" );
    }
#endif
}

void wifi_fb_init( void )
{
    if( s_fb_inited )
        return;

    esp_err_t err = esp_event_loop_create_default( );
    if( err != ESP_OK && err != ESP_ERR_INVALID_STATE )
    {
        ESP_LOGE( TAG_WIFI_FB, "esp_event_loop_create_default failed: %s", esp_err_to_name( err ) );
        return;
    }

    ESP_ERROR_CHECK( esp_event_handler_register( WIFI_EVENT, ESP_EVENT_ANY_ID, &fb_event_handler, NULL ) );
    ESP_ERROR_CHECK( esp_event_handler_register( IP_EVENT, IP_EVENT_STA_GOT_IP, &fb_event_handler, NULL ) );
#if CONFIG_WIFI_PROV_OVER_BLE
    ESP_ERROR_CHECK( esp_event_handler_register( WIFI_PROV_EVENT, ESP_EVENT_ANY_ID, &fb_event_handler, NULL ) );
    ESP_ERROR_CHECK( esp_event_handler_register( PROTOCOMM_TRANSPORT_BLE_EVENT, ESP_EVENT_ANY_ID, &fb_event_handler, NULL ) );
#endif

    s_sta_netif = esp_netif_create_default_wifi_sta( );

    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT( );
    err                    = esp_wifi_init( &cfg );
    if( err != ESP_OK )
    {
        ESP_LOGE( TAG_WIFI_FB, "esp_wifi_init failed: %s", esp_err_to_name( err ) );
        return;
    }
    esp_wifi_set_storage( WIFI_STORAGE_FLASH );
    esp_wifi_set_mode( WIFI_MODE_STA );
    s_fb_status = WIFI_STATUS_DISCONNECTED;
    s_fb_inited = true;
}

bool wifi_fb_has_stored_creds( void )
{
    if( !s_fb_inited )
        return false;
    wifi_config_t cfg = { 0 };
    if( esp_wifi_get_config( WIFI_IF_STA, &cfg ) != ESP_OK )
        return false;
    return cfg.sta.ssid[0] != '\0';
}

esp_err_t wifi_fb_connect( void )
{
    if( !s_fb_inited )
        return ESP_ERR_INVALID_STATE;
    if( s_fb_status == WIFI_STATUS_CONNECTED )
        return ESP_OK;
    if( s_prov_active )
        return ESP_ERR_INVALID_STATE;
    if( !wifi_fb_has_stored_creds( ) )
        return ESP_ERR_NOT_FOUND;

    s_connect_req = true;
    s_retry_num   = 0;
    s_fb_status   = WIFI_STATUS_DISCONNECTED;
    if( !s_fb_started )
    {
        esp_err_t err = esp_wifi_set_mode( WIFI_MODE_STA );
        if( err != ESP_OK )
        {
            ESP_LOGE( TAG_WIFI_FB, "esp_wifi_set_mode failed: %s", esp_err_to_name( err ) );
            return err;
        }
        err = esp_wifi_start( );
        if( err != ESP_OK )
        {
            ESP_LOGE( TAG_WIFI_FB, "esp_wifi_start failed: %s", esp_err_to_name( err ) );
            return err;
        }
        s_fb_started = true;
    }
    else
    {
        esp_wifi_connect( );
    }
    return ESP_OK;
}

void wifi_fb_disconnect( void )
{
    if( !s_fb_inited )
        return;
    s_connect_req = false;
    s_retry_num   = 0;
    if( s_fb_started )
    {
        esp_wifi_disconnect( );
        esp_wifi_stop( );
        s_fb_started = false;
    }
    s_fb_status = WIFI_STATUS_DISCONNECTED;
}

bool wifi_fb_is_connected( void )
{
    return s_fb_status == WIFI_STATUS_CONNECTED;
}

bool wifi_fb_is_provisioning( void )
{
    return s_prov_active;
}

esp_netif_t* wifi_fb_get_netif( void )
{
    return s_sta_netif;
}

void wifi_fb_set_event_cb( wifi_fb_event_cb_t cb )
{
    s_fb_cb = cb;
}

void wifi_fb_start_provisioning( bool reset_provisioning )
{
#if CONFIG_WIFI_PROV_OVER_BLE
    if( s_prov_active )
        return;
    if( !s_fb_inited )
        wifi_fb_init( );
    if( !s_fb_inited )
        return;
    if( s_fb_started )
        wifi_fb_disconnect( );

    if( !s_prov_mgr_inited )
    {
        wifi_prov_mgr_config_t config = { .scheme               = wifi_prov_scheme_ble,
                                          .scheme_event_handler = WIFI_PROV_SCHEME_BLE_EVENT_HANDLER_FREE_BTDM };
        esp_err_t err = wifi_prov_mgr_init( config );
        if( err != ESP_OK )
        {
            ESP_LOGE( TAG_WIFI_FB, "wifi_prov_mgr_init failed: %s", esp_err_to_name( err ) );
            return;
        }
        s_prov_mgr_inited = true;
    }

    bool provisioned = false;
    if( reset_provisioning )
    {
        ESP_LOGI( TAG_WIFI_FB, "Resetting Wi-Fi provisioning state" );
        wifi_prov_mgr_reset_provisioning( );
    }
    else
    {
        if( wifi_prov_mgr_is_provisioned( &provisioned ) == ESP_OK && provisioned )
        {
            wifi_prov_mgr_deinit( );
            s_prov_mgr_inited = false;
            s_prov_finished   = true;
            return;
        }
    }

    status_led_set_state( STATUS_LED_PROVISIONING );
    s_prov_finished = false;
    s_prov_active   = true;

    char service_name[12];
    get_device_service_name( service_name, sizeof( service_name ) );

    wifi_prov_security2_params_t sec2_params = { };
    get_sec2_salt( &sec2_params.salt, &sec2_params.salt_len );
    get_sec2_verifier( &sec2_params.verifier, &sec2_params.verifier_len );

    uint8_t custom_service_uuid[] = {
        0xb4, 0xdf, 0x5a, 0x1c, 0x3f, 0x6b, 0xf4, 0xbf, 0xea, 0x4a, 0x82, 0x03, 0x04, 0x90, 0x1a, 0x02,
    };
    wifi_prov_scheme_ble_set_service_uuid( custom_service_uuid );
    wifi_prov_mgr_endpoint_create( "custom-data" );

    esp_err_t err = wifi_prov_mgr_start_provisioning( WIFI_PROV_SECURITY_2, ( const void* ) &sec2_params, service_name, NULL );
    if( err != ESP_OK )
    {
        ESP_LOGE( TAG_WIFI_FB, "wifi_prov_mgr_start_provisioning failed: %s", esp_err_to_name( err ) );
        s_prov_active = false;
        return;
    }
    wifi_prov_mgr_endpoint_register( "custom-data", custom_prov_data_handler, NULL );
    ESP_LOGI( TAG_WIFI_FB, "BLE provisioning active: service '%s' (username=%s pop=%s transport=ble)", service_name,
              EXAMPLE_PROV_SEC2_USERNAME, EXAMPLE_PROV_SEC2_PWD );
#else
    ( void ) reset_provisioning;
#endif
}

/* -------------------------------------------------------------------------- */
/* --- Legacy wifi.h entry points (LTE build) ------------------------------- */
/* -------------------------------------------------------------------------- */

int wifi_sta_init( bool reset_provisioning )
{
    ( void ) reset_provisioning;
    wifi_fb_init( );
    if( !wifi_fb_has_stored_creds( ) )
        return -1;
    return 0;
}

int wifi_get_mac_address( uint8_t mac_address[6] )
{
    esp_err_t err = esp_read_mac( mac_address, ESP_MAC_WIFI_STA );
    if( err != ESP_OK )
    {
        ESP_LOGE( TAG_WIFI_FB, "esp_read_mac failed: %s", esp_err_to_name( err ) );
        return -1;
    }
    return 0;
}

wifi_status_t wifi_get_status( void )
{
    return s_fb_status;
}

#endif  // CONFIG_CUBICORE_WAN_LTE
