/*
 * SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
 * Copyright (c) 2026 Cubicore - Robie Elliz Tizon (@RobieElliz)
 */
/**
 * @file wan_mgr.c
 * @brief WAN policy manager for the RAK3112 Single Channel LTE hub.
 *        LTE is primary; saved Wi-Fi STA credentials are the fallback, connected only after LTE fails.
 */

#include "wan_mgr.h"
#include <string.h>

#if defined( CONFIG_CUBICORE_WAN_LTE )

#include <stdio.h>

#include <freertos/FreeRTOS.h>
#include <freertos/event_groups.h>
#include <freertos/task.h>

#include <esp_event.h>
#include <esp_log.h>
#include <esp_netif.h>
#include <esp_timer.h>

#include "status_led.h"
#include "wifi.h"

static const char* TAG_WAN = "wan_mgr";

#define EVT_LTE_UP   BIT0
#define EVT_LTE_DOWN BIT1
#define EVT_WIFI_UP  BIT2
#define EVT_WIFI_DN  BIT3
#define EVT_READY    BIT0

#define WIFI_RETRY_INTERVAL_MS 15000ULL

static EventGroupHandle_t s_events = NULL;
static EventGroupHandle_t s_ready  = NULL;
static volatile wan_active_t s_active = WAN_ACTIVE_NONE;
static volatile bool s_prov_req = false;
static volatile bool s_lte_up = false;
static volatile bool s_wifi_up = false;
static volatile bool s_provisioning = false;
static volatile bool s_started = false;

static bool dns_addr_is_public( const esp_ip4_addr_t* ip )
{
    if( !ip || ip->addr == 0 )
        return false;
    uint8_t a = esp_ip4_addr1( ip );
    uint8_t b = esp_ip4_addr2( ip );
    if( a == 0 || a == 10 || a == 127 || a >= 224 )
        return false;
    if( a == 169 && b == 254 )
        return false;
    if( a == 172 && b >= 16 && b <= 31 )
        return false;
    if( a == 192 && b == 168 )
        return false;
    if( a == 100 && b >= 64 && b <= 127 )
        return false;
    return true;
}

static void configure_dns( esp_netif_t* netif )
{
    if( !netif )
        return;
    esp_netif_dns_info_t dns_main = { 0 }, dns_backup = { 0 }, dns_fallback = { 0 };
    esp_netif_get_dns_info( netif, ESP_NETIF_DNS_MAIN, &dns_main );
    esp_netif_get_dns_info( netif, ESP_NETIF_DNS_BACKUP, &dns_backup );

    esp_ip4_addr_t orig_main = dns_main.ip.u_addr.ip4;
    if( !dns_addr_is_public( &dns_main.ip.u_addr.ip4 ) )
    {
        dns_main.ip.u_addr.ip4.addr = esp_ip4addr_aton( "8.8.8.8" );
        dns_main.ip.type            = ESP_IPADDR_TYPE_V4;
        if( orig_main.addr != 0 )
        {
            dns_backup.ip.u_addr.ip4 = orig_main;
            dns_backup.ip.type       = ESP_IPADDR_TYPE_V4;
        }
    }
    if( dns_backup.ip.u_addr.ip4.addr == 0 )
    {
        dns_backup.ip.u_addr.ip4.addr = esp_ip4addr_aton( "1.1.1.1" );
        dns_backup.ip.type            = ESP_IPADDR_TYPE_V4;
    }
    dns_fallback.ip.u_addr.ip4.addr = esp_ip4addr_aton( "1.1.1.1" );
    dns_fallback.ip.type            = ESP_IPADDR_TYPE_V4;

    esp_err_t err = esp_netif_set_dns_info( netif, ESP_NETIF_DNS_MAIN, &dns_main );
    if( err == ESP_OK )
        err = esp_netif_set_dns_info( netif, ESP_NETIF_DNS_BACKUP, &dns_backup );
    if( err == ESP_OK )
        err = esp_netif_set_dns_info( netif, ESP_NETIF_DNS_FALLBACK, &dns_fallback );
    if( err != ESP_OK )
        ESP_LOGW( TAG_WAN, "esp_netif_set_dns_info returned %s", esp_err_to_name( err ) );
    ESP_LOGI( TAG_WAN, "DNS configured on active WAN: " IPSTR " / " IPSTR " / " IPSTR, IP2STR( &dns_main.ip.u_addr.ip4 ),
              IP2STR( &dns_backup.ip.u_addr.ip4 ), IP2STR( &dns_fallback.ip.u_addr.ip4 ) );
}

