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
 * @brief Set card/tag proximity strength (0..100%).
 *
 * - 0: card absent -> steady red power indicator
 * - 1..100: card approaching -> smooth blue brightness proportional to proximity (closer = brighter)
 * Non-blocking and safe to call from the NFC polling loop.
 */
void ws2812_ind_set_proximity(uint8_t strength_pct);

/**
 * @brief Non-blocking trigger for 2 fast blue flashes on NFC read/write success.
 *
 * After the double blue flash finishes, smoothly resumes live blue proximity brightness
 * (if card is still near) or steady red power indicator (once card leaves).
 */
void ws2812_ind_trigger_success_blue(void);

/**
 * @brief Reset proximity and cancel any pending blink (returns smoothly to steady red).
 */
void ws2812_ind_reset(void);

/**
 * @brief Turn off WS2812 and disable RMT channels cleanly before entering light sleep.
 */
void ws2812_ind_prepare_sleep(void);

/**
 * @brief Re-enable RMT channels and restore steady red power indicator after light sleep.
 */
void ws2812_ind_resume(void);

/**
 * @brief Compute gamma-mapped blue brightness (0..255) for a given proximity percentage (0..100).
 */
uint8_t ws2812_ind_strength_to_blue(uint8_t strength_pct);

#ifdef __cplusplus
}
#endif
