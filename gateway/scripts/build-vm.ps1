# Builds and runs the QNX 8.0 x86_64 VirtualBox VM with mkqnximage, in <repo>\vm (gitignored).
#
#   .\gateway\scripts\build-vm.ps1            # build the image (the VM is created on the first build)
#   .\gateway\scripts\build-vm.ps1 -Start     # boot the existing VM headless (builds it first if missing)
#   .\gateway\scripts\build-vm.ps1 -Run       # rebuild the image, then boot it (wipes /data on the VM)
#   .\gateway\scripts\build-vm.ps1 -Stop      # power the VM off
#
# -Start and -Run wait until the VM answers on SSH, then write vm\ssh_config.
# After -Run, deploy again (gateway\scripts\deploy.ps1): the image then starts canalguardd and
# the cg-cloud loop at every boot. The image has a single user, root, reachable only with the
# SSH key below.
#
# Network: NIC 1 is VirtualBox host-only (SSH from this PC, address from VirtualBox DHCP).
# NIC 2 is bridged to the WiFi adapter so the ESP32 on the same WiFi can reach the gateway.
#
# Needs: QNX SDP 8.0 (D:\qnx800 or $env:QNX_BASE), VirtualBox, and the SSH key
# %USERPROFILE%\.ssh\canalguard_qnx_ed25519 (root login without a password).
param(
    [switch]$Start,
    [switch]$Run,
    [switch]$Stop,
    [string]$BridgeAdapter,
    [int]$WaitSeconds = 120,
    [string]$QnxBase = $(if ($env:QNX_BASE) { $env:QNX_BASE } else { 'D:\qnx800' })
)
# Native tools (VBoxManage, ssh) print progress on stderr; in Windows PowerShell 5.1
# 'Stop' would turn that into a fatal error, so failures are checked via exit codes.
$ErrorActionPreference = 'Continue'
$VmName = 'canalguard'
$repo = (Resolve-Path (Join-Path $PSScriptRoot '..\..')).Path
$vmDir = Join-Path $repo 'vm'
$vbm = 'C:\Program Files\Oracle\VirtualBox\VBoxManage.exe'
if (-not (Test-Path -LiteralPath $vbm)) { throw 'VirtualBox not found.' }

function Get-VmInfo { & $vbm showvminfo $VmName --machinereadable 2>$null }

function Get-VmState {
    $s = Get-VmInfo | Where-Object { $_ -match '^VMState=' }
    if ($s) { $s -replace '^VMState="(.*)"$', '$1' } else { 'none' }
}

function Stop-Vm {
    if ((Get-VmState) -in @('running', 'paused')) {
        & $vbm controlvm $VmName poweroff 2>&1 | Out-Null
        for ($i = 0; $i -lt 30 -and (Get-VmState) -notin @('poweroff', 'aborted'); $i++) { Start-Sleep -Milliseconds 500 }
        Write-Host "VM $VmName powered off"
    }
    if ((Get-VmState) -eq 'saved') { & $vbm discardstate $VmName 2>&1 | Out-Null }
}

function Build-Image {
    . (Join-Path $PSScriptRoot 'qnx-env.ps1') -QnxBase $QnxBase
    $vboxDir = Split-Path $vbm
    if (($env:Path -split ';') -notcontains $vboxDir) { $env:Path = "$env:Path;$vboxDir" }
    $pub = (Join-Path $env:USERPROFILE '.ssh\canalguard_qnx_ed25519.pub') -replace '\\', '/'
    if (-not (Test-Path -LiteralPath $pub)) { throw "SSH public key not found: $pub" }
    New-Item -ItemType Directory -Path $vmDir -Force | Out-Null
    # Boot-time start of canalguardd and the cg-cloud loop (see gateway\vm\post_start.custom).
    $snipDir = Join-Path $vmDir 'local\snippets'
    New-Item -ItemType Directory -Path $snipDir -Force | Out-Null
    Copy-Item -LiteralPath (Join-Path $PSScriptRoot '..\vm\post_start.custom') -Destination (Join-Path $snipDir 'post_start.custom') -Force
    # Only root, logging in with the SSH key: no test users with default passwords. Root gets a
    # random password nobody knows, so the VM console can't be logged into either.
    $chars = [char[]]'abcdefghijkmnopqrstuvwxyzABCDEFGHJKLMNPQRSTUVWXYZ23456789'
    $rng = [System.Security.Cryptography.RandomNumberGenerator]::Create()
    $bytes = New-Object byte[] 24
    $rng.GetBytes($bytes)
    $rootPw = -join ($bytes | ForEach-Object { $chars[$_ % $chars.Length] })
    Push-Location $vmDir
    try {
        $opts = @('--type=vbox', '--arch=x86_64', "--hostname=$VmName", '--cpu=2', '--ram=1G',
                  "--ssh-ident=$pub", "--users=root/$rootPw", '--tz=WIB-7', '--noprompt', '--build')
        & cmd /c ("mkqnximage.bat " + ($opts -join ' '))
        if ($LASTEXITCODE -ne 0) { throw "mkqnximage failed with exit code $LASTEXITCODE" }
    } finally {
        Pop-Location
    }
}