static void lte_got_ip_cb( void* arg )
{
    ( void ) arg;
    if( s_events )
        xEventGroupSetBits( s_events, EVT_LTE_UP );
}

static void lte_lost_ip_cb( void* arg )
{
    ( void ) arg;
    if( s_events )
        xEventGroupSetBits( s_events, EVT_LTE_DOWN );
}

static void wifi_event_cb( bool connected )
{
    if( s_events )
        xEventGroupSetBits( s_events, connected ? EVT_WIFI_UP : EVT_WIFI_DN );
}

static void set_led_connecting( void )
{
    status_led_set_state( STATUS_LED_WIFI_CONNECTING );
}

static void wan_mgr_task( void* arg )
{
    ( void ) arg;
    bool     lte_up           = false;
    bool     wifi_up          = false;
    bool     wifi_attempt     = false;
    bool     lte_failed_once  = false;
    bool     provision_started = false;
    uint32_t boot_ms          = ( uint32_t ) ( esp_timer_get_time( ) / 1000LL );
    uint32_t last_wifi_try_ms = 0;
    uint32_t now_ms           = boot_ms;

    set_led_connecting( );

    while( 1 )
    {
        EventBits_t bits = xEventGroupWaitBits( s_events, EVT_LTE_UP | EVT_LTE_DOWN | EVT_WIFI_UP | EVT_WIFI_DN, pdTRUE,
                                                pdFALSE, pdMS_TO_TICKS( 500 ) );
        now_ms           = ( uint32_t ) ( esp_timer_get_time( ) / 1000LL );

        if( bits & EVT_LTE_UP )
        {
            ESP_LOGI( TAG_WAN, "LTE became primary WAN" );
            lte_up          = true;
            lte_failed_once = false;
            if( wifi_up || wifi_attempt )
            {
                wifi_fb_disconnect( );
                wifi_up      = false;
                wifi_attempt = false;
            }
            esp_netif_t* ppp = lte_backhaul_get_netif( );
            if( ppp )
            {
                esp_netif_set_default_netif( ppp );
                configure_dns( ppp );
            }
            s_active = WAN_ACTIVE_LTE;
            status_led_set_state( STATUS_LED_OPERATIONAL );
            xEventGroupSetBits( s_ready, EVT_READY );
        }

        if( bits & EVT_LTE_DOWN )
        {
            ESP_LOGW( TAG_WAN, "LTE WAN lost — enabling Wi-Fi fallback if credentials exist" );
            lte_up          = false;
            lte_failed_once = true;
            if( s_active == WAN_ACTIVE_LTE )
                s_active = WAN_ACTIVE_NONE;
            last_wifi_try_ms = 0;
            wifi_attempt     = false;
            if( !wifi_up )
                set_led_connecting( );
        }

        if( bits & EVT_WIFI_UP )
        {
            wifi_up      = true;
            wifi_attempt = false;
            if( !lte_up )
            {
                ESP_LOGI( TAG_WAN, "Wi-Fi fallback became active WAN" );
                esp_netif_t* sta = wifi_fb_get_netif( );
                if( sta )
                {
                    esp_netif_set_default_netif( sta );
                    configure_dns( sta );
                }
                s_active = WAN_ACTIVE_WIFI;
                status_led_set_state( STATUS_LED_OPERATIONAL_FALLBACK );
                xEventGroupSetBits( s_ready, EVT_READY );
            }
            else
            {
                ESP_LOGI( TAG_WAN, "LTE is primary; dropping Wi-Fi fallback association" );
                wifi_fb_disconnect( );
                wifi_up = false;
            }
        }

        if( bits & EVT_WIFI_DN )
        {
            wifi_up      = false;
            wifi_attempt = false;
            last_wifi_try_ms = now_ms;
            if( s_active == WAN_ACTIVE_WIFI )
            {
                s_active = WAN_ACTIVE_NONE;
                set_led_connecting( );
            }
        }

        /* Provisioning completion detection */
        if( provision_started && !wifi_fb_is_provisioning( ) )
        {
            provision_started = false;
            s_provisioning    = false;
            wifi_attempt      = false;
            last_wifi_try_ms  = 0;
            ESP_LOGI( TAG_WAN, "Provisioning flow ended (stored creds=%d)", wifi_fb_has_stored_creds( ) ? 1 : 0 );
            if( wifi_fb_has_stored_creds( ) )
                set_led_connecting( );
        }

        /* Fallback decision */
        if( !lte_up && !wifi_up && !provision_started )
        {
            bool has_wifi = wifi_fb_has_stored_creds( );
            if( has_wifi )
            {
                lte_status_t ls;
                lte_backhaul_get_status( &ls );
                bool lte_failed = lte_failed_once || ls.state == LTE_STATE_RECOVERING || ls.state == LTE_STATE_ERROR;
                bool allow_retry = ( lte_failed || last_wifi_try_ms != 0 ) &&
                                   ( ( now_ms - last_wifi_try_ms ) >= WIFI_RETRY_INTERVAL_MS );
                if( lte_failed && !wifi_attempt && allow_retry )
                {
                    ESP_LOGI( TAG_WAN, "LTE unavailable -> connecting saved Wi-Fi fallback" );
                    wifi_attempt     = true;
                    last_wifi_try_ms = now_ms;
                    set_led_connecting( );
                    if( wifi_fb_connect( ) != ESP_OK )
                    {
                        wifi_attempt     = false;
                        last_wifi_try_ms = now_ms;
                    }
                }
            }
            else if( !provision_started && s_prov_req )
            {
                /* No saved Wi-Fi creds: only start BLE provisioning on explicit BOOT double-tap request.
                 * LTE recovery keeps retrying in the background; never auto-advertise BLE on LTE failure. */
                bool reset = s_prov_req;
                s_prov_req = false;
                ESP_LOGI( TAG_WAN, "Starting BLE provisioning for Wi-Fi fallback (reset=%d)", reset ? 1 : 0 );
                provision_started = true;
                s_provisioning    = true;
                wifi_fb_start_provisioning( reset );
                if( !wifi_fb_is_provisioning( ) )
                {
                    provision_started = false;
                    s_provisioning    = false;
                    wifi_attempt      = false;
                    last_wifi_try_ms  = 0;
                }
            }
        }
        else if( s_prov_req )
        {
            /* Double-tap while LTE active: start provisioning without dropping LTE */
            ESP_LOGI( TAG_WAN, "BLE provisioning request while WAN active -> starting provisioning" );
            bool reset = s_prov_req;
            s_prov_req = false;
            if( !provision_started )
            {
                provision_started = true;
                s_provisioning    = true;
                wifi_fb_start_provisioning( reset );
                if( !wifi_fb_is_provisioning( ) )
                {
                    provision_started = false;
                    s_provisioning    = false;
                    wifi_attempt      = false;
                    last_wifi_try_ms  = 0;
                }
            }
        }

        /* Keep LED reflecting active WAN while operational (never override BLE provisioning breathing) */
        if( !provision_started && !s_provisioning )
        {
            if( lte_up && s_active == WAN_ACTIVE_LTE )
                status_led_set_state( STATUS_LED_OPERATIONAL );
            else if( wifi_up && s_active == WAN_ACTIVE_WIFI )
                status_led_set_state( STATUS_LED_OPERATIONAL_FALLBACK );
        }

        s_lte_up  = lte_up;
        s_wifi_up = wifi_up;
        ( void ) lte_failed_once;
    }
}

