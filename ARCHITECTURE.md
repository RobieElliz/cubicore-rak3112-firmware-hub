# Architecture — Cubicore RAK3112 Firmware Hub Series (Main / Basic / Single LTE)

This document describes the system as it is currently implemented in this workspace.
For the original design rationale see `PLAN_CUBICORE_RAK3112_2CH_HUB.md`.

## 1. Workspace Layout

| Path | Role | Versioned in git? |
| :--- | :--- | :--- |
| `one_channel_hub/` | Firmware source (fork of Semtech `one_channel_hub` v1.1.1) | Yes (nested repo) |
| `one_channel_hub/lorahub/` | ESP-IDF application project | Yes |
| `one_channel_hub/components/` | `liblorahub`, `smtc_ral`, `radio_drivers` | Yes |
| `builds/` | Prebuilt binaries + `manifest.json` consumed by the flasher | No |
| `flasher/` | Offline WebSerial flasher + serial monitor | No |
| `PLAN_CUBICORE_RAK3112_2CH_HUB.md` | Implementation plan and bench-test checklist | No |

## 2. Hardware Platform

**Cubicore Devboard / RAK3112** — ESP32-S3 (dual-core LX7, 16 MB flash, 8 MB PSRAM) + Semtech SX1262.

| Function | GPIO / Setting |
| :--- | :--- |
| SX1262 SPI `NSS / SCK / MOSI / MISO` | `7 / 5 / 6 / 3` |
| SX1262 `NRESET / BUSY / DIO1 (IRQ)` | `8 / 48 / 47` |
| SX1262 `ANT_SW` | `4` (driven HIGH by HAL) |
| SX1262 `DIO2` / `DIO3` | RF switch / TCXO `1.8 V`, LDO mode |
| Blue LED / Green LED (Main only) | `45` / `46` (LEDC PWM, active HIGH) |
| BOOT button | `0` (active LOW) |
| USB-C console | Native USB Serial/JTAG (`GPIO 19/20`) |
| Inter-board UART1 | Straight-through `43 ↔ 43`, `44 ↔ 44` + common GND |
| Battery divider / I2C Grove | `1` / `9 (SDA), 40 (SCL)` |

Radios on the two boards are tuned to different channels, so **firmware is not interchangeable between roles**:

| Parameter | `rak3112_main` (Build 1) | `rak3112_basic` (Build 2) | `rak3112_single_lte` (Build 3) |
| :--- | :--- | :--- | :--- |
| Role | Primary Hub — LEDs, BLE provisioning, sync master | Secondary Hub — headless, sync slave | Standalone Single Channel — LEDs, BLE provisioning, LTE backhaul |
| Frequency / SF / BW | `916.600 MHz` / `SF10` / `BW125` | `916.800 MHz` / `SF10` / `BW125` | `916.600 MHz` / `SF10` / `BW125` |
| LNS / SNTP | `au1.cloud.thethings.network:1700` / `ntp.pagasa.dost.gov.ph` | same | same |
| Gateway ID | Auto (Wi-Fi MAC) | Auto (Wi-Fi MAC) | Auto (eFuse/Wi-Fi MAC) |
| WAN | Wi-Fi STA only | Wi-Fi STA synced from Main | **LTE primary via A7670C PPPoS**; saved Wi-Fi STA fallback only after LTE fails |
| Modem UART | — | — | UART2 `ESP TX=GPIO18`, `ESP RX=GPIO17` @ 460800 (A7670C TX→GPIO17, RX→GPIO18) |
| Peer UART1 | `TX=GPIO43`, `RX=GPIO44` | `TX=GPIO44`, `RX=GPIO43` | Disabled (`PEER_SYNC_ENABLE=n`; GPIO43/44 free) |
| BLE provisioning | Enabled (`LRHB_xxxxxx`) | Disabled (`CONFIG_BT_ENABLED=n`) | Enabled (Wi-Fi fallback credentials) |
| OLED display | Disabled | Disabled | Disabled |

## 3. Firmware Architecture (`one_channel_hub/lorahub/main/`)

### 3.1 Boot Flow (`main.c`)
1. `status_led_init()` → `STATUS_LED_BOOT` (Main only; no-op on Basic).
2. `nvs_flash_init()`; `peer_link_init()` immediately claims UART1 on `GPIO 43/44`.
3. Main: consume NVS `cubicore/prov_pending` flag → sets `reset_wifi_provisioning`; start `button_mon`.
   Basic: legacy boot-button setup (unused for provisioning).
