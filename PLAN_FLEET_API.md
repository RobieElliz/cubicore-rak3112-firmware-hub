# Fleet Management API — Analysis & Implementation Plan

Status: proposed plan (2026-12-18), no firmware changes yet.
Scope: expose gateway telemetry/config/commands to a third-party fleet-management platform across the Cubicore RAK3112 builds (`main`, `basic`, `single_lte`).

## 1. Executive Summary

- **Do not expose an inbound API directly to the internet from the gateway.** On the Single LTE hub the WAN is carrier CGNAT (`10.x` PPP address); inbound connections are impossible without carrier port forwarding/VPN. An inbound listener only works on local LAN/Wi-Fi.
- **Recommended model: outbound fleet agent in firmware** — the gateway connects out to a fleet endpoint (HTTPS JSON polling for v1, optional MQTT/TLS for low-latency fleets), reports telemetry/heartbeat, and receives queued commands.
- **Keep the existing local HTTP server** on port 8000 only for on-site/debug use; it is currently unauthenticated (including `POST /api/v1/set_config` and `POST /api/v1/reboot`) and must be protected before exposing.
- **Transport abstraction** so a third party can use either:
  - HTTPS REST polling (default v1: minimal dependencies, any backend, easy to test with `curl`/Postman), or
  - MQTT over TLS (preferred if the fleet platform supports it: persistent connection, lower data/latency, LWT online/offline).
- **Never allow unauthenticated remote OTA/config changes.** Add auth, command expiry/replay protection, signed OTA later.

## 2. Current Firmware Facts / Constraints

- Existing HTTP server (`lorahub/main/http_server.c`), port 8000, starts after first WAN ready + SNTP + packet forwarder:
  - `GET /api/v1/get_config`, `POST /api/v1/set_config`
  - `GET /api/v1/get_info`
  - `POST /api/v1/reboot`
  - `GET /api/v1/wan` (active WAN, LTE state/IP/carrier/band/APN/CSQ/RSSI/RSRP/RSRQ/CEREG, bytes, Wi-Fi/provisioning status)
  - legacy `/`, `/submit`, `/reboot`
  - **No authentication.**
- LTE status exists via `wan_mgr_get_status()` and `lte_backhaul_get_status()`; packet-forwarder/radio counters are currently internal/printed but not exposed by an API (need getter).
- NVS config exists (`config_nvs.c`, LTE `lte_cfg`, Wi-Fi); no fleet namespace yet.
- `single_lte` partition table is one 3 MB `factory` app partition — **no OTA slots**. OTA needs a partition-table redesign (16 MB flash has room, e.g. `otadata` + two app slots).
- LTE is primary WAN; saved Wi-Fi STA fallback only after LTE fails and dropped when LTE returns. Fleet traffic must follow whatever netif is active and survive switchover.
- Build resources: `single_lte` app ~1.33 MB / 3 MB partition, 8 MB PSRAM, ~58% app partition free.
- ESP-IDF has built-in `esp_http_client`, `esp_http_server`, `esp_https_ota`, `json`, `mqtt` in the local IDF 5.5.3 tree; IDF 5.3.1 build parity still pending. No cloud/broker dependency currently required.
- TTN already exposes gateway connection/packet metadata; that can complement but does **not** provide LTE diagnostics, custom config, logs or OTA. Firmware agent is still needed.

## 3. Connectivity Options

| Option | Works over LTE CGNAT? | Third-party effort | Latency | Data/overhead | Security | Verdict |
|---|---|---|---|---|---|---|
| Inbound REST on gateway (`:8000`) | No (CGNAT); LAN only | Connect to device IP | Low on LAN | Low | Must add auth/TLS; firewall/NAT complexity | Local debug only |
| **HTTPS polling agent (gateway POST/GET)** | **Yes** | Simple REST endpoint/webhook; `curl` testable | Poll interval (30–60 s default) | Higher per request due TLS unless keep-alive | TLS + token/mTLS | **Recommended v1** |
| **MQTT/TLS client** | **Yes** | Broker + JSON topics; many fleet platforms support MQTT | Seconds | Lowest (persistent connection) | TLS + per-device credentials/ACL | **Recommended when third party supports MQTT / phase 2** |
| WebSocket/WSS | Yes | Custom backend | Seconds | Medium | TLS | MQTT is more standard |
| VPN/overlay (WireGuard/Tailscale) | Yes | Need VPN network + device agent; third party on VPN | Low | Medium; bigger stack | Network-level exposure risk | Optional remote-debug only |