void wan_mgr_init( void )
{
    if( s_events )
        return;
    s_events = xEventGroupCreate( );
    s_ready  = xEventGroupCreate( );

    esp_err_t err = esp_event_loop_create_default( );
    if( err != ESP_OK && err != ESP_ERR_INVALID_STATE )
        ESP_LOGE( TAG_WAN, "esp_event_loop_create_default failed: %s", esp_err_to_name( err ) );

    lte_config_t cfg = {
        .uart_num  = CONFIG_CUBICORE_LTE_UART_NUM,
        .tx_gpio   = CONFIG_CUBICORE_LTE_UART_TX_GPIO,
        .rx_gpio   = CONFIG_CUBICORE_LTE_UART_RX_GPIO,
        .baud      = CONFIG_CUBICORE_LTE_UART_BAUD,
        .on_got_ip = lte_got_ip_cb,
        .on_lost_ip = lte_lost_ip_cb,
        .cb_arg    = NULL,
    };
    err = lte_backhaul_init( &cfg );
    if( err != ESP_OK )
    {
        ESP_LOGE( TAG_WAN, "lte_backhaul_init failed: %s", esp_err_to_name( err ) );
    }

    wifi_fb_set_event_cb( wifi_event_cb );
    wifi_fb_init( );
    ESP_LOGI( TAG_WAN, "WAN manager initialized (LTE primary, Wi-Fi fallback: %s)",
              wifi_fb_has_stored_creds( ) ? "saved creds found" : "no saved creds" );
}