4. `lgw_nvs_load_config()` (if `CONFIG_GET_CFG_FROM_FLASH`) loads overrides from NVS namespace `storage`.
5. `wifi_sta_init()` (blocks until Wi-Fi is connected; on Basic blocks until credentials arrive over UART).
6. SNTP sync, HTTP server, temperature sensor, `launch_pkt_fwd()` → `STATUS_LED_OPERATIONAL`.

### 3.2 Wi-Fi & Provisioning (`wifi.c`)
- **Main:** `wifi_prov_mgr` over BLE with `WIFI_PROV_SCHEME_BLE_EVENT_HANDLER_FREE_BTDM`. Unprovisioned boot, `prov_pending`, or the startup reset path erase provisioning state and enter BLE provisioning (`LRHB_<MAC suffix>`). On connect, the active SSID/password are published via `peer_link_set_local_wifi_creds()`.
- **Basic:** no BLE stack. Reads `esp_wifi_get_config(WIFI_IF_STA)`. If NVS has no SSID it calls `peer_link_wait_for_wifi_creds()` and writes the received credentials with `WIFI_STORAGE_FLASH` before `esp_wifi_start()`.

### 3.3 Runtime Provisioning Trigger (`button_mon.c`)
- Polls `GPIO 0` every 20 ms, 40 ms debounce, two press/release taps within 700 ms.
- Callback (Main): set `STATUS_LED_PROVISIONING`, write `prov_pending = 1` to NVS namespace `cubicore`, delay 250 ms, `esp_restart()`.
- Restart is required because BLE controller memory is freed when provisioning ends.

### 3.4 Inter-Board Link (`peer_link.c/.h`)
UART1, 115200 8N1, line-oriented ASCII frames immune to ROM boot banner noise:

```
@@LH:WIFI,<ssid_hex>,<pass_hex>,<crc16>\n      Main -> Basic
@@LH:ACK,<0|1>,<crc16>\n                       Basic -> Main
@@LH:PING,<cred_hash_hex>,<crc16>\n            Main -> Basic (every 2 s)
@@LH:HB,<has_creds>,<wifi_ok>,<lns_ok>,<cred_hash_hex>,<crc16>\n   Basic -> Main
```

- `crc16` = CRC-16/CCITT (poly `0x1021`, init `0xFFFF`) over the body excluding the trailing comma and CRC.
- `cred_hash` = 32-bit FNV-1a over `ssid` + `0xFF` + `pass`.
- Main sends `WIFI` up to 5 times (300 ms apart, ~1.5 s) after publishing credentials; it also pushes again whenever a Basic heartbeat reports a missing or mismatched hash.
- Basic buffers initial credentials during boot, or applies + restarts when credentials change while running.
- Main marks the peer online if any valid frame arrived within 10 s.

### 3.5 Status LEDs (`status_led.c/.h`, Main only)
LEDC low-speed timer 0, 8-bit resolution, 5 kHz, 25 ms tick task.
Blue = `GPIO 45`, Green = `GPIO 46`.

| State | Pattern |
| :--- | :--- |
| `BOOT` | Blue fast blink 200 ms |
| `WIFI_CONNECTING` | Blue medium blink 350 ms |
| `PROVISIONING` | Blue smooth breathing 2.0 s |
| `SYNCING_PEER` | Blue + Green cyan pulse 150 ms |
| `OPERATIONAL` | Green solid when peer online / breathing 2.4 s when waiting; 70 ms Blue flash on LoRa RX/TX |
| `ERROR` | Alternating Blue/Green strobe 125 ms |

### 3.6 Persisted State (NVS)
| Namespace | Key | Purpose |
| :--- | :--- | :--- |
| default Wi-Fi namespaces | `wifi_config` | Station credentials (managed by ESP-IDF) |
| `wifi_prov` (IDF managed) | — | Provisioning state |
| `cubicore` | `prov_pending` (u8) | One-shot double-tap reprovision flag |
| `storage` | LNS address/port, channel freq/DR/BW, SNTP | Optional runtime config overrides written by HTTP API |

`lgw_nvs_load_config()` applies `storage` values over compiled `sdkconfig` defaults when present.

### 3.7 Packet Forwarder (`pkt_fwd.c`)
- Standard Semtech single-channel hub flow: `thread_up`, `thread_down`, `thread_jit`, `thread_pktfwd`.
- Cubicore additions: LED activity pulse on RX/TX, `STATUS_LED_OPERATIONAL` + `peer_link_set_local_health(true, true)` after radios start.

