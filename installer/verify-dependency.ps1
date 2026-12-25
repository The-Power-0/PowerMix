# CI preflight only. Does not execute or install the driver.
$ErrorActionPreference = 'Stop'
$uri = 'https://github.com/vadimgrn/usbip-win2/releases/download/v.0.9.8.1/USBip-0.9.8.1-x64.exe'
$expected = '38cad6d4432b52d5bb9409d9ad03b72fdffc4ada4cd3a48fbeca1a2752a8518a'
$path = Join-Path $env:RUNNER_TEMP 'PowerMix-USBip-0.9.8.1-x64.exe'
try {
  Invoke-WebRequest -Uri $uri -OutFile $path -MaximumRedirection 5 -TimeoutSec 120
  if ((Get-Item -LiteralPath $path).Length -ne 26083632) { throw 'Unexpected USB/IP asset size' }
  if ((Get-FileHash -LiteralPath $path -Algorithm SHA256).Hash -ne $expected) { throw 'USB/IP hash mismatch' }
  $sig = Get-AuthenticodeSignature -LiteralPath $path
  if ($sig.Status -ne 'Valid') { throw "USB/IP signature is not valid: $($sig.Status)" }
  Write-Host "Pinned USB/IP installer Authenticode valid: $($sig.SignerCertificate.Subject)"
} finally {
  Remove-Item -LiteralPath $path -Force -ErrorAction SilentlyContinue
}
