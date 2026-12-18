/*
 * SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
 * Copyright (c) 2026 Cubicore - Robie Elliz Tizon (@RobieElliz)
 */
/**
 * @file lte_backhaul.c
 * @brief SIMCom A7670C PPPoS LTE backhaul for the Cubicore RAK3112 Single Channel LTE hub.
 *
 * Ported/trimmed from the Cubicore modem-bringup core:
 * AT engine + PPPoS netif + 4-tier recovery + PH multi-carrier auto-APN.
 * No SoftAP/NAPT, no SMS, no web portal, no cloud push.
 */

#include "sdkconfig.h"
#include "lte_backhaul.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include <freertos/FreeRTOS.h>
#include <freertos/event_groups.h>
#include <freertos/semphr.h>
#include <freertos/task.h>

#include <driver/gpio.h>
#include <driver/uart.h>
#include <esp_event.h>
#include <esp_log.h>
#include <esp_netif.h>
#include <esp_netif_net_stack.h>
#include <esp_netif_ppp.h>
#include <esp_timer.h>
#include <esp_task_wdt.h>
#include <lwip/netif.h>
#include <nvs.h>
#include <nvs_flash.h>

#if defined( CONFIG_CUBICORE_WAN_LTE )

static const char* TAG_LTE = "lte_backhaul";

#define LTE_NVS_NS      "lte_cfg"
#define LTE_UART_RX_BUF 16384
#define LTE_UART_TX_BUF 8192
#define LTE_PPP_DEAD_BIT BIT0
#define LTE_MAX_APN_CANDS 5
#define LTE_PDP_CID     1

typedef struct
{
    const char* plmn;
    const char* spn_keyword;
    const char* carrier_name;
    const char* apns[4];
} carrier_profile_t;

static const carrier_profile_t s_ph_carriers[] = {
    { "515-02", "GOMO",   "GOMO",        { "gomo.ph", "internet.globe.com.ph", "http.globe.com.ph", NULL } },
    { "515-02", "Cherry", "Cherry",      { "internet.cherry.com.ph", "internet.globe.com.ph", NULL, NULL } },
    { "515-02", "TM",     "TM",          { "http.globe.com.ph", "internet.globe.com.ph", NULL, NULL } },
    { "515-02", NULL,     "Globe",       { "internet.globe.com.ph", "http.globe.com.ph", "athome.globe.com.ph", "www.globe.com.ph" } },
    { "515-01", NULL,     "Globe",       { "internet.globe.com.ph", "http.globe.com.ph", NULL, NULL } },
    { "515-66", NULL,     "DITO",        { "internet.dito.ph", NULL, NULL, NULL } },
    { "515-03", "PLDT",   "PLDT Home",   { "pldthomewifi", "internet", "smartlte", "smartbro" } },
    { "515-03", "TNT",    "TNT",         { "internet", "smartlte", NULL, NULL } },
    { "515-03", NULL,     "Smart",       { "internet", "smartlte", "smartbro", NULL } },
    { "515-18", NULL,     "Smart",       { "internet", "smartlte", NULL, NULL } },
    { "515-05", NULL,     "Sun / Smart", { "internet", "minternet", "smartlte", NULL } },
};

static const carrier_profile_t s_roaming_iot_carriers[] = {
    { "894446", "CONEXA", "Conexa IoT", { "eapn1.net", "wlapn.com", "internet", NULL } },
};

typedef struct
{
    esp_netif_driver_base_t base;
} modem_driver_t;

static lte_config_t s_cfg = {
    .uart_num = 2,
    .tx_gpio  = 17,
    .rx_gpio  = 18,
    .baud     = 460800,
};

static modem_driver_t          s_driver;
static esp_netif_t*            s_ppp_netif      = NULL;
static EventGroupHandle_t      s_ppp_evg        = NULL;
static SemaphoreHandle_t       s_at_mux         = NULL;
static SemaphoreHandle_t       s_uart_pause_sem = NULL;
static SemaphoreHandle_t       s_status_mux     = NULL;
static volatile bool           s_uart_pause_req = false;
static volatile bool           s_uart_in_read   = false;
static volatile bool           s_passthrough_at = false;
static int                     s_uart_pause_depth = 0;

static volatile bool     s_modem_data_mode = false;
static volatile bool     s_connected       = false;
static volatile bool     s_ppp_phase_dead  = true;
static volatile bool     s_ppp_stopping    = false;
static volatile bool     s_link_failed     = false;
static volatile bool     s_reconnect_req   = false;
static volatile bool     s_started         = false;
static volatile bool     s_lost_reported   = false;
static lte_state_t       s_state           = LTE_STATE_STOPPED;

static esp_ip4_addr_t s_ip = { 0 }, s_netmask = { 0 }, s_gw = { 0 };
static char           s_carrier[48] = { 0 };
static char           s_band[24]    = { 0 };
static char           s_apn[64]     = { 0 };
static char           s_imei[24]    = { 0 };
static char           s_iccid[24]   = { 0 };
static char           s_imsi[20]    = { 0 };
static int            s_csq         = 99;
static int            s_rssi_dbm    = 0;
static int            s_rsrp_dbm    = 0;
static float          s_rsrq_db     = 0.0f;
static int            s_cereg       = 0;

static portMUX_TYPE s_stat_mux   = portMUX_INITIALIZER_UNLOCKED;
static uint32_t     s_rx_bytes   = 0;
static uint32_t     s_tx_bytes   = 0;

static char s_at_rx_buf[1024];
static char s_at_line_buf[256];
static char s_resp_buf[768];

static char s_apn_cands[LTE_MAX_APN_CANDS][64];
static int  s_apn_cand_count = 0;
static int  s_apn_cand_idx   = 0;
static bool s_apn_is_custom  = false;
static bool s_sim_swapped    = false;
static bool s_sim_identity_done = false;
static char s_custom_apn_nvs[64] = { 0 };
static char s_ok_apn_nvs[64] = { 0 };
static char s_last_iccid_nvs[24] = { 0 };

/* -------------------------------------------------------------------------- */
/* --- Small helpers -------------------------------------------------------- */
/* -------------------------------------------------------------------------- */

static void safe_wdt_reset( void )
{
    if( esp_task_wdt_status( NULL ) == ESP_OK )
    {
        esp_task_wdt_reset( );
    }
}

static void feedable_delay_ms( uint32_t delay_ms )
{
    uint32_t remaining = delay_ms;
    while( remaining > 0 )
    {
        uint32_t chunk = ( remaining > 500 ) ? 500 : remaining;
        vTaskDelay( pdMS_TO_TICKS( chunk ) );
        safe_wdt_reset( );
        remaining -= chunk;
    }
}

static void trim_inplace( char* s )
{
    if( s == NULL )
        return;
    size_t len = strlen( s );
    while( len > 0 && ( s[len - 1] == ' ' || s[len - 1] == '\t' || s[len - 1] == '\r' || s[len - 1] == '\n' ) )
    {
        s[--len] = '\0';
    }
    size_t start = 0;
    while( s[start] == ' ' || s[start] == '\t' )
        start++;
    if( start > 0 )
        memmove( s, s + start, len - start + 1 );
}

static void copy_bounded( char* dst, size_t dstsz, const char* src )
{
    if( dst == NULL || dstsz == 0 )
        return;
    snprintf( dst, dstsz, "%.*s", ( int ) ( dstsz - 1 ), src ? src : "" );
}

static const char* strcasestr_ci( const char* haystack, const char* needle )
{
    if( !haystack || !needle || !*needle )
        return haystack;
    size_t nlen = strlen( needle );
    for( const char* p = haystack; *p; p++ )
    {
        if( strncasecmp( p, needle, nlen ) == 0 )
            return p;
    }
    return NULL;
}

static bool has_ipv4_dotted( const char* s )
{
    int dots = 0;
    for( const char* p = s; *p; p++ )
    {
        if( *p == '.' )
            dots++;
        else if( !isdigit( ( unsigned char ) *p ) )
            return false;
    }
    return dots == 3;
}

static bool dns_is_valid_public( const esp_ip4_addr_t* ip )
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

static void set_state( lte_state_t st )
{
    s_state = st;
}

/* -------------------------------------------------------------------------- */
/* --- NVS helpers ---------------------------------------------------------- */
/* -------------------------------------------------------------------------- */

static bool nvs_get_str_key( const char* key, char* out, size_t max_out )
{
    nvs_handle_t h;
    if( nvs_open( LTE_NVS_NS, NVS_READONLY, &h ) != ESP_OK )
        return false;
    size_t len = max_out;
    bool   ok  = ( nvs_get_str( h, key, out, &len ) == ESP_OK );
    nvs_close( h );
    return ok;
}

static void nvs_set_str_key( const char* key, const char* value )
{
    nvs_handle_t h;
    if( nvs_open( LTE_NVS_NS, NVS_READWRITE, &h ) == ESP_OK )
    {
        if( value == NULL || value[0] == '\0' )
            nvs_erase_key( h, key );
        else
            nvs_set_str( h, key, value );
        nvs_commit( h );
        nvs_close( h );
    }
}

