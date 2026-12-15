; SPDX-License-Identifier: Apache-2.0
; Yiwei (一苇输入法) Windows 64-bit NSIS MUI2 Installer.
; Requires administrator privileges to register the system TSF input method
; (yiwei_tsf.dll) and grant AppContainer RX ACLs under Program Files.

Unicode True
ManifestDPIAware true
SetCompressor /SOLID lzma

!ifndef APP_VERSION
  !error "APP_VERSION is required (e.g. /DAPP_VERSION=0.2.0)"
!endif
!ifndef STAGE_DIR
  !error "STAGE_DIR is required"
!endif
!ifndef OUT_FILE
  !error "OUT_FILE is required"
!endif

!define APP_NAME "一苇输入法"
!define APP_ID "org.yiwei.ime"
!define APP_EXE "yiwei_tray.exe"
!define UNINST_EXE "Uninstall Yiwei.exe"
!define UNINST_KEY "SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\${APP_ID}"
!define LEGACY_UNINST_KEY "SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\Yiwei"

Name "${APP_NAME} ${APP_VERSION}"
OutFile "${OUT_FILE}"
VIProductVersion "${APP_VERSION}.0"
VIAddVersionKey /LANG=2052 "ProductName" "${APP_NAME}"
VIAddVersionKey /LANG=2052 "FileDescription" "一苇输入法安装程序"
VIAddVersionKey /LANG=2052 "FileVersion" "${APP_VERSION}.0"
VIAddVersionKey /LANG=2052 "ProductVersion" "${APP_VERSION}"
VIAddVersionKey /LANG=2052 "CompanyName" "Yiwei Contributors"
VIAddVersionKey /LANG=2052 "LegalCopyright" "Yiwei Contributors (Apache-2.0)"

InstallDir "$PROGRAMFILES64\Yiwei"
InstallDirRegKey HKLM "${UNINST_KEY}" "InstallLocation"
RequestExecutionLevel admin
BrandingText "${APP_NAME} ${APP_VERSION}"

ShowInstDetails show
ShowUninstDetails show

!include "MUI2.nsh"
!include "FileFunc.nsh"
!include "LogicLib.nsh"
!include "x64.nsh"

!define MUI_ABORTWARNING
!define MUI_ICON "..\..\shell\win\assets\yiwei_tray.ico"
!define MUI_UNICON "..\..\shell\win\assets\yiwei_tray.ico"
!define MUI_HEADERIMAGE
!define MUI_HEADERIMAGE_BITMAP "assets\installer-header.bmp"
!define MUI_HEADERIMAGE_UNBITMAP "assets\installer-header.bmp"
!define MUI_WELCOMEFINISHPAGE_BITMAP "assets\installer-sidebar.bmp"
!define MUI_UNWELCOMEFINISHPAGE_BITMAP "assets\installer-sidebar.bmp"

!define MUI_WELCOMEPAGE_TITLE "欢迎使用一苇输入法 ${APP_VERSION} 安装向导"
!define MUI_WELCOMEPAGE_TEXT "本向导将在您的计算机上安装一苇输入法（含离线中文拼音引擎与语音输入支持）。$\r$\n$\r$\n安装程序将自动注册 Windows TSF 系统输入法组件，并完整保留既有用户词库与个人设置。$\r$\n$\r$\n点击「下一步」继续安装。"

!define MUI_FINISHPAGE_TITLE "一苇输入法 ${APP_VERSION} 安装完成"
!define MUI_FINISHPAGE_TEXT "一苇输入法已成功安装并完成系统输入法注册。$\r$\n$\r$\n您随时可以按 Win+Space 切换至「一苇输入法」。"
!define MUI_FINISHPAGE_RUN
!define MUI_FINISHPAGE_RUN_TEXT "立即运行一苇"
!define MUI_FINISHPAGE_RUN_FUNCTION "LaunchYiweiAsUser"
!define MUI_CUSTOMFUNCTION_ABORT FailedOrCancelled

!insertmacro MUI_PAGE_WELCOME
!insertmacro MUI_PAGE_COMPONENTS
!insertmacro MUI_PAGE_DIRECTORY
!insertmacro MUI_PAGE_INSTFILES
!insertmacro MUI_PAGE_FINISH

!insertmacro MUI_UNPAGE_CONFIRM
!insertmacro MUI_UNPAGE_INSTFILES

!insertmacro MUI_LANGUAGE "SimpChinese"

