# Writes <repo>\vm\ssh_config for the running QNX VM, so `ssh -F vm/ssh_config canalguard-vm`
# and scp work without touching your personal ~/.ssh/config.
#
# The VM gets its address from VirtualBox's host-only DHCP server, so this script looks the
# address up from the DHCP lease each time. Pass -Ip to use a fixed address instead.
#
# QNX's sshd offers aes*-ctr ciphers. With Windows OpenSSH, letting the two sides pick a MAC
# freely failed with "Corrupted MAC on input", so the cipher and MAC are pinned here.
param([string]$Ip, [string]$VmName = 'canalguard')
# Native tools (VBoxManage, ssh) print progress on stderr; in Windows PowerShell 5.1
# 'Stop' would turn that into a fatal error, so failures are checked via exit codes.
$ErrorActionPreference = 'Continue'
$repo = (Resolve-Path (Join-Path $PSScriptRoot '..\..')).Path
$vbm  = 'C:\Program Files\Oracle\VirtualBox\VBoxManage.exe'

if (-not $Ip) {
    $info = & $vbm showvminfo $VmName --machinereadable
    $mac  = (($info | Where-Object { $_ -match '^macaddress1=' }) -replace '^macaddress1="(.*)"$', '$1')
    $mac  = ($mac -split '(..)' | Where-Object { $_ }) -join ':'
    $ifc  = (($info | Where-Object { $_ -match '^hostonlyadapter1=' }) -replace '^hostonlyadapter1="(.*)"$', '$1')
    $lease = & $vbm dhcpserver findlease "--interface=$ifc" "--mac-address=$mac" 2>&1
    $m = [regex]::Match(($lease -join "`n"), 'IP Address:\s+(\d+\.\d+\.\d+\.\d+)')
    if (-not $m.Success) { throw "No DHCP lease found for $VmName ($mac). Is the VM running?" }
    $Ip = $m.Groups[1].Value
}

$sshDir = (Join-Path $env:USERPROFILE '.ssh') -replace '\\', '/'
$cfg = @"
Host canalguard-vm
  HostName $Ip
  User root
  IdentityFile $sshDir/canalguard_qnx_ed25519
  IdentitiesOnly yes
  UserKnownHostsFile $sshDir/known_hosts_canalguard
  StrictHostKeyChecking accept-new
  Ciphers aes128-ctr
  MACs hmac-sha2-256
  ConnectTimeout 8
  BatchMode yes
"@
$out = Join-Path $repo 'vm\ssh_config'
New-Item -ItemType Directory -Path (Split-Path $out) -Force | Out-Null
[System.IO.File]::WriteAllText($out, ($cfg -replace "`r`n", "`n") + "`n")
Write-Host "Wrote $out (canalguard-vm = $Ip)"
