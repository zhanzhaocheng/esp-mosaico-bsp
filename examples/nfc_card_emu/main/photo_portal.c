/*
 * SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0
 */

#include "photo_portal.h"
#include "xmas_page.h"

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_check.h"
#include "esp_event.h"
#include "esp_heap_caps.h"
#include "esp_http_server.h"
#include "esp_jpeg_dec.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lwip/sockets.h"
#include "nvs_flash.h"

static const char *TAG = "photo_portal";

#define PHOTO_AP_CHANNEL            6
#define PHOTO_AP_MAX_CONN           4
#define PHOTO_MAX_JPEG_BYTES        (256U * 1024U)
#define PHOTO_MAX_DIM               480U
#define PHOTO_DNS_PORT              53
#define WIFI_RECONNECT_BASE_US      (3000000ULL)
#define WIFI_RECONNECT_MAX_US       (20000000ULL)
#define WIFI_RECONNECT_AP_BUSY_US   (30000000ULL)

static photo_portal_config_t s_cfg;
static httpd_handle_t s_httpd;
static esp_timer_handle_t s_reconnect_timer;
static bool s_started;
static portMUX_TYPE s_net_lock = portMUX_INITIALIZER_UNLOCKED;
static photo_portal_net_state_t s_net_state;
static uint8_t s_retry_streak;

/* Self-contained offline mobile HTML5 photo uploader (no external CDN required).
 * Crops & scales any smartphone photo to 480x480 Baseline JPEG in the browser before POSTing.
 */
