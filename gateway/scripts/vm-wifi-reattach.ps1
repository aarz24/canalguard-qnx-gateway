# Re-attaches the running VM's NIC 2 to the WiFi adapter and renews its DHCP address.
# Needed after the PC's WiFi adapter restarts (sleep/resume, band change, driver reset):
# VirtualBox keeps NIC 2 "bridged" but traffic stops until the bridge is attached again.
#
#   .\gateway\scripts\vm-wifi-reattach.ps1
param([string]$Adapter = 'Intel(R) Wireless-AC 9560 160MHz', [string]$VmName = 'canalguard')
# Native tools print to stderr; failures are checked via exit codes (see build-vm.ps1).
$ErrorActionPreference = 'Continue'
$vbm = 'C:\Program Files\Oracle\VirtualBox\VBoxManage.exe'

& $vbm controlvm $VmName nic2 null 2>&1 | Out-Null
Start-Sleep -Seconds 2
& $vbm controlvm $VmName nic2 bridged $Adapter
if ($LASTEXITCODE -ne 0) { Write-Warning 'Could not bridge NIC 2. Is the VM running and the adapter name right?'; exit 1 }
Start-Sleep -Seconds 3

$guest = @'
dhcpcd -n vtnet1 >/dev/null 2>&1 || dhcpcd -b vtnet1 >/dev/null 2>&1
i=0
while [ $i -lt 20 ]; do
  ifconfig vtnet1 | grep -q 'inet 192\.168\.' && break
  sleep 1; i=$((i+1))
done
ifconfig vtnet1 | grep 'inet '
'@
& (Join-Path $PSScriptRoot 'vm-run.ps1') -Script $guest
