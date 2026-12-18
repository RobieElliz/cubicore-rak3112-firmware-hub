# Implementation Plan: Cubicore Devboard (RAK3112) 2-Channel PH915 LoRaWAN Hub

## 1. System & Repository Scan Summary

### Target Hardware: Cubicore Devboard (RAK3112)
- **Module**: RAK3112 (ESP32-S3 dual-core LX7, 16 MB Flash, 8 MB PSRAM, Semtech SX1262 transceiver)
- **Internal ESP32-S3 ↔ SX1262 Connections** *(hardwired inside RAK3112, do not reuse)*:
  - `SPI_NSS` = `GPIO 7`, `SPI_SCK` = `GPIO 5`, `SPI_MOSI` = `GPIO 6`, `SPI_MISO` = `GPIO 3`
  - `NRESET` = `GPIO 8`, `DIO1 (IRQ)` = `GPIO 47`, `BUSY` = `GPIO 48`, `ANT_SW` = `GPIO 4`
  - `DIO2` = RF switch (`is_dio2_set_as_rf_switch = true`), `DIO3` = TCXO power (`1.8 V` / `1.6 V` radio-controlled)
- **Cubicore Devboard Peripherals**:
  - **Blue LED**: `GPIO 45`
  - **Green LED**: `GPIO 46`
  - **BOOT Button**: `GPIO 0` (active-LOW to GND)
  - **USB-C**: Native ESP32-S3 USB (`GPIO 19/20`, no external USB-UART bridge on `GPIO 43/44`)
  - **Inter-Board Link (`P6`/`P7` on RAK3112, `J2-13`/`J2-14` on Cubicore Devboard)**: `GPIO 43` (`UART0_TX`) and `GPIO 44` (`UART0_RX`)
  - **Battery Voltage Divider**: `GPIO 1` (1.0 MΩ / 1.5 MΩ resistor divider)
  - **I2C / Grove (`J6`)**: `GPIO 9` (`SDA`), `GPIO 40` (`SCL`)
  - **OLED Display**: None onboard (`CONFIG_GATEWAY_DISPLAY=n`)

### Toolchain & Upstream Repo Findings
- **ESP-IDF**: v5.3.1 or newer (see `README.md` Quick Start; satisfies `idf >= 5.2.1` in `lorahub/main/idf_component.yml`).
- **Missing External Radio Drivers**: `components/radio_drivers/CMakeLists.txt` requires cloning `sx126x_driver` (`v2.3.2`), `llcc68_driver` (`v2.3.2`), and `SWDR001` as `lr11xx_driver` (`v2.4.1`) into `components/radio_drivers/`.
- **Existing HAL Behavior**:
  - `components/liblorahub/lorahub_hal.c` already configures `shield_pinout->antenna_sw` as an output driven HIGH when `!= 0xFF` (handles RAK3112 `GPIO 4` automatically).
  - `lorahub/main/main.c` currently polls `USER_BUTTON_GPIO` only during a startup delay (`CONFIG_WIFI_PROV_DELAY_S`) before `wifi_sta_init()`.
  - `lorahub/main/wifi.c` uses `WIFI_PROV_SCHEME_BLE_EVENT_HANDLER_FREE_BTDM`, which frees Bluetooth controller RAM once Wi-Fi starts. Re-entering BLE provisioning cleanly at runtime therefore requires persisting a flag in NVS and performing a fast `esp_restart()` into provisioning mode.

---

## 2. Inter-Board UART Architecture (`GPIO 43` & `GPIO 44`)

Using `GPIO 43` and `GPIO 44` for inter-board communication is completely compatible with the RAK3112 + SX1262 (zero conflict with the LoRa radio SPI pins), provided we handle three ESP32-S3 hardware details in firmware:

1. **Move ESP-IDF Console off `UART0` (`GPIO 43/44`) to Native USB**:
   - By default, ESP-IDF outputs all `ESP_LOG*` / `printf` logs on `UART0` (`GPIO 43 TX` / `GPIO 44 RX`), which would flood and corrupt the inter-board link.
   - Since the Cubicore Devboard uses native ESP32-S3 USB (`GPIO 19/20`), both `sdkconfig.defaults.rak3112_main` and `sdkconfig.defaults.rak3112_basic` will set:
     - `CONFIG_ESP_CONSOLE_USB_SERIAL_JTAG=y`
     - `CONFIG_ESP_CONSOLE_SECONDARY_NONE=y`
   - Result: USB-C continues to provide serial logs (`idf.py monitor`) and flashing, while `GPIO 43` & `GPIO 44` are dedicated exclusively to `UART_NUM_1` for board-to-board sync.