### 3.8 New/Modified Source Files
- New: `components/smtc_ral/bsp/sx126x/rak3112_sx1262.c/.h`, `lorahub/main/{status_led,button_mon,peer_link}.c/.h`, `lorahub/sdkconfig.defaults.rak3112_{main,basic}`, `lorahub/build_rak3112_dual.ps1`.
- Modified: `lorahub/main/{main.c,wifi.c,pkt_fwd.c,hw_board_defs.h,Kconfig.projbuild,CMakeLists.txt}`, `components/liblorahub/lorahub_hal.c`, `components/smtc_ral/{CMakeLists.txt,bsp/sx126x/ral_sx126x_bsp.c}`.
- Vendored drivers (untracked clones): `components/radio_drivers/{sx126x_driver,llcc68_driver,lr11xx_driver}`.

### 3.9 Single Channel LTE Backhaul (Build 3)
- New component `components/lte_backhaul/` (`lte_backhaul.c/.h`, trimmed from the Cubicore modem-bringup core): SIMCom A7670C AT engine, PPPoS netif, LTE-only mode (`AT+CNMP=38`), PH multi-carrier auto-APN, SIM-swap detection (NVS `lte_cfg`: `custom_apn`, `ok_apn`, `last_iccid`), 3-tier modem recovery (`ATH`/re-dial → `CFUN=4/1` → `AT+CRESET`), IPv4 single-stack PPP (`ATD*99***1#`, `AT+CGPADDR=1`).
- `wan_mgr.c/.h`: LTE is primary WAN. Saved Wi-Fi STA credentials are connected **only after LTE fails**; when LTE returns, Wi-Fi is dropped and default netif switches back to PPP. BLE provisioning `LRHB_xxxxxx` starts **only on explicit BOOT double-tap (`prov_pending`)**; LTE failure with no saved Wi-Fi credentials does not auto-advertise BLE (LTE recovery keeps retrying in background). Handles default netif + DNS (`8.8.8.8`/`1.1.1.1` fallback) and LED state.
- `wifi_fb.c`: non-blocking Wi-Fi STA fallback + BLE provisioning implementation compiled only when `CONFIG_CUBICORE_WAN_LTE=y` (replaces `wifi.c` for that target; `wifi.c` is wrapped in `#if !CONFIG_CUBICORE_WAN_LTE`).
- `main.c`: LTE boot path inits `wan_mgr`, waits for first WAN ready, then SNTP → HTTP server → packet forwarder.
- `http_server.c`: adds `GET /api/v1/wan` (active WAN, LTE state/IP/carrier/band/APN/CSQ/RSSI/RSRP/RSRQ/CEREG, rx/tx bytes, Wi-Fi/provisioning state).
- LED states: `STATUS_LED_OPERATIONAL` solid green + Blue RX/TX flash = LTE primary; `STATUS_LED_OPERATIONAL_FALLBACK` green slow blink + Blue flash = Wi-Fi fallback; blue medium blink = connecting/provisioning breathing as before.
- Build preset `sdkconfig.defaults.rak3112_single_lte`: role SINGLE, peer sync off, `CONFIG_CUBICORE_WAN_LTE=y`, UART2 ESP TX18/RX17 @ 460800, PSRAM OPI 8 MB, PPP IPv4-only, brownout level 7, custom partition table `partitions_rak3112_lte.csv` (factory app `0x10000`, size `0x300000` = 3 MB).
- Verified local build (ESP-IDF 5.5.3, rebuilt 2026-12-18): `rak3112_single_lte_lorahub.bin` 1,330,464 B (0x144d20; 58% free in 3 MB partition). Main/Basic also compile cleanly with shared changes.
- Hardware verification: tested on Cubicore Devboard units with A7670C (UART2 ESP TX=GPIO18 / RX=GPIO17 @ 460800): 8 MB OPI PSRAM, LTE registration + PPP IPv4, SNTP over LTE, packet forwarder start, BLE provisioning `LRHB_<MAC>` (explicit BOOT double-tap only), TTN gateway `PULL_ACK`, and end-to-end OTAA join + uplink/downlink with an external RAK3112 test node. A replacement devboard with a custom gateway EUI build also verified LTE attach + SNTP + `PULL_ACK`; a transient PPP IPCP timeout led to the error-handling fixes (`stop_ppp_netif_clean()` before modem recovery, retry current/saved APN once before rotating). Pending: saved Wi-Fi fallback/restore switchback, BOOT double-tap provisioning test, LTE+LoRa RF coexistence soak.

