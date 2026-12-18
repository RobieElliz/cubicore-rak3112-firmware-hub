/*______                              _
 / _____)             _              | |
( (____  _____ ____ _| |_ _____  ____| |__
 \____ \| ___ |    (_   _) ___ |/ ___)  _ \
 _____) ) ____| | | || |_| ____( (___| | | |
(______/|_____)_|_|_| \__)_____)\____)_| |_|
  (C)2024 Semtech

Description:
    Configure LoRaHub and forward packets to a server over UDP.

License: Revised BSD License, see LICENSE.TXT file include in the project
*/

/* -------------------------------------------------------------------------- */
/* --- DEPENDENCIES --------------------------------------------------------- */

#include <stdint.h>  /* C99 types */
#include <stdbool.h> /* bool type */
#include <stdlib.h>  /* atoi, exit */

#include <sys/types.h>
#include <sys/socket.h> /* socket specific definitions */
#include <netdb.h>
#include <arpa/inet.h> /* IP address conversion stuff */
#include <pthread.h>

#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include <esp_log.h>
#include <esp_pthread.h>
#include <driver/gpio.h>
#include <driver/temperature_sensor.h>

/* WiFi, SNTP, ... */
#include <nvs.h>
#include <nvs_flash.h>
#include <esp_netif.h>
#include <esp_netif_sntp.h>

/* Services */
#include "wifi.h"
#include "display.h"
#include "http_server.h"
#include "pkt_fwd.h"
#include "status_led.h"
#include "button_mon.h"
#include "peer_link.h"
#include "wan_mgr.h"

#include "lorahub_version.h"
#include "main_defs.h"
#include "hw_board_defs.h"
#include "config_nvs.h"

/* -------------------------------------------------------------------------- */
/* --- PRIVATE MACROS ------------------------------------------------------- */

/* -------------------------------------------------------------------------- */
/* --- PRIVATE CONSTANTS ---------------------------------------------------- */

/* ESP32 logging tags */
static const char* TAG_MAIN = "main";

/* -------------------------------------------------------------------------- */
/* --- PRIVATE TYPES -------------------------------------------------------- */

/* -------------------------------------------------------------------------- */
/* --- PRIVATE VARIABLES (GLOBAL) ------------------------------------------- */

/* signal handling variables */
volatile bool exit_sig = false; /* 1 -> application terminates cleanly (shut down hardware, close open files, etc) */

/* SNTP configuration */
static char ntp_serv_addr[64] = CONFIG_SNTP_SERVER_ADDRESS; /* address of the SNTP server (host name or IPv4) */

/* Board specific */
#if !defined( CONFIG_CUBICORE_BOOT_DOUBLE_TAP_PROV )
static int user_button_pressed = 0; /* Number of time the user button has been pressed */
#endif

/* -------------------------------------------------------------------------- */
/* --- PRIVATE FUNCTIONS DECLARATION ---------------------------------------- */

#if !defined( CONFIG_CUBICORE_HAS_STATUS_LEDS )
static void configure_user_led( void );
static void set_user_led( bool on );
#endif
#if !defined( CONFIG_CUBICORE_BOOT_DOUBLE_TAP_PROV )
static void configure_user_button( void );
#endif

/* -------------------------------------------------------------------------- */
/* --- PRIVATE FUNCTIONS DEFINITION ----------------------------------------- */

#if defined( CONFIG_CUBICORE_BOOT_DOUBLE_TAP_PROV )
#define CUBICORE_NVS_NS "cubicore"
#define CUBICORE_NVS_KEY_PROV "prov_pending"

static bool consume_prov_pending_flag( void )
{
    nvs_handle_t handle;
    uint8_t      val = 0;
    if( nvs_open( CUBICORE_NVS_NS, NVS_READWRITE, &handle ) == ESP_OK )
    {
        if( nvs_get_u8( handle, CUBICORE_NVS_KEY_PROV, &val ) == ESP_OK && val != 0 )
        {
            nvs_set_u8( handle, CUBICORE_NVS_KEY_PROV, 0 );
            nvs_commit( handle );
        }
        nvs_close( handle );
    }
    return ( val != 0 );
}

static void on_boot_double_tap( void )
{
    ESP_LOGW( TAG_MAIN, "Double-tap BOOT -> entering WiFi BLE provisioning mode..." );
    status_led_set_state( STATUS_LED_PROVISIONING );

    nvs_handle_t handle;
    if( nvs_open( CUBICORE_NVS_NS, NVS_READWRITE, &handle ) == ESP_OK )
    {
        nvs_set_u8( handle, CUBICORE_NVS_KEY_PROV, 1 );
        nvs_commit( handle );
        nvs_close( handle );
    }

    vTaskDelay( pdMS_TO_TICKS( 250 ) );
    esp_restart( );
}
#endif  // CONFIG_CUBICORE_BOOT_DOUBLE_TAP_PROV

