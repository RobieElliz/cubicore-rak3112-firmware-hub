/*
 * SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
 * Copyright (c) 2026 Cubicore - Robie Elliz Tizon (@RobieElliz)
 */
#include "peer_link.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <freertos/task.h>
#include <driver/uart.h>
#include <esp_log.h>
#include <esp_system.h>
#include <esp_timer.h>
#include <esp_wifi.h>

#include "status_led.h"

#if defined( CONFIG_CUBICORE_PEER_SYNC_ENABLE )

static const char* TAG_PEER = "peer_link";

#define PEER_UART_PORT UART_NUM_1
#define PEER_UART_BAUD 115200
#define PEER_RX_BUF_SIZE 512
#define PEER_LINE_MAX 320
#define PEER_HEARTBEAT_MS 2000
#define PEER_ONLINE_TIMEOUT_US ( 10 * 1000 * 1000LL )

static SemaphoreHandle_t s_mutex        = NULL;
static SemaphoreHandle_t s_creds_sem    = NULL;
static bool              s_initialized  = false;
static bool              s_wifi_ok      = false;
static bool              s_lns_ok       = false;
static bool              s_has_creds    = false;
static char              s_ssid[33]     = { 0 };
static char              s_pass[65]     = { 0 };
static uint32_t          s_cred_hash    = 0;
static volatile bool     s_ack_received = false;
static volatile int64_t  s_last_peer_us = 0;
static volatile bool     s_app_running  = false;

static uint32_t fnv1a_creds( const char* ssid, const char* pass )
{
    uint32_t h = 2166136261UL;
    for( const uint8_t* p = ( const uint8_t* ) ssid; *p != 0; p++ )
    {
        h ^= *p;
        h *= 16777619UL;
    }
    h ^= 0xFF;
    h *= 16777619UL;
    for( const uint8_t* p = ( const uint8_t* ) pass; *p != 0; p++ )
    {
        h ^= *p;
        h *= 16777619UL;
    }
    return h;
}

static uint16_t crc16_ccitt( const uint8_t* data, size_t len )
{
    uint16_t crc = 0xFFFF;
    for( size_t i = 0; i < len; i++ )
    {
        crc ^= ( uint16_t ) data[i] << 8;
        for( int b = 0; b < 8; b++ )
        {
            if( crc & 0x8000 )
            {
                crc = ( crc << 1 ) ^ 0x1021;
            }
            else
            {
                crc <<= 1;
            }
        }
    }
    return crc;
}

#if defined( CONFIG_CUBICORE_ROLE_MAIN )
static void hex_encode( const uint8_t* in, size_t len, char* out, size_t out_max )
{
    static const char hex[] = "0123456789ABCDEF";
    size_t            pos   = 0;
    for( size_t i = 0; i < len && ( pos + 2 ) < out_max; i++ )
    {
        out[pos++] = hex[( in[i] >> 4 ) & 0x0F];
        out[pos++] = hex[in[i] & 0x0F];
    }
    out[pos] = '\0';
}
#else
static int hex_val( char c )
{
    if( c >= '0' && c <= '9' )
        return c - '0';
    if( c >= 'A' && c <= 'F' )
        return c - 'A' + 10;
    if( c >= 'a' && c <= 'f' )
        return c - 'a' + 10;
    return -1;
}

static bool hex_decode( const char* in, char* out, size_t out_max )
{
    size_t len = strlen( in );
    if( ( len % 2 ) != 0 || ( len / 2 ) >= out_max )
    {
        return false;
    }
    for( size_t i = 0; i < len; i += 2 )
    {
        int hi = hex_val( in[i] );
        int lo = hex_val( in[i + 1] );
        if( hi < 0 || lo < 0 )
        {
            return false;
        }
        out[i / 2] = ( char ) ( ( hi << 4 ) | lo );
    }
    out[len / 2] = '\0';
    return true;
}
#endif

