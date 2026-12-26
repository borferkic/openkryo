# Builds OpenKryo and its Windows installer: openkryo-<version>-windows-x64-setup.exe in the
# repository's root. Needs Qt 6 and MinGW on the PATH, and Inno Setup 6.
$ErrorActionPreference = 'Stop'
Set-Location (Join-Path $PSScriptRoot '..\..')
function Check { if ($LASTEXITCODE) { throw "exit code $LASTEXITCODE" } }

$version = [regex]::Match((Get-Content CMakeLists.txt -Raw), 'project\(openkryo VERSION ([0-9.]+)').Groups[1].Value
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release; Check
cmake --build build --target openkryo openkryo-sensor; Check

if (Test-Path dist) { Remove-Item dist -Recurse }
New-Item -ItemType Directory dist\openkryo, dist\sensor, dist\modules | Out-Null
Copy-Item build\openkryo.exe, LICENSE dist\openkryo
windeployqt --qmldir src --no-translations dist\openkryo\openkryo.exe; Check
Copy-Item build\openkryo-sensor.exe dist\sensor

# PawnIO's signed module for Intel processors (LGPL 2.1, https://github.com/namazso/PawnIO.Modules).
$zip = 'dist\modules.zip'
Invoke-WebRequest 'https://github.com/namazso/PawnIO.Modules/releases/download/0.2.11/release_0_2_11.zip' -OutFile $zip
if ((Get-FileHash $zip).Hash -ne '43608cb89bc84247fef1368a139013f7d043e17db6d6c8dfc9b46bf0905a81f4') { throw 'PawnIO.Modules: unexpected file' }
Expand-Archive $zip dist\modules
Copy-Item (Get-ChildItem dist\modules -Recurse -Filter IntelMSR.bin)[0].FullName dist\sensor
Copy-Item packaging\windows\PawnIO-NOTICE.txt dist\sensor

$iscc = "${env:ProgramFiles(x86)}\Inno Setup 6\ISCC.exe"
if (-not (Test-Path $iscc)) { choco install innosetup -y --no-progress; Check }
& $iscc /Qp "/DAppVersion=$version" packaging\windows\openkryo.iss; Check