/* -------------------------------------------------------------------------- */
/* --- UART RX task pause/resume + AT engine -------------------------------- */
/* -------------------------------------------------------------------------- */

static void pause_uart_rx_task( void )
{
    if( s_at_mux )
    {
        while( xSemaphoreTakeRecursive( s_at_mux, pdMS_TO_TICKS( 1000 ) ) != pdTRUE )
        {
            safe_wdt_reset( );
        }
    }
    s_uart_pause_depth++;
    if( s_uart_pause_depth == 1 )
    {
        s_passthrough_at   = true;
        s_uart_pause_req   = true;
        __sync_synchronize( );
        if( s_uart_pause_sem )
            xSemaphoreTake( s_uart_pause_sem, 0 );
        int64_t t0 = esp_timer_get_time( );
        while( s_uart_in_read && ( esp_timer_get_time( ) - t0 ) < 200000LL )
        {
            safe_wdt_reset( );
            if( s_uart_pause_sem )
                xSemaphoreTake( s_uart_pause_sem, pdMS_TO_TICKS( 20 ) );
            else
                vTaskDelay( pdMS_TO_TICKS( 10 ) );
        }
    }
}

static void resume_uart_rx_task( void )
{
    if( s_uart_pause_depth > 0 )
    {
        s_uart_pause_depth--;
        if( s_uart_pause_depth == 0 )
        {
            s_uart_pause_req = false;
            s_passthrough_at = false;
            __sync_synchronize( );
        }
    }
    if( s_at_mux )
        xSemaphoreGiveRecursive( s_at_mux );
}

static bool is_at_error_line( const char* line )
{
    if( strcmp( line, "ERROR" ) == 0 )
        return true;
    if( strncmp( line, "+CME ERROR:", 11 ) == 0 )
        return true;
    if( strncmp( line, "+CMS ERROR:", 11 ) == 0 )
        return true;
    if( strcmp( line, "NO CARRIER" ) == 0 )
        return true;
    if( strcmp( line, "NO DIALTONE" ) == 0 )
        return true;
    if( strcmp( line, "BUSY" ) == 0 )
        return true;
    return false;
}

static bool at_cmd_expect( const char* cmd, const char* expected, char* out_resp, size_t max_resp,
                           uint32_t timeout_ms )
{
    pause_uart_rx_task( );

    if( cmd && cmd[0] != '\0' )
    {
        uart_flush_input( s_cfg.uart_num );
        uart_write_bytes( s_cfg.uart_num, cmd, strlen( cmd ) );
        uart_write_bytes( s_cfg.uart_num, "\r", 1 );
    }

    s_at_rx_buf[0]  = '\0';
    size_t total    = 0;
    size_t line_start = 0;
    size_t scan_pos = 0;
    size_t echo_end_offset = 0;
    bool   echo_skipped    = ( cmd == NULL || cmd[0] == '\0' );
    bool   expected_matched = false;
    bool   saw_ok = false, saw_err = false, saw_connect = false, done = false;
    int64_t t0         = esp_timer_get_time( );
    int64_t timeout_us = ( int64_t ) timeout_ms * 1000LL;

    while( !done && ( esp_timer_get_time( ) - t0 ) < timeout_us )
    {
        safe_wdt_reset( );
        int space = ( int ) ( sizeof( s_at_rx_buf ) - 1 - total );
        if( space <= 0 )
        {
            if( line_start > 0 )
            {
                memmove( s_at_rx_buf, s_at_rx_buf + line_start, total - line_start );
                total -= line_start;
                scan_pos -= line_start;
                echo_end_offset = ( echo_end_offset >= line_start ) ? ( echo_end_offset - line_start ) : 0;
                line_start   = 0;
                s_at_rx_buf[total] = '\0';
                space = ( int ) ( sizeof( s_at_rx_buf ) - 1 - total );
            }
            else
            {
                break;
            }
        }

        size_t avail = 0;
        int    r     = 0;
        uart_get_buffered_data_len( s_cfg.uart_num, &avail );
        if( avail > 0 )
        {
            int to_read = ( ( int ) avail < space ) ? ( int ) avail : space;
            r = uart_read_bytes( s_cfg.uart_num, ( uint8_t* ) s_at_rx_buf + total, to_read, 0 );
        }
        else
        {
            int64_t rem_us = timeout_us - ( esp_timer_get_time( ) - t0 );
            if( rem_us <= 0 )
                break;
            TickType_t wait_ticks = ( rem_us >= 10000LL ) ? pdMS_TO_TICKS( 10 ) : 1;
            if( wait_ticks == 0 )
                wait_ticks = 1;
            r = uart_read_bytes( s_cfg.uart_num, ( uint8_t* ) s_at_rx_buf + total, 1, wait_ticks );
            if( r > 0 )
            {
                total += ( size_t ) r;
                space = ( int ) ( sizeof( s_at_rx_buf ) - 1 - total );
                avail = 0;
                if( space > 0 && uart_get_buffered_data_len( s_cfg.uart_num, &avail ) == ESP_OK && avail > 0 )
                {
                    int to_read = ( ( int ) avail < space ) ? ( int ) avail : space;
                    int r2 = uart_read_bytes( s_cfg.uart_num, ( uint8_t* ) s_at_rx_buf + total, to_read, 0 );
                    if( r2 > 0 )
                        total += ( size_t ) r2;
                }
                goto process_bytes;
            }
        }

        if( r > 0 )
        {
            total += ( size_t ) r;
        process_bytes:
            s_at_rx_buf[total] = '\0';
            while( scan_pos < total && !done )
            {
                char c = s_at_rx_buf[scan_pos];
                if( c == '\r' || c == '\n' )
                {
                    size_t raw_len  = scan_pos - line_start;
                    size_t copy_len = ( raw_len < sizeof( s_at_line_buf ) - 1 ) ? raw_len : ( sizeof( s_at_line_buf ) - 1 );
                    memcpy( s_at_line_buf, s_at_rx_buf + line_start, copy_len );
                    s_at_line_buf[copy_len] = '\0';
                    trim_inplace( s_at_line_buf );
                    line_start = scan_pos + 1;
                    if( c == '\r' && line_start < total && s_at_rx_buf[line_start] == '\n' )
                    {
                        scan_pos++;
                        line_start++;
                    }
                    if( s_at_line_buf[0] != '\0' )
                    {
                        if( !echo_skipped && cmd && strcmp( s_at_line_buf, cmd ) == 0 )
                        {
                            echo_skipped    = true;
                            echo_end_offset = line_start;
                        }
                        else if( strcmp( s_at_line_buf, "OK" ) == 0 )
                        {
                            saw_ok = true;
                            if( !expected || strcmp( expected, "OK" ) == 0 )
                                expected_matched = true;
                            done = true;
                        }
                        else if( is_at_error_line( s_at_line_buf ) )
                        {
                            saw_err = true;
                            done    = true;
                        }
                        else if( strcmp( s_at_line_buf, "CONNECT" ) == 0 || strncmp( s_at_line_buf, "CONNECT ", 8 ) == 0 )
                        {
                            saw_connect = true;
                            if( expected && strcmp( expected, "CONNECT" ) == 0 )
                            {
                                expected_matched = true;
                                done             = true;
                            }
                        }
                        else
                        {
                            if( expected && strstr( s_at_line_buf, expected ) != NULL )
                                expected_matched = true;
                        }
                    }
                }
                scan_pos++;
            }
        }
    }

    if( out_resp && max_resp > 0 )
    {
        const char* src = ( echo_end_offset < total ) ? ( s_at_rx_buf + echo_end_offset ) : s_at_rx_buf;
        strncpy( out_resp, src, max_resp - 1 );
        out_resp[max_resp - 1] = '\0';
    }

    bool ok = false;
    if( !saw_err )
    {
        if( expected == NULL )
            ok = saw_ok;
        else if( strcmp( expected, "CONNECT" ) == 0 )
            ok = saw_connect;
        else
            ok = expected_matched && ( saw_ok || saw_connect );
    }

    resume_uart_rx_task( );
    return ok;
}

/* -------------------------------------------------------------------------- */
/* --- PPP netif driver / events -------------------------------------------- */
/* -------------------------------------------------------------------------- */

static void stop_ppp_netif_clean( bool wait_briefly )
{
    if( !s_ppp_netif || s_ppp_phase_dead || s_ppp_stopping )
        return;
    s_ppp_stopping = true;
    esp_netif_action_stop( s_ppp_netif, 0, 0, 0 );
    if( wait_briefly && s_ppp_evg && !s_ppp_phase_dead )
        xEventGroupWaitBits( s_ppp_evg, LTE_PPP_DEAD_BIT, pdFALSE, pdTRUE, pdMS_TO_TICKS( 1500 ) );
}

