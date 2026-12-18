#!/usr/bin/env bash
# SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
# Copyright (c) 2026 Cubicore - Robie Elliz Tizon (@RobieElliz)
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
ROOT_DIR="$(cd "$SCRIPT_DIR/.." && pwd)"
cd "$ROOT_DIR"

# Find a real Python 3 interpreter (avoid macOS /usr/bin/python3 stub when CLT is missing)
PY_BIN=""
for cand in python3 /opt/homebrew/bin/python3 /usr/local/bin/python3 /Library/Frameworks/Python.framework/Versions/Current/bin/python3; do
    if command -v "$cand" >/dev/null 2>&1; then
        if "$cand" -c "import http.server, socket" >/dev/null 2>&1; then
            PY_BIN="$cand"
            break
        fi
    fi
done

find_free_port() {
    "$1" -c '
import socket
for p in range(8765, 8796):
    s = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    try:
        s.bind(("127.0.0.1", p))
        s.close()
        print(p)
        raise SystemExit(0)
    except OSError:
        s.close()
raise SystemExit(1)
'
}

open_browser() {
    local url="$1"
    for app in "Google Chrome" "Microsoft Edge" "Brave Browser" "Arc"; do
        if [ -d "/Applications/${app}.app" ] || [ -d "$HOME/Applications/${app}.app" ]; then
            open -a "$app" "$url" >/dev/null 2>&1 && echo "$app" && return 0
        fi
    done
    open "$url" >/dev/null 2>&1 || true
    echo "Default browser (Note: Chrome or Edge is required for WebSerial)"
}

if [ -n "$PY_BIN" ]; then
    PORT="$(find_free_port "$PY_BIN")"
    APP_URL="http://127.0.0.1:${PORT}/flasher/index.html"

    echo ""
    echo "=========================================================="
    echo "  Cubicore RAK3112 2-Channel Hub Local Flasher (macOS)"
    echo "=========================================================="
    echo "  Workspace : $ROOT_DIR"
    echo "  URL       : $APP_URL"
    BROWSER_USED="$(open_browser "$APP_URL")"
    echo "  Browser   : $BROWSER_USED"
    echo "  Keep this terminal window open while flashing. Press Ctrl+C to quit."
    echo ""

    exec "$PY_BIN" -u -c '
import http.server
import socketserver
import os
import sys

root = os.getcwd()
port = int(sys.argv[1])

class FlasherHandler(http.server.SimpleHTTPRequestHandler):
    def __init__(self, *args, **kwargs):
        super().__init__(*args, directory=root, **kwargs)

    extensions_map = {
        **http.server.SimpleHTTPRequestHandler.extensions_map,
        ".js": "application/javascript; charset=utf-8",
        ".mjs": "application/javascript; charset=utf-8",
        ".css": "text/css; charset=utf-8",
        ".json": "application/json; charset=utf-8",
        ".bin": "application/octet-stream",
        ".svg": "image/svg+xml",
    }

    def end_headers(self):
        self.send_header("Cache-Control", "no-store, no-cache, must-revalidate")
        self.send_header("Pragma", "no-cache")
        super().end_headers()

    def do_GET(self):
        path_only = self.path.split("?", 1)[0]
        if path_only == "/api/ping":
            body = b"{\"ok\":true,\"os\":\"macos\"}"
            self.send_response(200)
            self.send_header("Content-Type", "application/json; charset=utf-8")
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body)
            return
        if path_only in ("/", "/flasher", "/flasher/"):
            self.path = "/flasher/index.html"
        super().do_GET()

    def log_message(self, format, *args):
        pass

class ReusableTCPServer(socketserver.ThreadingMixIn, socketserver.TCPServer):
    allow_reuse_address = True
    daemon_threads = True

with ReusableTCPServer(("127.0.0.1", port), FlasherHandler) as httpd:
    try:
        httpd.serve_forever()
    except KeyboardInterrupt:
        pass
' "$PORT"
elif command -v node >/dev/null 2>&1; then
    echo "Python 3 unavailable; starting Node fallback server..."
    exec node -e '
const http = require("http");
const fs = require("fs");
const path = require("path");
const { execFile } = require("child_process");
const root = path.resolve(process.cwd());
const mime = { ".html":"text/html; charset=utf-8", ".js":"application/javascript; charset=utf-8", ".css":"text/css; charset=utf-8", ".json":"application/json; charset=utf-8", ".bin":"application/octet-stream", ".svg":"image/svg+xml" };
const srv = http.createServer((req, res) => {
  res.setHeader("Cache-Control", "no-store");
  let p = decodeURIComponent((req.url || "/").split("?")[0]);
  if (p === "/api/ping") { res.writeHead(200, {"Content-Type":"application/json"}); return res.end("{\"ok\":true,\"os\":\"macos\"}"); }
  if (p === "/" || p === "/flasher" || p === "/flasher/") p = "/flasher/index.html";
  const fp = path.resolve(root, p.replace(/^\/+/, ""));
  if (!fp.startsWith(root + path.sep)) { res.writeHead(403); return res.end(); }
  fs.stat(fp, (err, st) => {
    if (err || !st.isFile()) { res.writeHead(404); return res.end("Not Found"); }
    res.writeHead(200, { "Content-Type": mime[path.extname(fp).toLowerCase()] || "application/octet-stream", "Content-Length": st.size, "Last-Modified": st.mtime.toUTCString() });
    if (req.method === "HEAD") return res.end();
    fs.createReadStream(fp).pipe(res);
  });
});
srv.listen(0, "127.0.0.1", () => {
  const url = `http://127.0.0.1:${srv.address().port}/flasher/index.html`;
  console.log("Cubicore RAK3112 Flasher:", url);
  execFile("open", ["-a", "Google Chrome", url], (e) => { if (e) execFile("open", [url]); });
});
'
else
    echo "ERROR: Neither Python 3 nor Node.js was found on this Mac."
    echo "Run: xcode-select --install   (or install Python 3 / Homebrew)"
    read -n 1 -s -r -p "Press any key to close..."
    exit 1
fi