void wait_on_error( lorahub_error_t error, int line )
{
    /* Send error code to display (if available) */
    display_error_t err = { .err = error, .line = line };
    display_update_error( &err );

#if defined( CONFIG_CUBICORE_HAS_STATUS_LEDS )
    status_led_set_state( STATUS_LED_ERROR );
    vTaskDelay( pdMS_TO_TICKS( 10000 ) );
#else
    /* loop and blink LED for 10 seconds */
    bool led_status = true;
    for( int i = 0; i < 10; i++ )
    {
        led_status = !led_status;
        set_user_led( led_status );
        vTaskDelay( 1000 / portTICK_PERIOD_MS );
    };
#endif

    /* Reset the ESP32 */
    esp_restart( );
}

/* ~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~ */

#if !defined( CONFIG_CUBICORE_BOOT_DOUBLE_TAP_PROV )
static void IRAM_ATTR gpio_interrupt_handler( void* args )
{
    user_button_pressed += 1;
}
#endif

/* ~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~ */

#if !defined( CONFIG_CUBICORE_HAS_STATUS_LEDS )
static void configure_user_led( void )
{
#ifdef USER_LED_GPIO
    gpio_reset_pin( USER_LED_GPIO );
    gpio_set_direction( USER_LED_GPIO, GPIO_MODE_OUTPUT );
    gpio_set_level( USER_LED_GPIO, 0 );
#endif
}

/* ~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~ */

static void set_user_led( bool on )
{
#ifdef USER_LED_GPIO
    gpio_set_level( USER_LED_GPIO, ( on == true ) ? 1 : 0 );
#endif
}
#endif

/* ~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~ */

#if !defined( CONFIG_CUBICORE_BOOT_DOUBLE_TAP_PROV )
static void configure_user_button( void )
{
    gpio_reset_pin( USER_BUTTON_GPIO );
    gpio_set_direction( USER_BUTTON_GPIO, GPIO_MODE_INPUT );
    gpio_set_intr_type( USER_BUTTON_GPIO, GPIO_INTR_POSEDGE );

    gpio_install_isr_service( 0 );
    gpio_isr_handler_add( USER_BUTTON_GPIO, gpio_interrupt_handler, NULL );
}
#endif

/* ~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~ */

void thread_display( void )
{
    ESP_LOGI( TAG_MAIN, "start Display thread" );

#if defined( CONFIG_GATEWAY_DISPLAY )
    display_init( );
#else
    ESP_LOGW( TAG_MAIN, "No display initialized" );
    return;
#endif

    while( !exit_sig )
    {
        vTaskDelay( 1000 / portTICK_PERIOD_MS );
        display_refresh( );
    }
}

/* -------------------------------------------------------------------------- */
/* --- MAIN FUNCTION -------------------------------------------------------- */

