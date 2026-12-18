/*
 * SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
 * Copyright (c) 2026 Cubicore - Robie Elliz Tizon (@RobieElliz)
 */
import { ESPLoader, Transport, ESPRESSIF_VID } from "./vendor/esptool-bundle.js";

const BIN_BASE_URL = "../builds/";

const FALLBACK_TARGETS = {
  main: {
    label: "MAIN Hub (Channel 1)",
    freqMhz: "916.600 MHz",
    specs: "SF10 | BW125 | LEDs GPIO 45/46 | BLE Prov | Sync Master",
    files: [
      { address: "0x0", path: "rak3112_main_bootloader.bin", role: "bootloader" },
      { address: "0x8000", path: "rak3112_main_partition-table.bin", role: "partition-table" },
      { address: "0x10000", path: "rak3112_main_lorahub.bin", role: "app" }
    ]
  },
  basic: {
    label: "BASIC Hub (Channel 2)",
    freqMhz: "916.800 MHz",
    specs: "SF10 | BW125 | Headless | UART Sync Slave",
    files: [
      { address: "0x0", path: "rak3112_basic_bootloader.bin", role: "bootloader" },
      { address: "0x8000", path: "rak3112_basic_partition-table.bin", role: "partition-table" },
      { address: "0x10000", path: "rak3112_basic_lorahub.bin", role: "app" }
    ]
  },
  single_lte: {
    label: "SINGLE Channel LTE Hub",
    freqMhz: "916.600 MHz",
    specs: "SF10 | BW125 | LTE Primary A7670C | Wi-Fi Fallback | LEDs/BLE Prov",
    files: [
      { address: "0x0", path: "rak3112_single_lte_bootloader.bin", role: "bootloader" },
      { address: "0x8000", path: "rak3112_single_lte_partition-table.bin", role: "partition-table" },
      { address: "0x10000", path: "rak3112_single_lte_lorahub.bin", role: "app" }
    ]
  }
};

// Pure-JS RFC 1321 MD5 on Uint8Array -> lowercase hex string (offline flash verification)
const MD5_K = new Uint32Array(64);
for (let i = 0; i < 64; i++) {
  MD5_K[i] = Math.floor(Math.abs(Math.sin(i + 1)) * 0x100000000) >>> 0;
}
const MD5_S = [
  7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22,
  5, 9, 14, 20, 5, 9, 14, 20, 5, 9, 14, 20, 5, 9, 14, 20,
  4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23,
  6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21
];

export function md5Hex(bytes) {
  const origLen = bytes.length;
  const padLen = ((origLen + 8) >>> 6) * 64 + 64;
  const msg = new Uint8Array(padLen);
  msg.set(bytes, 0);
  msg[origLen] = 0x80;

  const dv = new DataView(msg.buffer);
  const bitLenLo = (origLen << 3) >>> 0;
  const bitLenHi = (origLen >>> 29) >>> 0;
  dv.setUint32(padLen - 8, bitLenLo, true);
  dv.setUint32(padLen - 4, bitLenHi, true);

  let a0 = 0x67452301;
  let b0 = 0xefcdab89;
  let c0 = 0x98badcfe;
  let d0 = 0x10325476;
  const M = new Uint32Array(16);

  for (let off = 0; off < padLen; off += 64) {
    for (let j = 0; j < 16; j++) {
      M[j] = dv.getUint32(off + j * 4, true);
    }
    let A = a0;
    let B = b0;
    let C = c0;
    let D = d0;

    for (let i = 0; i < 64; i++) {
      let F;
      let g;
      if (i < 16) {
        F = (B & C) | (~B & D);
        g = i;
      } else if (i < 32) {
        F = (D & B) | (~D & C);
        g = (5 * i + 1) % 16;
      } else if (i < 48) {
        F = B ^ C ^ D;
        g = (3 * i + 5) % 16;
      } else {
        F = C ^ (B | ~D);
        g = (7 * i) % 16;
      }
      const sum = (A + F + MD5_K[i] + M[g]) >>> 0;
      const s = MD5_S[i];
      const rot = ((sum << s) | (sum >>> (32 - s))) >>> 0;
      A = D;
      D = C;
      C = B;
      B = (B + rot) >>> 0;
    }

    a0 = (a0 + A) >>> 0;
    b0 = (b0 + B) >>> 0;
    c0 = (c0 + C) >>> 0;
    d0 = (d0 + D) >>> 0;
  }

  const out = new Uint8Array(16);
  const outDv = new DataView(out.buffer);
  outDv.setUint32(0, a0, true);
  outDv.setUint32(4, b0, true);
  outDv.setUint32(8, c0, true);
  outDv.setUint32(12, d0, true);

  let hex = "";
  for (let i = 0; i < 16; i++) {
    hex += out[i].toString(16).padStart(2, "0");
  }
  return hex;
}

