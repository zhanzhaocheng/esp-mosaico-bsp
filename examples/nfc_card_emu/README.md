# FSV9512 NFC Smart Card Emulation (Type 4A, Direct I2C)

Passive **NFC Forum Type 4A Tag** Card Emulation example for the **FSV9512** (PN512-compatible) NFC subboard on ESP-Mosaico (direct I2C, no EEPROM).

> **Hardware note:** Card Emulation requires **FSV9512** (hardware `Config` + `AutoColl` target state machine and passive load modulation). WS1850S is reader-only and does not support Card Emulation.

## Dropdown Card Presets (8 Modes)

1. **Bilibili Web Play** *(Default, `UID 08:E5:73:01`)* — Bilibili embedded HTML5 web player `https://player.bilibili.com/player.html?bvid=BV1hW411t754&autoplay=1` (*Jingle Bells HD Lyrics*, 2:30). Plays directly in mobile browsers with **no app required**.
2. **QQ Music: Jingle Bells** (`UID 08:E5:73:02`) — `qqmusic://qq.com/media/playSonglist?...` + Android AAR `com.tencent.qqmusic`. Opens QQ Music and auto-plays.
3. **NetEase: Jingle Bells** (`UID 08:E5:73:03`) — `orpheus://song/1360470154/?autoplay=1` + Android AAR `com.netease.cloudmusic`. Opens NetEase Cloud Music and auto-plays.
4. **Wi-Fi: `esp-Office-2.4G`** (`UID 08:E5:73:04`) — Standard NFC Forum Wi-Fi Simple Configuration (`application/vnd.wfa.wsc`) record for `CONFIG_NFC_CE_WIFI_SSID` / `CONFIG_NFC_CE_WIFI_PASS` (default: `esp-Office-2.4G` / `1qazxsw2`).
5. **One-Tap Navigation** (`UID 08:E5:73:05`) — Cross-platform HTTPS AMap navigation link (`CONFIG_NFC_CE_NAV_URI`, default Espressif HQ at 上海市浦东新区北蔡镇御北路 235 弄 T3). Works on both Android and iOS.
6. **Photo 1/2: Join AP** (`UID 08:E5:73:06`) — NFC Forum WSC record for Mosaico's built-in SoftAP (`CONFIG_NFC_CE_AP_SSID` / `CONFIG_NFC_CE_AP_PASS`, default `ESP-Mosaico` / `mosaico888`). Tap once to join the hotspot directly without typing a password.
7. **Photo 2/2: Send Photo** (`UID 08:E5:73:07`) — Opens `http://192.168.4.1/` over Mosaico's local SoftAP (bypasses corporate Wi-Fi AP/client isolation). Pick any photo from your phone's album — the browser crops/scales it to `480x480` JPEG and casts it fullscreen onto the CO5300 display. Tap anywhere on the display to close the photo.
8. **Merry Christmas!** (`UID 08:E5:73:08`) — Opens `CONFIG_NFC_CE_XMAS_URI` directly over 4G/5G or any Wi-Fi (**no SoftAP connection required**; defaults to an interactive 3D Three.js Christmas tree with falling snow and holiday music). You can also host `web/christmas.html` on any static site, or set `http://192.168.4.1/xmas` for offline SoftAP snowfall + fireworks + Mosaico celebration sync.

## Tap-to-Send Photo Quick Flow (No App Needed)

1. Select **Photo 1/2: Join AP** on Mosaico and tap your phone to auto-connect to `ESP-Mosaico` (password `mosaico888`).
   - Many phones will automatically pop up the Captive Portal uploader right after connecting.
2. Select **Photo 2/2: Send Photo** on Mosaico and tap your phone to open `http://192.168.4.1/`.
3. Pick any photo from your phone's gallery, choose **Cover** or **Contain**, and tap **发送到 Mosaico 屏幕** (tap the Mosaico screen anytime to close the photo).

## Configuration (`idf.py menuconfig`)

Navigate to **NFC Card Emulation (FSV9512) Demo**:
- `CONFIG_NFC_CE_BILIBILI_BVID`: Bilibili video BV ID (default `BV1hW411t754`).
- `CONFIG_NFC_CE_QQMUSIC_SONGMID`: QQ Music songmid (default `004IKQMb2mUbqF`).
- `CONFIG_NFC_CE_NETEASE_SONGID`: NetEase Cloud Music song ID (default `1360470154`).
- `CONFIG_NFC_CE_WIFI_SSID` / `CONFIG_NFC_CE_WIFI_PASS`: Target Wi-Fi SSID/password for Tap-to-Connect and STA LAN casting (default `esp-Office-2.4G` / `1qazxsw2`).
- `CONFIG_NFC_CE_AP_SSID` / `CONFIG_NFC_CE_AP_PASS`: Fallback SoftAP credentials for offline/cross-network casting (default `ESP-Mosaico` / `mosaico888`).
- `CONFIG_NFC_CE_NAV_URI`: One-Tap Navigation map URL.

## Build and Run

```bash
idf.py --preview set-target esp32s31
idf.py build
idf.py -p PORT flash monitor
```
