# Runs a shell script on the QNX VM over SSH and prints its output.
# Copying a script avoids PowerShell 5.1 mangling quotes in long ssh command lines.
#
#   .\gateway\scripts\vm-run.ps1 -Script 'pidin info; ifconfig'
#   .\gateway\scripts\vm-run.ps1 -File gateway\test\e2e.sh
#
# To leave a program running on the VM, detach all three standard streams, or ssh keeps
# the session open waiting for it:  nohup ./canalguardd > /tmp/gw.log 2>&1 < /dev/null &
param([string]$Script, [string]$File, [string[]]$Arguments = @())
# Native tools (VBoxManage, ssh) print progress on stderr; in Windows PowerShell 5.1
# 'Stop' would turn that into a fatal error, so failures are checked via exit codes.
$ErrorActionPreference = 'Continue'
$repo = (Resolve-Path (Join-Path $PSScriptRoot '..\..')).Path
$cfg  = Join-Path $repo 'vm\ssh_config'
if (-not (Test-Path -LiteralPath $cfg)) { & (Join-Path $PSScriptRoot 'vm-ssh-config.ps1') | Out-Null }

if ($File) { $Script = [System.IO.File]::ReadAllText((Resolve-Path -LiteralPath $File).Path) }
if (-not $Script) { throw 'Pass -Script or -File.' }

$tmp = Join-Path $env:TEMP ('cg-vm-' + [guid]::NewGuid().ToString('N') + '.sh')
[System.IO.File]::WriteAllText($tmp, ($Script -replace "`r`n", "`n") + "`n")
try {
    & scp -q -F $cfg $tmp 'canalguard-vm:/tmp/cg-run.sh'
    if ($LASTEXITCODE -ne 0) { throw "scp failed ($LASTEXITCODE)" }
    & ssh -F $cfg canalguard-vm (@('sh', '/tmp/cg-run.sh') + $Arguments)
    $code = $LASTEXITCODE
} finally {
    Remove-Item -LiteralPath $tmp -ErrorAction SilentlyContinue
}
exit $code
