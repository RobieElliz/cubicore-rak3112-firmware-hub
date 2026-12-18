# AGENTS.md — Working Agreement for This Repository

Guidance for coding agents and contributors. Read `ARCHITECTURE.md` and
`PLAN_CUBICORE_RAK3112_2CH_HUB.md` before changing firmware or flasher behavior.

## 0. Repository & Contribution Workflow

- **Canonical repository:** `RobieElliz/cubicore-rak3112-firmware-hub`, default branch `main`. Do not add or push to upstream/Lora-net remotes.
- **Work on a feature branch:** clone locally, create a branch (`git switch -c feat/...`), keep commits focused, and update affected docs with code changes.
- **No secrets or private identifiers:** never commit Wi-Fi credentials, TTN/API keys, provisioning PoP values, customer data, or hardware-specific identifiers (board MACs/serials/EUIs/IPs) to code, docs, or commit messages.
- **License scope (source-available):** Cubicore-original code/docs are under **PolyForm Noncommercial 1.0.0** (`LICENSE`, `COMMERCIAL_LICENSE.md`, `robie@cubicore.io`) — **non-commercial use only; commercial license available**. Add the SPDX header (`PolyForm-Noncommercial-1.0.0`, `Copyright (c) 2026 Cubicore - Robie Elliz Tizon (@RobieElliz)`) to new Cubicore files. Never apply PolyForm Noncommercial to Semtech-derived or third-party files — those keep Revised BSD / Clear BSD / MIT / Apache-2.0 under `THIRD_PARTY_NOTICES.md` and `licenses/`. Retain attribution notices; see `AUTHORS.md`.
- **Binaries:** only commit `builds/*.bin` and `builds/manifest.json` after rebuilding and hardware-verifying; regenerate the manifest via the build script, never hand-edit sizes/timestamps.

## 1. Where Things Live

- **Firmware source is inside `one_channel_hub/`.** Edit source there, not binaries.
- **`builds/` and `flasher/` are tracked deliverables in this repo.** Be careful when overwriting `.bin` files or `manifest.json`.
- **Repository root** holds the architecture/plan/changelog docs, agent guides, and license/notice files (`LICENSE`, `COMMERCIAL_LICENSE.md`, `AUTHORS.md`, `THIRD_PARTY_NOTICES.md`, `licenses/`) plus brand assets under `assets/logos/`.
- Runtime config lives in NVS; do not assume compiled defaults always win.

## 2. Build Environment

- Project targets **ESP-IDF v5.3.1** (`one_channel_hub/lorahub/dependencies.lock`). The `rak3112_single_lte` target was also verified with **ESP-IDF v5.5.3** on macOS. Always verify `main`, `basic`, and `single_lte` compile with shared changes.
- Windows host build (with ESP-IDF exported so `idf.py` is on `PATH`):
  ```powershell
  cd one_channel_hub\lorahub
  powershell -ExecutionPolicy Bypass -File .\build_rak3112_dual.ps1 -Target all
  ```
  (`-Target main`, `basic`, `single_lte`, or `manifest` also work.) The script builds in local temporary directories to avoid path/UNC issues and writes binaries + `builds/manifest.json`. For macOS/Linux, invoke `idf.py` directly with the same `sdkconfig.defaults.rak3112_*` presets (see `README.md` Quick Start).
- After any firmware change: rebuild affected targets (always verify `main`, `basic`, and `single_lte` compile), confirm binary sizes fit their app partitions (`0x177000` Main/Basic; `0x300000` Single LTE), and regenerate `manifest.json`. Never hand-edit sizes/timestamps except when appending a locally built target with matching artifacts.
- Flasher is plain JS/HTML/CSS plus a bundled `vendor/esptool-bundle.js` (do not assume internet access or `npm`). There is no Node.js on the macOS host; verify in a browser on the Windows host.

## 3. Firmware Conventions

- Three role builds share one codebase via Kconfig (`CONFIG_CUBICORE_ROLE_MAIN` / `CUBICORE_ROLE_BASIC` / `CUBICORE_ROLE_SINGLE`, `CONFIG_CUBICORE_HAS_STATUS_LEDS`, `CONFIG_CUBICORE_BOOT_DOUBLE_TAP_PROV`, `CONFIG_CUBICORE_PEER_SYNC_ENABLE`, `CONFIG_CUBICORE_WAN_LTE`). Keep `sdkconfig.defaults.rak3112_{main,basic,single_lte}` in sync when adding Kconfig symbols.
- New source files in `lorahub/main` must be registered in `lorahub/main/CMakeLists.txt`; new components (e.g. `components/lte_backhaul`) must be added to `EXTRA_COMPONENT_DIRS` in `lorahub/CMakeLists.txt`.
- Guard hardware-specific code with the existing Kconfig symbols; Basic must build with `CONFIG_BT_ENABLED=n` and no display/LEDs. `wifi.c` is wrapped in `#if !defined(CONFIG_CUBICORE_WAN_LTE)` and `wifi_fb.c`/`wan_mgr.c` provide LTE-build implementations; `lte_backhaul.c` is compiled as an empty TU without `CONFIG_CUBICORE_WAN_LTE` (its API relies on PPP lwIP config only enabled in the LTE preset).
- **Single LTE policy invariant:** LTE (A7670C on UART2 `ESP TX=GPIO18`, `ESP RX=GPIO17`, 460800) is always primary WAN. Saved Wi-Fi STA fallback credentials must be connected **only after LTE fails**; when LTE returns, drop Wi-Fi and restore PPP as default netif. Do not add standby Wi-Fi association while LTE is primary. BLE provisioning `LRHB_xxxxxx` must start only on explicit BOOT double-tap, never automatically on LTE failure/no saved Wi-Fi credentials. Single LTE build uses role SINGLE, peer sync disabled, LEDs + double-tap BLE provisioning, and its own 3 MB partition table (`partitions_rak3112_lte.csv`). On PPP IPCP timeout, stop the PPP netif cleanly before modem recovery and retry the current/saved APN once before rotating APN candidates.
- Peer-link protocol changes (`@@LH:` frames, CRC-16/CCITT, FNV-1a hash) must stay compatible between Main and Basic, and both binaries must be rebuilt together. Keep frame bodies well under `PEER_LINE_MAX` (320 bytes).
- Preserve the straight-through UART pin roles (Main TX43/RX44, Basic TX44/RX43) and the USB Serial/JTAG console setting so UART0 pins stay free; Single LTE keeps peer UART disabled.
- Keep code style consistent with surrounding files (spaces inside parentheses, brace placement, `ESP_LOGx` tags).

