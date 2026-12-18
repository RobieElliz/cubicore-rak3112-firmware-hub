/*
 * SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
 * Copyright (c) 2026 Cubicore - Robie Elliz Tizon (@RobieElliz)
 */
#include "status_led.h"

#include <stdint.h>
#include <math.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <driver/ledc.h>
#include <esp_timer.h>

#include "hw_board_defs.h"

#if defined( CONFIG_CUBICORE_HAS_STATUS_LEDS ) && defined( USER_LED_BLUE_GPIO ) && defined( USER_LED_GREEN_GPIO )

#define LEDC_MODE_USED LEDC_LOW_SPEED_MODE
#define LEDC_TIMER_USED LEDC_TIMER_0
#define LEDC_DUTY_RES LEDC_TIMER_8_BIT
#define LEDC_MAX_DUTY 255
#define LEDC_FREQ_HZ 5000
#define LEDC_CH_BLUE LEDC_CHANNEL_0
#define LEDC_CH_GREEN LEDC_CHANNEL_1

#define LED_TICK_MS 25
#define ACTIVITY_PULSE_US ( 70 * 1000 )

static volatile status_led_state_t s_state          = STATUS_LED_BOOT;
#if defined( CONFIG_CUBICORE_PEER_SYNC_ENABLE )
static volatile bool s_peer_online = false;
#else
static volatile bool s_peer_online = true; /* standalone build: no peer to wait for */
#endif
static volatile int64_t s_activity_until = 0;

static void set_led_duty( uint8_t blue, uint8_t green )
{
    ledc_set_duty( LEDC_MODE_USED, LEDC_CH_BLUE, blue );
    ledc_update_duty( LEDC_MODE_USED, LEDC_CH_BLUE );
    ledc_set_duty( LEDC_MODE_USED, LEDC_CH_GREEN, green );
    ledc_update_duty( LEDC_MODE_USED, LEDC_CH_GREEN );
}

/* Smooth gamma-like breathing value (0..255) for phase in [0, period_ms) */
static uint8_t breath_curve( uint32_t tick_ms, uint32_t period_ms, uint8_t min_duty, uint8_t max_duty )
{
    float phase = ( float ) ( tick_ms % period_ms ) / ( float ) period_ms;
    float s     = 0.5f * ( 1.0f - cosf( 2.0f * ( float ) M_PI * phase ) ); /* 0..1..0 */
    float gamma = s * s;                                                   /* perceptual curve */
    return ( uint8_t ) ( min_duty + ( uint8_t ) ( ( float ) ( max_duty - min_duty ) * gamma ) );
}

static void status_led_task( void* arg )
{
    ( void ) arg;
    uint32_t elapsed_ms = 0;

    while( 1 )
    {
        status_led_state_t st         = s_state;
        bool               peer_ok    = s_peer_online;
        int64_t            now_us     = esp_timer_get_time( );
        bool               act_flash  = ( now_us < s_activity_until );
        uint8_t            blue_duty  = 0;
        uint8_t            green_duty = 0;

        switch( st )
        {
        case STATUS_LED_OFF:
            blue_duty  = 0;
            green_duty = 0;
            break;

        case STATUS_LED_BOOT:
            /* Fast Blue blink */
            blue_duty  = ( ( elapsed_ms / 200 ) % 2 == 0 ) ? 180 : 0;
            green_duty = 0;
            break;

        case STATUS_LED_WIFI_CONNECTING:
            /* Medium Blue blink */
            blue_duty  = ( ( elapsed_ms / 350 ) % 2 == 0 ) ? 200 : 0;
            green_duty = 0;
            break;

        case STATUS_LED_PROVISIONING:
            /* Smooth breathing Blue */
            blue_duty  = breath_curve( elapsed_ms, 2000, 4, 255 );
            green_duty = 0;
            break;

        case STATUS_LED_SYNCING_PEER:
            /* Cyan/Aqua mix pulse (Blue + Green together) */
            blue_duty  = ( ( elapsed_ms / 150 ) % 2 == 0 ) ? 180 : 40;
            green_duty = blue_duty;
            break;

        case STATUS_LED_OPERATIONAL:
            if( peer_ok )
            {
                /* Both boards online & healthy: steady Green */
                green_duty = 180;
            }
            else
            {
                /* Main online, waiting on Basic peer heartbeat: gentle Green breathing */
                green_duty = breath_curve( elapsed_ms, 2400, 35, 200 );
            }
            /* Brief Blue flash on LoRa RX/TX packet */
            blue_duty = act_flash ? 255 : 0;
            break;

        case STATUS_LED_OPERATIONAL_FALLBACK:
            /* Operational on Wi-Fi fallback WAN: Green slow blink + Blue RX/TX activity flash */
            green_duty = ( ( elapsed_ms / 500 ) % 2 == 0 ) ? 180 : 0;
            blue_duty  = act_flash ? 255 : 0;
            break;

        case STATUS_LED_ERROR:
            /* Fast alternating Blue/Green error strobe */
            if( ( elapsed_ms / 125 ) % 2 == 0 )
            {
                blue_duty  = 255;
                green_duty = 0;
            }
            else
            {
                blue_duty  = 0;
                green_duty = 255;
            }
            break;
        }

        set_led_duty( blue_duty, green_duty );
        vTaskDelay( pdMS_TO_TICKS( LED_TICK_MS ) );
        elapsed_ms += LED_TICK_MS;
    }
}

void status_led_init( void )
{
    ledc_timer_config_t timer_cfg = {
        .speed_mode      = LEDC_MODE_USED,
        .duty_resolution = LEDC_DUTY_RES,
        .timer_num       = LEDC_TIMER_USED,
        .freq_hz         = LEDC_FREQ_HZ,
        .clk_cfg         = LEDC_AUTO_CLK,
    };
    ESP_ERROR_CHECK( ledc_timer_config( &timer_cfg ) );

    ledc_channel_config_t ch_blue = {
        .gpio_num   = USER_LED_BLUE_GPIO,
        .speed_mode = LEDC_MODE_USED,
        .channel    = LEDC_CH_BLUE,
        .intr_type  = LEDC_INTR_DISABLE,
        .timer_sel  = LEDC_TIMER_USED,
        .duty       = 0,
        .hpoint     = 0,
    };
    ESP_ERROR_CHECK( ledc_channel_config( &ch_blue ) );

    ledc_channel_config_t ch_green = {
        .gpio_num   = USER_LED_GREEN_GPIO,
        .speed_mode = LEDC_MODE_USED,
        .channel    = LEDC_CH_GREEN,
        .intr_type  = LEDC_INTR_DISABLE,
        .timer_sel  = LEDC_TIMER_USED,
        .duty       = 0,
        .hpoint     = 0,
    };
    ESP_ERROR_CHECK( ledc_channel_config( &ch_green ) );

    xTaskCreate( status_led_task, "status_led", 2048, NULL, 2, NULL );
}

void status_led_set_state( status_led_state_t state )
{
    s_state = state;
}

void status_led_set_peer_online( bool online )
{
    s_peer_online = online;
}

void status_led_pulse_activity( void )
{
    s_activity_until = esp_timer_get_time( ) + ACTIVITY_PULSE_US;
}

#else

void status_led_init( void )
{
}

void status_led_set_state( status_led_state_t state )
{
    ( void ) state;
}

void status_led_set_peer_online( bool online )
{
    ( void ) online;
}

void status_led_pulse_activity( void )
{
}

#endif