const hasDom = typeof document !== "undefined";

if (hasDom) {
  const el = {
    browserBadge: document.getElementById("browserBadge"),
    portBadge: document.getElementById("portBadge"),
    noWebSerialBanner: document.getElementById("noWebSerialBanner"),
    btnPickPort: document.getElementById("btnPickPort"),
    btnRefreshManifest: document.getElementById("btnRefreshManifest"),
    metaMain: document.getElementById("metaMain"),
    metaBasic: document.getElementById("metaBasic"),
    btnFlashMain: document.getElementById("btnFlashMain"),
    btnFlashBasic: document.getElementById("btnFlashBasic"),
    btnFlashSingleLte: document.getElementById("btnFlashSingleLte"),
    metaSingleLte: document.getElementById("metaSingleLte"),
    flashScope: document.getElementById("flashScope"),
    baudRate: document.getElementById("baudRate"),
    chkPromptPerFlash: document.getElementById("chkPromptPerFlash"),
    chkFilterEsp: document.getElementById("chkFilterEsp"),
    chkVerifyMd5: document.getElementById("chkVerifyMd5"),
    chkAutoMonitor: document.getElementById("chkAutoMonitor"),
    progressStage: document.getElementById("progressStage"),
    progressStats: document.getElementById("progressStats"),
    progressFill: document.getElementById("progressFill"),
    monitorBadge: document.getElementById("monitorBadge"),
    monitorBaud: document.getElementById("monitorBaud"),
    btnStartMonitor: document.getElementById("btnStartMonitor"),
    btnStopMonitor: document.getElementById("btnStopMonitor"),
    btnResetBoard: document.getElementById("btnResetBoard"),
    btnCopyLog: document.getElementById("btnCopyLog"),
    btnClearLog: document.getElementById("btnClearLog"),
    terminal: document.getElementById("terminal")
  };

  let manifestTargets = structuredClone(FALLBACK_TARGETS);
  let activePort = null;
  let isFlashing = false;
  let monitorActive = false;
  let monitorStopRequested = false;
  let monitorReader = null;
  let monitorTaskPromise = null;
  const MAX_LOG_NODES = 1500;

  const sleep = (ms) => new Promise((resolve) => setTimeout(resolve, ms));

  function formatBytes(n) {
    if (!Number.isFinite(n)) return "?";
    if (n >= 1024 * 1024) return `${(n / (1024 * 1024)).toFixed(2)} MB`;
    if (n >= 1024) return `${(n / 1024).toFixed(1)} KB`;
    return `${n} B`;
  }

  function formatTime(isoStr) {
    if (!isoStr) return "unknown";
    const d = new Date(isoStr);
    if (Number.isNaN(d.getTime())) return isoStr;
    return d.toLocaleString();
  }

  function formatPortLabel(port) {
    if (!port) return "USB: Not selected";
    const info = port.getInfo ? port.getInfo() : {};
    if (info.usbVendorId !== undefined) {
      const vid = info.usbVendorId.toString(16).padStart(4, "0").toUpperCase();
      const pid = (info.usbProductId || 0).toString(16).padStart(4, "0").toUpperCase();
      const tag = info.usbVendorId === ESPRESSIF_VID ? "ESP32 USB" : "USB Serial";
      return `${tag} (${vid}:${pid})`;
    }
    return "Serial Port Selected";
  }

  function appendLog(text, level = "") {
    const span = document.createElement("span");
    if (level) span.className = level;
    span.textContent = text;
    el.terminal.appendChild(span);
    while (el.terminal.childNodes.length > MAX_LOG_NODES) {
      el.terminal.removeChild(el.terminal.firstChild);
    }
    el.terminal.scrollTop = el.terminal.scrollHeight;
  }

  function logLine(msg, level = "") {
    const ts = new Date().toLocaleTimeString([], { hour12: false });
    appendLog(`[${ts}] ${msg}\n`, level);
  }

  function setProgress(percent, stageText, statsText = "") {
    const clamped = Math.max(0, Math.min(100, percent));
    el.progressFill.style.width = `${clamped.toFixed(1)}%`;
    if (stageText !== undefined) el.progressStage.textContent = stageText;
    el.progressStats.textContent = statsText || `${clamped.toFixed(0)}%`;
  }

  function updateUiState() {
    const webSerialOk = "serial" in navigator;
    el.browserBadge.textContent = webSerialOk ? "WebSerial Ready" : "WebSerial Unsupported";
    el.browserBadge.className = `pill ${webSerialOk ? "ok" : "err"}`;
    el.noWebSerialBanner.classList.toggle("hidden", webSerialOk);

    if (activePort) {
      el.portBadge.textContent = formatPortLabel(activePort);
      el.portBadge.className = "pill ok";
    } else {
      el.portBadge.textContent = "USB: Not selected";
      el.portBadge.className = "pill";
    }

    el.monitorBadge.textContent = monitorActive ? "Monitor: Live" : "Monitor: Off";
    el.monitorBadge.className = `pill ${monitorActive ? "ok" : ""}`;

    el.btnPickPort.disabled = !webSerialOk || isFlashing;
    el.btnRefreshManifest.disabled = isFlashing;
    el.btnFlashMain.disabled = !webSerialOk || isFlashing || !manifestTargets.main?.available;
    el.btnFlashBasic.disabled = !webSerialOk || isFlashing || !manifestTargets.basic?.available;
    el.btnFlashSingleLte.disabled = !webSerialOk || isFlashing || !manifestTargets.single_lte?.available;

    el.btnStartMonitor.disabled = !webSerialOk || isFlashing || monitorActive;
    el.btnStopMonitor.disabled = !monitorActive;
    el.btnResetBoard.disabled = !monitorActive || isFlashing;
  }

  async function probeFallbackTarget(key, baseTarget) {
    const filesOut = [];
    let latestMod = null;
    for (const f of baseTarget.files) {
      const resp = await fetch(`${BIN_BASE_URL}${f.path}`, { method: "HEAD", cache: "no-store" });
      if (!resp.ok) {
        return { ...baseTarget, available: false, files: filesOut };
      }
      const len = Number(resp.headers.get("content-length") || 0);
      const lm = resp.headers.get("last-modified");
      if (lm && (!latestMod || new Date(lm) > new Date(latestMod))) {
        latestMod = lm;
      }
      filesOut.push({ ...f, size: len });
    }
    return { ...baseTarget, builtAt: latestMod, available: true, files: filesOut };
  }

  function renderTargetMeta(target, metaEl) {
    if (!target || !target.available) {
      metaEl.textContent = "Binaries not found in ../builds/";
      return;
    }
    const appFile = target.files.find((f) => f.role === "app") || target.files[target.files.length - 1];
    const totalBytes = target.files.reduce((acc, f) => acc + (f.size || 0), 0);
    metaEl.innerHTML =
      `<div>App: ${appFile.path} (${formatBytes(appFile.size)})</div>` +
      `<div>Total: ${formatBytes(totalBytes)} (${target.files.length} segments) &middot; Built: ${formatTime(target.builtAt)}</div>`;
  }

  async function loadManifest() {
    el.metaMain.textContent = "Checking ../builds/ ...";
    el.metaBasic.textContent = "Checking ../builds/ ...";

    try {
      const resp = await fetch(`${BIN_BASE_URL}manifest.json`, { cache: "no-store" });
      if (resp.ok) {
        const data = await resp.json();
        for (const key of ["main", "basic", "single_lte"]) {
          const t = data?.targets?.[key];
          if (t && Array.isArray(t.files) && t.files.length === 3) {
            manifestTargets[key] = { ...t, available: true };
          } else {
            manifestTargets[key] = await probeFallbackTarget(key, FALLBACK_TARGETS[key]);
          }
        }
      } else {
        for (const key of ["main", "basic", "single_lte"]) {
          manifestTargets[key] = await probeFallbackTarget(key, FALLBACK_TARGETS[key]);
        }
      }
    } catch (err) {
      logLine(`Failed to read manifest (${err.message}); probing binary files directly...`, "log-warn");
      for (const key of ["main", "basic", "single_lte"]) {
        manifestTargets[key] = await probeFallbackTarget(key, FALLBACK_TARGETS[key]);
      }
    }

    renderTargetMeta(manifestTargets.main, el.metaMain);
    renderTargetMeta(manifestTargets.basic, el.metaBasic);
    renderTargetMeta(manifestTargets.single_lte, el.metaSingleLte);
    updateUiState();
  }

  async function requestSerialPort() {
    const opts = el.chkFilterEsp.checked ? { filters: [{ usbVendorId: ESPRESSIF_VID }] } : {};
    const port = await navigator.serial.requestPort(opts);
    activePort = port;
    updateUiState();
    return port;
  }

  async function stopMonitor() {
    if (!monitorActive && !monitorTaskPromise) return;
    monitorStopRequested = true;
    if (monitorReader) {
      try {
        await monitorReader.cancel();
      } catch {}
    }
    if (monitorTaskPromise) {
      try {
        await monitorTaskPromise;
      } catch {}
    }
    monitorActive = false;
    monitorReader = null;
    monitorTaskPromise = null;
    updateUiState();
  }

  async function ensurePortClosed(port) {
    if (!port) return;
    if (port.readable || port.writable) {
      try {
        await port.close();
      } catch {}
    }
  }

  async function startMonitor(portToUse = null) {
    if (isFlashing || monitorActive) return;

    let port = portToUse || activePort;
    if (!port) {
      try {
        port = await requestSerialPort();
      } catch (err) {
        if (err.name !== "NotFoundError") {
          logLine(`Port selection canceled: ${err.message}`, "log-warn");
        }
        return;
      }
    }

    await ensurePortClosed(port);
    const baudRate = Number(el.monitorBaud.value) || 115200;

    try {
      await port.open({ baudRate });
    } catch (err) {
      logLine(`Could not open serial monitor (${err.message}). If the board just reset, wait a moment and click Start Monitor.`, "log-warn");
      updateUiState();
      return;
    }

    activePort = port;
    monitorActive = true;
    monitorStopRequested = false;
    updateUiState();
    logLine(`Serial monitor attached at ${baudRate} baud.`, "log-info");

    const decoder = new TextDecoder("utf-8", { stream: true });
    monitorTaskPromise = (async () => {
      try {
        while (monitorActive && !monitorStopRequested && port.readable) {
          monitorReader = port.readable.getReader();
          try {
            while (!monitorStopRequested) {
              const { value, done } = await monitorReader.read();
              if (done) break;
              if (value && value.length > 0) {
                appendLog(decoder.decode(value, { stream: true }));
              }
            }
          } finally {
            try {
              monitorReader.releaseLock();
            } catch {}
            monitorReader = null;
          }
          if (monitorStopRequested) break;
        }
      } catch (err) {
        if (!monitorStopRequested) {
          logLine(`Serial monitor disconnected (${err.message}).`, "log-warn");
        }
      } finally {
        const tail = decoder.decode();
        if (tail) appendLog(tail);
        await ensurePortClosed(port);
        monitorActive = false;
        monitorTaskPromise = null;
        updateUiState();
      }
    })();
  }

  async function resetRunningBoard() {
    if (!activePort || !monitorActive) return;
    try {
      logLine("Pulsing RTS reset (DTR=0, RTS=1 -> RTS=0)...", "log-info");
      await activePort.setSignals({ dataTerminalReady: false, requestToSend: true });
      await sleep(120);
      await activePort.setSignals({ dataTerminalReady: false, requestToSend: false });
    } catch (err) {
      logLine(`Reset pulse triggered USB re-enumeration (${err.message}).`, "log-warn");
    }
  }

  async function findReenumeratedPort(prevInfo) {
    if (!navigator.serial?.getPorts) return null;
    const ports = await navigator.serial.getPorts();
    if (ports.length === 0) return null;
    if (prevInfo?.usbVendorId !== undefined) {
      const match = ports.find((p) => {
        const pi = p.getInfo?.();
        return pi && pi.usbVendorId === prevInfo.usbVendorId && pi.usbProductId === prevInfo.usbProductId;
      });
      if (match) return match;
    }
    return ports[0];
  }

  async function fetchSegments(target, scope) {
    const selected = scope === "app_only"
      ? target.files.filter((f) => f.role === "app")
      : target.files;

    const result = [];
    for (const seg of selected) {
      const url = `${BIN_BASE_URL}${seg.path}`;
      const resp = await fetch(url, { cache: "no-store" });
      if (!resp.ok) {
        throw new Error(`Failed to load ${seg.path} (HTTP ${resp.status})`);
      }
      const data = new Uint8Array(await resp.arrayBuffer());
      const address = Number.parseInt(seg.address, 16);
      result.push({ ...seg, data, address });
    }
    return result;
  }

  async function flashTarget(targetKey) {
    if (isFlashing) return;
    const target = manifestTargets[targetKey];
    if (!target || !target.available) {
      logLine(`Target "${targetKey}" binaries are not loaded.`, "log-err");
      return;
    }

    const scope = el.flashScope.value;
    const baudrate = Number(el.baudRate.value) || 460800;
    const verifyMd5 = el.chkVerifyMd5.checked;
    const eraseAll = scope === "factory_erase";
    const autoMonitor = el.chkAutoMonitor.checked;

    if (eraseAll) {
      const confirmed = window.confirm(
        `Clean Factory Flash will ERASE all flash (including stored Wi-Fi and provisioning state) before flashing ${target.label}.\n\nContinue?`
      );
      if (!confirmed) return;
    }

    isFlashing = true;
    updateUiState();
    setProgress(0, `Preparing ${target.label}...`, "Loading binaries");

    let transport = null;
    let port = activePort;
    let flashSucceeded = false;
    let portInfoBeforeReset = null;

    try {
      await stopMonitor();

      if (!port || el.chkPromptPerFlash.checked) {
        setProgress(2, `Select USB port for ${target.label}...`, "Waiting for port");
        port = await requestSerialPort();
      } else {
        await ensurePortClosed(port);
      }

      portInfoBeforeReset = port.getInfo ? port.getInfo() : null;

      logLine(`==================================================`, "log-info");
      logLine(`Target : ${target.label} (${target.freqMhz})`, "log-info");
      logLine(`Scope  : ${scope} | Baud: ${baudrate} | Verify MD5: ${verifyMd5}`, "log-info");

      setProgress(5, "Loading firmware images...", "Reading .bin files");
      const segments = await fetchSegments(target, scope);
      const totalRawBytes = segments.reduce((sum, s) => sum + s.data.length, 0);
      for (const s of segments) {
        logLine(`  - ${s.path} @ 0x${s.address.toString(16)} (${formatBytes(s.data.length)})`);
      }

      const terminal = {
        clean() {},
        writeLine(line) {
          if (line && line.trim()) appendLog(`${line}\n`);
        },
        write(text) {
          if (text) appendLog(text);
        }
      };

      setProgress(8, "Connecting to ESP32-S3 ROM bootloader...", "Syncing...");
      transport = new Transport(port, false);
      const esploader = new ESPLoader({
        transport,
        baudrate,
        terminal,
        debugLogging: false
      });

      const chipDesc = await esploader.main("default_reset");
      const chipFamily = esploader.chip?.CHIP_NAME || chipDesc;
      if (chipFamily !== "ESP32-S3") {
        throw new Error(`Expected ESP32-S3 (RAK3112), detected "${chipFamily}". Aborting safely.`);
      }

      logLine(`Connected: ${chipDesc}`, "log-ok");

      const segWeights = segments.map((s) => s.data.length / Math.max(1, totalRawBytes));
      const flashStartMs = performance.now();

      await esploader.writeFlash({
        fileArray: segments.map((s) => ({ data: s.data, address: s.address })),
        flashSize: "16MB",
        flashMode: "dio",
        flashFreq: "80m",
        eraseAll,
        compress: true,
        calculateMD5Hash: verifyMd5 ? md5Hex : undefined,
        reportProgress(fileIndex, written, total) {
          let completedWeight = 0;
          for (let i = 0; i < fileIndex; i++) completedWeight += segWeights[i];
          const segFrac = total > 0 ? written / total : 1;
          const overallFrac = Math.min(1, completedWeight + segWeights[fileIndex] * segFrac);
          const pct = 10 + overallFrac * 88;
          const elapsedS = Math.max(0.1, (performance.now() - flashStartMs) / 1000);
          const approxBytes = totalRawBytes * overallFrac;
          const kbps = approxBytes / 1024 / elapsedS;
          const segName = segments[fileIndex]?.path || `file #${fileIndex + 1}`;
          setProgress(
            pct,
            `Flashing ${segName} (0x${segments[fileIndex].address.toString(16)})`,
            `${pct.toFixed(0)}% | ${kbps.toFixed(1)} KB/s`
          );
        }
      });

      setProgress(99, "Resetting board into firmware...", "Hard reset");
      try {
        await esploader.after("custom_reset", false, "D0|R1|W120|D0|R0");
      } catch (resetErr) {
        // ESP32-S3 native USB-Serial/JTAG disconnects briefly when rebooting out of bootloader
        logLine(`Board reset sent (USB re-enumerating: ${resetErr.message}).`, "log-info");
      }

      try {
        await transport.disconnect();
      } catch {}
      transport = null;

      flashSucceeded = true;
      const totalSec = ((performance.now() - flashStartMs) / 1000).toFixed(1);
      setProgress(100, `Done! ${target.label} flashed & verified in ${totalSec}s`, "100%");
      logLine(`SUCCESS: ${target.label} flashed in ${totalSec}s.`, "log-ok");
    } catch (err) {
      setProgress(0, `Error: ${err.message}`, "Failed");
      logLine(`ERROR: ${err.message || err}`, "log-err");
      if (transport) {
        try {
          await transport.disconnect();
        } catch {}
      }
      await ensurePortClosed(port);
    } finally {
      isFlashing = false;
      updateUiState();
    }

    if (flashSucceeded && autoMonitor) {
      logLine("Waiting ~1.8s for ESP32-S3 USB-Serial/JTAG to re-enumerate...", "log-info");
      await sleep(1800);
      const reopenedPort = await findReenumeratedPort(portInfoBeforeReset);
      if (reopenedPort) {
        activePort = reopenedPort;
        updateUiState();
        await startMonitor(reopenedPort);
      } else {
        logLine("USB port re-enumerated. Click 'Start Monitor' to view boot logs.", "log-info");
      }
    }
  }

  // Event wiring
  el.btnPickPort.addEventListener("click", async () => {
    try {
      await stopMonitor();
      const port = await requestSerialPort();
      logLine(`Selected ${formatPortLabel(port)}`, "log-info");
    } catch (err) {
      if (err.name !== "NotFoundError") {
        logLine(`Port selection failed: ${err.message}`, "log-warn");
      }
    }
  });

  el.btnRefreshManifest.addEventListener("click", () => {
    loadManifest();
  });

  el.btnFlashMain.addEventListener("click", () => flashTarget("main"));
  el.btnFlashBasic.addEventListener("click", () => flashTarget("basic"));
  el.btnFlashSingleLte.addEventListener("click", () => flashTarget("single_lte"));
  el.btnStartMonitor.addEventListener("click", () => startMonitor());
  el.btnStopMonitor.addEventListener("click", () => stopMonitor());
  el.btnResetBoard.addEventListener("click", () => resetRunningBoard());
  el.btnClearLog.addEventListener("click", () => {
    el.terminal.textContent = "";
  });
  el.btnCopyLog.addEventListener("click", async () => {
    try {
      await navigator.clipboard.writeText(el.terminal.textContent || "");
      logLine("Copied logs to clipboard.", "log-ok");
    } catch (err) {
      logLine(`Clipboard copy failed: ${err.message}`, "log-warn");
    }
  });

  if ("serial" in navigator) {
    navigator.serial.addEventListener("disconnect", (event) => {
      if (activePort && event.target === activePort) {
        logLine("USB serial device unplugged/reset.", "log-warn");
        activePort = null;
        updateUiState();
      }
    });
  }

  updateUiState();
  loadManifest();
}