static void send_framed( const char* body )
{
    if( !s_initialized )
    {
        return;
    }
    uint16_t crc = crc16_ccitt( ( const uint8_t* ) body, strlen( body ) );
    char     line[PEER_LINE_MAX];
    int      n = snprintf( line, sizeof( line ), "@@LH:%s,%04X\n", body, crc );
    if( n > 0 && n < ( int ) sizeof( line ) )
    {
        uart_write_bytes( PEER_UART_PORT, line, n );
    }
}

#if defined( CONFIG_CUBICORE_ROLE_MAIN )
static void send_wifi_frame( void )
{
    char ssid_copy[33] = { 0 };
    char pass_copy[65] = { 0 };

    xSemaphoreTake( s_mutex, portMAX_DELAY );
    if( !s_has_creds )
    {
        xSemaphoreGive( s_mutex );
        return;
    }
    strncpy( ssid_copy, s_ssid, sizeof( ssid_copy ) - 1 );
    strncpy( pass_copy, s_pass, sizeof( pass_copy ) - 1 );
    xSemaphoreGive( s_mutex );

    char ssid_hex[68]  = { 0 };
    char pass_hex[132] = { 0 };
    hex_encode( ( const uint8_t* ) ssid_copy, strlen( ssid_copy ), ssid_hex, sizeof( ssid_hex ) );
    hex_encode( ( const uint8_t* ) pass_copy, strlen( pass_copy ), pass_hex, sizeof( pass_hex ) );

    char body[240];
    snprintf( body, sizeof( body ), "WIFI,%s,%s", ssid_hex, pass_hex );
    send_framed( body );
}

static void send_ping_frame( void )
{
    uint32_t hash = 0;
    xSemaphoreTake( s_mutex, portMAX_DELAY );
    hash = s_has_creds ? s_cred_hash : 0;
    xSemaphoreGive( s_mutex );

    char body[48];
    snprintf( body, sizeof( body ), "PING,%08lX", ( unsigned long ) hash );
    send_framed( body );
}
#else
static void send_hb_frame( void )
{
    uint32_t hash = 0;
    bool     has  = false;
    bool     w_ok = false;
    bool     l_ok = false;

    xSemaphoreTake( s_mutex, portMAX_DELAY );
    has  = s_has_creds;
    hash = has ? s_cred_hash : 0;
    w_ok = s_wifi_ok;
    l_ok = s_lns_ok;
    xSemaphoreGive( s_mutex );

    char body[64];
    snprintf( body, sizeof( body ), "HB,%d,%d,%d,%08lX", has ? 1 : 0, w_ok ? 1 : 0, l_ok ? 1 : 0,
              ( unsigned long ) hash );
    send_framed( body );
}

static void send_ack_frame( uint8_t ok )
{
    char body[32];
    snprintf( body, sizeof( body ), "ACK,%u", ok );
    send_framed( body );
}
#endif

