/*
 * SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0
 */

#include "ws2812_ind.h"

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "driver/gpio.h"
#include "driver/rmt_tx.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/portmacro.h"
#include "freertos/task.h"

static const char *TAG = "ws2812_ind";

/* Subboard connector Pin 8 (H8) RGB_LED: GPIO12 on left slot, GPIO10 on right slot. */
#define WS2812_GPIO_LEFT        GPIO_NUM_12
#define WS2812_GPIO_RIGHT       GPIO_NUM_10
#define WS2812_CHANNEL_COUNT    2U

/* Drive up to 4 LEDs with identical color (a single WS2812 latches the first 24 bits and ignores the rest). */
#define WS2812_LED_COUNT        4U
#define WS2812_RMT_RES_HZ       (10U * 1000U * 1000U) /* 10 MHz -> 100 ns / tick */

/* 50 Hz smooth animation loop */
#define WS2812_TICK_MS          20U

/* Idle power indicator: steady red */
#define WS2812_PWR_RED_R        80U
#define WS2812_PWR_RED_G        0U
#define WS2812_PWR_RED_B        0U

/* Recognition success: 2 fast bright blue flashes */
#define WS2812_BLINK_CYCLES     2U
#define WS2812_BLINK_PRE_OFF_MS 55U
#define WS2812_BLINK_ON_MS      75U
#define WS2812_BLINK_OFF_MS     75U
#define WS2812_BLUE_PEAK_R      0U
#define WS2812_BLUE_PEAK_G      24U
#define WS2812_BLUE_PEAK_B      255U

typedef struct {
    gpio_num_t gpio;
    rmt_channel_handle_t chan;
    rmt_encoder_handle_t encoder;
    bool enabled;
} ws2812_slot_ch_t;

static ws2812_slot_ch_t s_chans[WS2812_CHANNEL_COUNT] = {
    {.gpio = WS2812_GPIO_LEFT},
    {.gpio = WS2812_GPIO_RIGHT},
};
static portMUX_TYPE s_lock = portMUX_INITIALIZER_UNLOCKED;
static uint8_t s_target_strength_pct;
static bool s_blue_blink_req;
static volatile bool s_sleep_req;
static volatile bool s_task_paused;
static bool s_initialized;

static uint8_t s_last_r = 0xFFU;
static uint8_t s_last_g = 0xFFU;
static uint8_t s_last_b = 0xFFU;

static void ws2812_send_rgb(uint8_t r, uint8_t g, uint8_t b, bool force)
{
    if (!force && r == s_last_r && g == s_last_g && b == s_last_b) {
        return;
    }
    s_last_r = r;
    s_last_g = g;
    s_last_b = b;

    uint8_t grb[WS2812_LED_COUNT * 3U];
    for (size_t i = 0; i < WS2812_LED_COUNT; ++i) {
        grb[i * 3U + 0U] = g;
        grb[i * 3U + 1U] = r;
        grb[i * 3U + 2U] = b;
    }

    const rmt_transmit_config_t tx_cfg = {
        .loop_count = 0,
        .flags.eot_level = 0,
    };

    for (size_t i = 0; i < WS2812_CHANNEL_COUNT; ++i) {
        if (!s_chans[i].chan || !s_chans[i].encoder || !s_chans[i].enabled) {
            continue;
        }
        if (rmt_transmit(s_chans[i].chan, s_chans[i].encoder, grb, sizeof(grb), &tx_cfg) == ESP_OK) {
            (void)rmt_tx_wait_all_done(s_chans[i].chan, pdMS_TO_TICKS(20));
        }
    }
}

/* Quadratic gamma curve so closer card proximity feels perceptually smooth from dim blue to full bright blue. */
uint8_t ws2812_ind_strength_to_blue(uint8_t strength_pct)
{
    if (strength_pct == 0U) {
        return 0U;
    }
    if (strength_pct > 100U) {
        strength_pct = 100U;
    }
    const uint32_t s = strength_pct;
    return (uint8_t)(10U + (s * s * 245U) / 10000U);
}

static int32_t smooth_step(int32_t cur, int32_t target, int32_t rise_pct, int32_t fall_pct)
{
    const int32_t diff = target - cur;
    if (diff == 0) {
        return cur;
    }
    int32_t step;
    if (diff > 0) {
        step = (diff * rise_pct) / 100;
        if (step < 5) {
            step = (diff < 5) ? diff : 5;
        }
    } else {
        step = (diff * fall_pct) / 100;
        if (step > -4) {
            step = (diff > -4) ? diff : -4;
        }
    }
    int32_t next = cur + step;
    if (next < 0) {
        next = 0;
    } else if (next > 255) {
        next = 255;
    }
    return next;
}

