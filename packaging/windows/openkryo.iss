; OpenKryo's Windows installer (Inno Setup 6). build.ps1 fills dist\ and passes AppVersion.
;
; It installs the app, the service that reads the processor's temperature and, from its
; official release, the PawnIO driver that service needs. Only the installer asks for
; administrator rights: OpenKryo itself runs without them.

#define PawnIOUrl "https://github.com/namazso/PawnIO.Setup/releases/download/2.2.0/PawnIO_setup.exe"
#define PawnIOHash "1f519a22e47187f70a1379a48ca604981c4fcf694f4e65b734aaa74a9fba3032"

[Setup]
AppId={{6B0C7C0E-6E0B-4B57-9C39-0B6E1C5F2A41}
AppName=OpenKryo
AppVersion={#AppVersion}
AppPublisher=Boris SdK
AppPublisherURL=https://github.com/borferkic/openkryo
DefaultDirName={autopf}\OpenKryo
; The service runs with high rights, so its file must stay where only administrators can write.
DisableDirPage=yes
DisableProgramGroupPage=yes
PrivilegesRequired=admin
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
MinVersion=10.0
LicenseFile=..\..\LICENSE
SetupIconFile=openkryo.ico
UninstallDisplayIcon={app}\openkryo.exe
UninstallDisplayName=OpenKryo
WizardStyle=modern
Compression=lzma2
SolidCompression=yes
CloseApplications=no
OutputDir=..\..
OutputBaseFilename=openkryo-{#AppVersion}-windows-x64-setup

[Languages]
Name: "en"; MessagesFile: "compiler:Default.isl"
Name: "es"; MessagesFile: "compiler:Languages\Spanish.isl"
Name: "da"; MessagesFile: "compiler:Languages\Danish.isl"

[CustomMessages]
en.Running=OpenKryo is open. Quit it from its tray icon (the TEC turns off), then press OK to go on.
es.Running=OpenKryo está abierto. Ciérralo desde su icono de la bandeja (el TEC se apaga) y pulsa Aceptar para seguir.
da.Running=OpenKryo er åben. Afslut den fra ikonet i proceslinjen (TEC'en slukkes), og tryk OK for at fortsætte.
en.Sensor=Show the processor's temperature (installs the PawnIO driver, needs an Internet connection)
es.Sensor=Mostrar la temperatura del procesador (instala el controlador PawnIO, necesita conexión a Internet)
da.Sensor=Vis processorens temperatur (installerer PawnIO-driveren, kræver internetforbindelse)
en.DriverFailed=The PawnIO driver could not be installed. OpenKryo works, but shows the processor's load instead of its temperature. Run this installer again to retry.
es.DriverFailed=No se pudo instalar el controlador PawnIO. OpenKryo funciona, pero muestra la carga del procesador en vez de su temperatura. Vuelve a ejecutar este instalador para reintentarlo.
da.DriverFailed=PawnIO-driveren kunne ikke installeres. OpenKryo virker, men viser processorens belastning i stedet for temperaturen. Kør installationen igen for at prøve igen.
en.InstallingDriver=Installing the PawnIO driver…
es.InstallingDriver=Instalando el controlador PawnIO…
da.InstallingDriver=Installerer PawnIO-driveren…

[Tasks]
Name: "sensor"; Description: "{cm:Sensor}"
Name: "desktopicon"; Description: "{cm:CreateDesktopIcon}"; Flags: unchecked

[InstallDelete]
; Qt's files change between versions; leftovers of an older one could be loaded.
Type: filesandordirs; Name: "{app}\qml"
Type: files; Name: "{app}\*.dll"

[Files]
Source: "..\..\dist\openkryo\*"; DestDir: "{app}"; Flags: ignoreversion recursesubdirs
Source: "..\..\dist\sensor\*"; DestDir: "{app}"; Flags: ignoreversion

[Icons]
Name: "{autoprograms}\OpenKryo"; Filename: "{app}\openkryo.exe"
Name: "{autodesktop}\OpenKryo"; Filename: "{app}\openkryo.exe"; Tasks: desktopicon

[Registry]
; "Start with the system" is the app's own option; uninstalling takes it away.
Root: HKCU; Subkey: "Software\Microsoft\Windows\CurrentVersion\Run"; ValueType: none; ValueName: "OpenKryo"; Flags: uninsdeletevalue

[Run]
Filename: "{app}\openkryo.exe"; Description: "{cm:LaunchProgram,OpenKryo}"; Flags: nowait postinstall skipifsilent runasoriginaluser

[UninstallRun]
; PawnIO stays: other monitoring programs share it, and it has its own uninstaller.
Filename: "{app}\openkryo-sensor.exe"; Parameters: "--uninstall"; Flags: runhidden; RunOnceId: "sensor"

[Code]
function AppIsRunning: Boolean;
var
  Locator, Service, Found: Variant;
begin
  Result := False;
  try
    Locator := CreateOleObject('WbemScripting.SWbemLocator');
    Service := Locator.ConnectServer('.', 'root\CIMV2');
    Found := Service.ExecQuery('SELECT ProcessId FROM Win32_Process WHERE Name = ''openkryo.exe''');
    Result := Found.Count > 0;
  except
  end;
end;

function WaitForQuit: Boolean;
begin
  while AppIsRunning do
    if SuppressibleMsgBox(CustomMessage('Running'), mbInformation, MB_OKCANCEL, IDCANCEL) <> IDOK then
    begin
      Result := False;
      exit;
    end;
  Result := True;
end;

function InitializeSetup: Boolean;
begin
  Result := WaitForQuit;
end;

function InitializeUninstall: Boolean;
begin
  Result := WaitForQuit;
end;

// The service holds its own file open: an older one goes before the new files arrive.
function PrepareToInstall(var NeedsRestart: Boolean): String;
var
  Code: Integer;
begin
  Result := '';
  if FileExists(ExpandConstant('{app}\openkryo-sensor.exe')) then
    Exec(ExpandConstant('{app}\openkryo-sensor.exe'), '--uninstall', '', SW_HIDE, ewWaitUntilTerminated, Code);
end;

function InstallDriver: Boolean;
var
  Code: Integer;
begin
  Result := RegKeyExists(HKLM, 'SYSTEM\CurrentControlSet\Services\PawnIO');
  if Result then
    exit;
  try
    // Fails unless the file is exactly the one this installer was made with.
    DownloadTemporaryFile('{#PawnIOUrl}', 'PawnIO_setup.exe', '{#PawnIOHash}', nil);
    Exec(ExpandConstant('{tmp}\PawnIO_setup.exe'), '-install -silent', '', SW_HIDE, ewWaitUntilTerminated, Code);
    Log(Format('PawnIO setup ended with %d', [Code]));
  except
    Log('PawnIO: ' + GetExceptionMessage);
  end;
  Result := RegKeyExists(HKLM, 'SYSTEM\CurrentControlSet\Services\PawnIO');
end;

procedure CurStepChanged(CurStep: TSetupStep);
var
  Code: Integer;
begin
  if (CurStep <> ssPostInstall) or not WizardIsTaskSelected('sensor') then
    exit;
  WizardForm.StatusLabel.Caption := CustomMessage('InstallingDriver');
  if not InstallDriver then
    SuppressibleMsgBox(CustomMessage('DriverFailed'), mbError, MB_OK, IDOK);
  // Without the driver the service just waits for it.
  Exec(ExpandConstant('{app}\openkryo-sensor.exe'), '--install', '', SW_HIDE, ewWaitUntilTerminated, Code);
  Log(Format('Sensor service: %d', [Code]));
end;