2. **Ignore Cold-Boot ROM Banner Noise**:
   - At power-on/reset, the ESP32-S3 ROM bootloader briefly outputs a ~100 ms boot banner on `GPIO 43` before the application boots and reassigns `GPIO 43/44` to `UART_NUM_1`.
   - Using a **strictly framed packet format** (magic header + CRC-16) ensures any startup ROM text in the RX FIFO is cleanly discarded.
3. **Confirmed Straight-Through Wiring Orientation (`43 ↔ 43`, `44 ↔ 44`)**:
   - The two boards are wired **straight-through** on `GPIO 43` and `GPIO 44` (`43 ↔ 43`, `44 ↔ 44`) plus common `GND`.
   - ESP32-S3's GPIO Matrix assigns `UART_NUM_1` differently per role in Kconfig (`CONFIG_CUBICORE_PEER_UART_TX_GPIO` / `RX_GPIO`):
     - **Build 1 (`rak3112_main`)**: `TX = GPIO 43`, `RX = GPIO 44`
     - **Build 2 (`rak3112_basic`)**: `TX = GPIO 44`, `RX = GPIO 43`

---

## 3. Dual-Build Specification (2-Channel PH915 / AS923-3 Hub)

| Parameter | Build 1: `rak3112_main` | Build 2: `rak3112_basic` |
| :--- | :--- | :--- |
| **Role** | Primary Hub (BLE Prov, Boot Double-Tap, LEDs, Sync Master) | Secondary Hub (Headless, Sync Slave) |
| **LNS Address** | `au1.cloud.thethings.network` | `au1.cloud.thethings.network` |
| **LNS Port** | `1700` | `1700` |
| **Frequency** | `916.600 MHz` (`916600000` Hz) | `916.800 MHz` (`916800000` Hz) |
| **Spreading Factor** | `10` (`SF10`) | `10` (`SF10`) |
| **Bandwidth** | `125 kHz` (`BW125`) | `125 kHz` (`BW125`) |
| **SNTP Server** | `ntp.pagasa.dost.gov.ph` | `ntp.pagasa.dost.gov.ph` |
| **Gateway ID** | Auto (`GATEWAY_ID_AUTO=y`, unique Wi-Fi MAC) | Auto (`GATEWAY_ID_AUTO=y`, unique Wi-Fi MAC) |
| **OLED Display** | Disabled (`CONFIG_GATEWAY_DISPLAY=n`) | Disabled (`CONFIG_GATEWAY_DISPLAY=n`) |
| **LEDs** | Blue = `GPIO 45`, Green = `GPIO 46` (LEDC PWM) | None |
| **Wi-Fi Provisioning** | BLE (`LRHB_xxxxxx`) + Double-Tap `GPIO 0` | Disabled (`CONFIG_CUBICORE_PEER_SYNC_SLAVE`); receives creds via UART |

---

## 4. Feature Design

### 4.1. Boot Button Double-Tap → Runtime Provisioning Mode (Main Build)
- Remove the blocking `CONFIG_WIFI_PROV_DELAY_S` loop at startup in `main.c` so the hub boots straight into normal operation (or directly into BLE provisioning if NVS has no stored Wi-Fi credentials or `prov_pending == 1`).
- Add a dedicated button monitor (`button_mon.c/.h`) polling `GPIO 0` (`20 ms` poll interval) with `GPIO_PULLUP_ENABLE` (active-LOW):
  - Debounce period: `40 ms`
  - Double-tap window: two clean press/release cycles within `700 ms`
  - **On Double-Tap (while running)**:
    1. Immediately set LED state to **Breathing Blue** so the user gets instant feedback.
    2. Write `prov_pending = 1` in NVS namespace `"cubicore"`.
    3. Call `esp_restart()` (~0.5 s reboot) so `wifi_sta_init(true)` starts with full BT/BLE controller memory intact (`LRHB_xxxxxx` BLE provisioning).
  - On provisioning completion (`WIFI_PROV_CRED_RECV` + `WIFI_PROV_END`), clear `prov_pending = 0`.

