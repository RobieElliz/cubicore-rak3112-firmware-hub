@echo off
REM SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
REM Copyright (c) 2026 Cubicore - Robie Elliz Tizon (@RobieElliz)
setlocal
pushd "%~dp0" >nul 2>&1
if errorlevel 1 (
    echo Failed to enter flasher directory: %~dp0
    pause
    exit /b 1
)

powershell -NoProfile -ExecutionPolicy Bypass -File "serve_win.ps1"
if errorlevel 1 (
    echo.
    echo Flasher exited with an error.
    pause
)

popd >nul 2>&1
endlocal
