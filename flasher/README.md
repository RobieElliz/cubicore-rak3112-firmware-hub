# Cubicore RAK3112 — Portable Hub Local Flasher

Self-contained offline WebSerial GUI flasher + USB serial monitor for the **Cubicore Devboard (RAK3112 / ESP32-S3)** PH915 LoRaWAN Hub builds (Main, Basic, and Single Channel LTE).

Works directly from a local copy or mounted network share on **Windows** and **macOS** — no ESP-IDF, no `pip install`, and no internet connection required when flashing.

## Firmware Targets Loaded Automatically

Reads directly from `../builds/`, so you can copy just `flasher/` + `builds/` to any Windows PC or MacBook:

- **MAIN Hub (`916.600 MHz`)**: `rak3112_main_bootloader.bin` (`0x0`), `rak3112_main_partition-table.bin` (`0x8000`), `rak3112_main_lorahub.bin` (`0x10000`)
- **BASIC Secondary (`916.800 MHz`)**: `rak3112_basic_bootloader.bin` (`0x0`), `rak3112_basic_partition-table.bin` (`0x8000`), `rak3112_basic_lorahub.bin` (`0x10000`)
- **SINGLE Channel LTE Hub (`916.600 MHz`)**: `rak3112_single_lte_bootloader.bin` (`0x0`), `rak3112_single_lte_partition-table.bin` (`0x8000`), `rak3112_single_lte_lorahub.bin` (`0x10000`) — LTE primary via A7670C on UART2 ESP TX18/RX17, saved Wi-Fi STA fallback after LTE failure, LEDs/BLE provisioning. Uses a 3 MB app partition (`partitions_rak3112_lte.csv`); flash offsets match the other builds.

Flash settings match ESP-IDF (`dio`, `80m`, `16MB`, default `460800` baud, compressed + MD5 verified).

---

## How to Launch

### Windows 10 / 11
1. Double-click **`Flasher_Windows.bat`** (uses built-in PowerShell + opens Google Chrome or Microsoft Edge in app-window mode).
2. Connect your Cubicore Devboard via **USB-C**, click **Flash MAIN Firmware**, **Flash BASIC Firmware**, or **Flash SINGLE LTE Firmware**, and choose the ESP32-S3 USB port.

### macOS (Apple Silicon / Intel)
1. First time after copying to a Mac, grant execute permission once in Terminal:
   ```bash
   chmod +x Flasher_Mac.command
   ```
2. Double-click **`Flasher_Mac.command`** (uses macOS `python3` or `node` and opens Chrome / Edge / Brave / Arc).
   - *Note*: **Google Chrome, Microsoft Edge, Brave, or Arc** is required because Safari does not implement the WebSerial API.

---

## Notes & Troubleshooting

- **Keep Wi-Fi vs Factory Erase**: By default (`Full Firmware (Keep Wi-Fi / NVS)`), flashing updates the hub without erasing NVS credentials. Switch **Flash Scope** to `Clean Factory Flash (Erase All Flash)` when you want to wipe Wi-Fi and reset provisioning state.
- **Wrong-Board Guard**: `Prompt USB port each flash` is checked by default so you select the target board's COM / `/dev/cu.usbmodem*` port cleanly when alternating between Main and Basic. Uncheck it if you are repeatedly flashing the same board.
- **Manual Bootloader Fallback**: If a board fails to auto-enter download mode, hold **BOOT**, tap **RST**, release **BOOT**, then click Flash again.
- **Bundled Dependencies**: Espressif [`esptool-js`](vendor/esptool-js.LICENSE) (`Apache-2.0`) and pako 2.1.0 (`MIT AND Zlib`, see `../licenses/pako-MIT-Zlib.txt`) bundled locally in `vendor/esptool-bundle.js`. See the repository root `LICENSE`, `COMMERCIAL_LICENSE.md`, and `THIRD_PARTY_NOTICES.md` for Cubicore/third-party licensing and attribution.
