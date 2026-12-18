# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 The DeadPixel contributors
#
# One command per test layer (see docs/testing.md). From the repo folder:
#
#   .\tools\test.ps1 guardrails              # 1. rule checks, seconds, no board
#   .\tools\test.ps1 unit                    # 2. host unit tests (needs gcc, see docs)
#   .\tools\test.ps1 device   -Port COM12    # 3. on-device unit tests, then re-flash DeadPixel
#   .\tools\test.ps1 blackbox -Port COM12    # 4. black-box API test over USB (~6 min)
#   .\tools\test.ps1 blackbox -Port COM12 -Quick
#   .\tools\test.ps1 blackbox -Ws 192.168.4.1   # ...or over the hotspot
#   .\tools\test.ps1 all      -Port COM12    # 1, 3 and 4 (and 2 if gcc is installed)
#
# Uses PlatformIO's own Python and pio, so nothing needs to be on PATH.

param(
  [Parameter(Position = 0, Mandatory = $true)]
  [ValidateSet("guardrails", "unit", "device", "blackbox", "all")]
  [string]$Layer,
  [string]$Port = "COM12",
  [string]$Ws = "",
  [switch]$Quick
)

$ErrorActionPreference = "Stop"
$repo = Split-Path -Parent $PSScriptRoot
$penv = Join-Path $env:USERPROFILE ".platformio\penv\Scripts"
$py = Join-Path $penv "python.exe"
$pio = Join-Path $penv "pio.exe"
if (-not (Test-Path $py)) { $py = "python" }
if (-not (Test-Path $pio)) { $pio = "pio" }
Set-Location $repo

$failed = @()

function Invoke-Guardrails {
  & $py tools/guardrails.py
  if ($LASTEXITCODE -ne 0) { $script:failed += "guardrails" }
}

function Invoke-Unit {
  if (-not (Get-Command g++ -ErrorAction SilentlyContinue)) {
    Write-Host "SKIP unit tests: no host C++ compiler (g++) on PATH. CI runs them on every push;" -ForegroundColor Yellow
    Write-Host "     to run them here too, see docs/testing.md 'Host unit tests on Windows'." -ForegroundColor Yellow
    return
  }
  & $pio test -e native
  if ($LASTEXITCODE -ne 0) { $script:failed += "unit" }
}

function Invoke-Device {
  # Builds a small test app, flashes it, reads Unity's results over serial.
  & $pio test -e devicetest --upload-port $Port --test-port $Port
  if ($LASTEXITCODE -ne 0) { $script:failed += "device" }
  # The test app replaced DeadPixel: put the real firmware back. (LittleFS
  # and saved settings were never touched.)
  Write-Host "`nRe-flashing DeadPixel firmware..." -ForegroundColor Cyan
  & $pio run -e headless -t upload --upload-port $Port
  if ($LASTEXITCODE -ne 0) { $script:failed += "re-flash" }
}

function Invoke-Blackbox {
  $a = @("tools/blackbox.py")
  if ($Ws) { $a += @("--ws", $Ws) } else { $a += @("--serial", $Port) }
  if ($Quick) { $a += "--quick" }
  $a += @("--report", "blackbox-report.md")
  & $py @a
  if ($LASTEXITCODE -ne 0) { $script:failed += "blackbox" }
}

switch ($Layer) {
  "guardrails" { Invoke-Guardrails }
  "unit" { Invoke-Unit }
  "device" { Invoke-Device }
  "blackbox" { Invoke-Blackbox }
  "all" {
    Invoke-Guardrails
    Invoke-Unit
    Invoke-Device
    Write-Host "Waiting 8 s for the board to boot..."; Start-Sleep -Seconds 8
    Invoke-Blackbox
  }
}

if ($failed.Count) {
  Write-Host "`nFAILED: $($failed -join ', ')" -ForegroundColor Red
  exit 1
}
Write-Host "`nALL PASSED" -ForegroundColor Green
