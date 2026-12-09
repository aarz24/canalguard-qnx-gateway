# Writes <repo>\vm\ssh_config for the running QNX VM, so `ssh -F vm/ssh_config canalguard-vm`
# and scp work without touching your personal ~/.ssh/config. Exit code 1 if no address is known.
#
# The VM gets its address from VirtualBox's host-only DHCP server, so this script looks up
# the current (unexpired) DHCP lease each time. Pass -Ip to use a fixed address instead.
#
# QNX's sshd offers aes*-ctr ciphers. With Windows OpenSSH, letting the two sides pick a MAC
# freely failed with "Corrupted MAC on input", so the cipher and MAC are pinned here.
param([string]$Ip, [string]$VmName = 'canalguard', [switch]$Quiet)
# Native tools print to stderr; failures are checked via exit codes (see build-vm.ps1).
$ErrorActionPreference = 'Continue'
$repo = (Resolve-Path (Join-Path $PSScriptRoot '..\..')).Path
$vbm  = 'C:\Program Files\Oracle\VirtualBox\VBoxManage.exe'

if (-not $Ip) {
    $info = & $vbm showvminfo $VmName --machinereadable 2>$null
    $mac  = (($info | Where-Object { $_ -match '^macaddress1=' }) -replace '^macaddress1="(.*)"$', '$1')
    $mac  = ($mac -split '(..)' | Where-Object { $_ }) -join ':'
    $ifc  = (($info | Where-Object { $_ -match '^hostonlyadapter1=' }) -replace '^hostonlyadapter1="(.*)"$', '$1')
    $lease = (& $vbm dhcpserver findlease "--interface=$ifc" "--mac-address=$mac" 2>&1) -join "`n"
    $ipm   = [regex]::Match($lease, 'IP Address:\s+(\d+\.\d+\.\d+\.\d+)')
    $state = [regex]::Match($lease, 'State:\s+(\w+)').Groups[1].Value
    $exp   = [regex]::Match($lease, 'Expire:\s+\S+\s+\((\d+)\)')
    $now   = [DateTimeOffset]::UtcNow.ToUnixTimeSeconds()
    if (-not $ipm.Success -or $state -ne 'acked' -or ($exp.Success -and [int64]$exp.Groups[1].Value -le $now)) {
        if (-not $Quiet) { Write-Host "No current DHCP lease for $VmName ($mac). Is the VM running?" }
        exit 1
    }
    $Ip = $ipm.Groups[1].Value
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
if (-not $Quiet) { Write-Host "Wrote $out (canalguard-vm = $Ip)" }
exit 0
