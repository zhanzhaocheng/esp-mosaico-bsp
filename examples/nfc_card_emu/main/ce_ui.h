/*
 * SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0
 */

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

#define CE_MAX_SITES 12U

typedef enum {
    CE_STATE_OFFLINE = 0,
    CE_STATE_PAUSED,
    CE_STATE_READY,
    CE_STATE_RF_FIELD,
    CE_STATE_ACTIVE_SESSION,
    CE_STATE_SERVED_OK,
    CE_STATE_ERROR,
} ce_visual_state_t;

typedef struct {
    const char *name;        /**< Dropdown label & card title (ASCII) */
    const char *detail;      /**< Detail line shown on card (URL / phone / Wi-Fi / app) */
    const char *badge;       /**< Short badge shown in card corner (e.g. WEB, PHONE, WI-FI, APP) */
    const char *ndef_label;  /**< Short NDEF type label in params line (e.g. NDEF URI, NDEF WSC) */
    const char *uid_str;     /**< Emulated 4-byte UID string (08:XX:XX:XX) */
    uint32_t accent_rgb;     /**< Accent color for card border & badge */
} ce_site_view_t;

typedef struct {
    size_t selected_index;
    bool enabled;
    uint32_t change_gen;
} ce_ui_command_t;

esp_err_t ce_ui_init(const ce_site_view_t *sites, size_t site_count);
void ce_ui_set_hardware(bool online, const char *hw_subtitle);
void ce_ui_set_site_detail(size_t index, const char *detail);
void ce_ui_update_status(ce_visual_state_t state,
                         const char *activity_line,
                         uint32_t tap_count);
void ce_ui_get_command(ce_ui_command_t *out_cmd);

/**
 * @brief Display a decoded RGB565_LE photo fullscreen on the 480x480 screen (thread-safe).
 *
 * Ownership of @p rgb565_buf is transferred to ce_ui and freed automatically when replaced.
 */
void ce_ui_show_photo_rgb565(uint8_t *rgb565_buf, uint16_t width, uint16_t height);

/**
 * @brief Hide the fullscreen photo overlay and return to the NFC Smart Card UI (thread-safe).
 */
void ce_ui_hide_photo(void);

/**
 * @brief Show the fullscreen "MERRY CHRISTMAS!" celebration overlay on the 480x480 screen (thread-safe).
 */
void ce_ui_show_xmas_celebration(void);

#ifdef __cplusplus
}
#endif