Var CreateDesktop
Var TxnExit
Var PsExe
Var RestartAfterSilent

!macro ResolvePowerShell label_prefix
  ; 32-bit NSIS on 64-bit Windows must invoke Sysnative powershell.exe so
  ; regsvr32.exe and 64-bit registry views execute natively without WOW64 redirection.
  IfFileExists "$WINDIR\Sysnative\WindowsPowerShell\v1.0\powershell.exe" 0 ${label_prefix}_sysdir
    StrCpy $PsExe "$WINDIR\Sysnative\WindowsPowerShell\v1.0\powershell.exe"
    Goto ${label_prefix}_done
  ${label_prefix}_sysdir:
    StrCpy $PsExe "$SYSDIR\WindowsPowerShell\v1.0\powershell.exe"
  ${label_prefix}_done:
!macroend

!macro NormalizeInstDir label_prefix
  StrLen $0 $INSTDIR
  IntCmp $0 3 ${label_prefix}_done ${label_prefix}_done 0
  StrCpy $1 $INSTDIR 1 -1
  StrCmp $1 "\" 0 ${label_prefix}_done
    StrCpy $INSTDIR $INSTDIR -1
  ${label_prefix}_done:
!macroend

!macro RunTransaction mode
  SetRegView 64
  !insertmacro NormalizeInstDir norm_${mode}
  ClearErrors
  SetOutPath "$PLUGINSDIR"
  File /oname=installer-transaction.ps1 "installer-transaction.ps1"
  IfErrors txn_extract_error_${mode}
  ; Leave $PLUGINSDIR before spawning PowerShell so csc.exe (Add-Type) cannot
  ; pick up NSIS's 32-bit native System.dll plugin from the inherited CWD.
  SetOutPath "$WINDIR"
  nsExec::ExecToStack /TIMEOUT=180000 '"$PsExe" -NoLogo -NoProfile -NonInteractive -ExecutionPolicy Bypass -File "$PLUGINSDIR\installer-transaction.ps1" -Mode ${mode} -InstallDir "$INSTDIR" -Payload "$PLUGINSDIR\payload" -DesktopShortcut "$CreateDesktop" -ExpectedVersion "${APP_VERSION}"'
  Pop $TxnExit
  Pop $0
  StrCmp $0 "" +2
    DetailPrint "$0"
  StrCmp $TxnExit "0" txn_done_${mode}
  StrCmp $TxnExit "error" txn_unknown_${mode}
  StrCmp $TxnExit "timeout" txn_unknown_${mode}
  SetErrorLevel $TxnExit
  Abort "一苇输入法操作失败（错误码 $TxnExit）。详细信息请查看上方安装日志。"
txn_unknown_${mode}:
  SetErrorLevel 25
  Abort "一苇输入法安装事务未完成，下次运行安装程序将自动尝试恢复。"
txn_extract_error_${mode}:
  SetErrorLevel 22
  Abort "无法释放安装事务脚本。"
txn_done_${mode}:
!macroend

Function .onInit
  SetRegView 64
  StrCpy $CreateDesktop "0"
  StrCpy $TxnExit "0"
  StrCpy $RestartAfterSilent "0"
  !insertmacro ResolvePowerShell init_ps

  ${IfNot} ${RunningX64}
    IfSilent x64_silent_abort
      MessageBox MB_ICONSTOP|MB_OK "一苇输入法仅支持 64 位 Windows 10/11 系统。"
    x64_silent_abort:
    SetErrorLevel 20
    Abort
  ${EndIf}

  ; Parse command-line switches for compatibility with /SILENT (yw_tray_upgrade.c)
  ; in addition to native NSIS /S and /D=<InstallDir>.
  ClearErrors
  ${GetParameters} $R0
  ${GetOptions} $R0 "/SILENT" $R1
  IfErrors check_verysilent
    SetSilent silent
    Goto silent_checked
check_verysilent:
  ClearErrors
  ${GetOptions} $R0 "/VERYSILENT" $R1
  IfErrors silent_checked
    SetSilent silent
silent_checked:

  ClearErrors
  ${GetOptions} $R0 "/RESTARTAPPLICATIONS" $R1
  IfErrors restart_flag_done
    StrCpy $RestartAfterSilent "1"
restart_flag_done:

  ; Read previous 64-bit InstallLocation unless overridden via /D=
  ClearErrors
  ${GetOptions} $R0 "/D=" $R1
  IfErrors read_prev_dir prev_dir_done