static void ws2812_ind_task(void *arg)
{
    (void)arg;
    int32_t cur_r = (int32_t)WS2812_PWR_RED_R;
    int32_t cur_b = 0;

    while (true) {
        if (s_sleep_req) {
            s_task_paused = true;
            cur_r = (int32_t)WS2812_PWR_RED_R;
            cur_b = 0;
            vTaskDelay(pdMS_TO_TICKS(WS2812_TICK_MS));
            continue;
        }
        s_task_paused = false;

        bool do_blue_blink = false;
        uint8_t strength_pct = 0;

        portENTER_CRITICAL(&s_lock);
        if (s_blue_blink_req) {
            do_blue_blink = true;
            s_blue_blink_req = false;
        }
        strength_pct = s_target_strength_pct;
        portEXIT_CRITICAL(&s_lock);

        if (do_blue_blink) {
            /* Brief dark gap first so the 2 fast blue flashes pop sharply even from bright blue. */
            ws2812_send_rgb(0, 0, 0, false);
            vTaskDelay(pdMS_TO_TICKS(WS2812_BLINK_PRE_OFF_MS));

            for (unsigned i = 0; i < WS2812_BLINK_CYCLES && !s_sleep_req; ++i) {
                ws2812_send_rgb(WS2812_BLUE_PEAK_R, WS2812_BLUE_PEAK_G, WS2812_BLUE_PEAK_B, false);
                vTaskDelay(pdMS_TO_TICKS(WS2812_BLINK_ON_MS));
                if (s_sleep_req) {
                    break;
                }
                ws2812_send_rgb(0, 0, 0, false);
                vTaskDelay(pdMS_TO_TICKS(WS2812_BLINK_OFF_MS));
            }
            cur_r = 0;
            cur_b = 0;
            continue;
        }

        const int32_t target_r = (strength_pct == 0U) ? (int32_t)WS2812_PWR_RED_R : 0;
        const int32_t target_b = (int32_t)ws2812_ind_strength_to_blue(strength_pct);

        /* Cross-fade cleanly: when switching into blue proximity, drop red fast; when leaving, return to red. */
        cur_r = smooth_step(cur_r, target_r, 25, 45);
        cur_b = smooth_step(cur_b, target_b, 38, 25);

        ws2812_send_rgb((uint8_t)cur_r, 0, (uint8_t)cur_b, false);
        vTaskDelay(pdMS_TO_TICKS(WS2812_TICK_MS));
    }
}

static esp_err_t init_single_channel(ws2812_slot_ch_t *ch)
{
    (void)gpio_hold_dis(ch->gpio);
    (void)gpio_sleep_sel_dis(ch->gpio);

    const rmt_tx_channel_config_t chan_cfg = {
        .gpio_num = ch->gpio,
        .clk_src = RMT_CLK_SRC_DEFAULT,
        .resolution_hz = WS2812_RMT_RES_HZ,
        .mem_block_symbols = 64,
        .trans_queue_depth = 2,
    };
    esp_err_t ret = rmt_new_tx_channel(&chan_cfg, &ch->chan);
    if (ret != ESP_OK) {
        ESP_LOGW(TAG, "RMT TX channel init failed on GPIO%d: %s", (int)ch->gpio, esp_err_to_name(ret));
        ch->chan = NULL;
        return ret;
    }

    /* WS2812 timing at 10 MHz (100 ns/tick):
     *   bit0: 300 ns high + 900 ns low
     *   bit1: 900 ns high + 300 ns low */
    const rmt_bytes_encoder_config_t enc_cfg = {
        .bit0 = {
            .level0 = 1,
            .duration0 = 3,
            .level1 = 0,
            .duration1 = 9,
        },
        .bit1 = {
            .level0 = 1,
            .duration0 = 9,
            .level1 = 0,
            .duration1 = 3,
        },
        .flags.msb_first = 1,
    };
    ret = rmt_new_bytes_encoder(&enc_cfg, &ch->encoder);
    if (ret != ESP_OK) {
        ESP_LOGW(TAG, "RMT bytes encoder init failed on GPIO%d: %s", (int)ch->gpio, esp_err_to_name(ret));
        (void)rmt_del_channel(ch->chan);
        ch->chan = NULL;
        ch->encoder = NULL;
        return ret;
    }

    ret = rmt_enable(ch->chan);
    if (ret != ESP_OK) {
        ESP_LOGW(TAG, "RMT enable failed on GPIO%d: %s", (int)ch->gpio, esp_err_to_name(ret));
        (void)rmt_del_encoder(ch->encoder);
        (void)rmt_del_channel(ch->chan);
        ch->chan = NULL;
        ch->encoder = NULL;
        return ret;
    }
    ch->enabled = true;
    return ESP_OK;
}

