# SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
# Copyright (c) 2026 Cubicore - Robie Elliz Tizon (@RobieElliz)
# Zero-dependency static HTTP server for Cubicore RAK3112 WebSerial Flasher (Windows)
param(
    [switch]$NoBrowser
)

$ErrorActionPreference = "Stop"

$FlasherDir = Split-Path -Parent $MyInvocation.MyCommand.Path
$WorkspaceRoot = [System.IO.Path]::GetFullPath((Join-Path $FlasherDir ".."))

function Find-FreePort {
    param([int]$Start = 8765, [int]$End = 8795)
    for ($p = $Start; $p -le $End; $p++) {
        $probe = $null
        try {
            $probe = [System.Net.Sockets.TcpListener]::new([System.Net.IPAddress]::Loopback, $p)
            $probe.Start()
            $probe.Stop()
            return $p
        }
        catch {
            if ($probe) { try { $probe.Stop() } catch {} }
        }
    }
    throw "No free localhost port found between $Start and $End."
}

function Get-MimeType {
    param([string]$Ext)
    switch ($Ext.ToLowerInvariant()) {
        ".html" { return "text/html; charset=utf-8" }
        ".js"   { return "application/javascript; charset=utf-8" }
        ".mjs"  { return "application/javascript; charset=utf-8" }
        ".css"  { return "text/css; charset=utf-8" }
        ".json" { return "application/json; charset=utf-8" }
        ".svg"  { return "image/svg+xml" }
        ".png"  { return "image/png" }
        ".bin"  { return "application/octet-stream" }
        ".txt"  { return "text/plain; charset=utf-8" }
        default { return "application/octet-stream" }
    }
}

function Open-FlasherBrowser {
    param([string]$Url)

    $edgeCandidates = @(
        "$env:ProgramFiles\Microsoft\Edge\Application\msedge.exe",
        "${env:ProgramFiles(x86)}\Microsoft\Edge\Application\msedge.exe",
        "$env:LocalAppData\Microsoft\Edge\Application\msedge.exe"
    )
    $chromeCandidates = @(
        "$env:ProgramFiles\Google\Chrome\Application\chrome.exe",
        "${env:ProgramFiles(x86)}\Google\Chrome\Application\chrome.exe",
        "$env:LocalAppData\Google\Chrome\Application\chrome.exe"
    )

    foreach ($exe in $chromeCandidates) {
        if ($exe -and (Test-Path $exe)) {
            Start-Process -FilePath $exe -ArgumentList "--app=$Url"
            return "Google Chrome (app window)"
        }
    }
    foreach ($exe in $edgeCandidates) {
        if ($exe -and (Test-Path $exe)) {
            Start-Process -FilePath $exe -ArgumentList "--app=$Url"
            return "Microsoft Edge (app window)"
        }
    }

    Start-Process $Url
    return "Default browser"
}

$Port = Find-FreePort
$Prefix = "http://127.0.0.1:$Port/"
$AppUrl = "${Prefix}flasher/index.html"

$Listener = [System.Net.HttpListener]::new()
$Listener.Prefixes.Add($Prefix)
$Listener.Start()

Write-Host ""
Write-Host "==========================================================" -ForegroundColor Cyan
Write-Host "  Cubicore RAK3112 2-Channel Hub Local Flasher (Windows)" -ForegroundColor Cyan
Write-Host "==========================================================" -ForegroundColor Cyan
Write-Host "  Workspace : $WorkspaceRoot"
Write-Host "  URL       : $AppUrl" -ForegroundColor Green
if (-not $NoBrowser) {
    $BrowserUsed = Open-FlasherBrowser -Url $AppUrl
    Write-Host "  Browser   : $BrowserUsed"
} else {
    Write-Host "  Browser   : Skipped (-NoBrowser)"
}
Write-Host "  Keep this window open while flashing. Press Ctrl+C to quit." -ForegroundColor Yellow
Write-Host ""

try {
    while ($Listener.IsListening) {
        $ctx = $null
        try {
            $ctx = $Listener.GetContext()
        }
        catch [System.Net.HttpListenerException] {
            break
        }
        catch [System.ObjectDisposedException] {
            break
        }

        try {
            $req = $ctx.Request
            $resp = $ctx.Response
            $resp.Headers["Cache-Control"] = "no-store, no-cache, must-revalidate"
            $resp.Headers["Pragma"] = "no-cache"

            $rawPath = $req.Url.AbsolutePath
            $decodedPath = [System.Uri]::UnescapeDataString($rawPath)

            if ($decodedPath -eq "/api/ping") {
                $bytes = [System.Text.Encoding]::UTF8.GetBytes('{"ok":true,"os":"windows"}')
                $resp.ContentType = "application/json; charset=utf-8"
                $resp.ContentLength64 = $bytes.Length
                $resp.OutputStream.Write($bytes, 0, $bytes.Length)
                $resp.Close()
                continue
            }

            if ($decodedPath -eq "/" -or $decodedPath -eq "/flasher" -or $decodedPath -eq "/flasher/") {
                $decodedPath = "/flasher/index.html"
            }

            $rel = $decodedPath.TrimStart('/').Replace('/', '\')
            $candidate = [System.IO.Path]::GetFullPath((Join-Path $WorkspaceRoot $rel))

            # Prevent directory traversal outside workspace root
            $rootPrefix = $WorkspaceRoot.TrimEnd('\') + '\'
            if (-not $candidate.StartsWith($rootPrefix, [System.StringComparison]::OrdinalIgnoreCase)) {
                $resp.StatusCode = 403
                $resp.Close()
                continue
            }

            if ((Test-Path $candidate -PathType Container)) {
                $candidate = Join-Path $candidate "index.html"
            }

            if (-not (Test-Path $candidate -PathType Leaf)) {
                $resp.StatusCode = 404
                $msg = [System.Text.Encoding]::UTF8.GetBytes("404 Not Found: $rawPath")
                $resp.ContentType = "text/plain; charset=utf-8"
                $resp.ContentLength64 = $msg.Length
                $resp.OutputStream.Write($msg, 0, $msg.Length)
                $resp.Close()
                continue
            }

            $ext = [System.IO.Path]::GetExtension($candidate)
            $resp.ContentType = Get-MimeType -Ext $ext
            $resp.StatusCode = 200

            $fi = [System.IO.FileInfo]::new($candidate)
            $resp.AddHeader("Last-Modified", $fi.LastWriteTimeUtc.ToString("R"))

            if ($req.HttpMethod -eq "HEAD") {
                $resp.ContentLength64 = $fi.Length
                $resp.Close()
                continue
            }

            $fileBytes = [System.IO.File]::ReadAllBytes($candidate)
            $resp.ContentLength64 = $fileBytes.Length
            $resp.OutputStream.Write($fileBytes, 0, $fileBytes.Length)
            $resp.Close()
        }
        catch {
            if ($ctx -and $ctx.Response) {
                try {
                    $ctx.Response.StatusCode = 500
                    $ctx.Response.Close()
                }
                catch {}
            }
        }
    }
}
finally {
    if ($Listener) {
        try { $Listener.Stop() } catch {}
        try { $Listener.Close() } catch {}
    }
}