# NIC 2 can only be changed while the VM is off.
function Set-Bridge {
    $adapter = $BridgeAdapter
    if (-not $adapter) {
        $blocks = ((& $vbm list bridgedifs) -join "`n") -split "`n\s*`n"
        $wifi = $blocks | Where-Object { $_ -match 'Wireless:\s+Yes' -and $_ -match 'Status:\s+Up' } | Select-Object -First 1
        if (-not $wifi) { Write-Warning 'No connected WiFi adapter found, NIC 2 left as it is. Pass -BridgeAdapter "<name>".'; return }
        $adapter = [regex]::Match($wifi, '(?m)^Name:\s+(.+?)\s*$').Groups[1].Value
    }
    $info = Get-VmInfo
    $nic2 = ($info | Where-Object { $_ -match '^nic2=' }) -replace '^nic2="(.*)"$', '$1'
    $br2 = ($info | Where-Object { $_ -match '^bridgeadapter2=' }) -replace '^bridgeadapter2="(.*)"$', '$1'
    if ($nic2 -ne 'bridged' -or $br2 -ne $adapter) {
        & $vbm modifyvm $VmName --nic2 bridged --nictype2 virtio "--bridgeadapter2=$adapter" --cableconnected2 on
        if ($LASTEXITCODE -ne 0) { throw 'Could not configure NIC 2.' }
        Write-Host "NIC 2 bridged to: $adapter"
    }
}

function Wait-Ssh([int]$Seconds) {
    $cfgScript = Join-Path $PSScriptRoot 'vm-ssh-config.ps1'
    $cfg = Join-Path $vmDir 'ssh_config'
    $deadline = (Get-Date).AddSeconds($Seconds)
    while ((Get-Date) -lt $deadline) {
        & $cfgScript -Quiet
        if ($LASTEXITCODE -eq 0) {
            & ssh -F $cfg canalguard-vm true 2>$null
            if ($LASTEXITCODE -eq 0) { & $cfgScript; return $true }
        }
        Start-Sleep -Seconds 3
    }
    $false
}

if ($Stop) { Stop-Vm; return }
if (-not $Start -and -not $Run) { Build-Image; return }

if ($Run) {
    Stop-Vm
    Build-Image   # mkqnximage keeps the SSH host keys in vm\local, so known_hosts stays valid
} elseif ((Get-VmState) -eq 'none' -or -not (Test-Path -LiteralPath (Join-Path $vmDir 'output\disk-vbox.vmdk'))) {
    Build-Image
}

if ((Get-VmState) -eq 'saved') {
    # A resumed VM comes back with a stale clock and an expired DHCP lease, so boot it fresh.
    & $vbm discardstate $VmName 2>&1 | Out-Null
    Write-Host 'Discarded the saved VM state (fresh boot instead of resume).'
}
if ((Get-VmState) -ne 'running') {
    Set-Bridge
    & $vbm startvm $VmName --type headless
    if ($LASTEXITCODE -ne 0) { throw 'VBoxManage startvm failed.' }
}
if (Wait-Ssh $WaitSeconds) {
    Write-Host 'VM is up.'
} else {
    Write-Warning "The VM did not answer on SSH within $WaitSeconds s."
    exit 1
}