read_prev_dir:
  StrCmp $INSTDIR "$PROGRAMFILES64\Yiwei" 0 prev_dir_done
  ClearErrors
  ReadRegStr $R2 HKLM "${UNINST_KEY}" "InstallLocation"
  IfErrors read_legacy_dir
  StrCmp $R2 "" read_legacy_dir
    StrCpy $INSTDIR $R2
    Goto prev_dir_done
read_legacy_dir:
  ClearErrors
  ReadRegStr $R2 HKLM "${LEGACY_UNINST_KEY}" "InstallLocation"
  IfErrors prev_dir_done
  StrCmp $R2 "" prev_dir_done
    StrCpy $INSTDIR $R2
prev_dir_done:

!ifdef REQUIRE_VC_REDIST
  !if "${REQUIRE_VC_REDIST}" == "1"
    ClearErrors
    ReadRegDWORD $0 HKLM "SOFTWARE\Microsoft\VisualStudio\14.0\VC\Runtimes\x64" "Installed"
    IfErrors vc_redist_missing
    IntCmp $0 1 vc_redist_ok vc_redist_missing vc_redist_ok
    vc_redist_missing:
      IfSilent vc_redist_silent_fail
      MessageBox MB_ICONSTOP|MB_OK "未检测到 Microsoft Visual C++ 2015-2022 Redistributable (x64)。$\r$\n$\r$\n请先从微软官网安装 vc_redist.x64.exe 后再重新运行一苇输入法安装程序。"
    vc_redist_silent_fail:
      SetErrorLevel 26
      Abort
    vc_redist_ok:
  !endif
!endif
FunctionEnd

Function un.onInit
  SetRegView 64
  StrCpy $CreateDesktop "0"
  StrCpy $TxnExit "0"
  !insertmacro ResolvePowerShell uninit_ps
FunctionEnd

Function FailedOrCancelled
  StrCmp $TxnExit "0" 0 +2
    SetErrorLevel 1
FunctionEnd

Function LaunchYiweiAsUser
  ; Installer runs elevated (High-IL). Launch yiwei_tray.exe via explorer.exe
  ; so the desktop Shell spawns the tray at standard Medium-IL without elevation isolation.
  IfFileExists "$INSTDIR\${APP_EXE}" 0 launch_done
    Exec '"$WINDIR\explorer.exe" "$INSTDIR\${APP_EXE}"'
  launch_done:
FunctionEnd

Section "一苇核心程序与输入法" SecMain
  SectionIn RO
  SetRegView 64
  InitPluginsDir
  ClearErrors
  SetOutPath "$PLUGINSDIR\payload"
  DetailPrint "正在释放并暂存一苇输入法程序文件..."
  File /r "${STAGE_DIR}\*.*"
  IfErrors extract_failed
  WriteUninstaller "$PLUGINSDIR\payload\${UNINST_EXE}"
  IfErrors extract_failed
  Goto extract_done
extract_failed:
  StrCpy $TxnExit "22"
  SetErrorLevel 22
  Abort "安装文件暂存失败。"
extract_done:
SectionEnd

Section /o "创建桌面快捷方式" SecDesktopShortcut
  StrCpy $CreateDesktop "1"
SectionEnd

Section "-Commit"
  !insertmacro RunTransaction Install
  DetailPrint "一苇输入法安装完成，用户词库与个人设置已保留。"
  IfSilent 0 commit_done
    StrCmp $RestartAfterSilent "1" 0 commit_done
      Call LaunchYiweiAsUser
commit_done:
SectionEnd

Section "Uninstall"
  SetRegView 64
  InitPluginsDir
  StrCpy $CreateDesktop "0"
  !insertmacro RunTransaction Uninstall
  DetailPrint "一苇输入法已卸载，用户词库与个人设置已保留。"
SectionEnd

!insertmacro MUI_FUNCTION_DESCRIPTION_BEGIN
  !insertmacro MUI_DESCRIPTION_TEXT ${SecMain} "安装一苇输入法守护进程、托盘程序、Windows TSF 系统输入法组件及精简中文词库（必选）。"
  !insertmacro MUI_DESCRIPTION_TEXT ${SecDesktopShortcut} "在桌面创建一苇输入法快捷方式（默认不勾选）。"
!insertmacro MUI_FUNCTION_DESCRIPTION_END
