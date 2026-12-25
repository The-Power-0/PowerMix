param([string]$OutDir = "driver-dist", [string]$SourceDir = "")
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$pin = 'bc620750290b6bd463a8168ade5e54255ab9cac7'
function Exec([scriptblock]$Command) { & $Command; if ($LASTEXITCODE -ne 0) { throw "Command failed ($LASTEXITCODE): $Command" } }
if (!$SourceDir) {
    $SourceDir = Join-Path $env:TEMP ("PowerMix-SysVAD-" + [guid]::NewGuid())
    Exec { git init $SourceDir }
    Exec { git -C $SourceDir remote add origin https://github.com/microsoft/Windows-driver-samples.git }
    Exec { git -C $SourceDir fetch --depth 1 origin $pin }
    Exec { git -C $SourceDir checkout --detach FETCH_HEAD }
}
if ((git -C $SourceDir rev-parse HEAD) -ne $pin) { throw "Unexpected upstream revision" }
if (git -C $SourceDir status --porcelain) { throw "Source checkout must be clean" }
Exec { git -C $SourceDir submodule update --init --depth 1 }
Exec { python "$PSScriptRoot/prepare.py" $SourceDir }
$sln = Join-Path $SourceDir 'audio/sysvad/sysvad.sln'
$vswhere = "${env:ProgramFiles(x86)}/Microsoft Visual Studio/Installer/vswhere.exe"
$msbuild = & $vswhere -latest -requires Microsoft.Component.MSBuild -find 'MSBuild\**\Bin\MSBuild.exe' | Select-Object -First 1
if (!$msbuild) { throw "Visual Studio MSBuild unavailable" }
# Do not sign or install anything on the build runner. Compile the driver and stamp the INF.
# Use the two projects directly, matching the sample's original dependency layout.
Push-Location (Split-Path $sln)
try {
    Exec { & $msbuild 'EndpointsCommon/EndpointsCommon.vcxproj' /p:Configuration=Release /p:Platform=x64 /p:SignMode=Off /p:WindowsTargetPlatformVersion=10.0.26100.0 /m }
    Exec { & $msbuild 'TabletAudioSample/TabletAudioSample.vcxproj' /p:Configuration=Release /p:Platform=x64 /p:SignMode=Off /p:WindowsTargetPlatformVersion=10.0.26100.0 /p:EnableInf2Cat=false /m }
} finally { Pop-Location }
$sys = Get-ChildItem "$SourceDir/audio/sysvad/TabletAudioSample" -Recurse -Filter PowerMixAudio.sys | Select-Object -First 1
if (!$sys) { throw "Driver binary missing" }
$dest = Join-Path $root $OutDir
New-Item -ItemType Directory -Path $dest -Force | Out-Null
Copy-Item $sys.FullName -Destination $dest
Copy-Item "$SourceDir/LICENSE" "$dest/Microsoft-SysVAD-LICENSE.txt"
Copy-Item "$PSScriptRoot/README.md" "$dest/README.md"
Copy-Item "$PSScriptRoot/PowerMixAudio.inx" "$dest/PowerMixAudio.inf"
"Kernel compiled. INF/catalog validation pending. Unsigned; DO NOT INSTALL." | Set-Content "$dest/BUILD-STATUS.txt"
$bin = "${env:ProgramFiles(x86)}/Windows Kits/10/bin/10.0.26100.0"
$stamp = Join-Path $bin 'x86/stampinf.exe'
Exec { & $stamp -d '12/25/2026' -a amd64 -v '0.3.0.0' -k '1.15' -x -f "$dest/PowerMixAudio.inf" }
# Avoid MSBuild's runner-specific InfVerif.dll load issue by invoking the
# WDK's own validation executable. No bypass of INF validation on success.
$toolsDir = "${env:ProgramFiles(x86)}/Windows Kits/10/Tools"
$verif = Get-ChildItem $toolsDir,$bin -ErrorAction SilentlyContinue -Recurse -Filter InfVerif.exe | Where-Object { $_.Directory.Name -in @('x86','x64') } | Sort-Object { if ($_.Directory.Name -eq 'x64') {0} else {1} } | Select-Object -First 1
if (!$verif) { throw "WDK InfVerif executable not installed (compiled .sys is development-only)" }
Exec { & $verif.FullName /w "$dest/PowerMixAudio.inf" }
$cat = Get-ChildItem $bin -Recurse -Filter Inf2Cat.exe | Where-Object { $_.Directory.Name -in @('x86','x64') } | Select-Object -First 1
if (!$cat) { throw "WDK Inf2Cat missing" }
Exec { & $cat.FullName "/driver:$dest" /os:10_NI_X64,10_GE_X64 /uselocaltime }
"Kernel compiled. INF verified, catalog generated. Unsigned; DO NOT INSTALL." | Set-Content "$dest/BUILD-STATUS.txt"
Get-FileHash "$dest/PowerMixAudio.sys","$dest/PowerMixAudio.inf","$dest/PowerMixAudio.cat" -Algorithm SHA256 | Format-List | Out-File "$dest/SHA256.txt"
