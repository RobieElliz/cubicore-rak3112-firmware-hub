<p align="center">
  <img src="assets/logos/cubicore-logo-thumb.png" alt="Cubicore logo" height="120">
  &nbsp;&nbsp;
  <img src="assets/logos/cubicore-wordmark-tag.png" alt="Cubicore — Design. Deploy. Connect." height="92">
</p>

# Cubicore RAK3112 Firmware Hub Series

Source-available Cubicore firmware project for the **Cubicore Devboard (RAK3112 / ESP32-S3 + SX1262)** LoRaWAN gateway family.

> Derived in part from Semtech `one_channel_hub` v1.1.1 and Semtech RAL/SX126x drivers under their original BSD licenses. See `THIRD_PARTY_NOTICES.md`. Cubicore-original additions are source-available under the **PolyForm Noncommercial License 1.0.0** (`LICENSE`) — **non-commercial use only; commercial license available** (`COMMERCIAL_LICENSE.md`, [robie@cubicore.io](mailto:robie@cubicore.io)).

## Builds

| Target | Frequency | Role | Key features |
|---|---|---|---|
| `rak3112_main` | 916.600 MHz, SF10/BW125 | Primary hub | LEDs GPIO45/46, BLE provisioning (`LRHB_<MAC>`), Wi-Fi, peer-link master, BOOT double-tap reprovision |
| `rak3112_basic` | 916.800 MHz, SF10/BW125 | Secondary hub | Headless, peer-link slave, Wi-Fi credentials synced from Main |
| `rak3112_single_lte` | 916.600 MHz, SF10/BW125 | Standalone single-channel LTE hub | A7670C LTE primary via UART2 (ESP TX GPIO18 / RX GPIO17 @ 460800), saved Wi-Fi STA fallback only after LTE failure, LEDs/BLE provisioning (BOOT double-tap only), 3 MB app partition, `/api/v1/wan` |

All builds target TTN AU1 (`au1.cloud.thethings.network:1700`) and PAGASA SNTP (`ntp.pagasa.dost.gov.ph`).

## Repository Layout

- `one_channel_hub/` — ESP-IDF firmware source (`lorahub/`, `components/`)
  - `lorahub/main/` — packet forwarder, WAN manager, LED/button/peer-link, HTTP server
  - `components/lte_backhaul/` — A7670C AT/PPPoS backhaul
  - `components/liblorahub/`, `components/smtc_ral/`, `components/radio_drivers/` — Semtech LoRaHub HAL/RAL/SX126x driver stack
- `assets/logos/` — Cubicore logo mark and wordmark brand assets (see `assets/logos/README.md`)
- `builds/` — exported firmware binaries + `manifest.json` consumed by the flasher
- `flasher/` — offline WebSerial flasher + USB serial monitor (Chromium browsers)
- `ARCHITECTURE.md` — detailed hardware, pinout, firmware, NVS, build, flasher architecture and risks
- `AGENTS.md` — coding/working conventions and invariants
- `CHANGELOG.md` — changelog and hardware verification notes
- `PLAN_CUBICORE_RAK3112_2CH_HUB.md` — original Main/Basic implementation plan (status updated)
- `PLAN_FLEET_API.md` — fleet-management API analysis & implementation plan (outbound HTTPS/MQTT agent, local API hardening, OTA phases)
- `LICENSE` — PolyForm Noncommercial License 1.0.0 for Cubicore-original code (scope notice + attribution inside)
- `COMMERCIAL_LICENSE.md` — commercial licensing information and contact
- `AUTHORS.md` — developer and third-party credits
- `THIRD_PARTY_NOTICES.md` — third-party attribution and license summary
- `licenses/` — retained third-party license texts

## Quick Start

### Requirements

- **ESP-IDF 5.3.1** (pinned in `one_channel_hub/lorahub/dependencies.lock`). The `rak3112_single_lte` target was also verified with **ESP-IDF 5.5.3**.
- **Build host:** Windows PowerShell script provided; macOS/Linux users can build directly with `idf.py` using the same presets.
- **Flashing:** Chromium-based browser (Chrome, Edge, Brave, or Arc) for the WebSerial flasher. No Node.js is required.
- **No build needed:** prebuilt firmware binaries are in `builds/` and can be flashed directly with `flasher/`.