static esp_err_t modem_transmit( void* h, void* buffer, size_t len )
{
    ( void ) h;
    if( !s_modem_data_mode || s_passthrough_at )
        return ESP_ERR_INVALID_STATE;
    size_t free_tx = 0;
    if( uart_get_tx_buffer_free_size( s_cfg.uart_num, &free_tx ) == ESP_OK && free_tx < len )
        return ESP_FAIL;
    const uint8_t* ptr     = ( const uint8_t* ) buffer;
    size_t         written = 0;
    while( written < len )
    {
        int sent = uart_write_bytes( s_cfg.uart_num, ptr + written, len - written );
        if( sent < 0 )
        {
            ESP_LOGE( TAG_LTE, "uart_write_bytes failed" );
            return ESP_FAIL;
        }
        written += ( size_t ) sent;
    }
    portENTER_CRITICAL( &s_stat_mux );
    s_tx_bytes += ( uint32_t ) written;
    portEXIT_CRITICAL( &s_stat_mux );
    return ESP_OK;
}

static esp_err_t modem_post_attach( esp_netif_t* netif, esp_netif_iodriver_handle h )
{
    s_driver.base.netif = netif;
    esp_netif_driver_ifconfig_t cfg = {
        .handle              = h,
        .transmit            = modem_transmit,
        .driver_free_rx_buffer = NULL,
    };
    return esp_netif_set_driver_config( netif, &cfg );
}

static esp_err_t ppp_netif_ensure_up_cb( void* ctx )
{
    struct netif* nif = ( struct netif* ) ctx;
    if( nif && !netif_is_up( nif ) )
    {
        netif_set_up( nif );
        ESP_LOGW( TAG_LTE, "Restored NETIF_FLAG_UP on PPP lwIP netif" );
    }
    return ESP_OK;
}

static void notify_got_ip( void )
{
    if( s_cfg.on_got_ip )
        s_cfg.on_got_ip( s_cfg.cb_arg );
}

static void notify_lost_ip( void )
{
    if( s_cfg.on_lost_ip )
        s_cfg.on_lost_ip( s_cfg.cb_arg );
}

static void report_lte_failure( lte_state_t st )
{
    set_state( st );
    notify_lost_ip( ); /* tells WAN manager LTE is unavailable (enables Wi-Fi fallback) */
}

static void mark_lost_ip( const char* reason )
{
    bool was_connected = s_connected;
    s_connected        = false;
    s_link_failed      = true;
    portENTER_CRITICAL( &s_stat_mux );
    s_ip.addr      = 0;
    s_gw.addr      = 0;
    s_netmask.addr = 0;
    portEXIT_CRITICAL( &s_stat_mux );
    ESP_LOGW( TAG_LTE, "LTE link lost: %s", reason );
    if( was_connected && !s_lost_reported )
    {
        s_lost_reported = true;
        notify_lost_ip( );
    }
}

static void on_ip_event( void* arg, esp_event_base_t base, int32_t id, void* data )
{
    ( void ) arg;
    if( base == IP_EVENT && id == IP_EVENT_PPP_GOT_IP )
    {
        if( !s_modem_data_mode )
        {
            ESP_LOGW( TAG_LTE, "Ignoring stale IP_EVENT_PPP_GOT_IP" );
            return;
        }
        ip_event_got_ip_t* ev = ( ip_event_got_ip_t* ) data;

        esp_netif_dns_info_t dns1 = { 0 }, dns2 = { 0 };
        esp_netif_get_dns_info( s_ppp_netif, ESP_NETIF_DNS_MAIN, &dns1 );
        esp_netif_get_dns_info( s_ppp_netif, ESP_NETIF_DNS_BACKUP, &dns2 );
        esp_ip4_addr_t orig_dns1 = dns1.ip.u_addr.ip4;
        if( !dns_is_valid_public( &dns1.ip.u_addr.ip4 ) )
        {
            dns1.ip.u_addr.ip4.addr = esp_ip4addr_aton( "8.8.8.8" );
            dns1.ip.type            = ESP_IPADDR_TYPE_V4;
            if( orig_dns1.addr != 0 )
            {
                dns2.ip.u_addr.ip4 = orig_dns1;
                dns2.ip.type       = ESP_IPADDR_TYPE_V4;
            }
        }
        if( dns2.ip.u_addr.ip4.addr == 0 )
        {
            dns2.ip.u_addr.ip4.addr = esp_ip4addr_aton( "1.1.1.1" );
            dns2.ip.type            = ESP_IPADDR_TYPE_V4;
        }
        esp_netif_set_dns_info( s_ppp_netif, ESP_NETIF_DNS_MAIN, &dns1 );
        esp_netif_set_dns_info( s_ppp_netif, ESP_NETIF_DNS_BACKUP, &dns2 );

        portENTER_CRITICAL( &s_stat_mux );
        s_ip          = ev->ip_info.ip;
        s_netmask     = ev->ip_info.netmask;
        s_gw          = ev->ip_info.gw;
        s_connected   = true;
        s_link_failed = false;
        portEXIT_CRITICAL( &s_stat_mux );

        s_lost_reported = false;
        s_ppp_stopping  = false;

        struct netif* lwip_ppp = ( struct netif* ) esp_netif_get_netif_impl( s_ppp_netif );
        if( lwip_ppp )
            esp_netif_tcpip_exec( ppp_netif_ensure_up_cb, lwip_ppp );

        set_state( LTE_STATE_CONNECTED );
        ESP_LOGI( TAG_LTE, "LTE IP acquired: " IPSTR " gw " IPSTR " (DNS " IPSTR " / " IPSTR ")", IP2STR( &s_ip ),
                  IP2STR( &s_gw ), IP2STR( &dns1.ip.u_addr.ip4 ), IP2STR( &dns2.ip.u_addr.ip4 ) );

        if( !s_apn_is_custom && s_apn[0] != '\0' )
            nvs_set_str_key( "ok_apn", s_apn );

        notify_got_ip( );
    }
    else if( base == IP_EVENT && id == IP_EVENT_PPP_LOST_IP )
    {
        stop_ppp_netif_clean( false );
        mark_lost_ip( "PPP Lost IP" );
    }
    else if( base == NETIF_PPP_STATUS )
    {
        ESP_LOGI( TAG_LTE, "PPP status event: id=%ld", ( long ) id );
        if( id >= NETIF_PP_PHASE_OFFSET && id < NETIF_PPP_INTERNAL_ERR_OFFSET )
        {
            if( id == NETIF_PPP_PHASE_DEAD )
            {
                s_ppp_phase_dead = true;
                s_ppp_stopping   = false;
                if( s_ppp_evg )
                    xEventGroupSetBits( s_ppp_evg, LTE_PPP_DEAD_BIT );
            }
            else if( id != NETIF_PPP_PHASE_DISCONNECT )
            {
                s_ppp_phase_dead = false;
                if( s_ppp_evg )
                    xEventGroupClearBits( s_ppp_evg, LTE_PPP_DEAD_BIT );
                if( id == NETIF_PPP_PHASE_TERMINATE )
                    s_ppp_stopping = true;
            }
        }
        if( ( id > 0 && id < NETIF_PP_PHASE_OFFSET && id != NETIF_PPP_ERRORUSER ) ||
            id >= NETIF_PPP_INTERNAL_ERR_OFFSET )
        {
            if( id != NETIF_PPP_CONNECT_FAILED && !s_ppp_phase_dead && !s_ppp_stopping )
                stop_ppp_netif_clean( false );
            char rsn[48];
            snprintf( rsn, sizeof( rsn ), "PPP error code %ld", ( long ) id );
            mark_lost_ip( rsn );
        }
    }
}

static void modem_uart_rx_task( void* arg )
{
    ( void ) arg;
    static uint8_t rx_buf[1024];
    int            consecutive_rx = 0;

    while( 1 )
    {
        bool want_read = !s_uart_pause_req && !s_passthrough_at && s_modem_data_mode && !s_reconnect_req;
        if( !want_read )
        {
            s_uart_in_read = false;
            consecutive_rx = 0;
            if( s_uart_pause_req && s_uart_pause_sem )
                xSemaphoreGive( s_uart_pause_sem );
            vTaskDelay( pdMS_TO_TICKS( 20 ) );
            continue;
        }

        s_uart_in_read = true;
        __sync_synchronize( );
        if( s_uart_pause_req || s_passthrough_at || !s_modem_data_mode )
        {
            s_uart_in_read = false;
            if( s_uart_pause_sem )
                xSemaphoreGive( s_uart_pause_sem );
            vTaskDelay( pdMS_TO_TICKS( 10 ) );
            continue;
        }

        int len = uart_read_bytes( s_cfg.uart_num, rx_buf, sizeof( rx_buf ), pdMS_TO_TICKS( 20 ) );
        s_uart_in_read = false;
        if( s_uart_pause_req && s_uart_pause_sem )
            xSemaphoreGive( s_uart_pause_sem );

        if( len > 0 && s_modem_data_mode && s_ppp_netif != NULL )
        {
            consecutive_rx++;
            portENTER_CRITICAL( &s_stat_mux );
            s_rx_bytes += ( uint32_t ) len;
            portEXIT_CRITICAL( &s_stat_mux );
            esp_err_t ret = esp_netif_receive( s_ppp_netif, rx_buf, ( size_t ) len, NULL );
            if( ret != ESP_OK )
                ESP_LOGD( TAG_LTE, "esp_netif_receive failed: %d", ret );
            if( consecutive_rx >= 50 )
            {
                consecutive_rx = 0;
                vTaskDelay( 1 );
            }
        }
        else
        {
            consecutive_rx = 0;
        }
    }
}

