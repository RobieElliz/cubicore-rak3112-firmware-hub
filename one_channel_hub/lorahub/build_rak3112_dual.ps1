# SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
# Copyright (c) 2026 Cubicore - Robie Elliz Tizon (@RobieElliz)
param(
    [ValidateSet("all", "main", "basic", "single_lte", "manifest")]
    [string]$Target = "all"
)

$ErrorActionPreference = "Stop"

$LorahubDir = Split-Path -Parent $MyInvocation.MyCommand.Path
$OutDir = [System.IO.Path]::GetFullPath((Join-Path $LorahubDir "..\..\builds"))
New-Item -ItemType Directory -Force -Path $OutDir | Out-Null

# Require ESP-IDF to be exported so idf.py is available (only when building)
if ($Target -ne "manifest" -and -not (Get-Command idf.py -ErrorAction SilentlyContinue)) {
    Write-Error "idf.py not found in PATH. Export your ESP-IDF environment first (see README Quick Start)."
    exit 1
}

function Build-Variant {
    param([string]$Name, [string]$DefaultsFile)

    Write-Host "=== Building $Name ($DefaultsFile) ===" -ForegroundColor Cyan
    $BuildDir = Join-Path $env:TEMP "lorahub_build_$Name"
    $SdkConfig = Join-Path $env:TEMP "lorahub_sdkconfig_$Name"

    Push-Location $LorahubDir
    try {
        if (Test-Path $SdkConfig) { Remove-Item -Force $SdkConfig }
        idf.py -B $BuildDir -DSDKCONFIG="$SdkConfig" -DSDKCONFIG_DEFAULTS="$DefaultsFile" build
        if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

        Copy-Item -Force (Join-Path $BuildDir "lorahub.bin") (Join-Path $OutDir "${Name}_lorahub.bin")
        Copy-Item -Force (Join-Path $BuildDir "bootloader\bootloader.bin") (Join-Path $OutDir "${Name}_bootloader.bin")
        Copy-Item -Force (Join-Path $BuildDir "partition_table\partition-table.bin") (Join-Path $OutDir "${Name}_partition-table.bin")
        Write-Host "=== Output binaries copied to $OutDir ===" -ForegroundColor Green
    }
    finally {
        Pop-Location
    }
}

function Write-FlashManifest {
    $specs = @(
        @{
            Key     = "main"
            Prefix  = "rak3112_main"
            Label   = "MAIN Hub (Channel 1)"
            FreqMhz = "916.600 MHz"
            Specs   = "SF10 | BW125 | LEDs GPIO 45/46 | BLE Prov | Sync Master"
            Uart    = "UART1 TX=GPIO43, RX=GPIO44 (Straight-through)"
        },
        @{
            Key     = "basic"
            Prefix  = "rak3112_basic"
            Label   = "BASIC Hub (Channel 2)"
            FreqMhz = "916.800 MHz"
            Specs   = "SF10 | BW125 | Headless | UART Sync Slave"
            Uart    = "UART1 TX=GPIO44, RX=GPIO43 (Straight-through)"
        },
        @{
            Key     = "single_lte"
            Prefix  = "rak3112_single_lte"
            Label   = "SINGLE Channel LTE Hub"
            FreqMhz = "916.600 MHz"
            Specs   = "SF10 | BW125 | LTE Primary A7670C | Wi-Fi Fallback | LEDs/BLE Prov"
            Uart    = "UART2 ESP TX=GPIO18, ESP RX=GPIO17 (A7670C @ 460800)"
        }
    )

    $targetsObj = [ordered]@{}
    foreach ($s in $specs) {
        $segs = @(
            @{ addr = "0x0"; name = "$($s.Prefix)_bootloader.bin"; role = "bootloader" },
            @{ addr = "0x8000"; name = "$($s.Prefix)_partition-table.bin"; role = "partition-table" },
            @{ addr = "0x10000"; name = "$($s.Prefix)_lorahub.bin"; role = "app" }
        )

        $filesOut = @()
        $latestTime = $null
        $complete = $true
        foreach ($seg in $segs) {
            $full = Join-Path $OutDir $seg.name
            if (Test-Path $full) {
                $fi = Get-Item $full
                if ($null -eq $latestTime -or $fi.LastWriteTimeUtc -gt $latestTime) {
                    $latestTime = $fi.LastWriteTimeUtc
                }
                $filesOut += [ordered]@{
                    address = $seg.addr
                    path    = $seg.name
                    role    = $seg.role
                    size    = [int64]$fi.Length
                }
            }
            else {
                $complete = $false
            }
        }

        if ($complete) {
            $targetsObj[$s.Key] = [ordered]@{
                label   = $s.Label
                freqMhz = $s.FreqMhz
                specs   = $s.Specs
                uart    = $s.Uart
                lns     = "au1.cloud.thethings.network:1700"
                sntp    = "ntp.pagasa.dost.gov.ph"
                builtAt = $latestTime.ToString("o")
                files   = $filesOut
            }
        }
    }

    $manifest = [ordered]@{
        board       = "Cubicore Devboard (RAK3112 / ESP32-S3)"
        chip        = "ESP32-S3"
        flashMode   = "dio"
        flashFreq   = "80m"
        flashSize   = "16MB"
        baudrate    = 460800
        generatedAt = (Get-Date).ToUniversalTime().ToString("o")
        targets     = $targetsObj
    }

    $manifestPath = Join-Path $OutDir "manifest.json"
    $json = $manifest | ConvertTo-Json -Depth 6
    [System.IO.File]::WriteAllText($manifestPath, $json, [System.Text.UTF8Encoding]::new($false))
    Write-Host "=== Wrote flash manifest to $manifestPath ===" -ForegroundColor Green
}

if ($Target -eq "all" -or $Target -eq "main") {
    Build-Variant -Name "rak3112_main" -DefaultsFile "sdkconfig.defaults.rak3112_main"
}
if ($Target -eq "all" -or $Target -eq "basic") {
    Build-Variant -Name "rak3112_basic" -DefaultsFile "sdkconfig.defaults.rak3112_basic"
}
if ($Target -eq "all" -or $Target -eq "single_lte") {
    Build-Variant -Name "rak3112_single_lte" -DefaultsFile "sdkconfig.defaults.rak3112_single_lte"
}
Write-FlashManifest
