# Opens the live demo view in four windows:
#   1. "QNX gateway"   canalguardd running in the foreground on the QNX VM (decisions, latency reports)
#   2. "Sensor node"   the ESP32's serial log (readings, gateway replies, GATEWAY/FALLBACK mode)
#   3. "Cloud uploads" the log of cg-cloud, the separate low-priority process that uploads to Firebase
#   4. "QNX shell"     an SSH shell on the VM, for pidin and other commands on camera
#
#   .\gateway\scripts\demo.ps1               # sensor node on COM7
#   .\gateway\scripts\demo.ps1 -Port COM5
#
# Close a window (or press Ctrl+C in it) to stop that part. Stopping the gateway window is the
# fallback demo: the node switches to FALLBACK after 10 s, keeps driving the display itself and
# uploads to Firebase by itself. In the QNX shell:
#   slay cg-cloud                  kill the uploader (its loop restarts it after 2 s)
#   slay -s SIGUSR1 cg-cloud       toggle a simulated 10 s network stall before each upload
param([string]$Port = 'COM7')
$ErrorActionPreference = 'Continue'
$repo = (Resolve-Path (Join-Path $PSScriptRoot '..\..')).Path
$cfg = Join-Path $repo 'vm\ssh_config'
# Make sure the VM is up and vm\ssh_config points at it.
& (Join-Path $PSScriptRoot 'build-vm.ps1') -Start
if ($LASTEXITCODE -ne 0) { Write-Warning 'The VM did not come up; not opening the demo windows.'; exit 1 }
# Stop any background gateway so the foreground one can bind UDP 5005; (re)start the uploader loop.
& ssh -F $cfg canalguard-vm 'slay -f canalguardd 2>/dev/null; sh /data/canalguard/cloud-bg.sh start' 2>$null
$pio = Join-Path $env:USERPROFILE '.platformio\penv\Scripts\pio.exe'
$nodeDir = Join-Path $repo 'firmware\sensor_node'
$windows = @(
    @{ Title = 'QNX gateway (canalguardd on QNX 8.0)';
       Cmd = "& ssh -t -F '$cfg' canalguard-vm 'cd /data/canalguard && ./canalguardd'" },
    @{ Title = "Sensor node (ESP32 on $Port)";
       Cmd = "chcp 65001 > `$null; & '$pio' device monitor -d '$nodeDir' -p $Port" },
    @{ Title = 'Cloud uploads (cg-cloud on QNX, priority 10)';
       Cmd = "& ssh -t -F '$cfg' canalguard-vm 'tail -n 3 -f /tmp/cloud.log'" },
    @{ Title = 'QNX shell';
       Cmd = "Write-Host 'Try:  pidin -p canalguardd     (thread priorities: 50f alert, 40f rx)'; Write-Host '      slay -s SIGUSR1 cg-cloud  (simulated 10 s network stall, again to end it)'; & ssh -t -F '$cfg' canalguard-vm" }
)
foreach ($w in $windows) {
    $cmd = "`$Host.UI.RawUI.WindowTitle = '$($w.Title)'; Set-Location '$repo'; $($w.Cmd)"
    Start-Process -FilePath 'powershell.exe' -ArgumentList @('-NoExit', '-NoProfile', '-Command', $cmd)
    Start-Sleep -Milliseconds 800
}
Write-Host 'Demo windows opened.'