esp_err_t ws2812_ind_init(void)
{
    if (s_initialized) {
        return ESP_OK;
    }

    unsigned ready_cnt = 0;
    for (size_t i = 0; i < WS2812_CHANNEL_COUNT; ++i) {
        if (init_single_channel(&s_chans[i]) == ESP_OK) {
            ++ready_cnt;
        }
    }
    if (ready_cnt == 0U) {
        return ESP_FAIL;
    }

    /* Power-on indicator: steady red immediately on boot. */
    ws2812_send_rgb(WS2812_PWR_RED_R, WS2812_PWR_RED_G, WS2812_PWR_RED_B, true);

    const BaseType_t core = (portNUM_PROCESSORS > 1) ? 1 : 0;
    if (xTaskCreatePinnedToCore(ws2812_ind_task, "ws2812_ind", 3072,
                                NULL, 3, NULL, core) != pdPASS) {
        return ESP_ERR_NO_MEM;
    }

    s_initialized = true;
    ESP_LOGI(TAG, "WS2812 ready on GPIO%d (left) & GPIO%d (right): red power -> blue proximity -> 2x blue flash",
             (int)WS2812_GPIO_LEFT, (int)WS2812_GPIO_RIGHT);
    return ESP_OK;
}

void ws2812_ind_set_proximity(uint8_t strength_pct)
{
    if (!s_initialized) {
        return;
    }
    if (strength_pct > 100U) {
        strength_pct = 100U;
    }
    portENTER_CRITICAL(&s_lock);
    s_target_strength_pct = strength_pct;
    portEXIT_CRITICAL(&s_lock);
}

void ws2812_ind_trigger_success_blue(void)
{
    if (!s_initialized) {
        return;
    }
    portENTER_CRITICAL(&s_lock);
    s_blue_blink_req = true;
    portEXIT_CRITICAL(&s_lock);
}

void ws2812_ind_reset(void)
{
    if (!s_initialized) {
        return;
    }
    portENTER_CRITICAL(&s_lock);
    s_target_strength_pct = 0;
    s_blue_blink_req = false;
    portEXIT_CRITICAL(&s_lock);
}

void ws2812_ind_prepare_sleep(void)
{
    if (!s_initialized) {
        return;
    }
    ws2812_ind_reset();
    s_sleep_req = true;

    /* Wait for background animation task to enter its paused state (up to ~180 ms if mid-blink). */
    for (unsigned i = 0; !s_task_paused && i < 40U; ++i) {
        vTaskDelay(pdMS_TO_TICKS(5));
    }

    /* Turn off all WS2812 LEDs cleanly to save power during light sleep, then disable RMT TX. */
    ws2812_send_rgb(0, 0, 0, true);
    for (size_t i = 0; i < WS2812_CHANNEL_COUNT; ++i) {
        if (s_chans[i].chan && s_chans[i].enabled) {
            (void)rmt_disable(s_chans[i].chan);
            s_chans[i].enabled = false;
        }
    }
}

void ws2812_ind_resume(void)
{
    if (!s_initialized) {
        return;
    }
    for (size_t i = 0; i < WS2812_CHANNEL_COUNT; ++i) {
        if (s_chans[i].chan && !s_chans[i].enabled) {
            if (rmt_enable(s_chans[i].chan) == ESP_OK) {
                s_chans[i].enabled = true;
            }
        }
    }
    s_last_r = 0xFFU;
    s_last_g = 0xFFU;
    s_last_b = 0xFFU;
    ws2812_ind_reset();
    ws2812_send_rgb(WS2812_PWR_RED_R, WS2812_PWR_RED_G, WS2812_PWR_RED_B, true);
    s_sleep_req = false;
}
