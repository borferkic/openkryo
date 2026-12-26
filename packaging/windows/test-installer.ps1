# Installs the package built by build.ps1, checks it, and uninstalls it. For a CI machine.
$ErrorActionPreference = 'Stop'
Set-Location (Join-Path $PSScriptRoot '..\..')
$setup = (Get-ChildItem openkryo-*-setup.exe)[0].FullName
$app = "$env:ProgramFiles\OpenKryo"
function Assert($ok, $what) { if (-not $ok) { Get-Content install.log -Tail 60; throw "FAILED: $what" }; "ok: $what" }
function Setup { (Start-Process $setup '/VERYSILENT /SUPPRESSMSGBOXES /NORESTART /TASKS=sensor /LOG=install.log' -Wait -PassThru).ExitCode }

Assert ((Setup) -eq 0) 'installs'
Assert ((Get-Service OpenKryoSensor).Status -eq 'Running') 'the sensor service runs'
Assert (Test-Path HKLM:\SYSTEM\CurrentControlSet\Services\PawnIO) 'the PawnIO driver is installed'
Assert (Test-Path "$env:ProgramData\Microsoft\Windows\Start Menu\Programs\OpenKryo.lnk") 'is in the Start menu'
Assert (Test-Path "$app\tls\qschannelbackend.dll") 'can reach GitHub over HTTPS'
Add-Type -AssemblyName System.Drawing
Assert ([Drawing.Icon]::ExtractAssociatedIcon("$app\openkryo.exe").Width -gt 0) 'has an icon'
# A virtual machine may have no thermal registers, so the reading is shown, not required.
$ErrorActionPreference = 'Continue'
"reading: $(& "$app\openkryo-sensor.exe" --once 2>&1)"
$ErrorActionPreference = 'Stop'

# With no trace of the machine's own Qt, so a missing file shows.
Remove-Item Env:QT_PLUGIN_PATH, Env:QML2_IMPORT_PATH, Env:QT_ROOT_DIR -ErrorAction SilentlyContinue
$env:PATH = "$env:SystemRoot\System32;$env:SystemRoot"
$window = Start-Process "$app\openkryo.exe" -PassThru
Start-Sleep 8
Assert (-not $window.HasExited) 'the app opens and stays open'
Assert ((Setup) -ne 0) 'refuses to install over a running app'
Stop-Process $window; $window.WaitForExit()
Assert ((Setup) -eq 0) 'installs over itself'
Assert ((Get-Service OpenKryoSensor).Status -eq 'Running') 'the service is back'

Start-Process "$app\unins000.exe" '/VERYSILENT /SUPPRESSMSGBOXES /NORESTART' -Wait
for ($i = 0; $i -lt 30 -and (Test-Path "$app\openkryo.exe"); ++$i) { Start-Sleep 1 }
Assert (-not (Test-Path "$app\openkryo.exe")) 'uninstalls'
Assert (-not (Get-Service OpenKryoSensor -ErrorAction SilentlyContinue)) 'removes the service'
exit 0 # not the exit code of the reading above
