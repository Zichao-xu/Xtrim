; SPDX-FileCopyrightText: 2026 NERV Systems Lab
; SPDX-License-Identifier: AGPL-3.0-only
Unicode true
!include "MUI2.nsh"
!include "x64.nsh"
!include "WinVer.nsh"
!include "LogicLib.nsh"
!define AppKey "Software\Microsoft\Windows\CurrentVersion\Uninstall\XtrimDesktop"
Name "Xtrim"
OutFile "Xtrim-Windows-${TARGET}-Setup.exe"
RequestExecutionLevel admin
InstallDir "$PROGRAMFILES64\Xtrim"
SetCompressor /SOLID lzma
VIProductVersion "${VERSION}.0.0.0"
VIAddVersionKey "ProductName" "Xtrim"
VIAddVersionKey "FileDescription" "Xtrim Setup (${TARGET})"
VIAddVersionKey "FileVersion" "${VERSION}.0.0"
VIAddVersionKey "LegalCopyright" "NERV Systems Lab"
!define MUI_ICON "Xtrim.ico"
!define MUI_UNICON "Xtrim.ico"
!define MUI_ABORTWARNING
!define MUI_WELCOMEPAGE_TEXT "$(Intro)"
!insertmacro MUI_PAGE_WELCOME
!insertmacro MUI_PAGE_INSTFILES
!define MUI_FINISHPAGE_RUN "$INSTDIR\Xtrim.exe"
!define MUI_FINISHPAGE_SHOWREADME
!define MUI_FINISHPAGE_SHOWREADME_TEXT "$(Shortcut)"
!define MUI_FINISHPAGE_SHOWREADME_FUNCTION DesktopIcon
!define MUI_FINISHPAGE_SHOWREADME_NOTCHECKED
!insertmacro MUI_PAGE_FINISH
!define MUI_UNCONFIRMPAGE_TEXT_TOP "$(Removal)"
!insertmacro MUI_UNPAGE_CONFIRM
!insertmacro MUI_UNPAGE_INSTFILES
!insertmacro MUI_UNPAGE_FINISH
!insertmacro MUI_LANGUAGE "English"
!insertmacro MUI_LANGUAGE "SimpChinese"
LangString Intro ${LANG_ENGLISH} "Install Xtrim and its network engine in Program Files. Open Xtrim from Start to create or join a network.$\r$\n$\r$\nSetup will close this installation’s desktop app. Network settings and membership are kept."
LangString Intro ${LANG_SIMPCHINESE} "将 Xtrim 和网络核心安装到 Program Files。安装后可从开始菜单打开 Xtrim，创建或加入网络。$\r$\n$\r$\n覆盖安装时将自动关闭本机当前安装的 Xtrim 窗口，保留入网身份和网络设置。"
LangString Shortcut ${LANG_ENGLISH} "Create a desktop shortcut"
LangString Shortcut ${LANG_SIMPCHINESE} "创建桌面快捷方式"
LangString Unsupported ${LANG_ENGLISH} "Use the universal installer on 64-bit Windows 10 or 11. ARM64 requires Windows 11 with .NET Framework 4.8.1."
LangString Unsupported ${LANG_SIMPCHINESE} "请在 64 位 Windows 10 或 11 上使用通用安装包。ARM64 需要 Windows 11 和 .NET Framework 4.8.1。"
LangString Removal ${LANG_ENGLISH} "Remove the desktop app and its shortcuts. Existing network identity and the registered background service are kept."
LangString Removal ${LANG_SIMPCHINESE} "将卸载桌面应用并删除快捷方式。保留已有的网络身份和已注册的后台服务。"
LangString Locked ${LANG_ENGLISH} "Another process has locked $1. Retry after it releases the file."
LangString Locked ${LANG_SIMPCHINESE} "其他进程正在独占 $1。文件释放后可直接重试。"
LangString Denied ${LANG_ENGLISH} "Windows denied access to $1. Check folder permissions and security software."
LangString Denied ${LANG_SIMPCHINESE} "Windows 拒绝访问 $1。请检查安装目录权限和安全软件。"
LangString Failed ${LANG_ENGLISH} "Could not update $1. Check available disk space and retry."
LangString Failed ${LANG_SIMPCHINESE} "更新 $1 失败。请检查磁盘空间后重试。"
LangString Repair ${LANG_ENGLISH} "Some files could not be restored. Please run setup again."
LangString Repair ${LANG_SIMPCHINESE} "部分文件未能恢复，请重新运行安装向导修复。"
LangString Restart ${LANG_ENGLISH} "The running service will use updated files the next time it starts."
LangString Restart ${LANG_SIMPCHINESE} "正在运行的服务下次启动时使用新版文件。"
Var Machine
Function .onInit
  SetShellVarContext all
  SetRegView 64
  ${IfNot} ${AtLeastWin10}
    Goto unsupported
  ${EndIf}
  ReadRegDWORD $1 HKLM "SOFTWARE\Microsoft\NET Framework Setup\NDP\v4\Full" "Release"
  ${If} ${IsNativeARM64}
    ${If} $1 < 533320
      Goto unsupported
    ${EndIf}
    StrCpy $Machine "arm64"
  ${ElseIf} ${IsNativeAMD64}
    StrCpy $Machine "amd64"
  ${Else}
    Goto unsupported
  ${EndIf}
  !if "${TARGET}" != "universal"
    StrCmp $Machine "${TARGET}" 0 unsupported
  !endif
  Return
  unsupported:
    MessageBox MB_ICONSTOP|MB_OK "$(Unsupported)" /SD IDOK
    SetErrorLevel 2
    Abort