static void handle_valid_body( char* body )
{
    s_last_peer_us = esp_timer_get_time( );

#if defined( CONFIG_CUBICORE_ROLE_MAIN )
    if( strncmp( body, "ACK,", 4 ) == 0 )
    {
        s_ack_received = true;
        status_led_set_peer_online( true );
        ESP_LOGI( TAG_PEER, "Basic peer ACKed WiFi sync (%s)", body + 4 );
    }
    else if( strncmp( body, "HB,", 3 ) == 0 )
    {
        int           peer_has = 0, peer_wifi = 0, peer_lns = 0;
        unsigned long peer_hash = 0;
        if( sscanf( body + 3, "%d,%d,%d,%lx", &peer_has, &peer_wifi, &peer_lns, &peer_hash ) == 4 )
        {
            status_led_set_peer_online( true );

            bool     need_push = false;
            uint32_t my_hash   = 0;
            xSemaphoreTake( s_mutex, portMAX_DELAY );
            if( s_has_creds && ( !peer_has || ( uint32_t ) peer_hash != s_cred_hash ) )
            {
                need_push = true;
                my_hash   = s_cred_hash;
            }
            xSemaphoreGive( s_mutex );

            if( need_push )
            {
                ESP_LOGI( TAG_PEER, "Peer WiFi hash mismatch (peer=%08lx, main=%08lX) -> pushing WiFi", peer_hash,
                          ( unsigned long ) my_hash );
                send_wifi_frame( );
            }
        }
    }
#else  /* CONFIG_CUBICORE_ROLE_BASIC */
    if( strncmp( body, "PING,", 5 ) == 0 )
    {
        unsigned long main_hash = 0;
        if( sscanf( body + 5, "%lx", &main_hash ) == 1 )
        {
            send_hb_frame( );
        }
    }
    else if( strncmp( body, "WIFI,", 5 ) == 0 )
    {
        char* p_ssid = body + 5;
        char* comma  = strchr( p_ssid, ',' );
        if( comma != NULL )
        {
            *comma       = '\0';
            char* p_pass = comma + 1;

            char new_ssid[33] = { 0 };
            char new_pass[65] = { 0 };
            if( hex_decode( p_ssid, new_ssid, sizeof( new_ssid ) ) &&
                hex_decode( p_pass, new_pass, sizeof( new_pass ) ) && ( new_ssid[0] != '\0' ) )
            {
                uint32_t new_hash = fnv1a_creds( new_ssid, new_pass );
                bool     changed  = false;
                bool     was_set  = false;

                xSemaphoreTake( s_mutex, portMAX_DELAY );
                was_set = s_has_creds;
                if( !s_has_creds || ( new_hash != s_cred_hash ) || ( strcmp( s_ssid, new_ssid ) != 0 ) ||
                    ( strcmp( s_pass, new_pass ) != 0 ) )
                {
                    changed = true;
                    strncpy( s_ssid, new_ssid, sizeof( s_ssid ) - 1 );
                    s_ssid[sizeof( s_ssid ) - 1] = '\0';
                    strncpy( s_pass, new_pass, sizeof( s_pass ) - 1 );
                    s_pass[sizeof( s_pass ) - 1] = '\0';
                    s_cred_hash                  = new_hash;
                    s_has_creds                  = true;
                }
                xSemaphoreGive( s_mutex );

                if( changed && s_app_running )
                {
                    ESP_LOGI( TAG_PEER, "Applying updated WiFi credentials from Main (SSID: %s)", new_ssid );
                    wifi_config_t wcfg = { 0 };
                    strncpy( ( char* ) wcfg.sta.ssid, new_ssid, sizeof( wcfg.sta.ssid ) );
                    strncpy( ( char* ) wcfg.sta.password, new_pass, sizeof( wcfg.sta.password ) );
                    esp_wifi_set_storage( WIFI_STORAGE_FLASH );
                    esp_wifi_set_config( WIFI_IF_STA, &wcfg );
                }
                else if( changed )
                {
                    ESP_LOGI( TAG_PEER, "Buffered initial WiFi credentials from Main (SSID: %s)", new_ssid );
                }

                send_ack_frame( 1 );

                if( s_creds_sem != NULL )
                {
                    xSemaphoreGive( s_creds_sem );
                }

                if( changed && was_set && s_app_running )
                {
                    ESP_LOGW( TAG_PEER, "WiFi credentials updated while running -> restarting to apply" );
                    vTaskDelay( pdMS_TO_TICKS( 200 ) );
                    esp_restart( );
                }
            }
            else
            {
                send_ack_frame( 0 );
            }
        }
    }
#endif
}