void wan_mgr_set_prov_request( bool reset_provisioning )
{
    if( reset_provisioning )
        s_prov_req = true;
}

void wan_mgr_start( void )
{
    if( s_started )
        return;
    s_started = true;
    lte_backhaul_start( );
    xTaskCreate( wan_mgr_task, "wan_mgr", 4096, NULL, 5, NULL );
}

bool wan_mgr_wait_ready( uint32_t timeout_ms )
{
    if( !s_ready )
        return false;
    TickType_t ticks = ( timeout_ms == 0 ) ? portMAX_DELAY : pdMS_TO_TICKS( timeout_ms );
    EventBits_t bits = xEventGroupWaitBits( s_ready, EVT_READY, pdFALSE, pdTRUE, ticks );
    return ( bits & EVT_READY ) != 0;
}

wan_active_t wan_mgr_get_active( void )
{
    return s_active;
}

void wan_mgr_get_status( wan_mgr_status_t* out )
{
    if( !out )
        return;
    memset( out, 0, sizeof( *out ) );
    out->active         = s_active;
    out->lte_connected  = s_lte_up;
    out->wifi_connected = s_wifi_up;
    out->provisioning   = s_provisioning;
}

void wan_mgr_set_custom_apn( const char* apn )
{
    lte_backhaul_set_custom_apn( apn );
}

#else

void wan_mgr_init( void ) {}
void wan_mgr_set_prov_request( bool reset_provisioning ) { ( void ) reset_provisioning; }
void wan_mgr_start( void ) {}
bool wan_mgr_wait_ready( uint32_t timeout_ms ) { ( void ) timeout_ms; return false; }
wan_active_t wan_mgr_get_active( void ) { return WAN_ACTIVE_NONE; }
void wan_mgr_get_status( wan_mgr_status_t* out ) { if( out ) memset( out, 0, sizeof( *out ) ); }
void wan_mgr_set_custom_apn( const char* apn ) { ( void ) apn; }

#endif  // CONFIG_CUBICORE_WAN_LTE
