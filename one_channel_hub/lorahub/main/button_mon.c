/*
 * SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
 * Copyright (c) 2026 Cubicore - Robie Elliz Tizon (@RobieElliz)
 */
#include "button_mon.h"

#include <stdbool.h>
#include <stdint.h>

#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <driver/gpio.h>
#include <esp_log.h>
#include <esp_timer.h>

#include "hw_board_defs.h"

#if defined( CONFIG_CUBICORE_BOOT_DOUBLE_TAP_PROV )

static const char* TAG_BTN = "btn_mon";

#define BTN_POLL_MS 20
#define BTN_DEBOUNCE_MS 40
#define BTN_DOUBLE_TAP_WINDOW_US ( 700 * 1000 )

static button_double_tap_cb_t s_double_tap_cb = NULL;

static void button_mon_task( void* arg )
{
    ( void ) arg;

    /* Wait until BOOT button is released after power-on/reset */
    while( gpio_get_level( USER_BUTTON_GPIO ) == 0 )
    {
        vTaskDelay( pdMS_TO_TICKS( 50 ) );
    }

    bool    stable_pressed   = false;
    bool    last_raw_pressed = false;
    int64_t last_change_us   = esp_timer_get_time( );
    uint8_t tap_count        = 0;
    int64_t first_tap_us     = 0;

    while( 1 )
    {
        int64_t now_us      = esp_timer_get_time( );
        bool    raw_pressed = ( gpio_get_level( USER_BUTTON_GPIO ) == 0 );

        if( raw_pressed != last_raw_pressed )
        {
            last_raw_pressed = raw_pressed;
            last_change_us   = now_us;
        }
        else if( ( raw_pressed != stable_pressed ) && ( ( now_us - last_change_us ) >= ( BTN_DEBOUNCE_MS * 1000 ) ) )
        {
            stable_pressed = raw_pressed;
            if( !stable_pressed )
            {
                /* Completed a press+release tap */
                if( ( tap_count == 0 ) || ( ( now_us - first_tap_us ) > BTN_DOUBLE_TAP_WINDOW_US ) )
                {
                    tap_count    = 1;
                    first_tap_us = now_us;
                    ESP_LOGD( TAG_BTN, "BOOT tap 1 detected" );
                }
                else
                {
                    tap_count = 0;
                    ESP_LOGI( TAG_BTN, "BOOT double-tap detected!" );
                    if( s_double_tap_cb != NULL )
                    {
                        s_double_tap_cb( );
                    }
                }
            }
        }

        if( ( tap_count > 0 ) && ( ( now_us - first_tap_us ) > BTN_DOUBLE_TAP_WINDOW_US ) )
        {
            tap_count = 0;
        }

        vTaskDelay( pdMS_TO_TICKS( BTN_POLL_MS ) );
    }
}

void button_mon_init( button_double_tap_cb_t on_double_tap )
{
    s_double_tap_cb = on_double_tap;

    gpio_config_t io_conf = {
        .pin_bit_mask = ( 1ULL << USER_BUTTON_GPIO ),
        .mode         = GPIO_MODE_INPUT,
        .pull_up_en   = GPIO_PULLUP_ENABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type    = GPIO_INTR_DISABLE,
    };
    ESP_ERROR_CHECK( gpio_config( &io_conf ) );

    xTaskCreate( button_mon_task, "button_mon", 3072, NULL, 5, NULL );
}

#else

void button_mon_init( button_double_tap_cb_t on_double_tap )
{
    ( void ) on_double_tap;
}

#endif