/* -------------------------------------------------------------------------- */
/* --- AT response parsing helpers ------------------------------------------ */
/* -------------------------------------------------------------------------- */

static const char* find_line_ci( const char* text, const char* prefix )
{
    const char* p = text;
    size_t      plen = strlen( prefix );
    while( p && *p )
    {
        if( strncasecmp( p, prefix, plen ) == 0 )
            return p;
        const char* nl = strchr( p, '\n' );
        if( !nl )
            break;
        p = nl + 1;
    }
    return NULL;
}

static void extract_quoted( const char* line, char* out, size_t max_out )
{
    out[0] = '\0';
    const char* q = strchr( line, '"' );
    if( !q )
        return;
    q++;
    const char* e = strchr( q, '"' );
    size_t      n = e ? ( size_t ) ( e - q ) : strlen( q );
    if( n >= max_out )
        n = max_out - 1;
    memcpy( out, q, n );
    out[n] = '\0';
}

static bool parse_cgpaddr_ipv4( const char* resp, char* out_ip, size_t max_out )
{
    const char* p = resp;
    while( p && *p )
    {
        if( strncmp( p, "+CGPADDR:", 9 ) == 0 )
        {
            const char* c1 = strchr( p, ',' );
            if( c1 )
            {
                int cid = atoi( p + 9 );
                if( cid == LTE_PDP_CID )
                {
                    const char* s = c1 + 1;
                    while( *s == ' ' )
                        s++;
                    size_t n = 0;
                    while( ( isdigit( ( unsigned char ) s[n] ) || s[n] == '.' ) && n < max_out - 1 )
                    {
                        out_ip[n] = s[n];
                        n++;
                    }
                    out_ip[n] = '\0';
                    if( n > 0 && has_ipv4_dotted( out_ip ) && strcmp( out_ip, "0.0.0.0" ) != 0 )
                        return true;
                }
            }
        }
        const char* nl = strchr( p, '\n' );
        if( !nl )
            break;
        p = nl + 1;
    }
    return false;
}

static bool parse_cgdcont_cid1( const char* resp, char* out_type, size_t max_type, char* out_apn, size_t max_apn )
{
    const char* p = resp;
    while( p && *p )
    {
        if( strncmp( p, "+CGDCONT:", 9 ) == 0 )
        {
            if( atoi( p + 9 ) == LTE_PDP_CID )
            {
                const char* q1 = strchr( p, '"' );
                if( q1 )
                {
                    const char* q2 = strchr( q1 + 1, '"' );
                    if( q2 )
                    {
                        size_t n = ( size_t ) ( q2 - q1 - 1 );
                        if( n >= max_type )
                            n = max_type - 1;
                        memcpy( out_type, q1 + 1, n );
                        out_type[n] = '\0';
                        const char* q3 = strchr( q2 + 1, '"' );
                        if( q3 )
                        {
                            const char* q4 = strchr( q3 + 1, '"' );
                            if( q4 )
                            {
                                size_t m = ( size_t ) ( q4 - q3 - 1 );
                                if( m >= max_apn )
                                    m = max_apn - 1;
                                memcpy( out_apn, q3 + 1, m );
                                out_apn[m] = '\0';
                                return true;
                            }
                        }
                    }
                }
            }
        }
        const char* nl = strchr( p, '\n' );
        if( !nl )
            break;
        p = nl + 1;
    }
    return false;
}

static bool parse_cereg_stat( const char* resp, int* out_stat )
{
    const char* p = find_line_ci( resp, "+CEREG:" );
    if( !p )
        return false;
    const char* colon = strchr( p, ':' );
    if( !colon )
        return false;
    colon++;
    int a = 0, b = 0;
    if( sscanf( colon, " %d,%d", &a, &b ) == 2 )
    {
        *out_stat = b;
        return true;
    }
    if( sscanf( colon, " %d", &a ) == 1 )
    {
        *out_stat = a;
        return true;
    }
    return false;
}

/* -------------------------------------------------------------------------- */
/* --- SIM identity, multi-carrier auto-APN --------------------------------- */
/* -------------------------------------------------------------------------- */

static const carrier_profile_t* lookup_ph_carrier( const char* plmn, const char* spn )
{
    if( !plmn )
        return NULL;
    const carrier_profile_t* fallback = NULL;
    for( size_t i = 0; i < sizeof( s_ph_carriers ) / sizeof( s_ph_carriers[0] ); i++ )
    {
        const carrier_profile_t* c = &s_ph_carriers[i];
        if( strcmp( c->plmn, plmn ) != 0 )
            continue;
        if( c->spn_keyword && spn && strcasestr_ci( spn, c->spn_keyword ) != NULL )
            return c;
        if( c->spn_keyword == NULL && fallback == NULL )
            fallback = c;
    }
    return fallback;
}

static const carrier_profile_t* lookup_roaming_iot_carrier( const char* spn, const char* iccid )
{
    for( size_t i = 0; i < sizeof( s_roaming_iot_carriers ) / sizeof( s_roaming_iot_carriers[0] ); i++ )
    {
        const carrier_profile_t* c = &s_roaming_iot_carriers[i];
        if( c->spn_keyword && spn && strcasestr_ci( spn, c->spn_keyword ) != NULL )
            return c;
        if( iccid && c->plmn && strncmp( iccid, c->plmn, strlen( c->plmn ) ) == 0 )
            return c;
    }
    return NULL;
}

static void build_apn_candidates( const char* home_plmn, const char* spn )
{
    s_apn_cand_count = 0;
    s_apn_cand_idx   = 0;
    s_apn_is_custom  = false;
    memset( s_apn_cands, 0, sizeof( s_apn_cands ) );

    if( s_custom_apn_nvs[0] != '\0' )
    {
        snprintf( s_apn_cands[0], sizeof( s_apn_cands[0] ), "%s", s_custom_apn_nvs );
        s_apn_cand_count = 1;
        s_apn_is_custom  = true;
        ESP_LOGI( TAG_LTE, "Using custom APN: %s", s_apn_cands[0] );
        return;
    }

    const carrier_profile_t* prof = lookup_ph_carrier( home_plmn, spn );
    if( !prof )
        prof = lookup_roaming_iot_carrier( spn, s_iccid );

    if( prof )
    {
        for( int i = 0; i < 4 && s_apn_cand_count < LTE_MAX_APN_CANDS; i++ )
        {
            if( prof->apns[i] && prof->apns[i][0] != '\0' )
                snprintf( s_apn_cands[s_apn_cand_count++], sizeof( s_apn_cands[0] ), "%s", prof->apns[i] );
        }
        ESP_LOGI( TAG_LTE, "Carrier profile matched: %s (PLMN %s, SPN '%s')", prof->carrier_name,
                  home_plmn ? home_plmn : "?", spn ? spn : "" );
        portENTER_CRITICAL( &s_stat_mux );
        snprintf( s_carrier, sizeof( s_carrier ), "%s LTE (%s)", prof->carrier_name, home_plmn ? home_plmn : "?" );
        portEXIT_CRITICAL( &s_stat_mux );
    }
    else
    {
        if( s_ok_apn_nvs[0] != '\0' )
            snprintf( s_apn_cands[s_apn_cand_count++], sizeof( s_apn_cands[0] ), "%s", s_ok_apn_nvs );
        snprintf( s_apn_cands[s_apn_cand_count++], sizeof( s_apn_cands[0] ), "internet" );
        ESP_LOGI( TAG_LTE, "Unknown carrier PLMN=%s SPN='%s' -> fallback APNs", home_plmn ? home_plmn : "?",
                  spn ? spn : "" );
    }

    /* Promote last working APN (ok_apn) to front if present */
    if( s_ok_apn_nvs[0] != '\0' )
    {
        for( int i = 0; i < s_apn_cand_count; i++ )
        {
            if( strcmp( s_apn_cands[i], s_ok_apn_nvs ) == 0 )
            {
                if( i != 0 )
                {
                    char tmp[64];
                    memcpy( tmp, s_apn_cands[0], sizeof( tmp ) );
                    memcpy( s_apn_cands[0], s_apn_cands[i], sizeof( s_apn_cands[0] ) );
                    memcpy( s_apn_cands[i], tmp, sizeof( s_apn_cands[i] ) );
                }
                break;
            }
        }
    }
    if( s_apn_cand_count == 0 )
        snprintf( s_apn_cands[s_apn_cand_count++], sizeof( s_apn_cands[0] ), "internet" );
}

static void rotate_apn_candidate( void )
{
    if( s_apn_is_custom || s_apn_cand_count <= 1 )
        return;
    s_apn_cand_idx = ( s_apn_cand_idx + 1 ) % s_apn_cand_count;
    ESP_LOGW( TAG_LTE, "Rotating APN candidate -> %s", s_apn_cands[s_apn_cand_idx] );
}

