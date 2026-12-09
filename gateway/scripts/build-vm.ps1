# Builds and runs the QNX 8.0 x86_64 VirtualBox VM with mkqnximage, in <repo>\vm (gitignored).
#
#   .\gateway\scripts\build-vm.ps1            # build the image (VM is created on first build)
#   .\gateway\scripts\build-vm.ps1 -Run       # build if needed, add the WiFi bridge, start headless
#   .\gateway\scripts\build-vm.ps1 -Stop      # power the VM off
#
# Network: NIC 1 is VirtualBox host-only (SSH from this PC, address from VirtualBox DHCP).
# NIC 2 is bridged to the WiFi adapter so the ESP32 on the same WiFi can reach the gateway.
#
# Needs: QNX SDP 8.0 (D:\qnx800 or $env:QNX_BASE), VirtualBox, and the SSH key
# %USERPROFILE%\.ssh\canalguard_qnx_ed25519 (root login without a password).
param(
    [switch]$Run,
    [switch]$Stop,
    [string]$BridgeAdapter,
    [string]$QnxBase = $(if ($env:QNX_BASE) { $env:QNX_BASE } else { 'D:\qnx800' })
)
# Native tools (VBoxManage, ssh) print progress on stderr; in Windows PowerShell 5.1
# 'Stop' would turn that into a fatal error, so failures are checked via exit codes.
$ErrorActionPreference = 'Continue'
$VmName = 'canalguard'
$repo = (Resolve-Path (Join-Path $PSScriptRoot '..\..')).Path
$vbm = 'C:\Program Files\Oracle\VirtualBox\VBoxManage.exe'
if (-not (Test-Path -LiteralPath $vbm)) { throw 'VirtualBox not found.' }

function Get-VmInfo { & $vbm showvminfo $VmName --machinereadable 2>$null }
function Get-VmState { $s = Get-VmInfo | Where-Object { $_ -match '^VMState=' }; if ($s) { $s -replace '^VMState="(.*)"$', '$1' } else { 'none' } }
function Stop-Vm {
    if ((Get-VmState) -eq 'running') {
        & $vbm controlvm $VmName poweroff | Out-Null
        for ($i = 0; $i -lt 30 -and (Get-VmState) -ne 'poweroff'; $i++) { Start-Sleep -Milliseconds 500 }
        Write-Host "VM $VmName powered off"
    }
}

if ($Stop) { Stop-Vm; return }

# 1. Build the image with mkqnximage.
. (Join-Path $PSScriptRoot 'qnx-env.ps1') -QnxBase $QnxBase
$vboxDir = Split-Path $vbm
if (($env:Path -split ';') -notcontains $vboxDir) { $env:Path = "$env:Path;$vboxDir" }
$pub = (Join-Path $env:USERPROFILE '.ssh\canalguard_qnx_ed25519.pub') -replace '\\', '/'
if (-not (Test-Path -LiteralPath $pub)) { throw "SSH public key not found: $pub" }

$vm = Join-Path $repo 'vm'
New-Item -ItemType Directory -Path $vm -Force | Out-Null
if ($Run) { Stop-Vm }
Push-Location $vm
try {
    $opts = @('--type=vbox', '--arch=x86_64', "--hostname=$VmName", '--cpu=2', '--ram=1G',
              "--ssh-ident=$pub", '--tz=WIB-7', '--noprompt', '--build')
    & cmd /c ("mkqnximage.bat " + ($opts -join ' '))
    if ($LASTEXITCODE -ne 0) { throw "mkqnximage failed with exit code $LASTEXITCODE" }
} finally {
    Pop-Location
}
if (-not $Run) { return }

# 2. Bridge NIC 2 to the WiFi adapter (only possible while the VM is off).
if (-not $BridgeAdapter) {
    $ifs = (& $vbm list bridgedifs) -join "`n"
    $blocks = $ifs -split "`n\s*`n"
    $wifi = $blocks | Where-Object { $_ -match 'Wireless:\s+Yes' -and $_ -match 'Status:\s+Up' } | Select-Object -First 1
    if (-not $wifi) { throw 'No connected WiFi adapter found. Pass -BridgeAdapter "<adapter name>".' }
    $BridgeAdapter = [regex]::Match($wifi, '(?m)^Name:\s+(.+?)\s*$').Groups[1].Value
}
$info = Get-VmInfo
$nic2 = ($info | Where-Object { $_ -match '^nic2=' }) -replace '^nic2="(.*)"$', '$1'
$br2 = ($info | Where-Object { $_ -match '^bridgeadapter2=' }) -replace '^bridgeadapter2="(.*)"$', '$1'
if ($nic2 -ne 'bridged' -or $br2 -ne $BridgeAdapter) {
    & $vbm modifyvm $VmName --nic2 bridged --nictype2 virtio "--bridgeadapter2=$BridgeAdapter" --cableconnected2 on
    if ($LASTEXITCODE -ne 0) { throw 'Could not configure NIC 2.' }
    Write-Host "NIC 2 bridged to: $BridgeAdapter"
}

# 3. Start headless.
& $vbm startvm $VmName --type headless
if ($LASTEXITCODE -ne 0) { throw 'VBoxManage startvm failed.' }
