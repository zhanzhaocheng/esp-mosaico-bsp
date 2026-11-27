/*
 * SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0
 */

#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Callback invoked after a smartphone uploads a photo and it is decoded to RGB565_LE.
 *
 * Ownership of @p rgb565_buf is transferred to the callback (caller must free it when done).
 */
typedef void (*photo_portal_image_cb_t)(uint8_t *rgb565_buf,
                                        uint16_t width,
                                        uint16_t height,
                                        void *user_ctx);

/**
 * @brief Callback invoked when the smartphone requests clearing the photo overlay.
 */
typedef void (*photo_portal_clear_cb_t)(void *user_ctx);

/**
 * @brief Network state snapshot reported by the APSTA photo portal.
 */
typedef struct {
    bool sta_connected;
    char sta_ip[20];      /**< LAN IPv4 when STA is connected, empty otherwise */
    uint8_t ap_clients;   /**< Number of smartphones currently connected to Mosaico SoftAP */
} photo_portal_net_state_t;

/**
 * @brief Callback invoked when STA IP or SoftAP client count changes.
 */
typedef void (*photo_portal_state_cb_t)(const photo_portal_net_state_t *state,
                                        void *user_ctx);

/**
 * @brief Callback invoked when the smartphone triggers the Christmas gift button on /xmas.
 */
typedef void (*photo_portal_xmas_cb_t)(void *user_ctx);

typedef struct {
    const char *sta_ssid;             /**< Target Wi-Fi router SSID to join in STA mode */
    const char *sta_password;         /**< Target Wi-Fi router password (empty for open) */
    const char *ap_ssid;              /**< Fallback SoftAP SSID (hosted at 192.168.4.1) */
    const char *ap_password;          /**< Fallback SoftAP password (>=8 chars WPA2, or empty) */
    photo_portal_image_cb_t on_image; /**< Called with decoded RGB565_LE buffer */
    photo_portal_clear_cb_t on_clear; /**< Called when user clears displayed photo */
    photo_portal_state_cb_t on_state; /**< Called when STA/AP connectivity changes */
    photo_portal_xmas_cb_t on_xmas;   /**< Called when user opens a Christmas greeting on /xmas */
    void *user_ctx;
} photo_portal_config_t;

/**
 * @brief Start Wi-Fi in APSTA mode (STA router + fallback SoftAP 192.168.4.1) and HTTP upload server.
 */
esp_err_t photo_portal_start(const photo_portal_config_t *cfg);

#ifdef __cplusplus
}
#endif