### Clone

```bash
git clone https://github.com/RobieElliz/cubicore-rak3112-firmware-hub.git
cd cubicore-rak3112-firmware-hub
```

### Build (Windows, ESP-IDF exported)

Install/export ESP-IDF 5.3.1 so `idf.py` is available in PowerShell, then:

```powershell
cd one_channel_hub\lorahub
powershell -ExecutionPolicy Bypass -File .\build_rak3112_dual.ps1 -Target all
```

Targets: `-Target all | main | basic | single_lte | manifest`. Outputs go to `builds/` and update `builds/manifest.json`.

### Build (manual, macOS/Linux or custom ESP-IDF)

From `one_channel_hub/lorahub` with ESP-IDF exported:

```bash
idf.py -B build_main -DSDKCONFIG=sdkconfig_main \
  -DSDKCONFIG_DEFAULTS=sdkconfig.defaults.rak3112_main build
```

Use `sdkconfig.defaults.rak3112_basic` or `sdkconfig.defaults.rak3112_single_lte` for the other targets. App binaries are `build_*/lorahub.bin`, with bootloader and partition table under `build_*/bootloader/` and `build_*/partition_table/`.

### Flash

- Windows: `flasher/Flasher_Windows.bat` (Chrome/Edge)
- macOS: `flasher/Flasher_Mac.command` (Chrome/Edge/Brave/Arc; `chmod +x` once)
- Read `flasher/README.md` for flash scopes (keep NVS / factory erase / app-only).

### Single LTE wiring

- A7670C `TX` → ESP **GPIO17** (ESP RX), A7670C `RX` → ESP **GPIO18** (ESP TX), shared GND, UART2 @ 460800
- Modem supply ~3.8 V / ≥ 2 A with level shifting as required
- Firmware Kconfig: `CONFIG_CUBICORE_LTE_UART_TX_GPIO=18`, `RX_GPIO=17`
- Gateway EUI defaults to MAC-derived EUI-64; override with `CONFIG_GATEWAY_ID_CUSTOM` if a replacement board must keep an existing TTN gateway registration (run only one board per EUI)

## License, Attribution & Commercial Use

- **Cubicore-original code and docs:** source-available under the **PolyForm Noncommercial License 1.0.0** (`LICENSE`) — **non-commercial use only**. This is not an OSI-approved open-source license.
- **Commercial use:** requires a separate written commercial license. See `COMMERCIAL_LICENSE.md` or contact [robie@cubicore.io](mailto:robie@cubicore.io).
- **Attribution:** retain copyright/license notices and credit **Cubicore - Robie Elliz Tizon (@RobieElliz)** with a link to <https://github.com/RobieElliz/cubicore-rak3112-firmware-hub>.
- **Brand assets:** Cubicore logos/wordmarks in `assets/logos/` are Cubicore trademarks/copyright, included for project identification only and not licensed for reuse or endorsement.
- **Semtech-derived and other third-party components:** remain under their original licenses (Revised BSD / Clear BSD / MIT / Apache-2.0) and are **not** covered by the PolyForm Noncommercial License. See `THIRD_PARTY_NOTICES.md`, `licenses/`, and the license files retained in the source tree.

## Status / Known Gaps

Working and hardware-verified: LTE bring-up, SNTP, packet forwarder start, TTN `PULL_ACK`, OTAA join + uplink/downlink end-to-end, error-handling fixes for PPP IPCP timeout, and explicit BLE provisioning policy.

Pending before production release:

- Saved Wi-Fi fallback → LTE restoration switchback on hardware
- BOOT double-tap BLE provisioning hardware test on `single_lte`
- LTE + LoRa 916 MHz RF coexistence soak
- Windows ESP-IDF 5.3.1 build of `single_lte`
- Main/Basic hardware bench verification (see `PLAN_CUBICORE_RAK3112_2CH_HUB.md`)
- Version bump/tag/release cut (current firmware string still `1.1.1`; changes tracked under `[Unreleased]`)

See `ARCHITECTURE.md` §6 and `CHANGELOG.md` for full constraints and verification history.