static const char s_index_html[] =
    "<!DOCTYPE html><html lang=\"zh-CN\"><head>"
    "<meta charset=\"utf-8\">"
    "<meta name=\"viewport\" content=\"width=device-width,initial-scale=1,maximum-scale=1,user-scalable=no\">"
    "<title>ESP-Mosaico Tap Photo</title>"
    "<style>"
    "*{box-sizing:border-box}"
    "body{margin:0;padding:18px;background:#0b1016;color:#eff5fa;font-family:-apple-system,BlinkMacSystemFont,'Segoe UI',Roboto,sans-serif;text-align:center}"
    ".card{max-width:420px;margin:0 auto;background:#151d27;border:1px solid #2b3848;border-radius:20px;padding:20px;box-shadow:0 12px 32px rgba(0,0,0,.45)}"
    "h1{margin:0 0 6px;font-size:21px;color:#68e4bc}"
    ".sub{margin:0 0 16px;font-size:13px;color:#8e9eaf}"
    ".preview-wrap{width:260px;height:260px;margin:0 auto 16px;border-radius:16px;overflow:hidden;border:2px solid #2b3848;background:#090d12;display:flex;align-items:center;justify-content:center}"
    "canvas{width:100%;height:100%;display:block}"
    ".modes{display:flex;gap:8px;justify-content:center;margin-bottom:14px}"
    ".mode-btn{flex:1;padding:9px 10px;border-radius:10px;border:1px solid #2b3848;background:#1a2533;color:#8e9eaf;font-size:13px;cursor:pointer}"
    ".mode-btn.active{border-color:#5cc8ff;color:#eff5fa;background:#1d3b4f}"
    ".btn{display:block;width:100%;padding:14px;border:none;border-radius:14px;font-size:16px;font-weight:600;cursor:pointer;margin-top:10px}"
    ".btn-pick{background:#1d3b4f;color:#eff5fa;border:1px solid #5cc8ff}"
    ".btn-send{background:#19a974;color:#fff}"
    ".btn-send:disabled{opacity:.45}"
    ".btn-clear{background:#252d38;color:#c7d3e0;font-size:14px;padding:11px}"
    "#status{margin-top:14px;min-height:20px;font-size:13px;color:#68e4bc}"
    "input[type=file]{display:none}"
    "</style></head><body>"
    "<div class=\"card\">"
    "<h1>ESP-Mosaico 碰一碰传图</h1>"
    "<p class=\"sub\">选择手机相册照片，直传 480x480 屏幕显示</p>"
    "<div class=\"preview-wrap\"><canvas id=\"cv\" width=\"480\" height=\"480\"></canvas></div>"
    "<div class=\"modes\">"
    "<button type=\"button\" id=\"mCover\" class=\"mode-btn active\">铺满裁切 (Cover)</button>"
    "<button type=\"button\" id=\"mContain\" class=\"mode-btn\">完整居中 (Contain)</button>"
    "</div>"
    "<label class=\"btn btn-pick\" for=\"fp\">从手机相册选择图片</label>"
    "<input id=\"fp\" type=\"file\" accept=\"image/*\">"
    "<button type=\"button\" id=\"sendBtn\" class=\"btn btn-send\" disabled>发送到 Mosaico 屏幕</button>"
    "<button type=\"button\" id=\"clearBtn\" class=\"btn btn-clear\">关闭屏幕照片 / 返回卡片</button>"
    "<div id=\"status\">请先选择一张图片</div>"
    "</div>"
    "<script>"
    "const cv=document.getElementById('cv'),ctx=cv.getContext('2d');"
    "const fp=document.getElementById('fp'),sendBtn=document.getElementById('sendBtn');"
    "const clearBtn=document.getElementById('clearBtn'),st=document.getElementById('status');"
    "const mCover=document.getElementById('mCover'),mContain=document.getElementById('mContain');"
    "let imgObj=null,fitMode='cover';"
    "function drawPlaceholder(){ctx.fillStyle='#090d12';ctx.fillRect(0,0,480,480);ctx.fillStyle='#4f6278';ctx.font='24px sans-serif';ctx.textAlign='center';ctx.fillText('480 x 480 预览区',240,248);}"
    "function render(){if(!imgObj){drawPlaceholder();return;}ctx.fillStyle='#000';ctx.fillRect(0,0,480,480);"
    "const iw=imgObj.naturalWidth||imgObj.width,ih=imgObj.naturalHeight||imgObj.height;"
    "const scale=(fitMode==='cover')?Math.max(480/iw,480/ih):Math.min(480/iw,480/ih);"
    "const dw=iw*scale,dh=ih*scale,dx=(480-dw)/2,dy=(480-dh)/2;"
    "ctx.drawImage(imgObj,dx,dy,dw,dh);}"
    "drawPlaceholder();"
    "mCover.onclick=()=>{fitMode='cover';mCover.classList.add('active');mContain.classList.remove('active');render();};"
    "mContain.onclick=()=>{fitMode='contain';mContain.classList.add('active');mCover.classList.remove('active');render();};"
    "fp.onchange=()=>{const f=fp.files&&fp.files[0];if(!f)return;"
    "st.style.color='#5cc8ff';st.textContent='正在读取图片...';"
    "const url=URL.createObjectURL(f);const im=new Image();"
    "im.onload=()=>{URL.revokeObjectURL(url);imgObj=im;render();sendBtn.disabled=false;st.style.color='#68e4bc';st.textContent='预览就绪，点击发送到屏幕';};"
    "im.onerror=()=>{URL.revokeObjectURL(url);st.style.color='#f0717e';st.textContent='图片读取失败，请换一张';};"
    "im.src=url;};"
    "sendBtn.onclick=()=>{if(!imgObj)return;sendBtn.disabled=true;st.style.color='#5cc8ff';st.textContent='正在压缩并上传...';"
    "cv.toBlob(async blob=>{if(!blob){st.style.color='#f0717e';st.textContent='压缩失败';sendBtn.disabled=false;return;}"
    "try{const res=await fetch('/api/photo',{method:'POST',headers:{'Content-Type':'image/jpeg'},body:blob});"
    "const txt=await res.text();"
    "if(res.ok){st.style.color='#68e4bc';st.textContent='发送成功 ('+Math.round(blob.size/1024)+' KB)，已上屏！';}"
    "else{st.style.color='#f0717e';st.textContent='发送失败: '+txt;}}"
    "catch(e){st.style.color='#f0717e';st.textContent='网络异常，请确认在同一 Wi-Fi 或连接 Mosaico 热点';}"
    "finally{sendBtn.disabled=false;}},'image/jpeg',0.86);};"
    "clearBtn.onclick=async()=>{try{await fetch('/api/clear',{method:'POST'});st.style.color='#e9b86d';st.textContent='已关闭屏幕照片';}"
    "catch(e){st.style.color='#f0717e';st.textContent='操作失败';}};"
    "</script></body></html>";