static const char* get_active_target_apn( void )
{
    if( s_apn_cand_count <= 0 )
        return "internet";
    if( s_apn_cand_idx >= s_apn_cand_count )
        s_apn_cand_idx = 0;
    return s_apn_cands[s_apn_cand_idx];
}

static bool query_sim_identity( void )
{
    bool sim_ready = false;
    for( int i = 0; i < 16; i++ )
    {
        if( at_cmd_expect( "AT+CPIN?", "READY", s_resp_buf, sizeof( s_resp_buf ), 1500 ) )
        {
            sim_ready = true;
            break;
        }
        feedable_delay_ms( 500 );
    }
    if( !sim_ready )
    {
        ESP_LOGE( TAG_LTE, "SIM not ready (AT+CPIN? not READY)" );
        return false;
    }

    at_cmd_expect( "ATE0", "OK", NULL, 0, 800 );
    at_cmd_expect( "AT+CMEE=2", "OK", NULL, 0, 800 );
    at_cmd_expect( "AT+CSCLK=0", "OK", NULL, 0, 800 );
    at_cmd_expect( "AT+CPSMS=0", "OK", NULL, 0, 600 );
    at_cmd_expect( "AT+CEDRXS=0", "OK", NULL, 0, 600 );
    at_cmd_expect( "AT+CNMP=38", "OK", NULL, 0, 800 ); /* LTE only */

    /* IMSI */
    char imsi_buf[32] = { 0 };
    if( at_cmd_expect( "AT+CIMI", "OK", s_resp_buf, sizeof( s_resp_buf ), 1500 ) )
    {
        const char* p = s_resp_buf;
        while( p && *p )
        {
            if( isdigit( ( unsigned char ) *p ) )
            {
                size_t n = 0;
                while( isdigit( ( unsigned char ) p[n] ) && n < sizeof( imsi_buf ) - 1 )
                {
                    imsi_buf[n] = p[n];
                    n++;
                }
                imsi_buf[n] = '\0';
                if( n >= 14 )
                    break;
            }
            const char* nl = strchr( p, '\n' );
            if( !nl )
                break;
            p = nl + 1;
        }
    }
    portENTER_CRITICAL( &s_stat_mux );
    copy_bounded( s_imsi, sizeof( s_imsi ), imsi_buf );
    portEXIT_CRITICAL( &s_stat_mux );

    /* ICCID */
    char iccid_buf[32] = { 0 };
    if( at_cmd_expect( "AT+CICCID", "OK", s_resp_buf, sizeof( s_resp_buf ), 1500 ) )
    {
        const char* p = find_line_ci( s_resp_buf, "+ICCID:" );
        const char* src = p ? ( strchr( p, ':' ) + 1 ) : s_resp_buf;
        if( p )
        {
            size_t n = 0;
            for( const char* q = src; *q && n < sizeof( iccid_buf ) - 1; q++ )
                if( isdigit( ( unsigned char ) *q ) )
                    iccid_buf[n++] = *q;
            iccid_buf[n] = '\0';
        }
    }
    if( iccid_buf[0] == '\0' &&
        at_cmd_expect( "AT+CCID", "OK", s_resp_buf, sizeof( s_resp_buf ), 1500 ) )
    {
        const char* p = find_line_ci( s_resp_buf, "+CCID:" );
        if( p )
        {
            const char* src = strchr( p, ':' ) + 1;
            size_t      n   = 0;
            for( const char* q = src; *q && n < sizeof( iccid_buf ) - 1; q++ )
                if( isalnum( ( unsigned char ) *q ) )
                    iccid_buf[n++] = *q;
            iccid_buf[n] = '\0';
        }
    }
    portENTER_CRITICAL( &s_stat_mux );
    copy_bounded( s_iccid, sizeof( s_iccid ), iccid_buf );
    portEXIT_CRITICAL( &s_stat_mux );

    /* SPN */
    char spn_buf[32] = { 0 };
    if( at_cmd_expect( "AT+CSPN?", "OK", s_resp_buf, sizeof( s_resp_buf ), 1500 ) )
    {
        const char* p = find_line_ci( s_resp_buf, "+CSPN:" );
        if( p )
            extract_quoted( p, spn_buf, sizeof( spn_buf ) );
    }

    /* IMEI */
    if( at_cmd_expect( "AT+CGSN", "OK", s_resp_buf, sizeof( s_resp_buf ), 1500 ) )
    {
        const char* p = s_resp_buf;
        while( p && *p )
        {
            if( isdigit( ( unsigned char ) *p ) )
            {
                size_t n = 0;
                char   tmp[24] = { 0 };
                while( isdigit( ( unsigned char ) p[n] ) && n < sizeof( tmp ) - 1 )
                {
                    tmp[n] = p[n];
                    n++;
                }
                if( n == 15 )
                {
                    portENTER_CRITICAL( &s_stat_mux );
                    snprintf( s_imei, sizeof( s_imei ), "%s", tmp );
                    portEXIT_CRITICAL( &s_stat_mux );
                    break;
                }
            }
            const char* nl = strchr( p, '\n' );
            if( !nl )
                break;
            p = nl + 1;
        }
    }

    /* SIM swap detection */
    s_sim_swapped       = false;
    s_sim_identity_done = true;
    if( iccid_buf[0] != '\0' )
    {
        if( s_last_iccid_nvs[0] != '\0' && strcmp( s_last_iccid_nvs, iccid_buf ) != 0 )
        {
            ESP_LOGW( TAG_LTE, "SIM swap detected (ICCID changed) -> clearing cached APN/phone" );
            nvs_set_str_key( "ok_apn", NULL );
            nvs_set_str_key( "sim_phone", NULL );
            s_ok_apn_nvs[0] = '\0';
            s_sim_swapped   = true;
        }
        if( strcmp( s_last_iccid_nvs, iccid_buf ) != 0 )
        {
            nvs_set_str_key( "last_iccid", iccid_buf );
            copy_bounded( s_last_iccid_nvs, sizeof( s_last_iccid_nvs ), iccid_buf );
        }
    }

    char home_plmn[12] = { 0 };
    if( strlen( imsi_buf ) >= 5 )
        snprintf( home_plmn, sizeof( home_plmn ), "%.3s-%.2s", imsi_buf, imsi_buf + 3 );
    build_apn_candidates( home_plmn, spn_buf );
    return true;
}

static bool refresh_signal_and_radio_info( void )
{
    int csq_val = 99;
    if( at_cmd_expect( "AT+CSQ", "OK", s_resp_buf, sizeof( s_resp_buf ), 1000 ) )
    {
        const char* p = find_line_ci( s_resp_buf, "+CSQ:" );
        if( p )
        {
            int a = 99, b = 99;
            if( sscanf( strchr( p, ':' ), ":%d,%d", &a, &b ) >= 1 )
                csq_val = a;
        }
    }
    int   rsrp = 0;
    float rsrq = 0.0f;
    if( at_cmd_expect( "AT+CESQ", "OK", s_resp_buf, sizeof( s_resp_buf ), 1000 ) )
    {
        const char* p = find_line_ci( s_resp_buf, "+CESQ:" );
        if( p )
        {
            int f1 = 99, f2 = 99, f3 = 99, f4 = 99, f5 = 255, f6 = 255;
            if( sscanf( strchr( p, ':' ), ":%d,%d,%d,%d,%d,%d", &f1, &f2, &f3, &f4, &f5, &f6 ) == 6 )
            {
                if( f5 <= 34 )
                    rsrq = -19.5f + 0.5f * ( float ) f5;
                if( f6 >= 1 && f6 <= 97 )
                    rsrp = -140 + f6;
            }
        }
    }

    int  cereg_now = 0;
    bool got_cereg = false;
    if( at_cmd_expect( "AT+CEREG?", "OK", s_resp_buf, sizeof( s_resp_buf ), 1200 ) )
        got_cereg = parse_cereg_stat( s_resp_buf, &cereg_now );

    char cpsi_band[24] = { 0 };
    char cpsi_carrier[48] = { 0 };
    if( at_cmd_expect( "AT+CPSI?", "OK", s_resp_buf, sizeof( s_resp_buf ), 1000 ) )
    {
        const char* p = find_line_ci( s_resp_buf, "+CPSI:" );
        if( p )
        {
            char  line[256] = { 0 };
            const char* nl  = strchr( p, '\n' );
            size_t n        = nl ? ( size_t ) ( nl - p ) : strlen( p );
            if( n >= sizeof( line ) )
                n = sizeof( line ) - 1;
            memcpy( line, p, n );
            line[n] = '\0';
            char* save  = NULL;
            char* tok   = strtok_r( line, ",", &save ); /* +CPSI: LTE */
            char* rat   = tok ? strchr( tok, ':' ) : NULL;
            if( rat )
                rat++;
            char* fields[8] = { 0 };
            int   fi        = 0;
            while( ( tok = strtok_r( NULL, ",", &save ) ) != NULL && fi < 8 )
                fields[fi++] = tok;
            if( rat )
            {
                trim_inplace( rat );
                if( strstr( rat, "NO SERVICE" ) != NULL )
                {
                    snprintf( cpsi_carrier, sizeof( cpsi_carrier ), "No Service" );
                }
                else if( fi >= 5 )
                {
                    const char* mccmnc = fields[1];
                    const char* band   = fields[5];
                    if( band )
                    {
                        const char* b = strstr( band, "EUTRAN-" );
                        snprintf( cpsi_band, sizeof( cpsi_band ), "%s", b ? ( b + 7 ) : band );
                        trim_inplace( cpsi_band );
                    }
                    char plmn_norm[12] = { 0 };
                    if( mccmnc )
                    {
                        /* +CPSI prints e.g. 515-03 or 51503 */
                        if( strchr( mccmnc, '-' ) )
                            snprintf( plmn_norm, sizeof( plmn_norm ), "%s", mccmnc );
                        else if( strlen( mccmnc ) >= 5 )
                            snprintf( plmn_norm, sizeof( plmn_norm ), "%.3s-%.2s", mccmnc, mccmnc + 3 );
                    }
                    const carrier_profile_t* prof = lookup_ph_carrier( plmn_norm, NULL );
                    if( prof )
                        snprintf( cpsi_carrier, sizeof( cpsi_carrier ), "%s LTE (%s)", prof->carrier_name, plmn_norm );
                    else if( plmn_norm[0] != '\0' )
                        snprintf( cpsi_carrier, sizeof( cpsi_carrier ), "%s LTE (%s)", rat, plmn_norm );
                }
            }
        }
    }

    portENTER_CRITICAL( &s_stat_mux );
    s_csq      = csq_val;
    s_rssi_dbm = ( csq_val != 99 && csq_val <= 31 ) ? ( -113 + 2 * csq_val ) : 0;
    s_rsrp_dbm = rsrp;
    s_rsrq_db  = rsrq;
    if( got_cereg )
        s_cereg = cereg_now;
    if( cpsi_band[0] != '\0' )
        snprintf( s_band, sizeof( s_band ), "%s", cpsi_band );
    if( cpsi_carrier[0] != '\0' )
        snprintf( s_carrier, sizeof( s_carrier ), "%s", cpsi_carrier );
    portEXIT_CRITICAL( &s_stat_mux );
    return got_cereg;
}