## 4. Proposed Architecture

```
pkt_fwd.c ── stats getter ─┐
wan_mgr / lte_backhaul ────┼──> telemetry_json.c ──┬──> local http_server (/api/v1/*)
config_nvs / system ───────┘                     └──> fleet_mgr task
                                                      ├── transport_http (HTTPS POST/GET, v1)
                                                      ├── transport_mqtt (TLS pub/sub, v2)
                                                      └── fleet_cfg NVS (endpoint, creds, interval)
local commands / README ──> command handler (reboot, set config, diagnostics, OTA later)
```

New component: `one_channel_hub/components/fleet_api/` (or `fleet_mgr`):
- `fleet_mgr.c/.h` — task, scheduling/backoff, WAN-state awareness, command executor.
- `telemetry_json.c/.h` — single source of JSON snapshot shared by local API and outbound fleet payloads (avoid duplicating `/api/v1/wan` builders).
- `fleet_transport.h` + `transport_http.c` (v1) / `transport_mqtt.c` (phase 2).
- `fleet_cfg.c` — NVS namespace `fleet`, redacted from config dumps.
- `fleet_cmd.c` — whitelisted commands, validation, ack/result.

Scheduling rules:
- Run only when an active WAN is ready (`wan_mgr_get_active() != NONE`); backoff 5 s → 30 s → 2 min → 5 min on errors.
- React to WAN changes (LTE ↔ Wi-Fi); do not hold stale sockets across switchover.
- Low task priority (below packet forwarder); stack ~8–12 KB; TLS buffers can use PSRAM (8 MB available).
- Default disabled until provisioned (`CONFIG_FLEET_DEFAULT_ENABLED=n` / NVS `enabled=false`).

## 5. Device Identity & Provisioning

- Primary device ID: **Gateway EUI** (hex, e.g. `0123456789ABCDEF`, uppercase) = stable identity for fleet registration.
- Include `target` (`main`/`basic`/`single_lte`), firmware version/build, hardware serial, uptime, reset reason.
- Credentials provisioning paths (choose one):
  1. **Factory/fleeting via flasher or NVS image** (best for production: endpoint + tenant/device token or client cert preloaded; redacted never printed in logs/APIs).
  2. Local authenticated API config on-site (requires admin token).
  3. Optional BLE provisioning extension (more work; not in v1).
- Never reuse TTN AppKey or Wi-Fi credentials as fleet credentials.

## 6. Contract

### Common telemetry JSON (`schema: "cubicore.gw.v1"`)

```json
{
  "schema": "cubicore.gw.v1",
  "msg_id": 123,
  "ts": "2026-12-18T10:00:00Z",
  "uptime_s": 3600,
  "eui": "0123456789ABCDEF",
  "target": "single_lte",
  "fw": "1.2.0-cubicore",
  "wan": {
    "active": "lte",
    "ip": "192.0.2.10",
    "gw": "192.0.2.1",
    "lte": {
      "state": "connected", "apn": "internet",
      "carrier": "Mobile Carrier LTE", "cereg": 1,
      "rsrp_dbm": -101, "rsrq_db": 0.0, "csq": 20,
      "rx_bytes": 0, "tx_bytes": 0
    },
    "wifi": { "connected": false, "provisioning": false }
  },
  "radio": {
    "freq_hz": 916600000, "sf": 10, "bw_khz": 125,
    "rx_packets": 0, "rx_ok": 0, "tx_packets": 0, "rf_temp_c": 36
  },
  "sys": { "temp_c": 36, "heap_free": 0, "psram_free": 0, "reset_reason": "poweron" },
  "alerts": []
}
```