static void notify_state_change(void)
{
    if (!s_cfg.on_state) {
        return;
    }
    photo_portal_net_state_t snap;
    portENTER_CRITICAL(&s_net_lock);
    snap = s_net_state;
    portEXIT_CRITICAL(&s_net_lock);
    s_cfg.on_state(&snap, s_cfg.user_ctx);
}

/* Minimal DNS responder on UDP 53 for SoftAP clients (192.168.4.x only):
 * resolves A-record queries to 192.168.4.1 so phones joining the fallback SoftAP
 * trigger the captive-portal photo upload page without affecting STA LAN traffic.
 */
static void dns_captive_task(void *arg)
{
    (void)arg;
    int sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (sock < 0) {
        ESP_LOGW(TAG, "DNS captive socket create failed");
        vTaskDelete(NULL);
        return;
    }

    int opt = 1;
    setsockopt(sock, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

    struct sockaddr_in addr = {
        .sin_family = AF_INET,
        .sin_port = htons(PHOTO_DNS_PORT),
        .sin_addr.s_addr = htonl(INADDR_ANY),
    };
    if (bind(sock, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
        ESP_LOGW(TAG, "DNS captive bind failed");
        close(sock);
        vTaskDelete(NULL);
        return;
    }

    uint8_t buf[256];
    while (true) {
        struct sockaddr_in client = {0};
        socklen_t client_len = sizeof(client);
        int len = recvfrom(sock, buf, sizeof(buf) - 16, 0,
                           (struct sockaddr *)&client, &client_len);
        if (len < 12) {
            continue;
        }
        /* Only answer SoftAP subnet (192.168.4.0/24). */
        const uint32_t ip_h = ntohl(client.sin_addr.s_addr);
        if ((ip_h & 0xFFFFFF00U) != 0xC0A80400U) {
            continue;
        }
        if ((buf[2] & 0x80U) != 0 || (buf[4] == 0 && buf[5] == 0)) {
            continue;
        }
        int pos = 12;
        while (pos < len && buf[pos] != 0) {
            pos += buf[pos] + 1;
        }
        pos += 5;
        if (pos > len || pos + 16 > (int)sizeof(buf)) {
            continue;
        }

        buf[2] = 0x81U;
        buf[3] = 0x80U;
        buf[6] = 0x00U;
        buf[7] = 0x01U;
        buf[8] = 0x00U;
        buf[9] = 0x00U;
        buf[10] = 0x00U;
        buf[11] = 0x00U;

        static const uint8_t ans[16] = {
            0xC0, 0x0C, 0x00, 0x01, 0x00, 0x01,
            0x00, 0x00, 0x00, 0x1E, 0x00, 0x04,
            192, 168, 4, 1,
        };
        memcpy(&buf[pos], ans, sizeof(ans));
        (void)sendto(sock, buf, (size_t)(pos + (int)sizeof(ans)), 0,
                     (struct sockaddr *)&client, client_len);
    }
}

static esp_err_t decode_jpeg_to_rgb565(uint8_t *jpeg_buf,
                                      size_t jpeg_len,
                                      uint8_t **out_rgb565,
                                      uint16_t *out_w,
                                      uint16_t *out_h)
{
    jpeg_dec_config_t dec_cfg = DEFAULT_JPEG_DEC_CONFIG();
    dec_cfg.output_type = JPEG_PIXEL_FORMAT_RGB565_LE;

    jpeg_dec_handle_t dec = NULL;
    jpeg_error_t jret = jpeg_dec_open(&dec_cfg, &dec);
    if (jret != JPEG_ERR_OK || !dec) {
        ESP_LOGE(TAG, "jpeg_dec_open failed (%d)", (int)jret);
        return ESP_FAIL;
    }

    jpeg_dec_io_t io = {
        .inbuf = jpeg_buf,
        .inbuf_len = (int)jpeg_len,
    };
    jpeg_dec_header_info_t info = {0};
    jret = jpeg_dec_parse_header(dec, &io, &info);
    if (jret != JPEG_ERR_OK) {
        ESP_LOGE(TAG, "jpeg_dec_parse_header failed (%d)", (int)jret);
        jpeg_dec_close(dec);
        return ESP_ERR_INVALID_ARG;
    }

    if (info.width == 0 || info.height == 0 ||
        info.width > PHOTO_MAX_DIM || info.height > PHOTO_MAX_DIM) {
        ESP_LOGE(TAG, "Unsupported image dimensions %ux%u (max %ux%u)",
                 info.width, info.height, PHOTO_MAX_DIM, PHOTO_MAX_DIM);
        jpeg_dec_close(dec);
        return ESP_ERR_INVALID_SIZE;
    }

    int out_len = 0;
    jret = jpeg_dec_get_outbuf_len(dec, &out_len);
    if (jret != JPEG_ERR_OK || out_len <= 0) {
        ESP_LOGE(TAG, "jpeg_dec_get_outbuf_len failed (%d)", (int)jret);
        jpeg_dec_close(dec);
        return ESP_FAIL;
    }

    /* 16-byte aligned PSRAM buffer required by esp_new_jpeg and clean for LVGL DMA. */
    uint8_t *rgb = heap_caps_aligned_alloc(16, (size_t)out_len, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!rgb) {
        rgb = heap_caps_aligned_alloc(16, (size_t)out_len, MALLOC_CAP_8BIT);
    }
    if (!rgb) {
        ESP_LOGE(TAG, "Failed to allocate %d bytes for RGB565 photo", out_len);
        jpeg_dec_close(dec);
        return ESP_ERR_NO_MEM;
    }

    io.outbuf = rgb;
    jret = jpeg_dec_process(dec, &io);
    jpeg_dec_close(dec);
    if (jret != JPEG_ERR_OK) {
        ESP_LOGE(TAG, "jpeg_dec_process failed (%d)", (int)jret);
        free(rgb);
        return ESP_FAIL;
    }

    *out_rgb565 = rgb;
    *out_w = info.width;
    *out_h = info.height;
    return ESP_OK;
}

static esp_err_t index_get_handler(httpd_req_t *req)
{
    ESP_LOGI(TAG, "HTTP GET %s (upload page)", req->uri);
    httpd_resp_set_type(req, "text/html; charset=utf-8");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_send(req, s_index_html, HTTPD_RESP_USE_STRLEN);
}

static esp_err_t xmas_get_handler(httpd_req_t *req)
{
    ESP_LOGI(TAG, "HTTP GET %s (Christmas page)", req->uri);
    httpd_resp_set_type(req, "text/html; charset=utf-8");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_send(req, s_xmas_html, HTTPD_RESP_USE_STRLEN);
}

static esp_err_t xmas_post_handler(httpd_req_t *req)
{
    ESP_LOGI(TAG, "HTTP POST /api/xmas -> Merry Christmas celebration triggered!");
    if (s_cfg.on_xmas) {
        s_cfg.on_xmas(s_cfg.user_ctx);
    }
    httpd_resp_set_type(req, "text/plain; charset=utf-8");
    return httpd_resp_sendstr(req, "MERRY_CHRISTMAS");
}

static esp_err_t favicon_get_handler(httpd_req_t *req)
{
    httpd_resp_set_status(req, "204 No Content");
    return httpd_resp_send(req, NULL, 0);
}

static esp_err_t photo_post_handler(httpd_req_t *req)
{
    const size_t total = (size_t)req->content_len;
    if (total == 0 || total > PHOTO_MAX_JPEG_BYTES) {
        httpd_resp_set_status(req, "413 Payload Too Large");
        return httpd_resp_sendstr(req, "Image must be 1B..256KB JPEG");
    }

    uint8_t *jpeg = heap_caps_malloc(total, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!jpeg) {
        jpeg = malloc(total);
    }
    if (!jpeg) {
        httpd_resp_set_status(req, "500 Internal Server Error");
        return httpd_resp_sendstr(req, "Out of memory");
    }

    size_t received = 0;
    while (received < total) {
        int r = httpd_req_recv(req, (char *)(jpeg + received), total - received);
        if (r <= 0) {
            if (r == HTTPD_SOCK_ERR_TIMEOUT) {
                continue;
            }
            free(jpeg);
            httpd_resp_set_status(req, "400 Bad Request");
            return httpd_resp_sendstr(req, "Upload interrupted");
        }
        received += (size_t)r;
    }

    uint8_t *rgb = NULL;
    uint16_t w = 0;
    uint16_t h = 0;
    esp_err_t ret = decode_jpeg_to_rgb565(jpeg, received, &rgb, &w, &h);
    free(jpeg);

    if (ret != ESP_OK) {
        httpd_resp_set_status(req, "400 Bad Request");
        return httpd_resp_sendstr(req, "Invalid JPEG (use 480x480 Baseline JPEG)");
    }

    ESP_LOGI(TAG, "Photo received & decoded: %ux%u (%u KB JPEG)",
             w, h, (unsigned)((received + 512U) / 1024U));

    if (s_cfg.on_image) {
        s_cfg.on_image(rgb, w, h, s_cfg.user_ctx);
    } else {
        free(rgb);
    }

    httpd_resp_set_type(req, "text/plain; charset=utf-8");
    return httpd_resp_sendstr(req, "OK");
}

static esp_err_t clear_post_handler(httpd_req_t *req)
{
    if (s_cfg.on_clear) {
        s_cfg.on_clear(s_cfg.user_ctx);
    }
    httpd_resp_set_type(req, "text/plain; charset=utf-8");
    return httpd_resp_sendstr(req, "CLEARED");
}

/* Redirect unknown captive-portal probe URLs (/generate_204, /hotspot-detect.html, etc.) to /. */
static esp_err_t captive_redirect_handler(httpd_req_t *req, httpd_err_code_t err)
{
    (void)err;
    ESP_LOGI(TAG, "HTTP 404 -> 302 redirect: %s", req->uri);
    httpd_resp_set_status(req, "302 Temporary Redirect");
    httpd_resp_set_hdr(req, "Location", "/");
    return httpd_resp_send(req, "Redirecting to ESP-Mosaico Photo Portal", HTTPD_RESP_USE_STRLEN);
}

static void wifi_reconnect_timer_cb(void *arg)
{
    (void)arg;
    /* Defer background STA scans while a phone is connected to our SoftAP so
     * photo uploads over 192.168.4.1 are never interrupted by off-channel scans. */
    uint8_t ap_clients = 0;
    portENTER_CRITICAL(&s_net_lock);
    ap_clients = s_net_state.ap_clients;
    portEXIT_CRITICAL(&s_net_lock);
    if (ap_clients > 0U) {
        if (s_reconnect_timer) {
            (void)esp_timer_start_once(s_reconnect_timer, WIFI_RECONNECT_AP_BUSY_US);
        }
        return;
    }
    (void)esp_wifi_connect();
}

static void wifi_event_handler(void *arg,
                               esp_event_base_t event_base,
                               int32_t event_id,
                               void *event_data)
{
    (void)arg;
    if (event_base == WIFI_EVENT) {
        if (event_id == WIFI_EVENT_STA_START) {
            if (s_cfg.sta_ssid && s_cfg.sta_ssid[0] != '\0') {
                ESP_LOGI(TAG, "APSTA: connecting STA to \"%s\"...", s_cfg.sta_ssid);
                (void)esp_wifi_connect();
            }
        } else if (event_id == WIFI_EVENT_STA_DISCONNECTED) {
            const wifi_event_sta_disconnected_t *disc =
                (const wifi_event_sta_disconnected_t *)event_data;
            uint8_t ap_clients = 0;
            portENTER_CRITICAL(&s_net_lock);
            s_net_state.sta_connected = false;
            s_net_state.sta_ip[0] = '\0';
            ap_clients = s_net_state.ap_clients;
            portEXIT_CRITICAL(&s_net_lock);

            notify_state_change();

            if (s_retry_streak < 4U) {
                ++s_retry_streak;
            }
            uint64_t delay_us = WIFI_RECONNECT_BASE_US * (uint64_t)s_retry_streak;
            if (delay_us > WIFI_RECONNECT_MAX_US) {
                delay_us = WIFI_RECONNECT_MAX_US;
            }
            /* Back off further while a phone is actively connected to our fallback SoftAP
             * so background STA channel scans don't interrupt SoftAP photo uploads. */
            if (ap_clients > 0U && delay_us < WIFI_RECONNECT_AP_BUSY_US) {
                delay_us = WIFI_RECONNECT_AP_BUSY_US;
            }
            ESP_LOGW(TAG, "STA disconnected (reason=%d), retrying in %lu s (SoftAP http://192.168.4.1/ active)",
                     disc ? (int)disc->reason : -1, (unsigned long)(delay_us / 1000000ULL));
            if (s_reconnect_timer && s_cfg.sta_ssid && s_cfg.sta_ssid[0] != '\0') {
                (void)esp_timer_stop(s_reconnect_timer);
                (void)esp_timer_start_once(s_reconnect_timer, delay_us);
            }
        } else if (event_id == WIFI_EVENT_AP_STACONNECTED) {
            uint8_t cnt = 0;
            portENTER_CRITICAL(&s_net_lock);
            if (s_net_state.ap_clients < 255U) {
                ++s_net_state.ap_clients;
            }
            cnt = s_net_state.ap_clients;
            portEXIT_CRITICAL(&s_net_lock);
            ESP_LOGI(TAG, "Phone joined fallback SoftAP \"%s\" (clients=%u) -> http://192.168.4.1/",
                     s_cfg.ap_ssid, (unsigned)cnt);
            notify_state_change();
        } else if (event_id == WIFI_EVENT_AP_STADISCONNECTED) {
            uint8_t cnt = 0;
            portENTER_CRITICAL(&s_net_lock);
            if (s_net_state.ap_clients > 0U) {
                --s_net_state.ap_clients;
            }
            cnt = s_net_state.ap_clients;
            portEXIT_CRITICAL(&s_net_lock);
            ESP_LOGI(TAG, "Phone left fallback SoftAP \"%s\" (clients=%u)",
                     s_cfg.ap_ssid, (unsigned)cnt);
            notify_state_change();
        }
    } else if (event_base == IP_EVENT && event_id == IP_EVENT_STA_GOT_IP) {
        const ip_event_got_ip_t *event = (const ip_event_got_ip_t *)event_data;
        char ip_str[20] = {0};
        snprintf(ip_str, sizeof(ip_str), IPSTR, IP2STR(&event->ip_info.ip));

        s_retry_streak = 0;
        portENTER_CRITICAL(&s_net_lock);
        s_net_state.sta_connected = true;
        snprintf(s_net_state.sta_ip, sizeof(s_net_state.sta_ip), "%s", ip_str);
        portEXIT_CRITICAL(&s_net_lock);

        /* Disable modem sleep once connected so LAN HTTP page loads & photo uploads stay snappy. */
        (void)esp_wifi_set_ps(WIFI_PS_NONE);

        ESP_LOGI(TAG, "STA connected (%s) -> LAN Portal: http://%s/  (SoftAP fallback: http://192.168.4.1/)",
                 s_cfg.sta_ssid, ip_str);
        notify_state_change();
    }
}

static esp_err_t wifi_apsta_start(const photo_portal_config_t *cfg)
{
    esp_err_t ret = nvs_flash_init();
    if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_RETURN_ON_ERROR(nvs_flash_erase(), TAG, "nvs erase");
        ret = nvs_flash_init();
    }
    ESP_RETURN_ON_ERROR(ret, TAG, "nvs init");

    ret = esp_netif_init();
    if (ret != ESP_OK && ret != ESP_ERR_INVALID_STATE) {
        return ret;
    }
    ret = esp_event_loop_create_default();
    if (ret != ESP_OK && ret != ESP_ERR_INVALID_STATE) {
        return ret;
    }
    esp_netif_create_default_wifi_sta();
    esp_netif_create_default_wifi_ap();

    const esp_timer_create_args_t timer_args = {
        .callback = wifi_reconnect_timer_cb,
        .name = "wifi_reconn",
    };
    ESP_RETURN_ON_ERROR(esp_timer_create(&timer_args, &s_reconnect_timer), TAG, "reconnect timer");

    ESP_RETURN_ON_ERROR(esp_event_handler_instance_register(
                            WIFI_EVENT, ESP_EVENT_ANY_ID, wifi_event_handler, NULL, NULL),
                        TAG, "reg wifi evt");
    ESP_RETURN_ON_ERROR(esp_event_handler_instance_register(
                            IP_EVENT, IP_EVENT_STA_GOT_IP, wifi_event_handler, NULL, NULL),
                        TAG, "reg ip evt");

    wifi_init_config_t init_cfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_RETURN_ON_ERROR(esp_wifi_init(&init_cfg), TAG, "wifi init");

    /* Configure STA interface (joins target LAN router). */
    wifi_config_t sta_cfg = {0};
    if (cfg->sta_ssid && cfg->sta_ssid[0] != '\0') {
        strncpy((char *)sta_cfg.sta.ssid, cfg->sta_ssid, sizeof(sta_cfg.sta.ssid) - 1U);
        if (cfg->sta_password && cfg->sta_password[0] != '\0') {
            strncpy((char *)sta_cfg.sta.password, cfg->sta_password, sizeof(sta_cfg.sta.password) - 1U);
            sta_cfg.sta.threshold.authmode = WIFI_AUTH_WPA2_PSK;
            sta_cfg.sta.sae_pwe_h2e = WPA3_SAE_PWE_BOTH;
        } else {
            sta_cfg.sta.threshold.authmode = WIFI_AUTH_OPEN;
        }
#ifdef CONFIG_ESP_WIFI_WPA3_COMPATIBLE_SUPPORT
        sta_cfg.sta.disable_wpa3_compatible_mode = 0;
#endif
    }

    /* Configure fallback SoftAP interface (always available at 192.168.4.1). */
    wifi_config_t ap_cfg = {0};
    strncpy((char *)ap_cfg.ap.ssid, cfg->ap_ssid, sizeof(ap_cfg.ap.ssid) - 1U);
    ap_cfg.ap.ssid_len = (uint8_t)strlen((const char *)ap_cfg.ap.ssid);
    ap_cfg.ap.channel = PHOTO_AP_CHANNEL;
    ap_cfg.ap.max_connection = PHOTO_AP_MAX_CONN;
    const size_t ap_pass_len = cfg->ap_password ? strlen(cfg->ap_password) : 0U;
    if (ap_pass_len >= 8U) {
        strncpy((char *)ap_cfg.ap.password, cfg->ap_password, sizeof(ap_cfg.ap.password) - 1U);
        ap_cfg.ap.authmode = WIFI_AUTH_WPA2_PSK;
    } else {
        ap_cfg.ap.authmode = WIFI_AUTH_OPEN;
    }

    ESP_RETURN_ON_ERROR(esp_wifi_set_mode(WIFI_MODE_APSTA), TAG, "set APSTA mode");
    if (cfg->sta_ssid && cfg->sta_ssid[0] != '\0') {
        ESP_RETURN_ON_ERROR(esp_wifi_set_config(WIFI_IF_STA, &sta_cfg), TAG, "set STA config");
    }
    ESP_RETURN_ON_ERROR(esp_wifi_set_config(WIFI_IF_AP, &ap_cfg), TAG, "set AP config");
    ESP_RETURN_ON_ERROR(esp_wifi_start(), TAG, "wifi start");

    ESP_LOGI(TAG, "APSTA ready: STA=\"%s\" | Fallback SoftAP=\"%s\" (%s) -> http://192.168.4.1/",
             cfg->sta_ssid ? cfg->sta_ssid : "",
             (const char *)ap_cfg.ap.ssid,
             (ap_cfg.ap.authmode == WIFI_AUTH_OPEN) ? "OPEN" : "WPA2-PSK");
    return ESP_OK;
}

esp_err_t photo_portal_start(const photo_portal_config_t *cfg)
{
    ESP_RETURN_ON_FALSE(cfg && cfg->ap_ssid && cfg->ap_ssid[0] != '\0',
                        ESP_ERR_INVALID_ARG, TAG, "invalid config");
    if (s_started) {
        return ESP_OK;
    }
    s_cfg = *cfg;
    memset(&s_net_state, 0, sizeof(s_net_state));
    s_retry_streak = 0;

    ESP_RETURN_ON_ERROR(wifi_apsta_start(cfg), TAG, "apsta start");

    httpd_config_t http_cfg = HTTPD_DEFAULT_CONFIG();
    http_cfg.stack_size = 8192;
    http_cfg.max_open_sockets = 7;
    http_cfg.max_uri_handlers = 12;
    http_cfg.recv_wait_timeout = 10;
    http_cfg.send_wait_timeout = 10;
    http_cfg.lru_purge_enable = true;
    http_cfg.core_id = (portNUM_PROCESSORS > 1) ? 1 : 0; /* Keep Core 0 free for low-latency NFC RATS */
    ESP_RETURN_ON_ERROR(httpd_start(&s_httpd, &http_cfg), TAG, "httpd start");

    static const httpd_uri_t uri_index = {
        .uri = "/",
        .method = HTTP_GET,
        .handler = index_get_handler,
    };
    static const httpd_uri_t uri_xmas = {
        .uri = "/xmas",
        .method = HTTP_GET,
        .handler = xmas_get_handler,
    };
    static const httpd_uri_t uri_xmas_post = {
        .uri = "/api/xmas",
        .method = HTTP_POST,
        .handler = xmas_post_handler,
    };
    static const httpd_uri_t uri_favicon = {
        .uri = "/favicon.ico",
        .method = HTTP_GET,
        .handler = favicon_get_handler,
    };
    static const httpd_uri_t uri_photo = {
        .uri = "/api/photo",
        .method = HTTP_POST,
        .handler = photo_post_handler,
    };
    static const httpd_uri_t uri_clear = {
        .uri = "/api/clear",
        .method = HTTP_POST,
        .handler = clear_post_handler,
    };
    ESP_RETURN_ON_ERROR(httpd_register_uri_handler(s_httpd, &uri_index), TAG, "reg /");
    ESP_RETURN_ON_ERROR(httpd_register_uri_handler(s_httpd, &uri_xmas), TAG, "reg /xmas");
    ESP_RETURN_ON_ERROR(httpd_register_uri_handler(s_httpd, &uri_xmas_post), TAG, "reg /api/xmas");
    ESP_RETURN_ON_ERROR(httpd_register_uri_handler(s_httpd, &uri_favicon), TAG, "reg /favicon.ico");
    ESP_RETURN_ON_ERROR(httpd_register_uri_handler(s_httpd, &uri_photo), TAG, "reg /api/photo");
    ESP_RETURN_ON_ERROR(httpd_register_uri_handler(s_httpd, &uri_clear), TAG, "reg /api/clear");
    ESP_RETURN_ON_ERROR(httpd_register_err_handler(s_httpd, HTTPD_404_NOT_FOUND, captive_redirect_handler),
                        TAG, "reg 404 captive redirect");

    const BaseType_t dns_core = (portNUM_PROCESSORS > 1) ? 1 : 0;
    xTaskCreatePinnedToCore(dns_captive_task, "dns_captive", 3072, NULL, 3, NULL, dns_core);

    s_started = true;
    notify_state_change();
    return ESP_OK;
}