static bool ensure_cid1_provisioned( const char* target_apn, bool force_reprovision )
{
    char cur_type[16] = { 0 }, cur_apn[64] = { 0 };
    bool already_ok = false;
    if( !force_reprovision &&
        at_cmd_expect( "AT+CGDCONT?", "OK", s_resp_buf, sizeof( s_resp_buf ), 1500 ) &&
        parse_cgdcont_cid1( s_resp_buf, cur_type, sizeof( cur_type ), cur_apn, sizeof( cur_apn ) ) )
    {
        if( strcasecmp( cur_type, "IP" ) == 0 && strcmp( cur_apn, target_apn ) == 0 )
            already_ok = true;
    }
    if( already_ok )
    {
        ESP_LOGI( TAG_LTE, "CID 1 already provisioned with IP/'%s'", target_apn );
        return true;
    }

    ESP_LOGI( TAG_LTE, "Provisioning CID 1 via CFUN=4 -> CGDCONT('%s') -> CFUN=1", target_apn );
    at_cmd_expect( "AT+CFUN=4", "OK", NULL, 0, 3000 );
    feedable_delay_ms( 400 );
    char cmd[128];
    snprintf( cmd, sizeof( cmd ), "AT+CGDCONT=%d,\"IP\",\"%s\"", LTE_PDP_CID, target_apn );
    bool ok = at_cmd_expect( cmd, "OK", NULL, 0, 1500 );
    snprintf( cmd, sizeof( cmd ), "AT+CGAUTH=%d,0", LTE_PDP_CID );
    at_cmd_expect( cmd, "OK", NULL, 0, 800 );
    feedable_delay_ms( 400 );
    at_cmd_expect( "AT+CFUN=1", "OK", NULL, 0, 4000 );
    at_cmd_expect( "AT+COPS=0", "OK", NULL, 0, 2000 );
    feedable_delay_ms( 800 );
    return ok;
}

static bool wait_for_cellular_registration( int max_wait_sec )
{
    at_cmd_expect( "AT+CEREG=2", "OK", NULL, 0, 600 );
    int loops = ( max_wait_sec > 0 ) ? ( max_wait_sec / 2 ) : 1;
    for( int i = 0; i < loops; i++ )
    {
        if( s_reconnect_req )
            return false;
        if( at_cmd_expect( "AT+CEREG?", "OK", s_resp_buf, sizeof( s_resp_buf ), 1500 ) )
        {
            int stat = 0;
            if( parse_cereg_stat( s_resp_buf, &stat ) )
            {
                portENTER_CRITICAL( &s_stat_mux );
                s_cereg = stat;
                portEXIT_CRITICAL( &s_stat_mux );
                if( stat == 1 || stat == 5 )
                {
                    ESP_LOGI( TAG_LTE, "EPS registered (stat=%d, %s) after %ds", stat, stat == 5 ? "Roaming" : "Home",
                              ( i + 1 ) * 2 );
                    return true;
                }
                if( stat == 3 )
                {
                    ESP_LOGW( TAG_LTE, "EPS registration denied (CEREG=3)" );
                    return false;
                }
                if( i % 3 == 0 )
                    ESP_LOGI( TAG_LTE, "Searching LTE (CEREG stat=%d, %ds / %ds)", stat, i * 2, max_wait_sec );
            }
        }
        if( i % 6 == 2 )
            refresh_signal_and_radio_info( );
        feedable_delay_ms( 2000 );
    }
    ESP_LOGW( TAG_LTE, "LTE registration timeout after %ds", max_wait_sec );
    return false;
}

/* -------------------------------------------------------------------------- */
/* --- Dial PPPoS ------------------------------------------------------------ */
/* -------------------------------------------------------------------------- */

static bool dial_ppp_server( const char* target_apn )
{
    pause_uart_rx_task( );

    if( !at_cmd_expect( "AT+CGATT?", "+CGATT: 1", NULL, 0, 1200 ) )
    {
        ESP_LOGI( TAG_LTE, "Attaching packet domain (AT+CGATT=1)..." );
        if( !at_cmd_expect( "AT+CGATT=1", "OK", NULL, 0, 8000 ) )
        {
            ESP_LOGE( TAG_LTE, "Packet domain attach failed" );
            resume_uart_rx_task( );
            return false;
        }
    }

    if( !at_cmd_expect( "AT+CGACT?", "+CGACT: 1,1", NULL, 0, 1200 ) )
    {
        char cmd[32];
        snprintf( cmd, sizeof( cmd ), "AT+CGACT=%d,1", LTE_PDP_CID );
        ESP_LOGI( TAG_LTE, "Activating PDP context (%s)...", cmd );
        if( !at_cmd_expect( cmd, "OK", NULL, 0, 10000 ) )
        {
            ESP_LOGE( TAG_LTE, "PDP activation failed for APN '%s'", target_apn );
            s_reconnect_req = false;
            resume_uart_rx_task( );
            return false;
        }
    }

    char pdp_ip[20] = { 0 };
    bool have_ipv4  = false;
    if( at_cmd_expect( "AT+CGPADDR=1", "OK", s_resp_buf, sizeof( s_resp_buf ), 1500 ) )
        have_ipv4 = parse_cgpaddr_ipv4( s_resp_buf, pdp_ip, sizeof( pdp_ip ) );
    if( !have_ipv4 )
    {
        ESP_LOGE( TAG_LTE, "CID 1 has no valid IPv4 address (CGPADDR)" );
        s_reconnect_req = false;
        resume_uart_rx_task( );
        return false;
    }
    ESP_LOGI( TAG_LTE, "CID 1 IPv4 verified (%s) for APN '%s'", pdp_ip, target_apn );

    at_cmd_expect( "AT+CNMI=0,0,0,0,0", "OK", NULL, 0, 600 );
    at_cmd_expect( "AT+CEREG=0", "OK", NULL, 0, 600 );
    at_cmd_expect( "AT+CREG=0", "OK", NULL, 0, 600 );
    at_cmd_expect( "AT+CGREG=0", "OK", NULL, 0, 600 );
    at_cmd_expect( "AT+CGEREP=0,0", "OK", NULL, 0, 600 );
    at_cmd_expect( "AT+CTZR=0", "OK", NULL, 0, 600 );

    portENTER_CRITICAL( &s_stat_mux );
    snprintf( s_apn, sizeof( s_apn ), "%s", target_apn );
    portEXIT_CRITICAL( &s_stat_mux );
    set_state( LTE_STATE_DIALING );

    char dial_cmd[32];
    snprintf( dial_cmd, sizeof( dial_cmd ), "ATD*99***%d#", LTE_PDP_CID );
    ESP_LOGI( TAG_LTE, "Dialing PPP (%s)...", dial_cmd );
    bool connected = at_cmd_expect( dial_cmd, "CONNECT", s_resp_buf, sizeof( s_resp_buf ), 10000 );
    if( !connected )
    {
        ESP_LOGW( TAG_LTE, "Dial failed (%s); ATH + retry...", s_resp_buf );
        at_cmd_expect( "ATH", "OK", NULL, 0, 1500 );
        feedable_delay_ms( 1200 );
        connected = at_cmd_expect( dial_cmd, "CONNECT", s_resp_buf, sizeof( s_resp_buf ), 10000 );
    }
    if( !connected )
    {
        ESP_LOGE( TAG_LTE, "PPP dial failed: %s", s_resp_buf );
        resume_uart_rx_task( );
        return false;
    }

    ESP_LOGI( TAG_LTE, "Modem CONNECT — entering PPPoS data mode" );
    s_ppp_phase_dead = false;
    s_ppp_stopping   = false;
    s_link_failed    = false;
    if( s_ppp_evg )
        xEventGroupClearBits( s_ppp_evg, LTE_PPP_DEAD_BIT );
    s_modem_data_mode = true;
    resume_uart_rx_task( );
    esp_netif_action_start( s_ppp_netif, 0, 0, 0 );
    return true;
}

