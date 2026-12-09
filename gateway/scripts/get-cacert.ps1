# Downloads the Mozilla CA bundle from curl.se into <repo>\third_party\cacert.pem (gitignored)
# and checks it against the published SHA-256. cg-cloud uses it to verify Firebase's certificate.
$ErrorActionPreference = 'Continue'
$repo = (Resolve-Path (Join-Path $PSScriptRoot '..\..')).Path
$dir = Join-Path $repo 'third_party'
New-Item -ItemType Directory -Path $dir -Force | Out-Null
$ca = Join-Path $dir 'cacert.pem'
& curl.exe -s -L --fail -o $ca https://curl.se/ca/cacert.pem
if ($LASTEXITCODE -ne 0) { Write-Warning 'Download failed.'; exit 1 }
$want = (((& curl.exe -s -L --fail https://curl.se/ca/cacert.pem.sha256) | Out-String).Trim() -split '\s+')[0].ToLowerInvariant()
$have = (Get-FileHash -LiteralPath $ca -Algorithm SHA256).Hash.ToLowerInvariant()
if ($have -ne $want) { Remove-Item -LiteralPath $ca -Force; Write-Warning 'SHA-256 mismatch: deleted.'; exit 1 }
Write-Host "cacert.pem OK (sha256 $have)"