- Version the schema; additive changes only within v1; unknown fields ignored.
- Redact secrets: never include `fleet_token`, Wi-Fi passwords, TTN keys, full raw logs by default.

### HTTPS REST transport (v1)

- Gateway → fleet server:
  - `POST {base_url}/v1/gateways/{eui}/telemetry` — body above, `Authorization: Bearer <device_token>`, `Content-Type: application/json`.
  - `GET {base_url}/v1/gateways/{eui}/commands?wait=25` — response `{ "commands": [ { "id": "...", "method": "...", "params": {...}, "expires_at": "..." } ] }` (long-poll optional; standard poll returns 204 when empty).
  - `POST {base_url}/v1/gateways/{eui}/ack` — `{ "id": "...", "status": "ok|error", "result": {...}, "error": "..." }`.
- Interval: default telemetry 60 s, command poll 30–60 s (configurable in NVS; minimum 10 s to protect LTE data/SIM).
- TLS: server cert validation (CA bundle or pinned CA in NVS), TLS 1.2+; client auth token or mTLS client cert.

### MQTT transport (phase 2, recommended for real-time fleet)

- Broker: `mqtts://<host>:8883` (TLS), unique client ID = `gw-<eui>`, username/token or client cert per device.
- Topics (prefix configurable, e.g. `cubicore/gw`):
  - `.../<eui>/state` (retained JSON online/offline? Use LWT `.../<eui>/status` = `online`/`offline` with retain)
  - `.../<eui>/telemetry` (JSON at interval)
  - `.../<eui>/event` (alerts/reconnects/config changes)
  - `.../<eui>/cmd` (from fleet, JSON command with id/expiry)
  - `.../<eui>/ack` (command result)
- QoS 1 for commands/ACK, QoS 0/1 for telemetry; keepalive 60 s; clean session false optional for offline commands.

### Command allowlist (v1/v2)

| Method | Params | Notes |
|---|---|---|
| `reboot` | `{}` | confirmation/guard; rate-limited |
| `set_config` | whitelisted fields | LNS host/port, SNTP, log level, telemetry interval, APN; **no arbitrary radio frequency changes** without explicit regulatory-safe whitelist |
| `get_diag` | `{}` | returns current snapshot + last errors |
| `fleet_config` | endpoint/token/topic/interval | careful: remote credential update, must validate + persist; never echo token |
| `ota_update` | `url`, `sha256`, `version`, `signature` | Phase 3 only; HTTPS URL + signature + rollback verification |

Commands carry `id`, `issued_at`, `expires_at` (default TTL 5 min), optional signature/HMAC; executor rejects expired/duplicate IDs.

## 7. Security Requirements (must-have)

1. **Auth on local HTTP API**: bearer token in NVS for mutating endpoints (`/api/v1/set_config`, `/api/v1/reboot`, `/submit`), ideally all `/api/v1/*`; rate-limit; bind/configurable port. Currently open to LAN/Wi-Fi clients.
2. **No inbound internet listener**; fleet agent is outbound only.
3. TLS validation on all fleet endpoints (CA bundle or pinned CA), SNTP time check before cert validation; handle clock-not-set.
4. Per-device credentials in NVS; not in logs, not in `/api/v1/get_config` output, not printed on serial; factory provisioning + rotation plan.
5. Command validation: whitelist, strict JSON, size limits, TTL/expiry, replay protection (command IDs), rate limit (`reboot` cooldown).
6. Do not expose raw modem AT, shell, debug dump, or arbitrary URL fetch publicly.
7. OTA: signed firmware + rollback (`esp_ota_mark_app_valid_cancel_rollback`), HTTPS; secure boot/flash encryption decision needed (eFuse irreversible).
8. Logging/telemetry must not leak Wi-Fi passwords, tokens, private keys; redact before upload.
9. Keep existing TTN packet-forwarder UDP behavior untouched; fleet task must not starve/block it.

