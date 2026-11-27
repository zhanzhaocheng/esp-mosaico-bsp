/*
 * SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0
 */

#pragma once

#include <stdint.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Initialize WS2812 indicator on both Mosaico subboard H8 pins
 *        (GPIO12 for left slot, GPIO10 for right slot) using native RMT TX.
 *
 * Lights up steady red on boot as a power indicator.
 */
esp_err_t ws2812_ind_init(void);

/**
 * @brief Set phone proximity strength (0..100%).
 *
 * - 0: phone absent -> steady red power indicator
 * - 1..100: phone approaching -> smooth blue brightness proportional to proximity (closer = brighter)
 * Non-blocking and safe to call from the NFC polling loop.
 */
void ws2812_ind_set_proximity(uint8_t strength_pct);

/**
 * @brief Non-blocking trigger for 2 fast blue flashes on NFC recognition success.
 *
 * After the double blue flash finishes, smoothly resumes live blue proximity brightness
 * (if phone is still near) or steady red power indicator (once phone leaves).
 */
void ws2812_ind_trigger_success_blue(void);

#ifdef __cplusplus
}
#endif