void app_main( )
{
    int                         i; /* loop variable and temporary variable for return value */
    esp_err_t                   esp_err;
    temperature_sensor_handle_t temp_sensor             = NULL;
    bool                        reset_wifi_provisioning = false;

    /* threads */
    pthread_t thrid_display;

    /* display version informations */
    ESP_LOGI( TAG_MAIN, "*** LoRaHUB v%s ***", LORAHUB_FW_VERSION_STR );

    /* Initialize display */
    i = pthread_create( &thrid_display, NULL, ( void* ( * ) ( void* ) ) thread_display, NULL );
    if( i != 0 )
    {
        ESP_LOGE( TAG_MAIN, "ERROR: [main] impossible to create display thread" );
        wait_on_error( LRHB_ERROR_OS, __LINE__ );
    }

    /* Update display */
    display_update_status( DISPLAY_STATUS_INITIALIZING );

    /* configure LED */
#if defined( CONFIG_CUBICORE_HAS_STATUS_LEDS )
    status_led_init( );
    status_led_set_state( STATUS_LED_BOOT );
#else
    configure_user_led( );
#endif

    /* Initialize NVS to store WiFi configuration */
    ESP_ERROR_CHECK( nvs_flash_init( ) );

    /* Start inter-board UART peer link immediately so Basic claims GPIO43/44 early */
    peer_link_init( );

    /* configure user button for wifi provisioning reset */
#if defined( CONFIG_CUBICORE_BOOT_DOUBLE_TAP_PROV )
    if( consume_prov_pending_flag( ) )
    {
        reset_wifi_provisioning = true;
        status_led_set_state( STATUS_LED_PROVISIONING );
        display_update_status( DISPLAY_STATUS_WIFI_PROVISIONING );
    }
    button_mon_init( on_boot_double_tap );
#else
    configure_user_button( );
#endif

    /* Load configuration from NVS */
#ifdef CONFIG_GET_CFG_FROM_FLASH
    esp_err = lgw_nvs_load_config( );
    if( esp_err != ESP_OK )
    {
        ESP_LOGW( TAG_MAIN, "WARNING: [main] failed to load config from NVS" );
    }
#endif

    /* Initialize the underlying TCP/IP stack */
    ESP_ERROR_CHECK( esp_netif_init( ) );

#if defined( CONFIG_CUBICORE_WAN_LTE )
    /* Single Channel LTE: LTE primary WAN, saved Wi-Fi STA credentials are connected only after LTE fails */
    wan_mgr_init( );
    wan_mgr_set_prov_request( reset_wifi_provisioning );
    wan_mgr_start( );
    ESP_LOGI( TAG_MAIN, "Waiting for WAN (LTE primary, Wi-Fi fallback)..." );
    wan_mgr_wait_ready( 0 );
#else
    /* Wait for user request for WiFi provisioning reset (legacy startup timer when double-tap is off) */
#if CONFIG_WIFI_PROV_OVER_BLE && !defined( CONFIG_CUBICORE_BOOT_DOUBLE_TAP_PROV )
    uint8_t wait_prov_nb        = 0;
    uint8_t wait_prov_delay_max = ( uint8_t ) CONFIG_WIFI_PROV_DELAY_S;
#if !defined( CONFIG_CUBICORE_HAS_STATUS_LEDS )
    set_user_led( true );
#endif
    while( ( wait_prov_nb < wait_prov_delay_max ) && ( user_button_pressed == 0 ) )
    {
        ESP_LOGI( TAG_MAIN, "WiFi provisioning reset? (%u)", wait_prov_delay_max - wait_prov_nb );
        vTaskDelay( 1000 / portTICK_PERIOD_MS );
        wait_prov_nb += 1;
    }
    if( user_button_pressed > 0 )
    {
        reset_wifi_provisioning = true;
        /* Update status for display */
        display_update_status( DISPLAY_STATUS_WIFI_PROVISIONING );
    }
#if !defined( CONFIG_CUBICORE_HAS_STATUS_LEDS )
    set_user_led( false );
#endif
#endif  // CONFIG_WIFI_PROV_OVER_BLE && !CONFIG_CUBICORE_BOOT_DOUBLE_TAP_PROV

    /* Initialize WiFi driver and configure for STAtion mode */
    i = wifi_sta_init( reset_wifi_provisioning );
    if( i != 0 )
    {
        ESP_LOGE( TAG_MAIN, "ERROR: failed to initialize WiFi station" );
        wait_on_error( LRHB_ERROR_WIFI, __LINE__ );
    }

    peer_link_set_local_health( true, false );
#endif  // CONFIG_CUBICORE_WAN_LTE

    /* Update display */
    display_update_status( DISPLAY_STATUS_INITIALIZING );

    /* Initialize SNTP to get time from network */
#if defined( CONFIG_CUBICORE_WAN_LTE )
    if( wan_mgr_get_active( ) != WAN_ACTIVE_NONE )
#else
    if( wifi_get_status( ) == WIFI_STATUS_CONNECTED )
#endif
    {
        /* Get SNTP server address from loaded config */
        const lgw_nvs_cfg_t* nvs_cfg;
        lgw_nvs_get_config( &nvs_cfg );
        snprintf( ntp_serv_addr, sizeof( ntp_serv_addr ), "%s", nvs_cfg->sntp_address );

        ESP_LOGI( TAG_MAIN, "Initializing SNTP from %s...", ntp_serv_addr );
        esp_sntp_config_t config = ESP_NETIF_SNTP_DEFAULT_CONFIG( ntp_serv_addr );
        esp_netif_sntp_init( &config );
        if( ( esp_err = esp_netif_sntp_sync_wait( pdMS_TO_TICKS( 10000 ) ) ) != ESP_OK )
        {
            ESP_LOGE( TAG_MAIN, "ERROR: SNTP timeout with %s", esp_err_to_name( esp_err ) );
        }
        else
        {
            ESP_LOGI( TAG_MAIN, "SNTP initialized" );
        }
    }

    /* Initialize HTTP server */
    http_server_init( );

    /* Initialize temperature sensor (before running the pkt fwd thread) */
    temperature_sensor_config_t temp_sensor_config = TEMPERATURE_SENSOR_CONFIG_DEFAULT( -10, 80 );
    ESP_ERROR_CHECK( temperature_sensor_install( &temp_sensor_config, &temp_sensor ) );
    ESP_ERROR_CHECK( temperature_sensor_enable( temp_sensor ) );

    /* Start Packet Forwarder */
    launch_pkt_fwd( temp_sensor );

    while( !exit_sig )
    {
        vTaskDelay( 1000 / portTICK_PERIOD_MS );
    }

    /* ----------------------------------------------- */
    /* no need to clean anything as we will restart ;) */
    /* ----------------------------------------------- */

    ESP_LOGI( TAG_MAIN, "INFO: Exiting LoRaHUB" );

    /* Reset the ESP32 */
    esp_restart( );
}