FunctionEnd

Function DesktopIcon
  CreateShortcut "$DESKTOP\Xtrim.lnk" "$INSTDIR\Xtrim.exe"
FunctionEnd

!macro Engine arch
  File "root\${arch}\xtrim.exe"
  File "root\${arch}\wintun.dll"
  File "root\${arch}\WebView2Loader.dll"
!macroend

Section "Xtrim"
  StrCpy $INSTDIR "$PROGRAMFILES64\Xtrim"
  !ifdef TESTROOT
    StrCpy $INSTDIR "${TESTROOT}"
  !endif
  InitPluginsDir
  SetOutPath "$PLUGINSDIR"
  File "InstallFiles.exe"
  SetOutPath "$PLUGINSDIR\payload\bin"
  !if "${TARGET}" == "universal"
    ${If} $Machine == "arm64"
      !insertmacro Engine arm64
    ${Else}
      !insertmacro Engine amd64
    ${EndIf}
  !else
    !insertmacro Engine "${TARGET}"
  !endif
  SetOutPath "$PLUGINSDIR\payload"
  File "root\Xtrim.exe"
  File "root\Microsoft.Web.WebView2.Core.dll"
  File "root\Microsoft.Web.WebView2.WinForms.dll"
  File "root\LICENSE"
  File "root\NOTICE"
  File "root\LICENSING.md"
  File /r "root\notices"
  File /r "root\ui"
  apply:
    nsExec::ExecToStack '"$PLUGINSDIR\InstallFiles.exe" "$INSTDIR"'
    Pop $0
    Pop $1
    ${If} $0 == 3010
      DetailPrint "Xtrim: $(Restart)"
    ${ElseIf} $0 != 0
      ${If} $0 == 3
        StrCpy $2 "$(Locked)"
      ${ElseIf} $0 == 5
        StrCpy $2 "$(Denied)"
      ${ElseIf} $0 == 4
        StrCpy $2 "$(Repair)"
      ${Else}
        StrCpy $2 "$(Failed)"
      ${EndIf}
      MessageBox MB_ICONEXCLAMATION|MB_RETRYCANCEL "$2" /SD IDCANCEL IDRETRY apply
      SetErrorLevel 3
      Abort
    ${EndIf}
  SetOutPath "$INSTDIR"
  WriteUninstaller "$INSTDIR\Uninstall.exe"
  !ifndef TESTROOT
    CreateShortcut "$SMPROGRAMS\Xtrim.lnk" "$INSTDIR\Xtrim.exe"
    WriteRegStr HKLM "${AppKey}" "DisplayName" "Xtrim"
    WriteRegStr HKLM "${AppKey}" "DisplayVersion" "${VERSION}.0.0"
    WriteRegStr HKLM "${AppKey}" "Publisher" "NERV Systems Lab"
    WriteRegStr HKLM "${AppKey}" "DisplayIcon" "$INSTDIR\Xtrim.exe"
    WriteRegStr HKLM "${AppKey}" "InstallLocation" "$INSTDIR"
    WriteRegStr HKLM "${AppKey}" "UninstallString" '$\"$INSTDIR\Uninstall.exe$\"'
    WriteRegDWORD HKLM "${AppKey}" "NoModify" 1
    WriteRegDWORD HKLM "${AppKey}" "NoRepair" 1
  !endif
SectionEnd

Section "Uninstall"
  SetShellVarContext all
  SetRegView 64
  !ifndef TESTROOT
    StrCmp $INSTDIR "$PROGRAMFILES64\Xtrim" +2
    Abort
  !endif
  InitPluginsDir
  SetOutPath "$PLUGINSDIR"
  File "InstallFiles.exe"
  nsExec::ExecToStack '"$PLUGINSDIR\InstallFiles.exe" --close "$INSTDIR"'
  Pop $0
  Pop $1
  ${If} $0 != 0
    SetErrorLevel 3
    Abort
  ${EndIf}
  !ifndef TESTROOT
    Delete "$SMPROGRAMS\Xtrim.lnk"
    Delete "$DESKTOP\Xtrim.lnk"
    DeleteRegKey HKLM "${AppKey}"
  !endif
  Delete "$INSTDIR\Xtrim.exe"
  Delete "$INSTDIR\Microsoft.Web.WebView2.Core.dll"
  Delete "$INSTDIR\Microsoft.Web.WebView2.WinForms.dll"
  Delete "$INSTDIR\bin\WebView2Loader.dll"
  ReadRegStr $0 HKLM "SYSTEM\CurrentControlSet\Services\xtrim" "ImagePath"
  ${If} $0 == ""
    Delete "$INSTDIR\bin\xtrim.exe"
    Delete "$INSTDIR\bin\wintun.dll"
    Delete "$INSTDIR\LICENSE"
    Delete "$INSTDIR\NOTICE"
    Delete "$INSTDIR\LICENSING.md"
    !include "remove-notices.nsh"
  ${EndIf}
  !include "remove-ui.nsh"
  RMDir "$INSTDIR\bin"
  Delete "$INSTDIR\Uninstall.exe"
  RMDir "$INSTDIR"
SectionEnd
