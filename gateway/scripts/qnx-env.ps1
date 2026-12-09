# Loads the QNX SDP 8.0 build environment into the current PowerShell session.
# PowerShell version of the qnxsdp-env.bat that ships with the SDP.
#
#   . .\gateway\scripts\qnx-env.ps1                    # SDP in D:\qnx800 or $env:QNX_BASE
#   . .\gateway\scripts\qnx-env.ps1 -QnxBase C:\qnx800
param([string]$QnxBase = $(if ($env:QNX_BASE) { $env:QNX_BASE } else { 'D:\qnx800' }))

if (-not (Test-Path -LiteralPath (Join-Path $QnxBase 'qnxsdp-env.bat'))) {
    throw "No QNX SDP found in '$QnxBase'. Pass -QnxBase <folder that contains qnxsdp-env.bat>."
}
$base = ((Resolve-Path -LiteralPath $QnxBase).Path.TrimEnd('\')) -replace '\\', '/'

$env:QNX_BASE                    = $base
$env:QNX_TARGET                  = "$base/target/qnx"
$env:QNX_HOST                    = "$base/host/win64/x86_64"
$env:QNX_CONFIGURATION_EXCLUSIVE = "$env:USERPROFILE/.qnx"
$env:QNX_CONFIGURATION           = $env:QNX_CONFIGURATION_EXCLUSIVE
$env:MAKEFLAGS                   = "-I$env:QNX_TARGET/usr/include"
$env:PYTHONDONTWRITEBYTECODE     = '1'
$env:TMPDIR                      = $env:TMP

$qnxPaths = @("$env:QNX_HOST/usr/bin", "$base/host/common/bin")
$rest = @($env:Path -split ';' | Where-Object { $_ -and ($qnxPaths -notcontains $_) })
$env:Path = (@($qnxPaths) + $rest) -join ';'

Write-Host "QNX SDP environment loaded from $base"
