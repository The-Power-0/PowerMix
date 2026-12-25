#Requires -Version 7.0
[CmdletBinding()]
param([Parameter(Mandatory)][string[]]$Paths, [string]$PublicCertificate)
$ErrorActionPreference = 'Stop'
if ($env:RUNNER_ENVIRONMENT -ne 'github-hosted' -or $env:GITHUB_ACTIONS -ne 'true' -or $env:GITHUB_REPOSITORY -ne 'The-Power-0/PowerMix' -or $env:GITHUB_EVENT_NAME -notin @('workflow_dispatch','push') -or $env:GITHUB_REF -ne 'refs/heads/development/mixamp-release') { throw 'Signing is restricted to the trusted PowerMix release workflow.' }
if (-not $env:THE_POWER_WINDOWS_SIGNING_PFX_BASE64 -or -not $env:THE_POWER_WINDOWS_SIGNING_PFX_PASSWORD -or $env:THE_POWER_WINDOWS_SIGNING_CERT_SHA256 -notmatch '^[0-9a-fA-F]{64}$') { throw 'Missing Windows signing secrets; provision the publisher certificate first.' }
$signTool = Get-ChildItem -Path (Join-Path ([Environment]::GetEnvironmentVariable('ProgramFiles(x86)')) 'Windows Kits\10\bin\*\x64\signtool.exe') -ErrorAction Stop | Sort-Object { [version]$_.Directory.Parent.Name } -Descending | Select-Object -First 1
if (-not $signTool) { throw 'Windows SDK SignTool not found.' }
$pfx = Join-Path $env:RUNNER_TEMP ("powermix-" + [guid]::NewGuid() + ".pfx")
$cert = $null
$rootAdded = $false
try {
    [IO.File]::WriteAllBytes($pfx,[Convert]::FromBase64String($env:THE_POWER_WINDOWS_SIGNING_PFX_BASE64))
    $password = ConvertTo-SecureString $env:THE_POWER_WINDOWS_SIGNING_PFX_PASSWORD -AsPlainText -Force
    $data = Get-PfxData -FilePath $pfx -Password $password
    $leaf = @($data.EndEntityCertificates)
    if ($leaf.Count -ne 1) { throw 'Expected exactly one signing certificate.' }
    $fingerprint = [Convert]::ToHexString([Security.Cryptography.SHA256]::HashData($leaf[0].RawData))
    if ($fingerprint -ne $env:THE_POWER_WINDOWS_SIGNING_CERT_SHA256 -or $leaf[0].Subject -ne 'CN=The-Power-0' -or $leaf[0].Issuer -ne $leaf[0].Subject) { throw 'Unexpected publisher certificate.' }
    if (Test-Path "Cert:\CurrentUser\My\$($leaf[0].Thumbprint)") { throw 'Unexpected pre-existing signing key on runner.' }
    $cert = @(Import-PfxCertificate -FilePath $pfx -Password $password -CertStoreLocation 'Cert:\CurrentUser\My') | Where-Object Thumbprint -eq $leaf[0].Thumbprint
    if (-not $cert -or -not $cert.HasPrivateKey) { throw 'Private signing key unavailable.' }
    $eku = @($cert.EnhancedKeyUsageList | ForEach-Object { $_.ObjectId })
    if ('1.3.6.1.5.5.7.3.3' -notin $eku -or $cert.NotAfter -le (Get-Date) -or $cert.NotBefore -gt (Get-Date)) { throw 'Invalid code signing usage or validity period.' }
    Write-Host 'Publisher key imported and fingerprint verified. Establishing ephemeral runner-only verification trust.'
    $root = [Security.Cryptography.X509Certificates.X509Store]::new('Root','LocalMachine')
    $root.Open('ReadWrite')
    try {
        if (-not (Test-Path "Cert:\LocalMachine\Root\$($cert.Thumbprint)")) {
            $root.Add([Security.Cryptography.X509Certificates.X509Certificate2]::new($cert.RawData))
            $rootAdded = $true
        }
    } finally { $root.Close() }
    Remove-Item Env:\THE_POWER_WINDOWS_SIGNING_PFX_BASE64,Env:\THE_POWER_WINDOWS_SIGNING_PFX_PASSWORD,Env:\THE_POWER_WINDOWS_SIGNING_CERT_SHA256 -ErrorAction SilentlyContinue
    Remove-Item -LiteralPath $pfx -Force
    foreach ($path in $Paths) {
        $target = (Resolve-Path -LiteralPath $path).Path
        Write-Host "Signing $target"
        & $signTool.FullName sign /s My /sha1 $cert.Thumbprint /fd SHA256 /tr http://timestamp.digicert.com /td SHA256 $target
        if ($LASTEXITCODE -ne 0) { throw "Signing or timestamping failed: $target" }
        Write-Host 'Verifying timestamped Authenticode signature'
        & $signTool.FullName verify /pa /v $target
        if ($LASTEXITCODE -ne 0) { throw "Signature verification failed: $target" }
        $signature = Get-AuthenticodeSignature -LiteralPath $target
        if ($signature.Status -ne 'Valid' -or $signature.SignerCertificate.Thumbprint -ne $cert.Thumbprint) { throw "Unexpected Authenticode signer: $target" }
    }
    if ($PublicCertificate) { Export-Certificate -Cert $cert -FilePath $PublicCertificate | Out-Null }
} finally {
    Remove-Item -LiteralPath $pfx -Force -ErrorAction SilentlyContinue
    if ($cert) {
        if ($rootAdded) { Remove-Item "Cert:\LocalMachine\Root\$($cert.Thumbprint)" -Force -ErrorAction SilentlyContinue }
        Remove-Item "Cert:\CurrentUser\My\$($cert.Thumbprint)" -DeleteKey -Force -ErrorAction SilentlyContinue
    }
    Remove-Item Env:\THE_POWER_WINDOWS_SIGNING_PFX_BASE64,Env:\THE_POWER_WINDOWS_SIGNING_PFX_PASSWORD,Env:\THE_POWER_WINDOWS_SIGNING_CERT_SHA256 -ErrorAction SilentlyContinue
}