static void process_line( char* line )
{
    /* Strip trailing CR/LF */
    size_t len = strlen( line );
    while( len > 0 && ( line[len - 1] == '\r' || line[len - 1] == '\n' ) )
    {
        line[--len] = '\0';
    }

    /* Find preamble @@LH: (ignores any ROM boot banner text preceding it) */
    char* start = strstr( line, "@@LH:" );
    if( start == NULL )
    {
        return;
    }
    char* body       = start + 5;
    char* last_comma = strrchr( body, ',' );
    if( last_comma == NULL || strlen( last_comma + 1 ) != 4 )
    {
        return;
    }

    unsigned int rx_crc = 0;
    if( sscanf( last_comma + 1, "%4x", &rx_crc ) != 1 )
    {
        return;
    }
    *last_comma = '\0';

    uint16_t calc_crc = crc16_ccitt( ( const uint8_t* ) body, strlen( body ) );
    if( calc_crc != ( uint16_t ) rx_crc )
    {
        ESP_LOGW( TAG_PEER, "CRC mismatch on peer frame: %s", body );
        return;
    }

    handle_valid_body( body );
}

static void peer_link_task( void* arg )
{
    ( void ) arg;
    char    line_buf[PEER_LINE_MAX] = { 0 };
    size_t  line_pos                = 0;
    uint8_t rx_chunk[64];
    int64_t last_tx_us = 0;

    while( 1 )
    {
        int rx_len = uart_read_bytes( PEER_UART_PORT, rx_chunk, sizeof( rx_chunk ), pdMS_TO_TICKS( 100 ) );
        for( int i = 0; i < rx_len; i++ )
        {
            char c = ( char ) rx_chunk[i];
            if( c == '\n' )
            {
                line_buf[line_pos] = '\0';
                if( line_pos > 0 )
                {
                    process_line( line_buf );
                }
                line_pos = 0;
            }
            else if( line_pos < ( sizeof( line_buf ) - 1 ) )
            {
                line_buf[line_pos++] = c;
            }
            else
            {
                /* Overflow: discard and resync at next newline */
                line_pos = 0;
            }
        }

        int64_t now_us = esp_timer_get_time( );

#if defined( CONFIG_CUBICORE_ROLE_MAIN )
        status_led_set_peer_online( ( s_last_peer_us > 0 ) && ( ( now_us - s_last_peer_us ) < PEER_ONLINE_TIMEOUT_US ) );

        if( ( now_us - last_tx_us ) >= ( PEER_HEARTBEAT_MS * 1000LL ) )
        {
            last_tx_us = now_us;
            send_ping_frame( );
        }
#else
        if( ( now_us - last_tx_us ) >= ( PEER_HEARTBEAT_MS * 1000LL ) )
        {
            last_tx_us = now_us;
            send_hb_frame( );
        }
#endif
    }
}

void peer_link_init( void )
{
    if( s_initialized )
    {
        return;
    }

    s_mutex     = xSemaphoreCreateMutex( );
    s_creds_sem = xSemaphoreCreateBinary( );

    uart_config_t uart_config = {
        .baud_rate  = PEER_UART_BAUD,
        .data_bits  = UART_DATA_8_BITS,
        .parity     = UART_PARITY_DISABLE,
        .stop_bits  = UART_STOP_BITS_1,
        .flow_ctrl  = UART_HW_FLOWCTRL_DISABLE,
        .source_clk = UART_SCLK_DEFAULT,
    };

    ESP_ERROR_CHECK( uart_driver_install( PEER_UART_PORT, PEER_RX_BUF_SIZE, 0, 0, NULL, 0 ) );
    ESP_ERROR_CHECK( uart_param_config( PEER_UART_PORT, &uart_config ) );
    ESP_ERROR_CHECK( uart_set_pin( PEER_UART_PORT, CONFIG_CUBICORE_PEER_UART_TX_GPIO, CONFIG_CUBICORE_PEER_UART_RX_GPIO,
                                   UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE ) );

    /* Drain any startup ROM bootloader noise */
    uart_flush_input( PEER_UART_PORT );

    s_initialized = true;
    ESP_LOGI( TAG_PEER, "Peer UART initialized (TX=GPIO%d, RX=GPIO%d, %d bps)", CONFIG_CUBICORE_PEER_UART_TX_GPIO,
              CONFIG_CUBICORE_PEER_UART_RX_GPIO, PEER_UART_BAUD );

    xTaskCreate( peer_link_task, "peer_link", 4096, NULL, 4, NULL );
}

