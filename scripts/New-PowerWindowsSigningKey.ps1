#Requires -Version 5.1
[CmdletBinding()]
param([switch]$UploadToPowerMix)
$ErrorActionPreference = 'Stop'
$dir = Join-Path $env:LOCALAPPDATA 'The-Power-0\WindowsSigning'
$pfx = Join-Path $dir 'The-Power-0-Windows.pfx'
$cer = Join-Path $dir 'The-Power-0-Windows.cer'
if ($UploadToPowerMix) {
    if (-not (Get-Command gh -ErrorAction SilentlyContinue)) { throw 'Install GitHub CLI and run gh auth login first.' }
    gh auth status
    if ($LASTEXITCODE -ne 0) { throw 'Run gh auth login first.' }
}
New-Item -ItemType Directory -Path $dir -Force | Out-Null
if ((Test-Path $pfx) -xor (Test-Path $cer)) { throw 'Incomplete key backup. Restore the missing file; never silently replace a signing identity.' }
$password = Read-Host 'Strong PFX backup password (store in your password manager)' -AsSecureString
if ($password.Length -lt 16) { throw 'Use a password of at least 16 characters.' }
if (-not (Test-Path $pfx)) {
    $confirm = Read-Host 'Confirm PFX backup password' -AsSecureString
    $p1 = [Net.NetworkCredential]::new('', $password).Password
    $p2 = [Net.NetworkCredential]::new('', $confirm).Password
    try { if ($p1 -cne $p2) { throw 'Passwords do not match.' } }
    finally { $p1 = $null; $p2 = $null }
    $cert = New-SelfSignedCertificate -Type CodeSigningCert -Subject 'CN=The-Power-0' -FriendlyName 'The-Power-0 Windows Release Signing' -KeyAlgorithm RSA -KeyLength 3072 -HashAlgorithm SHA256 -KeyExportPolicy Exportable -CertStoreLocation 'Cert:\CurrentUser\My' -NotAfter (Get-Date).AddYears(5)
    Export-PfxCertificate -Cert $cert -FilePath $pfx -Password $password -NoClobber | Out-Null
    Export-Certificate -Cert $cert -FilePath $cer | Out-Null
    Write-Host 'Created a new encrypted Windows publisher key. Back it up before use.'
}
$data = Get-PfxData -FilePath $pfx -Password $password
$leaf = @($data.EndEntityCertificates)
$public = [System.Security.Cryptography.X509Certificates.X509Certificate2]::new($cer)
if ($leaf.Count -ne 1 -or $leaf[0].Thumbprint -ne $public.Thumbprint -or $public.Subject -ne 'CN=The-Power-0') { throw 'Existing certificate and PFX do not match the expected identity.' }
if ($public.NotAfter -le (Get-Date)) { throw 'Certificate expired; plan key rotation explicitly.' }
$fingerprint = (Get-FileHash -LiteralPath $cer -Algorithm SHA256).Hash
if ($UploadToPowerMix) {
    [Convert]::ToBase64String([IO.File]::ReadAllBytes($pfx)) | gh secret set THE_POWER_WINDOWS_SIGNING_PFX_BASE64 --repo The-Power-0/PowerMix
    if ($LASTEXITCODE -ne 0) { throw 'PFX secret upload failed.' }
    $plain = [Net.NetworkCredential]::new('', $password).Password
    try {
        $plain | gh secret set THE_POWER_WINDOWS_SIGNING_PFX_PASSWORD --repo The-Power-0/PowerMix
        if ($LASTEXITCODE -ne 0) { throw 'Password secret upload failed.' }
    } finally { $plain = $null }
    $fingerprint | gh secret set THE_POWER_WINDOWS_SIGNING_CERT_SHA256 --repo The-Power-0/PowerMix
    if ($LASTEXITCODE -ne 0) { throw 'Fingerprint secret upload failed.' }
    Write-Host 'PowerMix signing secrets configured.'
}
Write-Host "Public certificate: $cer"
Write-Host "Public SHA-256 fingerprint: $fingerprint"
Write-Host "Encrypted private backup: $pfx"
Write-Host 'Do not share the PFX or its password. No certificate trust settings were changed.'