### 4.2. Inter-Board Wi-Fi Sync Protocol ("Act Like One")
- Implement `peer_link.c/.h` using `UART_NUM_1` (`115200 8N1`) over the straight-through `GPIO 43` / `GPIO 44` link (`Main`: `TX=43, RX=44`; `Basic`: `TX=44, RX=43`; shared `GND`).
- **Frame Format** (delimited ASCII/hex frame with `@@LH:` prefix + CRC-16/CCITT, immune to ROM boot banner text):
  - `@@LH:WIFI,<ssid_hex>,<pass_hex>,<crc16>\n` — Main → Basic
  - `@@LH:ACK,<ok>,<crc16>\n` — Basic → Main
  - `@@LH:PING,<cred_hash_hex>,<crc16>\n` — Main → Basic (every 2 s)
  - `@@LH:HB,<has_creds>,<wifi_ok>,<lns_ok>,<cred_hash_hex>,<crc16>\n` — Basic → Main
- **Sync Behavior**:
  1. **When Main completes BLE provisioning (or starts with STA creds)**: Main publishes the active SSID/password and FNV-1a credential hash to `peer_link` and pushes `WIFI` frames to Basic.
  2. **On Boot (both boards)**: Basic checks its NVS-stored `wifi_config_t`. If empty, it blocks on `peer_link_wait_for_wifi_creds()` until Main delivers valid credentials. Main periodically sends `PING`, Basic replies with `HB`, and Main pushes `WIFI` automatically whenever Basic reports missing credentials or a mismatched hash.
  3. **When Basic receives new `WIFI` credentials**: Basic writes them to NVS (`esp_wifi_set_storage(WIFI_STORAGE_FLASH)` + `esp_wifi_set_config(WIFI_IF_STA, &wcfg)`), replies with `ACK,1`, and if already running with prior credentials calls `esp_restart()` to apply the new Wi-Fi cleanly.

### 4.3. Dual-LED Status Patterns (Main Build: Blue `GPIO 45`, Green `GPIO 46`, Active-HIGH `1 = ON`)
Implemented in `status_led.c/.h` using ESP32-S3 `LEDC` 2-channel hardware PWM (8-bit resolution, 5 kHz) driven by a FreeRTOS task:

| Hub State | Blue (`GPIO 45`) | Green (`GPIO 46`) |
| :--- | :--- | :--- |
| **Booting** | Fast blink (`200 ms`) | Off |
| **Connecting Wi-Fi** | Medium blink (`350 ms`) | Off |
| **BLE Wi-Fi Provisioning Mode** | **Smooth Breathing** (gamma-curved cosine fade, `2.0 s` cycle) | Off |
| **Syncing Wi-Fi to Basic Board** | **Cyan/Aqua mix pulse** (`150 ms` alternating high/low) | **Cyan/Aqua mix pulse** (synchronized with Blue) |
| **Operational (Wi-Fi + LNS OK)** | `70 ms` bright flash on LoRa RX/TX packet | Solid ON when Basic peer online; gentle breathing (`2.4 s`) while waiting on peer |
| **Error / Wi-Fi Failed** | Fast alternating strobe (`125 ms`) | Fast alternating strobe (`125 ms`, opposite phase) |

---

## 5. Implemented File Changes

