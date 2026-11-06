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
  #define MaVersion   "0.0.1"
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
OutputBaseFilename=fracas-{#MaVersion}-windows-x64-installeur
Compression=lzma2/max
SolidCompression=yes
WizardStyle=modern
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
LicenseFile=..\LICENSE
UninstallDisplayName={#MonNom} {#MaVersion}

[Languages]
Name: "fr"; MessagesFile: "compiler:Languages\French.isl"
Name: "en"; MessagesFile: "compiler:Default.isl"

[Messages]
fr.WelcomeLabel2=Ceci va installer [name/ver], un plugin d'effets visuels réactifs au son pour OBS Studio.%n%nFerme OBS avant de continuer : le plugin ne peut pas être remplacé pendant qu'il tourne.%n%nAttention aux flashs : certains effets clignotent et bougent vite. Si tu diffuses à un public, pense aux personnes sujettes à l'épilepsie photosensible.
en.WelcomeLabel2=This will install [name/ver], an audio-reactive visual effects plugin for OBS Studio.%n%nClose OBS before continuing: the plugin cannot be replaced while it is running.%n%nFlash warning: some effects flash and move fast. If you stream to an audience, keep people with photosensitive epilepsy in mind.

[Files]
Source: "{#Rundir}\fracas-obs.dll";        DestDir: "{app}\bin\64bit"; Flags: ignoreversion
Source: "{#Rundir}\fracas-obs\effets\*";   DestDir: "{app}\data\effets"; Flags: ignoreversion recursesubdirs
Source: "{#Rundir}\fracas-obs\locale\*";   DestDir: "{app}\data\locale"; Flags: ignoreversion recursesubdirs
Source: "..\README.md";                    DestDir: "{app}"; Flags: ignoreversion
Source: "..\README.fr.md";                 DestDir: "{app}"; Flags: ignoreversion
Source: "..\LICENSE";                      DestDir: "{app}"; Flags: ignoreversion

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
    if ActiveLanguage() = 'fr' then
      MsgBox('OBS Studio est en cours d''exécution.' + #13#10 + #13#10 +
             'Ferme-le puis relance cette installation : le plugin ne peut pas être ' +
             'installé pendant qu''OBS tourne.', mbError, MB_OK)
    else
      MsgBox('OBS Studio is running.' + #13#10 + #13#10 +
             'Close it and run this installer again: the plugin cannot be installed ' +
             'while OBS is running.', mbError, MB_OK);
    Result := False;
  end;
end;