## 4. Build & Release Pipeline

- Toolchain: ESP-IDF **v5.3.1** originally (`one_channel_hub/lorahub/dependencies.lock`, Windows); the `rak3112_single_lte` target was also compiled locally on macOS with ESP-IDF **v5.5.3** (PlatformIO framework packages + Xtensa GCC 14.2.0).
- Script `lorahub/build_rak3112_dual.ps1` has `-Target all|main|basic|single_lte|manifest`; builds in `%TEMP%\lorahub_build_<name>`, copies binaries to `builds/`, writes `builds/manifest.json`.
- Outputs per target at standard offsets:
  - bootloader → `0x0`
  - partition table → `0x8000`
  - app → `0x10000`
  - Main/Basic partitions: NVS `0x9000/0x6000`, phy `0xf000/0x1000`, factory app `0x10000` size `0x177000` (1.5 MB)
  - Single LTE partitions (`partitions_rak3112_lte.csv`): NVS `0x9000/0x6000`, phy `0xf000/0x1000`, factory app `0x10000` size `0x300000` (3 MB)
- Current binary sizes: Main prebuilt 1,258,144 B (Nov 13 build; Dec 18 source compile check 1,271,920 B, 17% free), Basic prebuilt 980,544 B (Dec 18 compile check 962,032 B, 37% free), Single LTE 1,330,464 B (~42% of 3 MB, 58% free). Main/Basic prebuilt binaries remain the original Nov 13 builds; Single LTE exported Dec 18 (IDF 5.5.3).

## 5. Flasher (`flasher/`)

- Static site served locally by `Flasher_Mac.command` (Python 3 `http.server` or Node fallback) or `Flasher_Windows.bat` → `serve_win.ps1` (`HttpListener`).
- `app.js` loads `../builds/manifest.json` with fallback to direct file probing, fetches segments, checks chip is ESP32-S3, flashes via bundled `esptool-js` (`dio`, `80m`, `16MB`, compressed, optional MD5 verification), and offers a WebSerial serial monitor.
- Scopes: `full_keep` (bootloader + partition table + app), `factory_erase` (erase all first), `app_only` (`0x10000` only).
- Works only in Chromium-based browsers (WebSerial API).

## 6. Known Constraints & Risks

- **Flasher post-flash reset:** uses classic `D0|R1|W120|D0|R0` custom reset on a native USB-Serial/JTAG board; verify the board reboots into the app automatically (prefer USB-JTAG-aware `hard_reset` if not).
- **Stale NVS override:** a board configured through the HTTP API can retain old channel settings across a "Keep Wi-Fi / NVS" flash; use Factory Erase when repurposing a Main board as Basic or vice versa.
- **Basic credential apply:** `esp_wifi_set_config()` is called while connected without disconnecting or checking the return value before `ACK,1`; relies on `HB` hash mismatch to retry if it fails.
- **Main ACK parsing:** any `ACK,` frame (including `ACK,0`) is treated as success.
- **Health flags:** heartbeat `wifi_ok`/`lns_ok` are currently hard-coded `true`.
- **Line endings:** tracked files in `one_channel_hub` are currently CRLF (original blobs are LF), producing noisy `git status`.
- **Single LTE hardware status:** Verified on hardware (2026-12-16) for LTE bring-up, SNTP internet path, packet forwarder start, and BLE provisioning fallback. Wiring is `A7670C TX → GPIO17` (ESP RX) and `A7670C RX → GPIO18` (ESP TX), i.e. firmware `ESP TX=GPIO18`, `ESP RX=GPIO17` on UART2 @ 460800. TTN end-to-end verified via a separate RAK3112 AS923-3 node (OTAA join, uplink forwarding, RX1 join-accept/downlink TX with 0 TX errors; ~0.8–2.0 s TTN round trip). Still pending on hardware: saved-Wi-Fi fallback path (no credentials provisioned in test), LTE + LoRa 916 MHz RF coexistence soak.
- **Single LTE software notes:** A7670C modem component is a trimmed port of the Cubicore modem-bringup core (no SMS, no cloud push, no periodic Tier B online AT probe in v1; signal telemetry refreshes on connect/recovery). Wi-Fi fallback connects only on LTE failure as required; existing devices with saved Wi-Fi NVS creds keep them as fallback after a keep-NVS flash.
