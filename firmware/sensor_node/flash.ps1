# Builds and flashes the sensor node firmware with PlatformIO.
#
#   .\firmware\sensor_node\flash.ps1                  # normal firmware (env esp32dev)
#   .\firmware\sensor_node\flash.ps1 -SlowCloudDemo   # "before" demo build (env esp32dev_slowcloud)
#   .\firmware\sensor_node\flash.ps1 -Port COM5
#
# The demo build behaves like v1 (no gateway) with every Firebase upload blocking 5 s first.
# Flash the normal firmware again after filming.
param([string]$Port = 'COM7', [switch]$SlowCloudDemo)
$ErrorActionPreference = 'Continue'
$pio = Join-Path $env:USERPROFILE '.platformio\penv\Scripts\pio.exe'
if (-not (Test-Path -LiteralPath $pio)) { $pio = 'pio' }
$envName = if ($SlowCloudDemo) { 'esp32dev_slowcloud' } else { 'esp32dev' }
Write-Host "Flashing $envName to $Port ..."
& $pio run -d $PSScriptRoot -e $envName -t upload --upload-port $Port
if ($LASTEXITCODE -ne 0) { Write-Warning "pio failed with exit code $LASTEXITCODE"; exit $LASTEXITCODE }
Write-Host "Done: $envName is running on $Port."