static bool recover_modem_to_command_mode( void )
{
    pause_uart_rx_task( );
    s_modem_data_mode = false;
    s_passthrough_at  = true;

    const uint32_t cand_bauds[] = { ( uint32_t ) s_cfg.baud, 115200 };
    uint32_t       found_baud   = 0;

    for( size_t b = 0; b < 2 && found_baud == 0; b++ )
    {
        uart_wait_tx_done( s_cfg.uart_num, pdMS_TO_TICKS( 100 ) );
        uart_flush_input( s_cfg.uart_num );
        uart_set_baudrate( s_cfg.uart_num, cand_bauds[b] );
        feedable_delay_ms( 30 );
        if( at_cmd_expect( "AT", "OK", NULL, 0, 350 ) || at_cmd_expect( "AT", "OK", NULL, 0, 350 ) )
            found_baud = cand_bauds[b];
    }

    if( found_baud == 0 )
    {
        for( size_t b = 0; b < 2 && found_baud == 0; b++ )
        {
            uart_wait_tx_done( s_cfg.uart_num, pdMS_TO_TICKS( 100 ) );
            uart_flush_input( s_cfg.uart_num );
            uart_set_baudrate( s_cfg.uart_num, cand_bauds[b] );
            feedable_delay_ms( 1100 );
            uart_flush_input( s_cfg.uart_num );
            uart_write_bytes( s_cfg.uart_num, "+++", 3 );
            bool escaped = at_cmd_expect( NULL, "OK", NULL, 0, 1200 );
            if( !escaped )
                escaped = at_cmd_expect( "AT", "OK", NULL, 0, 600 );
            if( escaped )
            {
                found_baud = cand_bauds[b];
                at_cmd_expect( "ATH", "OK", NULL, 0, 1000 );
            }
        }
    }

    if( found_baud == 0 )
    {
        uart_flush_input( s_cfg.uart_num );
        uart_set_baudrate( s_cfg.uart_num, s_cfg.baud );
        ESP_LOGE( TAG_LTE, "Modem not responding to AT (check power/UART wiring)" );
        resume_uart_rx_task( );
        return false;
    }

    if( found_baud != ( uint32_t ) s_cfg.baud )
    {
        char ipr_cmd[32];
        snprintf( ipr_cmd, sizeof( ipr_cmd ), "AT+IPR=%d", s_cfg.baud );
        if( at_cmd_expect( ipr_cmd, "OK", NULL, 0, 800 ) )
        {
            uart_wait_tx_done( s_cfg.uart_num, pdMS_TO_TICKS( 100 ) );
            feedable_delay_ms( 80 );
            uart_flush_input( s_cfg.uart_num );
            uart_set_baudrate( s_cfg.uart_num, s_cfg.baud );
            feedable_delay_ms( 80 );
            if( at_cmd_expect( "AT", "OK", NULL, 0, 600 ) || at_cmd_expect( "AT", "OK", NULL, 0, 600 ) )
            {
                at_cmd_expect( "AT&W", "OK", NULL, 0, 800 );
                ESP_LOGI( TAG_LTE, "Modem UART locked at %d baud", s_cfg.baud );
            }
        }
    }

    resume_uart_rx_task( );
    return true;
}

/* -------------------------------------------------------------------------- */
/* --- Management task ------------------------------------------------------- */
/* -------------------------------------------------------------------------- */

static void lte_mgmt_task( void* arg )
{
    ( void ) arg;
    esp_task_wdt_add( NULL );

    /* Load NVS config */
    if( !nvs_get_str_key( "custom_apn", s_custom_apn_nvs, sizeof( s_custom_apn_nvs ) ) )
        s_custom_apn_nvs[0] = '\0';
    if( !nvs_get_str_key( "ok_apn", s_ok_apn_nvs, sizeof( s_ok_apn_nvs ) ) )
        s_ok_apn_nvs[0] = '\0';
    if( !nvs_get_str_key( "last_iccid", s_last_iccid_nvs, sizeof( s_last_iccid_nvs ) ) )
        s_last_iccid_nvs[0] = '\0';

    int            recovery_streak = 0;
    bool           did_boot_init   = false;
    const uint32_t ip_wait_ms      = 25000;

    while( 1 )
    {
        esp_task_wdt_reset( );
        if( !s_started )
        {
            feedable_delay_ms( 500 );
            continue;
        }

        s_reconnect_req = false;
        set_state( LTE_STATE_INIT );
        ESP_LOGI( TAG_LTE, "LTE bring-up/recovery cycle (tier %d)", recovery_streak );

        if( !recover_modem_to_command_mode( ) )
        {
            report_lte_failure( LTE_STATE_ERROR );
            recovery_streak++;
            feedable_delay_ms( 5000 );
            continue;
        }

        /* Baseline AT config + radio */
        at_cmd_expect( "ATE0", "OK", NULL, 0, 800 );
        at_cmd_expect( "AT+CMEE=2", "OK", NULL, 0, 800 );
        at_cmd_expect( "AT+CSCLK=0", "OK", NULL, 0, 800 );
        at_cmd_expect( "AT+CPSMS=0", "OK", NULL, 0, 600 );
        at_cmd_expect( "AT+CEDRXS=0", "OK", NULL, 0, 600 );
        at_cmd_expect( "AT+CNMP=38", "OK", NULL, 0, 800 );
        at_cmd_expect( "AT+COPS=0", "OK", NULL, 0, 2000 );

        /* Identity / SIM / APN candidates (refresh on boot and SIM swap) */
        if( !s_sim_identity_done || !did_boot_init || s_sim_swapped )
        {
            if( !query_sim_identity( ) )
            {
                report_lte_failure( LTE_STATE_ERROR );
                feedable_delay_ms( 3000 );
                continue;
            }
        }

        /* Tier 3 modem hard reset if repeated failures */
        if( recovery_streak >= 3 )
        {
            ESP_LOGW( TAG_LTE, "Tier 3 recovery: AT+CRESET modem hard reset" );
            at_cmd_expect( "AT+CRESET", "OK", NULL, 0, 2000 );
            feedable_delay_ms( 15000 );
            recovery_streak = 0;
            s_sim_identity_done = false;
            continue;
        }

        /* Tier 2 RF cycle after consecutive failures */
        bool need_cfun_cycle = ( recovery_streak == 2 );
        if( need_cfun_cycle )
        {
            ESP_LOGW( TAG_LTE, "Tier 2 recovery: CFUN=4/1 RF cycle" );
            at_cmd_expect( "AT+CFUN=4", "OK", NULL, 0, 3000 );
            feedable_delay_ms( 1200 );
            at_cmd_expect( "AT+CFUN=1", "OK", NULL, 0, 5000 );
            at_cmd_expect( "AT+COPS=0", "OK", NULL, 0, 2000 );
            feedable_delay_ms( 1500 );
        }

        const char* target_apn = get_active_target_apn( );
        if( !ensure_cid1_provisioned( target_apn, need_cfun_cycle || recovery_streak >= 1 ) )
        {
            ESP_LOGE( TAG_LTE, "CID 1 provisioning failed" );
            rotate_apn_candidate( );
            recovery_streak++;
            report_lte_failure( LTE_STATE_RECOVERING );
            feedable_delay_ms( 3000 );
            continue;
        }

        set_state( LTE_STATE_SEARCHING );
        refresh_signal_and_radio_info( );
        if( !wait_for_cellular_registration( 60 ) )
        {
            rotate_apn_candidate( );
            recovery_streak++;
            report_lte_failure( LTE_STATE_RECOVERING );
            feedable_delay_ms( 2000 );
            continue;
        }

        refresh_signal_and_radio_info( );
        if( !dial_ppp_server( target_apn ) )
        {
            rotate_apn_candidate( );
            recovery_streak++;
            report_lte_failure( LTE_STATE_RECOVERING );
            feedable_delay_ms( 2000 );
            continue;
        }

        did_boot_init = true;

        /* Wait for IPCP GOT_IP */
        uint32_t waited_ms = 0;
        while( waited_ms < ip_wait_ms && !s_link_failed && !s_connected && !s_reconnect_req )
        {
            feedable_delay_ms( 250 );
            waited_ms += 250;
        }
        if( !s_connected )
        {
            ESP_LOGW( TAG_LTE, "PPP IPCP timeout/failure (waited %ums)", ( unsigned ) waited_ms );
            stop_ppp_netif_clean( true );
            recover_modem_to_command_mode( );
            /* Retry the saved/current APN once before rotating to another candidate */
            if( recovery_streak > 0 )
                rotate_apn_candidate( );
            recovery_streak++;
            report_lte_failure( LTE_STATE_RECOVERING );
            feedable_delay_ms( 1500 );
            continue;
        }

        ESP_LOGI( TAG_LTE, "LTE CONNECTED (APN '%s', carrier '%s', RSRP %d dBm)", s_apn, s_carrier, s_rsrp_dbm );
        recovery_streak = 0;

        /* While connected, monitor link state */
        while( s_connected && !s_link_failed && !s_reconnect_req )
        {
            feedable_delay_ms( 1000 );
            esp_task_wdt_reset( );
        }

        if( s_link_failed || !s_connected )
        {
            bool was_conn = s_connected;
            mark_lost_ip( "Link down" );
            stop_ppp_netif_clean( true );
            s_modem_data_mode = false;
            recovery_streak++;
            set_state( LTE_STATE_RECOVERING );
            if( !was_conn )
                notify_lost_ip( );
        }
        feedable_delay_ms( 1500 );
    }
}

