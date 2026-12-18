# Third-Party Notices

This repository is source-available for Cubicore-original work under the
PolyForm Noncommercial License 1.0.0 (see `LICENSE` and
`COMMERCIAL_LICENSE.md`). It incorporates or derives from the following
open-source software. All original licenses and notices remain in effect for
those components. Third-party components are **not** relicensed under the
PolyForm Noncommercial License, and a Cubicore commercial license does not
override their terms.

When redistributing source or binaries, retain this notice, the applicable
license texts, and the copyright/license headers in the source files.

## Semtech LoRaHub / one_channel_hub

- Location: `one_channel_hub/` (`lorahub/main/pkt_fwd.c`, `jitqueue.c`,
  `display.c`, `http_server.c`, `wifi.c`, `config_nvs.c`, `main.c`,
  `components/liblorahub/`, `doc/`, `tools/util_net_downlink/`, etc.)
- License: Revised BSD License (see `one_channel_hub/LICENSE`), including the
  Parson MIT notice reproduced there.
- Copyright Semtech Corporation (and contributors); derived from
  `one_channel_hub` v1.1.1 (upstream `https://github.com/Lora-net/one_channel_hub.git`).
- Semtech license conditions include retaining the copyright notice, license
  conditions, and disclaimer, and not using the Semtech name to endorse
  derived products without permission.

## Parson

- Locations: `one_channel_hub/lorahub/main/parson.c`,
  `one_channel_hub/lorahub/main/parson.h`,
  `one_channel_hub/tools/util_net_downlink/{inc,src}/parson.*`
- License: MIT (`Copyright (c) 2012 - 2016 Krzysztof Gabis`)
- Full text: `licenses/parson-MIT.txt` and the file headers.

## Semtech RAL and radio drivers

- `one_channel_hub/components/smtc_ral/` — Semtech Radio Abstraction Layer
  - License: The Clear BSD License (see `one_channel_hub/components/smtc_ral/license.md`)
- `one_channel_hub/components/radio_drivers/sx126x_driver/` — Semtech SX126x driver
- `one_channel_hub/components/radio_drivers/lr11xx_driver/` — Semtech LR11xx driver
- `one_channel_hub/components/radio_drivers/llcc68_driver/` — Semtech LLCC68 driver
  - License: The Clear BSD License (see each driver's `LICENSE.txt`)
- `one_channel_hub/components/liblorahub/lr11xx_driver_extension.*` — Clear BSD
- Clear BSD explicitly grants no express or implied patent licenses.

## Espressif components and tools

- **esptool-js** — `flasher/vendor/esptool-bundle.js`, Apache-2.0; full text in
  `flasher/vendor/esptool-js.LICENSE`. Copyright Espressif Systems.
- **pako 2.1.0** — bundled inside `flasher/vendor/esptool-bundle.js`;
  license **MIT AND Zlib**; full texts in `licenses/pako-MIT-Zlib.txt`.
  Pako copyright (C) 2014-2017 Vitaly Puzrin and Andrei Tuputcyn; zlib portions
  (C) 1995-2013 Jean-loup Gailly and Mark Adler and pako zlib port contributors.
- **ESP-IDF 5.3.1 and ESP-IDF components** (Wi-Fi provisioning, PPP/lwIP,
  NimBLE, mbedTLS, etc.) — Apache-2.0 / MIT per ESP-IDF licensing; ESP-IDF
  license text in `licenses/espressif-ESP-IDF-APACHE-2.0.txt`.
- **espressif/esp_lvgl_port 1.4.0** — Apache-2.0; managed component declared in
  `one_channel_hub/lorahub/dependencies.lock` (not vendored in this repo);
  license text in `licenses/espressif-esp_lvgl_port-APACHE-2.0.txt`.
- **espressif/qrcode 0.1.0~2** — Apache-2.0; managed component declared in
  `one_channel_hub/lorahub/dependencies.lock` (not vendored in this repo);
  license text in `licenses/espressif-qrcode-APACHE-2.0.txt`.
- **lvgl/lvgl 8.4.0** — MIT; managed component declared in
  `one_channel_hub/lorahub/dependencies.lock` (not vendored in this repo);
  license text in `licenses/lvgl-MIT.txt`. Copyright (c) 2021 LVGL Kft.

## Test-node sketch (not included in this repository)

The external Arduino RAK3112 test-node sketch used during bench verification
links RadioLib (MIT-style license); it is not part of this gateway firmware
repository and is not distributed here.

## Cubicore additions

Cubicore-original code, documentation, flasher, build scripts, and configs are
licensed under the **PolyForm Noncommercial License 1.0.0** — see `LICENSE`.
They are **not** open source under an OSI-approved license.

- **Non-commercial use only.**
- **Commercial license available:** see `COMMERCIAL_LICENSE.md` or contact
  [robie@cubicore.io](mailto:robie@cubicore.io).
- **Attribution:** retain notices and credit **Cubicore - Robie Elliz Tizon
  (@RobieElliz)** with a link to
  <https://github.com/RobieElliz/cubicore-rak3112-firmware-hub>.

Semtech-derived files remain under Revised BSD / Clear BSD and are not covered
by PolyForm Noncommercial; see the license scope notice at the top of `LICENSE`.
