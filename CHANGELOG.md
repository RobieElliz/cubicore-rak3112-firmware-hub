# Changelog

All notable changes to the Cubicore RAK3112 Firmware Hub Series are documented here.
Format follows [Keep a Changelog](https://keepachangelog.com/en/1.1.0/); firmware version
strings come from `one_channel_hub/lorahub/main/lorahub_version.h`.

## [Unreleased]

### Added
- **RAK3112 Single Channel LTE Hub build (`rak3112_single_lte`)**:
  - New role `CUBICORE_ROLE_SINGLE` (standalone, LEDs GPIO45/46, BOOT double-tap BLE provisioning, peer sync disabled) and Kconfig `CONFIG_CUBICORE_WAN_LTE` + `CUBICORE_LTE_UART_{NUM,TX_GPIO,RX_GPIO,BAUD}` (defaults UART2, ESP TX GPIO18, ESP RX GPIO17, 460800).
  - New component `one_channel_hub/components/lte_backhaul/` — trimmed SIMCom A7670C PPPoS LTE backhaul ported from the Cubicore modem-bringup core (AT engine, LTE-only CNMP=38, PH multi-carrier auto-APN + SIM-swap detection, IPv4 single-stack PPP, 3-tier modem recovery; no SMS/SoftAP/NAPT/web portal/cloud push).
  - New `wan_mgr.c/.h`: LTE is primary WAN; saved Wi-Fi STA credentials are connected **only after LTE fails**, LTE recovery runs in background and switches default netif back to PPP when LTE returns. BLE provisioning `LRHB_xxxxxx` starts only on explicit BOOT double-tap (no auto-start on LTE failure/no saved Wi-Fi creds).
  - New `wifi_fb.c` non-blocking Wi-Fi STA fallback + BLE provisioning implementation (`wifi.c` wrapped for non-LTE builds).
  - New LED state `STATUS_LED_OPERATIONAL_FALLBACK` (green slow blink + blue RX/TX flash = Wi-Fi fallback; solid green + blue flash = LTE primary); standalone builds default peer-online true.
  - `GET /api/v1/wan` endpoint reporting active WAN, LTE IP/carrier/band/APN/signal/bytes, Wi-Fi and provisioning state.
  - `sdkconfig.defaults.rak3112_single_lte` + `partitions_rak3112_lte.csv`: 916.600 MHz SF10 BW125, TTN AU1, PAGASA SNTP, LEDs/BLE provisioning, PSRAM OPI, PPP IPv4-only/LCP echo, brownout level 7, factory app 3 MB (`0x10000`/`0x300000`), UART2 modem pins 17/18.
  - `build_rak3112_dual.ps1` `single_lte` target + manifest entry; flasher third card "Build 3: SINGLE Channel LTE" (`single_lte` target in `app.js`, `index.html`, `style.css`, responsive 3-card grid); flasher README updated.
  - Exported build outputs: `builds/rak3112_single_lte_{bootloader,partition-table,lorahub}.bin` (app 1,330,464 B, 58% free in 3 MB partition; rebuilt 2026-12-18 with error-handling/provisioning fixes), compiled locally with ESP-IDF 5.5.3; Main (1,271,920 B, 17% free) and Basic (962,032 B, 37% free) compile check clean with shared changes.
  - `ARCHITECTURE.md`/`AGENTS.md` updated with Single LTE architecture, pins, WAN policy, build notes, and pending hardware verification.

### Hardware Verification (2026-12-16 to 2026-12-18)
- Flashed `rak3112_single_lte` (bootloader + 3 MB partition table + app) onto a Cubicore Devboard with A7670C wired `A7670C TX → GPIO17` (ESP RX) / `A7670C RX → GPIO18` (ESP TX), UART2 @ 460800; firmware defaults `CUBICORE_LTE_UART_TX_GPIO=18`, `RX_GPIO=17`.
- Verified on hardware: 8 MB OPI PSRAM init; LTE registration + auto-APN PPP IPv4; SNTP over LTE; packet forwarder start; BLE provisioning `LRHB_<MAC>` (now explicit BOOT double-tap only); TTN gateway `PULL_ACK`; OTAA join + first uplink forwarded + RX1 downlink transmitted with 0 TX errors; subsequent reboots reconnect LTE in a few seconds.
- Replacement devboard verified with `rak3112_single_lte` and a custom gateway EUI build for an existing TTN registration: LTE attach + SNTP + `PULL_ACK` OK; a transient PPP IPCP timeout led to the error-handling fixes.
- Observed single-channel caveat with the external AS923-3 test node: the node hops between 916.6/916.8 MHz, so a 916.6-only hub hears ~50% of uplinks unless the node is locked to 916.6.

### Fixed (2026-12-18)
- Single LTE error handling after a transient PPP IPCP timeout: cleanly stops the PPP netif before modem recovery, retries the current/saved APN once before rotating APN candidates, and **no longer auto-starts BLE provisioning on LTE failure/no saved Wi-Fi creds** (BOOT double-tap only; LTE recovery continues silently in background).

### Changed
- Added Cubicore brand assets under `assets/logos/` (`cubicore-logo-thumb.png`, `cubicore-wordmark-tag.png`) and displayed them in the README header; logos/trademarks excluded from the PolyForm code license (`assets/logos/README.md`).
- Cleaned public documentation and Quick Start: removed internal workspace notes, added build prerequisites and manual build commands, genericized the Windows build script, and replaced privacy-redaction tokens with generic verification summaries.
- **Public source-available release:** Cubicore-original code/docs are now published under the **PolyForm Noncommercial License 1.0.0** (`LICENSE`) — non-commercial use only, commercial license available via `COMMERCIAL_LICENSE.md` / `robie@cubicore.io`; Semtech-derived and third-party code remains under its original BSD/Clear BSD/MIT/Apache-2.0 licenses (`THIRD_PARTY_NOTICES.md`, `licenses/`). Added `AUTHORS.md`, attribution notices, and SPDX headers in Cubicore-original files.
- Added missing third-party notices/license texts (Parson MIT, pako MIT+Zlib, LVGL MIT, `esp_lvgl_port`/`qrcode`/ESP-IDF Apache-2.0) and tracked `one_channel_hub/lorahub/build_rak3112_dual.ps1`.
- Redacted hardware identifiers (board serials/MACs, custom gateway EUI, test-node DevEUI, LTE IP/CGNAT addresses) from documentation.

### Known Issues / Pending
- Single Channel LTE still to verify on hardware: saved-Wi-Fi fallback path and LTE-restoration switchback (no Wi-Fi credentials provisioned in test), explicit BOOT double-tap BLE provisioning on the single-lte board, LTE + LoRa 916 MHz RF coexistence soak.
- Single-channel caveat observed with the AS923-3 test node: RadioLib hops between 916.6 and 916.8 MHz, so only ~50% of node uplinks are heard by the 916.6-only hub; lock the test node to 916.6 for deterministic tests.
- Dual-channel LTE sharing deferred (future plan: UART-tunnel Basic LNS traffic through Main's LTE socket; SoftAP+NAPT alternative not chosen).
- Windows IDF 5.3.1 build of `single_lte` not yet run (local validation and hardware test used IDF 5.5.3); no periodic online AT signal refresh in v1 `lte_backhaul`.

## [1.1.1-cubicore] - 2026-11-13

Initial Cubicore dual-board hub release on top of Semtech `one_channel_hub` v1.1.1.

### Added
- RAK3112 / Cubicore Devboard SX1262 board support (`rak3112_sx1262.c/.h`): pinout, DIO2 RF switch, DIO3 1.8 V TCXO, LDO mode, PA table.
- Dual-build configuration presets:
  - `rak3112_main` — 916.600 MHz, SF10, BW125, TTN AU1, PAGASA SNTP, dual LEDs, BLE provisioning, UART sync master.
  - `rak3112_basic` — 916.800 MHz, SF10, BW125, TTN AU1, PAGASA SNTP, headless, UART sync slave.
- Dual-LED status state machine on LEDC PWM (`status_led.c/.h`, Blue GPIO 45, Green GPIO 46): boot, connecting, provisioning breathing, peer sync pulse, operational with RX/TX activity flash, error strobe.
- BOOT button double-tap detector (`button_mon.c/.h`) that persists a one-shot NVS flag and restarts Main into BLE provisioning.
- Inter-board UART peer link (`peer_link.c/.h`, 115200 8N1, CRC-16 framed `@@LH:` protocol) for Wi-Fi credential sync (`WIFI`/`ACK`/`PING`/`HB`) and peer online tracking.
- Basic build auto-provisions Wi-Fi from credentials synced by Main; runtime credential changes are applied and persisted before restart.
- `build_rak3112_dual.ps1` dual-build helper producing binaries and `builds/manifest.json`.
- Portable offline WebSerial flasher + serial monitor in `flasher/` with Windows and macOS launchers, manifest loading, MD5 verification, and factory-erase / keep-NVS / app-only scopes.
- Project documentation: `ARCHITECTURE.md`, `AGENTS.md`, this changelog.

### Changed
- `main.c`: removed blocking provisioning delay when double-tap is enabled; added early peer-link init, NVS provisioning flag handling, and status LED integration.
- `wifi.c`: added provisioning event → LED transitions, Basic slave credential wait, and credential publishing to the peer link.
- `pkt_fwd.c`: added RX/TX LED activity pulses and peer health reporting on packet-forwarder start.
- `lorahub_hal.c` / `smtc_ral`: RAK3112 board selection guard and SX1262 BSP registration.
- `Kconfig.projbuild` and `hw_board_defs.h`: Cubicore board/role/LED/button/UART options and pin definitions.

### Known Issues
- Basic runtime credential update calls `esp_wifi_set_config()` while connected without checking the result.
- Main accepts `ACK,0` as a successful sync.
- Health heartbeat flags are hard-coded healthy.
- Flasher custom reset sequence needs hardware verification on native USB-Serial/JTAG.
- Tracked source files show CRLF line-ending diffs against upstream LF blobs.

Hardware bench tests from `PLAN_CUBICORE_RAK3112_2CH_HUB.md` §6 remain pending.
