# Copies the QNX build output and the target-side test scripts to /data/canalguard on the VM.
#
#   .\gateway\scripts\deploy.ps1           # copy, then (re)start the background gateway and uploader
#   .\gateway\scripts\deploy.ps1 -NoStart  # copy only (the background gateway stays stopped)
#   .\gateway\scripts\deploy.ps1 -E2E      # copy, start, then run test/e2e.sh on the VM
param([switch]$E2E, [switch]$NoStart)
# Native tools (VBoxManage, ssh) print progress on stderr; in Windows PowerShell 5.1
# 'Stop' would turn that into a fatal error, so failures are checked via exit codes.
$ErrorActionPreference = 'Continue'
$repo = (Resolve-Path (Join-Path $PSScriptRoot '..\..')).Path
$cfg = Join-Path $repo 'vm\ssh_config'
if (-not (Test-Path -LiteralPath $cfg)) { & (Join-Path $PSScriptRoot 'vm-ssh-config.ps1') | Out-Null }

$out = Join-Path $repo 'gateway\build\qnx-x86_64'
$files = @(Get-ChildItem -LiteralPath $out -File | Where-Object { $_.Extension -eq '' } | ForEach-Object { $_.FullName })
$files += Get-ChildItem -LiteralPath (Join-Path $repo 'gateway\test') -Filter '*.sh' | ForEach-Object { $_.FullName }
# cg-cloud settings and CA bundle, if present locally (both gitignored)
foreach ($extra in (Join-Path $repo 'gateway\cloud.conf'), (Join-Path $repo 'third_party\cacert.pem')) {
    if (Test-Path -LiteralPath $extra) { $files += $extra }
}
if ($files.Count -eq 0) { throw "Nothing to deploy in $out. Run: make -C gateway qnx" }

# Running executables can't be overwritten: stop the background gateway and uploader first
# (the image starts them at boot).
& ssh -F $cfg canalguard-vm 'mkdir -p /data/canalguard; cd /data/canalguard; [ -f cloud-bg.sh ] && sh cloud-bg.sh stop; [ -f gw-bg.sh ] && sh gw-bg.sh stop; true'
& scp -q -F $cfg @files 'canalguard-vm:/data/canalguard/'
if ($LASTEXITCODE -ne 0) { throw "scp failed ($LASTEXITCODE)" }
& ssh -F $cfg canalguard-vm 'chmod +x /data/canalguard/*'
Write-Host ("Deployed: " + (($files | ForEach-Object { Split-Path $_ -Leaf }) -join ', '))
if (-not $NoStart) {
    & ssh -F $cfg canalguard-vm 'cd /data/canalguard; sh gw-bg.sh start; [ -f cloud.conf ] && sh cloud-bg.sh start; true'
}

if ($E2E) {
    & ssh -F $cfg canalguard-vm 'sh /data/canalguard/e2e.sh'
    exit $LASTEXITCODE
}
