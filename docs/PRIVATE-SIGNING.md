# The-Power-0 Windows publisher identity

The reusable **The-Power-0** self-signed Authenticode certificate is for private testing of our Windows applications, not public Windows publisher verification or kernel driver signing. It is separate from Android/APK keys. A certificate does not automatically grant SmartScreen reputation or Windows trust. Never import an unverified certificate or disable SmartScreen, Secure Boot or driver signature enforcement. The published 0.5.0 alpha remains unsigned.

## One-time provisioning

On a trusted Windows PC, check out development/mixamp-release and review scripts/New-PowerWindowsSigningKey.ps1. Run it in PowerShell:

```powershell
.\scripts\New-PowerWindowsSigningKey.ps1
```

The script creates a five-year RSA-3072/SHA-256 code signing certificate with subject CN=The-Power-0. It asks for a strong unique PFX password and stores the encrypted private PFX and public CER under %LOCALAPPDATA%\The-Power-0\WindowsSigning, outside the repo. Back up both and the password separately. Re-running reuses the key; never commit or share the PFX or its password. Save the public SHA-256 fingerprint separately. No trust is installed.

To opt into PowerMix GitHub Actions signing, install/authenticate GitHub CLI first and rerun:

```powershell
.\scripts\New-PowerWindowsSigningKey.ps1 -UploadToPowerMix
```

This uploads the encrypted master key, password and fingerprint as GitHub Actions repository secrets via stdin. **Only enable this for trusted repositories and workflows:** any maintainer able to change a secret-bearing workflow may be able to extract the key. For future apps, favor a centrally controlled signing environment or offline signing over copying this shared key into multiple repositories. Rotate on compromise. Changing signing certificates requires a new trust decision.

## Test build

On this branch only, manually dispatch Windows build with sign_private=true, or rerun the failed signed release CI after provisioning. Normal CI is unsigned and never needs signing secrets. The manual path signs the CLI, native GUI and final installer, timestamps and verifies signatures using the public certificate in the temporary hosted runner trust store. For 0.5.5 the signed-only publication job checks all CI dependencies, final installer hash and certificate fingerprint before creating an immutable v0.5.5-alpha prerelease; ordinary CI cannot publish. The upstream companion and USB/IP vendor package retain their own signing status; the vendor package is never re-signed. Inno Setup uninstaller signing is not part of this initial implementation.

The public CER is included with the signed installer artifact; it is not automatically trusted on any end-user PC. For internal tests, independently verify its fingerprint and explicitly trust only your own verified certificate on the test PC according to Windows certificate trust policy. This is not a public-release trust solution. Public distribution should use an appropriate publicly trusted Authenticode signing service.

## Dependency

The custom WaveRT driver was retired. PowerMix uses Virtual Cables + the pinned upstream signed USB/IP driver + built-in Windows USB Audio. The installer keeps the existing detection/download/hash/Authenticode/repair logic. Private signing does not change that dependency's signature or any kernel trust policy.