void peer_link_set_local_wifi_creds( const char* ssid, const char* password )
{
    if( !s_initialized || ssid == NULL || ssid[0] == '\0' )
    {
        return;
    }
    const char* pass_safe = ( password != NULL ) ? password : "";

    xSemaphoreTake( s_mutex, portMAX_DELAY );
    strncpy( s_ssid, ssid, sizeof( s_ssid ) - 1 );
    s_ssid[sizeof( s_ssid ) - 1] = '\0';
    strncpy( s_pass, pass_safe, sizeof( s_pass ) - 1 );
    s_pass[sizeof( s_pass ) - 1] = '\0';
    s_cred_hash                  = fnv1a_creds( s_ssid, s_pass );
    s_has_creds                  = true;
    s_app_running                = true;
    xSemaphoreGive( s_mutex );

#if defined( CONFIG_CUBICORE_ROLE_MAIN )
    s_ack_received = false;
    status_led_set_state( STATUS_LED_SYNCING_PEER );
    for( int attempt = 0; attempt < 5 && !s_ack_received; attempt++ )
    {
        send_wifi_frame( );
        vTaskDelay( pdMS_TO_TICKS( 300 ) );
    }
#endif
}

void peer_link_set_local_health( bool wifi_ok, bool lns_ok )
{
    if( !s_initialized )
    {
        return;
    }
    xSemaphoreTake( s_mutex, portMAX_DELAY );
    s_wifi_ok     = wifi_ok;
    s_lns_ok      = lns_ok;
    s_app_running = true;
    xSemaphoreGive( s_mutex );
}

bool peer_link_wait_for_wifi_creds( char* ssid_out, size_t ssid_max, char* pass_out, size_t pass_max,
                                    uint32_t timeout_ms )
{
    if( !s_initialized )
    {
        return false;
    }

    TickType_t wait_ticks = ( timeout_ms == 0 ) ? portMAX_DELAY : pdMS_TO_TICKS( timeout_ms );
    while( 1 )
    {
        xSemaphoreTake( s_mutex, portMAX_DELAY );
        if( s_has_creds )
        {
            if( ssid_out != NULL && ssid_max > 0 )
            {
                strncpy( ssid_out, s_ssid, ssid_max - 1 );
                ssid_out[ssid_max - 1] = '\0';
            }
            if( pass_out != NULL && pass_max > 0 )
            {
                strncpy( pass_out, s_pass, pass_max - 1 );
                pass_out[pass_max - 1] = '\0';
            }
            xSemaphoreGive( s_mutex );
            return true;
        }
        xSemaphoreGive( s_mutex );

        if( xSemaphoreTake( s_creds_sem, wait_ticks ) != pdTRUE )
        {
            return false;
        }
    }
}

bool peer_link_is_peer_online( void )
{
    if( !s_initialized || s_last_peer_us == 0 )
    {
        return false;
    }
    return ( esp_timer_get_time( ) - s_last_peer_us ) < PEER_ONLINE_TIMEOUT_US;
}

#else

void peer_link_init( void )
{
}

void peer_link_set_local_wifi_creds( const char* ssid, const char* password )
{
    ( void ) ssid;
    ( void ) password;
}

void peer_link_set_local_health( bool wifi_ok, bool lns_ok )
{
    ( void ) wifi_ok;
    ( void ) lns_ok;
}

bool peer_link_wait_for_wifi_creds( char* ssid_out, size_t ssid_max, char* pass_out, size_t pass_max,
                                    uint32_t timeout_ms )
{
    ( void ) ssid_out;
    ( void ) ssid_max;
    ( void ) pass_out;
    ( void ) pass_max;
    ( void ) timeout_ms;
    return false;
}

bool peer_link_is_peer_online( void )
{
    return false;
}

#endif