## 4. Repo Hygiene

- If tracked files show line-ending-only diffs from the upstream LF→CRLF conversion, inspect real changes with:
  ```bash
  git diff --ignore-cr-at-eol
  ```
- Do not mass-rewrite line endings or reformat unrelated files in a feature change. Normalize line endings as a separate, explicit task.
- Feature files (RAK3112 BSP, peer link, LEDs, button monitor, sdkconfig presets, vendored radio drivers) are real work — do not delete or reset them.

## 5. Known Pitfalls to Check Before Shipping

- **Flasher reset:** `flasher/app.js` uses `custom_reset` with `D0|R1|W120|D0|R0`; verify on a real board that it reboots into firmware (native USB-Serial/JTAG may need `hard_reset`/USB-JTAG reset instead).
- **Basic Wi-Fi apply:** `peer_link.c` applies runtime credential updates without disconnecting or checking `esp_wifi_set_config()` result before `ACK,1`.
- **Main ACK parse:** `ACK,0` is currently accepted as success.
- **Health heartbeat** values are hard-coded `true`.
- **NVS overrides:** `storage` namespace values can override compiled frequency/LNS; test with a factory-erased board when validating channel config.
- **Windows launcher:** verify `serve_win.ps1` binds successfully without Administrator rights.
- **Single LTE hardware status:** Bench-verified on Cubicore Devboard with A7670C: wiring is `A7670C TX → GPIO17` (ESP RX) and `A7670C RX → GPIO18` (ESP TX), firmware `ESP TX=GPIO18`, `ESP RX=GPIO17`, UART2 @ 460800. Verified: PSRAM OPI 8 MB boot, LTE/PPP IPv4 connection, SNTP over LTE, packet forwarder start, BLE provisioning `LRHB_<MAC>` (explicit BOOT double-tap only; no auto-start on LTE failure/no saved credentials), TTN gateway `PULL_ACK`, and end-to-end OTAA join + uplink/downlink with an external RAK3112 test node. A replacement devboard with a custom gateway EUI build for an existing TTN registration also verified LTE attach + SNTP + `PULL_ACK`; a transient PPP IPCP timeout led to the error-handling fixes. Still to verify: saved-Wi-Fi fallback/restore switchback, BOOT double-tap provisioning on `single_lte`, LTE+LoRa RF coexistence soak. The trimmed `lte_backhaul` has no periodic online AT probe in v1 (signal refreshes on connect/recovery); modem hardening invariants (no `AT+CGACT=0,1`, IPv6 PPP off, `CGPADDR` check, `ATD*99***1#`, 7 s lull gate) apply to future changes.

## 6. Documentation — MANDATORY After Every Change

**Before finishing any task, you MUST update the docs that the change affects.** Do not leave code, builds, or flasher behavior out of sync with documentation.

### 6.1 Always update `CHANGELOG.md`
- Every functional, config, build, or flasher change gets an entry under `## [Unreleased]` using Added / Changed / Fixed / Removed / Known Issues sections.
- Write entries for humans: what changed and why it matters, not a file-by-file diff.
- When a release is cut, move `[Unreleased]` items under the new version heading with today's date.
- Do not add entries only for pure formatting/CRLF-only edits.

### 6.2 Update `ARCHITECTURE.md` whenever any of these change
- Hardware pinouts, GPIO roles, board or radio settings, `sdkconfig.defaults.*` values.
- Kconfig options, build targets, partition layout, binary sizes/offsets, build or manifest pipeline.
- Boot flow, Wi-Fi/provisioning flow, button behavior, LED state machine, peer-link frame format/CRC/hash/timing, NVS namespaces/keys.
- Packet forwarder behavior, HTTP endpoints, flasher pages/options/scripts, or flasher server behavior.
- Known limitations or risks (add new ones, remove fixed ones).

### 6.3 Sync related docs too
- `PLAN_CUBICORE_RAK3112_2CH_HUB.md`: update verification status / implemented-file lists when they change.
- `flasher/README.md`: update when flash scopes, defaults, supported browsers, build paths, or launchers change.
- `builds/manifest.json`: regenerated by the build script; never hand-edit.

### 6.4 Final self-check before reporting completion
1. Re-read your diff (use `git diff --ignore-cr-at-eol`).
2. Confirm `CHANGELOG.md` has an `[Unreleased]` entry for every user-visible change.
3. Confirm `ARCHITECTURE.md` matches the new behavior, numbers, and file layout.
4. Confirm no doc still describes the old behavior.
5. Confirm Cubicore-original files have SPDX/copyright headers and third-party license files/notices remain intact (`THIRD_PARTY_NOTICES.md`, `licenses/`, Semtech `LICENSE`/`license.md`/`LICENSE.txt`).
6. Report in your summary which docs you updated (or why none were needed).

- No secrets, Wi-Fi credentials, provisioning PoP values, or private hardware identifiers in docs, code, or commits.