### New Files
1. `components/smtc_ral/bsp/sx126x/rak3112_sx1262.h` & `.c` — RAK3112 SX1262 pinout (`NSS=7, SCK=5, MOSI=6, MISO=3, RST=8, BUSY=48, IRQ=47, ANT_SW=4`), DIO2 RF switch, DIO3 TCXO (`1.8 V`), PA table, LDO mode.
2. `lorahub/main/status_led.h` & `.c` — Dual-LED LEDC PWM state machine (`GPIO 45` Blue, `GPIO 46` Green) with smooth breathing and Cyan sync mix.
3. `lorahub/main/button_mon.h` & `.c` — Debounced BOOT button (`GPIO 0`) double-tap detector.
4. `lorahub/main/peer_link.h` & `.c` — Inter-board UART Wi-Fi credential sync & health heartbeat (`Main` master / `Basic` slave).
5. `lorahub/sdkconfig.defaults.rak3112_main` — Kconfig preset for Build 1 (916.6 MHz, SF10, BW125, TTN AU1, PAGASA SNTP, LEDs, BLE prov, Master `TX=43/RX=44`, USB Serial/JTAG console).
6. `lorahub/sdkconfig.defaults.rak3112_basic` — Kconfig preset for Build 2 (916.8 MHz, SF10, BW125, TTN AU1, PAGASA SNTP, no LEDs, no BLE prov, Slave `TX=44/RX=43`, USB Serial/JTAG console).
7. `lorahub/build_rak3112_dual.ps1` — PowerShell dual-build helper (builds in local temporary directories, copies `.bin` outputs to `builds\`, and writes `manifest.json`).

### Modified Files
1. `components/radio_drivers/` — Cloned `sx126x_driver`, `llcc68_driver`, `lr11xx_driver`.
2. `components/smtc_ral/CMakeLists.txt` — Added `bsp/sx126x/rak3112_sx1262.c`.
3. `components/smtc_ral/bsp/sx126x/ral_sx126x_bsp.c` — Selected `RAK3112_SX1262_INSTANTIATE` under `CONFIG_RAK3112`.
4. `components/liblorahub/lorahub_hal.c` — Added `CONFIG_RAK3112` guard requiring `CONFIG_RADIO_TYPE_SX1262`.
5. `lorahub/main/CMakeLists.txt` — Registered `status_led.c`, `button_mon.c`, `peer_link.c`.
6. `lorahub/main/Kconfig.projbuild` — Added `CONFIG_RAK3112`, role selection (`CUBICORE_ROLE_MAIN` vs `CUBICORE_ROLE_BASIC`), LED/button toggles, and inter-board UART GPIO options.
7. `lorahub/main/hw_board_defs.h` — Added `CONFIG_RAK3112` pin definitions (`USER_LED_GPIO 45`, `USER_LED_BLUE_GPIO 45`, `USER_LED_GREEN_GPIO 46`, `USER_BUTTON_GPIO 0`).
8. `lorahub/main/wifi.c` — Integrated BLE prov event LED transitions, `WIFI_PROV_CRED_FAIL` recovery, Basic slave NVS check / `peer_link_wait_for_wifi_creds()`, and credential publishing to `peer_link`.
9. `lorahub/main/main.c` & `pkt_fwd.c` — Integrated `status_led_init()`, early `peer_link_init()`, NVS `prov_pending` flag, `button_mon_init(on_boot_double_tap)`, RX/TX LED activity flashes, and LNS health reporting.

---

## 6. Verification Plan & Status

> **Status note 2026-12-18:** This plan originally covered the dual-board Main + Basic hub only. Build 3 (`rak3112_single_lte`, 916.6 MHz LTE-primary + saved Wi-Fi fallback) was added later; its implementation, pins, policy and verification status are tracked in `ARCHITECTURE.md` §3.9 and `CHANGELOG.md`.

1. **Build Verification (Completed)**: Built both `rak3112_main` and `rak3112_basic` cleanly with `ESP-IDF v5.3.1` via `one_channel_hub\lorahub\build_rak3112_dual.ps1`; generated binaries in `builds\`:
   - `rak3112_main_bootloader.bin`, `rak3112_main_partition-table.bin`, `rak3112_main_lorahub.bin`
   - `rak3112_basic_bootloader.bin`, `rak3112_basic_partition-table.bin`, `rak3112_basic_lorahub.bin`
2. **Build 3 (`single_lte`) Build/Verification (Completed locally with ESP-IDF 5.5.3, 2026-12-16/18)**:
   - `rak3112_single_lte_lorahub.bin` 1,330,464 B (58% free in 3 MB factory partition); bootloader + partition-table exported in `builds/` and listed in `builds/manifest.json`.
   - Hardware verified on Cubicore Devboard test units: A7670C LTE bring-up (UART2 ESP TX18/RX17 @ 460800), PPP IPv4, SNTP, packet forwarder, TTN gateway `PULL_ACK`, OTAA join + uplink + downlink end-to-end with test node, explicit-policy error-handling fixes compiled. Pending: saved Wi-Fi fallback/restore switchback, BOOT double-tap provisioning on single_lte, LTE+LoRa coexistence soak; Windows IDF 5.3.1 build of `single_lte`.
3. **Hardware Bench Tests — Main/Basic (Pending on Device)**:
   - Flash Build 1 to Main and Build 2 to Basic.
   - Verify BLE provisioning (`LRHB_xxxxxx`) starts on fresh Main boot with **Breathing Blue** LED.
   - Provision Wi-Fi via Espressif BLE Provisioning app → verify Main connects, pushes credentials over straight-through UART (`43↔43`, `44↔44`) to Basic, and Basic connects to the same Wi-Fi without BLE.
   - While both hubs are forwarding to `au1.cloud.thethings.network:1700`, **double-tap BOOT (`GPIO 0`)** on Main → verify instant **Breathing Blue**, re-provisioning to a second SSID, and automatic Wi-Fi update + restart on Basic.
   - Verify LoRaWAN uplinks on **916.600 MHz (SF10/BW125)** on Main and **916.800 MHz (SF10/BW125)** on Basic in TTN Console.