/* -------------------------------------------------------------------------- */
/* --- Public API ------------------------------------------------------------ */
/* -------------------------------------------------------------------------- */

esp_err_t lte_backhaul_init( const lte_config_t* cfg )
{
    if( cfg )
    {
        if( cfg->uart_num > 0 )
            s_cfg.uart_num = cfg->uart_num;
        if( cfg->tx_gpio >= 0 )
            s_cfg.tx_gpio = cfg->tx_gpio;
        if( cfg->rx_gpio >= 0 )
            s_cfg.rx_gpio = cfg->rx_gpio;
        if( cfg->baud > 0 )
            s_cfg.baud = cfg->baud;
        s_cfg.on_got_ip = cfg->on_got_ip;
        s_cfg.on_lost_ip = cfg->on_lost_ip;
        s_cfg.cb_arg = cfg->cb_arg;
    }

    if( s_at_mux == NULL )
        s_at_mux = xSemaphoreCreateRecursiveMutex( );
    if( s_uart_pause_sem == NULL )
        s_uart_pause_sem = xSemaphoreCreateBinary( );
    if( s_status_mux == NULL )
        s_status_mux = xSemaphoreCreateMutex( );
    if( s_ppp_evg == NULL )
    {
        s_ppp_evg = xEventGroupCreate( );
        if( s_ppp_evg )
            xEventGroupSetBits( s_ppp_evg, LTE_PPP_DEAD_BIT );
    }
    s_ppp_phase_dead = true;

    uart_config_t uart_config = {
        .baud_rate  = s_cfg.baud,
        .data_bits  = UART_DATA_8_BITS,
        .parity     = UART_PARITY_DISABLE,
        .stop_bits  = UART_STOP_BITS_1,
        .flow_ctrl  = UART_HW_FLOWCTRL_DISABLE,
        .source_clk = UART_SCLK_DEFAULT,
    };
    ESP_ERROR_CHECK( uart_driver_install( s_cfg.uart_num, LTE_UART_RX_BUF, LTE_UART_TX_BUF, 0, NULL, 0 ) );
    ESP_ERROR_CHECK( uart_param_config( s_cfg.uart_num, &uart_config ) );
    ESP_ERROR_CHECK( uart_set_pin( s_cfg.uart_num, s_cfg.tx_gpio, s_cfg.rx_gpio, UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE ) );
    gpio_set_pull_mode( ( gpio_num_t ) s_cfg.rx_gpio, GPIO_PULLUP_ONLY );
    uart_set_rx_timeout( s_cfg.uart_num, 2 );

    ESP_ERROR_CHECK( esp_event_handler_instance_register( IP_EVENT, IP_EVENT_PPP_GOT_IP, &on_ip_event, NULL, NULL ) );
    ESP_ERROR_CHECK( esp_event_handler_instance_register( IP_EVENT, IP_EVENT_PPP_LOST_IP, &on_ip_event, NULL, NULL ) );
    ESP_ERROR_CHECK( esp_event_handler_instance_register( NETIF_PPP_STATUS, ESP_EVENT_ANY_ID, &on_ip_event, NULL, NULL ) );

    esp_netif_config_t netif_cfg = ESP_NETIF_DEFAULT_PPP( );
    s_ppp_netif                  = esp_netif_new( &netif_cfg );
    if( s_ppp_netif == NULL )
    {
        ESP_LOGE( TAG_LTE, "Failed to create PPP netif" );
        return ESP_FAIL;
    }

    memset( &s_driver, 0, sizeof( s_driver ) );
    s_driver.base.post_attach = modem_post_attach;
    esp_err_t err             = esp_netif_attach( s_ppp_netif, &s_driver.base );
    if( err != ESP_OK )
    {
        ESP_LOGE( TAG_LTE, "Failed to attach modem driver: %s", esp_err_to_name( err ) );
        return err;
    }

    esp_netif_ppp_config_t ppp_cfg = {
        .ppp_phase_event_enabled = true,
        .ppp_error_event_enabled = true,
    };
    esp_netif_ppp_set_params( s_ppp_netif, &ppp_cfg );
    esp_err_t auth_err = esp_netif_ppp_set_auth(
        s_ppp_netif,
        ( esp_netif_auth_type_t ) ( NETIF_PPP_AUTHTYPE_NONE | NETIF_PPP_AUTHTYPE_PAP | NETIF_PPP_AUTHTYPE_CHAP ), "", "" );
    if( auth_err != ESP_OK )
        ESP_LOGW( TAG_LTE, "esp_netif_ppp_set_auth returned %s", esp_err_to_name( auth_err ) );

    xTaskCreatePinnedToCore( modem_uart_rx_task, "lte_uart_rx", 4096, NULL, 17, NULL, 1 );
    set_state( LTE_STATE_STOPPED );
    ESP_LOGI( TAG_LTE, "LTE modem initialized (UART%d TX=%d RX=%d @ %d baud)", s_cfg.uart_num, s_cfg.tx_gpio, s_cfg.rx_gpio,
              s_cfg.baud );
    return ESP_OK;
}

void lte_backhaul_start( void )
{
    if( s_started )
        return;
    s_started = true;
    xTaskCreatePinnedToCore( lte_mgmt_task, "lte_mgmt", 6144, NULL, 6, NULL, 0 );
}

void lte_backhaul_get_status( lte_status_t* out )
{
    if( !out )
        return;
    memset( out, 0, sizeof( *out ) );
    out->state     = s_state;
    out->connected = s_connected;
    if( s_status_mux )
        xSemaphoreTake( s_status_mux, portMAX_DELAY );
    out->ip      = s_ip;
    out->netmask = s_netmask;
    out->gw      = s_gw;
    snprintf( out->carrier, sizeof( out->carrier ), "%s", s_carrier );
    snprintf( out->band, sizeof( out->band ), "%s", s_band );
    snprintf( out->apn, sizeof( out->apn ), "%s", s_apn );
    snprintf( out->imei, sizeof( out->imei ), "%s", s_imei );
    snprintf( out->iccid, sizeof( out->iccid ), "%s", s_iccid );
    snprintf( out->imsi, sizeof( out->imsi ), "%s", s_imsi );
    out->csq      = s_csq;
    out->rssi_dbm = s_rssi_dbm;
    out->rsrp_dbm = s_rsrp_dbm;
    out->rsrq_db  = s_rsrq_db;
    out->cereg    = s_cereg;
    portENTER_CRITICAL( &s_stat_mux );
    out->rx_bytes = s_rx_bytes;
    out->tx_bytes = s_tx_bytes;
    portEXIT_CRITICAL( &s_stat_mux );
    if( s_status_mux )
        xSemaphoreGive( s_status_mux );
}

bool lte_backhaul_is_connected( void )
{
    return s_connected;
}

esp_netif_t* lte_backhaul_get_netif( void )
{
    return s_ppp_netif;
}

void lte_backhaul_set_custom_apn( const char* apn )
{
    char clean[64] = { 0 };
    if( apn )
    {
        size_t j = 0;
        for( size_t i = 0; apn[i] && j < sizeof( clean ) - 1; i++ )
        {
            char c = apn[i];
            if( isalnum( ( unsigned char ) c ) || c == '.' || c == '-' || c == '_' )
                clean[j++] = c;
        }
    }
    nvs_set_str_key( "custom_apn", clean );
    snprintf( s_custom_apn_nvs, sizeof( s_custom_apn_nvs ), "%s", clean );
    lte_backhaul_request_reconnect( );
}

void lte_backhaul_request_reconnect( void )
{
    s_reconnect_req = true;
}

#endif  // CONFIG_CUBICORE_WAN_LTE
