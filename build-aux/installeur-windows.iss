; Installeur Windows pour Fracas (plugin OBS)
; Écrit le 06/11/2026. Compiler avec :
;   & "$env:LOCALAPPDATA\Programs\Inno Setup 6\ISCC.exe" build-aux\installeur-windows.iss
;
; Installe dans %ProgramData%\obs-studio\plugins\fracas-obs\, l'emplacement moderne
; des plugins OBS : il ne dépend pas du dossier d'installation d'OBS, donc pas besoin
; de le détecter ni de gérer les installations portables.

#define MonNom        "Fracas"
; La version et le dossier peuvent venir de la ligne de commande (/DMaVersion=… /DRundir=…) : c'est ce que fait GitHub
#ifndef MaVersion
  #define MaVersion   "0.0.2"
#endif
#define MonAuteur     "FLRNCE"
#define MonSite       "https://flrnce.me/"
#define MonDossier    "fracas-obs"
; Dossier produit par : cmake --build build_x64 --config RelWithDebInfo
#ifndef Rundir
  #define Rundir      "..\build_x64\rundir\RelWithDebInfo"
#endif

[Setup]
AppId={{7B3C1E42-9A6D-4F18-B5E2-FRACASOBS001}
AppName={#MonNom}
AppVersion={#MaVersion}
AppVerName={#MonNom} {#MaVersion}
AppPublisher={#MonAuteur}
AppPublisherURL={#MonSite}
AppSupportURL={#MonSite}
DefaultDirName={commonappdata}\obs-studio\plugins\{#MonDossier}
; Pas de page de choix du dossier : un plugin OBS n'a qu'un emplacement valable
DisableDirPage=yes
DisableProgramGroupPage=yes
; Écriture dans ProgramData : droits administrateur demandés
PrivilegesRequired=admin
OutputDir=..\dist
OutputBaseFilename=fracas-obs-{#MaVersion}-windows-x64-installer
Compression=lzma2/max
SolidCompression=yes
; Thème sombre aux couleurs de Fracas (Inno Setup 6.6 ou plus). Images : installeur\
WizardStyle=modern dark
; Inno Setup saute l'accueil par défaut : on le veut, il porte l'avertissement sur les flashs
DisableWelcomePage=no
WizardImageFile=installeur\wizard-image.png
WizardSmallImageFile=installeur\wizard-small.png
SetupIconFile=installeur\fracas.ico
UninstallDisplayIcon={app}\fracas.ico
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
; Page de licence obligatoire : résumé en clair puis texte complet de la GPL
LicenseFile=installeur\license-installer.txt
UninstallDisplayName={#MonNom} {#MaVersion}

; Installeur entièrement en anglais (décision du 10/11/2026)
[Languages]
Name: "en"; MessagesFile: "compiler:Default.isl"

[Messages]
WelcomeLabel2=This will install [name/ver], an audio-reactive visual effects plugin for OBS Studio.%n%nClose OBS before continuing: the plugin cannot be replaced while it is running.%n%nFlash warning: some effects flash and move fast. If you stream to an audience, keep people with photosensitive epilepsy in mind.

[Files]
Source: "{#Rundir}\fracas-obs.dll";        DestDir: "{app}\bin\64bit"; Flags: ignoreversion
Source: "{#Rundir}\fracas-obs\effets\*";   DestDir: "{app}\data\effets"; Flags: ignoreversion recursesubdirs
Source: "{#Rundir}\fracas-obs\locale\*";   DestDir: "{app}\data\locale"; Flags: ignoreversion recursesubdirs
Source: "..\README.md";                    DestDir: "{app}"; Flags: ignoreversion
Source: "..\README.fr.md";                 DestDir: "{app}"; Flags: ignoreversion
Source: "..\LICENSE";                      DestDir: "{app}"; Flags: ignoreversion
Source: "installeur\fracas.ico";           DestDir: "{app}"; Flags: ignoreversion

; Le .pdb (symboles de débogage) n'est volontairement pas livré : 668 Ko inutiles
; à l'utilisateur. Le garder de côté pour analyser un éventuel rapport de plantage.

[Code]
// OBS verrouille la DLL du plugin tant qu'il tourne : on prévient plutôt que d'échouer
// au milieu de la copie avec un message Windows incompréhensible.
function ObsEnCours(): Boolean;
var
  Code: Integer;
begin
  Result := False;
  if Exec('cmd.exe', '/C tasklist /FI "IMAGENAME eq obs64.exe" | find /I "obs64.exe"',
          '', SW_HIDE, ewWaitUntilTerminated, Code) then
    Result := (Code = 0);
end;

function InitializeSetup(): Boolean;
begin
  Result := True;
  if ObsEnCours() then
  begin
    MsgBox('OBS Studio is running.' + #13#10 + #13#10 +
           'Close it and run this installer again: the plugin cannot be installed ' +
           'while OBS is running.', mbError, MB_OK);
    Result := False;
  end;
end;
