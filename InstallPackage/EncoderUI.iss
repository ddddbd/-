; EncoderUI 离线安装包脚本
; 运行方式：用 E:\Inno Setup\ISCC.exe 编译本脚本

#define MyAppName "编码器预览客户端"
#define MyAppVersion "1.0.0"
#define MyAppPublisher "EncoderUI"
#define MyAppExeName "EncoderUI.exe"
#define SourceDir "C:\Users\15723\Desktop\练习\编码器\x64\Release"
#define VcRedist "C:\Users\15723\Desktop\练习\编码器\InstallPackage\vc_redist.x64.exe"

[Setup]
AppId={{EncoderUI-1A2B3C4D-5E6F-7A8B-9C0D-1E2F3A4B5C6D}}
AppName={#MyAppName}
AppVersion={#MyAppVersion}
AppPublisher={#MyAppPublisher}
DefaultDirName={autopf}\EncoderUI
DefaultGroupName={#MyAppName}
OutputDir=C:\Users\15723\Desktop\练习\编码器\InstallPackage
OutputBaseFilename=EncoderUI-Setup
Compression=lzma2
SolidCompression=yes
ArchitecturesInstallIn64BitMode=x64
ArchitecturesAllowed=x64
WizardStyle=modern
PrivilegesRequired=admin
UninstallDisplayIcon={app}\{#MyAppExeName}

[Languages]
Name: "chinesesimplified"; MessagesFile: "compiler:Default.isl"

[Tasks]
Name: "desktopicon"; Description: "创建桌面快捷方式"; GroupDescription: "附加任务"; Flags: unchecked

[Files]
; 主程序及所有运行时依赖（包括 Qt、海康 SDK、OpenCV、VC++ Redist 安装包）
Source: "{#SourceDir}\*"; DestDir: "{app}"; Flags: ignoreversion recursesubdirs
Source: "{#VcRedist}"; DestDir: "{tmp}"; Flags: deleteafterinstall

[Icons]
Name: "{group}\{#MyAppName}"; Filename: "{app}\{#MyAppExeName}"
Name: "{group}\{cm:UninstallProgram,{#MyAppName}}"; Filename: "{uninstallexe}"
Name: "{autodesktop}\{#MyAppName}"; Filename: "{app}\{#MyAppExeName}"; Tasks: desktopicon

[Run]
; 静默安装 VS2019 x64 C++ 运行时（目标机无环境时必需）
Filename: "{tmp}\vc_redist.x64.exe"; Parameters: "/install /quiet /norestart"; StatusMsg: "正在安装 Visual C++ 运行库..."; Check: NeedsVCRedist
; 安装完成后可选运行程序
Filename: "{app}\{#MyAppExeName}"; Description: "立即运行 {#MyAppName}"; Flags: nowait postinstall skipifsilent

[Code]
// 判断是否已经安装过 VS2019/2015-2022 x64 C++ 运行时，避免重复安装
function NeedsVCRedist: Boolean;
var
  Version: Cardinal;
begin
  if RegQueryDWordValue(HKLM64, 'SOFTWARE\Microsoft\VisualStudio\14.0\VC\Runtimes\x64', 'Version', Version) then
  begin
    Result := False;
  end
  else if RegQueryDWordValue(HKLM, 'SOFTWARE\Microsoft\VisualStudio\14.0\VC\Runtimes\x64', 'Version', Version) then
  begin
    Result := False;
  end
  else
  begin
    Result := True;
  end;
end;

procedure InitializeWizard();
begin
  WizardForm.WelcomeLabel1.Caption := '欢迎使用 {#MyAppName}';
  WizardForm.WelcomeLabel2.Caption := '本程序将安装 {#MyAppName} 到您的电脑，并自动安装所需的 Visual C++ 运行库。';
end;