## 8. OTA / Partition Plan (Phase 3)

- Current `partitions_rak3112_lte.csv`: `nvs 0x9000/0x6000`, `phy 0xf000/0x1000`, `factory 0x10000/0x300000` — no OTA.
- Proposed 16 MB layout (example, verify with `parttool.py`):
  - keep `nvs` and `phy_init` at same offsets (preserve provisioning)
  - add `otadata` (`data, ota`) and `ota_0` / `ota_1` app slots (e.g. 0x300000 each; plenty of room in 16 MB)
  - decide factory/dual-OTA strategy; migrating existing boards needs full flash (keep NVS flash scope) and recovery instructions.
- OTA flow: command with HTTPS URL + SHA256 + version + signature → download to inactive slot with size cap → verify hash/signature → set boot partition + reboot → mark app valid after normal WAN/TTN health check; auto-rollback on failure.
- Main/Basic partition tables also need matching OTA design if fleet OTA is rolled out across all builds.

## 9. Phased Roadmap

| Phase | Deliverable | Est. |
|---|---|---|
| 0 | This plan + API contract (`OpenAPI`/JSON schema) finalized; pick third-party transport & provisioning | 0.5–1 d |
| 1 | `telemetry_json` refactor; `fleet_api` component + HTTPS transport (telemetry only) + NVS fleet config; local API auth/token; `pkt_fwd` stats getter | 3–5 d |
| 2 | HTTPS command poll + whitelist commands (`reboot`, `set_config` subset, `get_diag`) + ack; hardening/replay/TTL | 3–5 d |
| 3 | MQTT/TLS transport (if needed) + LWT presence; fleet e2e soak on LTE & Wi-Fi fallback | 3–5 d |
| 4 | OTA partition redesign + signed OTA + rollback + fleet rollout validation | 5–8 d + hardware tests |

## 10. Data Usage Estimate (rough)

- JSON telemetry ~1–2 KB per message.
- HTTPS every 60 s with new TLS handshake (~5–8 KB overhead): ~9–15 MB/day (~270–450 MB/month) unless connection reuse/keep-alive reduces overhead.
- MQTT/TLS persistent, 60 s telemetry + keepalive: ~2–4 MB/day (~60–120 MB/month).
- 30 s interval roughly doubles telemetry volume.
- Recommend default 60 s telemetry, 60 s HTTPS command poll; MQTT for larger fleets/data-sensitive SIMs.

## 11. Verification Plan

- Local HTTP API: token required, wrong/expired token rejected, oversized bodies rejected, config/reboot audit logged.
- HTTPS fleet mock server: register device, telemetry accepted, command returned, ack matched, retry/backoff after disconnect, WAN switch LTE→Wi-Fi→LTE continuity.
- MQTT broker (if phase 3): TLS verify, LWT offline/online, QoS1 command dedup/expiry.
- Security: no secrets in logs/APIs; invalid cert fails closed; replay command rejected; command allowlist tested.
- Resource/soak: 24–72 h LTE + LoRa traffic + fleet polling; monitor heap/PSRAM/temp; verify packet forwarder PULL_ACK and TTN stats unaffected.
- OTA: invalid hash/signature rejected; power loss during download/reboot safe; rollback verified.

## 12. Open Decisions

1. Which third-party fleet platform/API (MQTT broker vs HTTPS REST)? Does it require inbound access to the gateway or accept outbound agent?
2. Where do fleet credentials/endpoint come from at production (flasher NVS provisioning, local API, BLE)?
3. Which remote config fields are allowed (APN, LNS, SNTP, channel/frequency, telemetry interval)?
4. Is OTA required in v1, and is enabling secure boot (irreversible eFuse) acceptable?
5. Fleet works on `single_lte` only first, or Main/Basic too?
6. Data cap/SIM budget and desired telemetry/command latency.
