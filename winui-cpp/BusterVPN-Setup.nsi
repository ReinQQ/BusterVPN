; Standalone NSIS installer for BusterVPN v2.1 (native WinUI 3 client).
; Expects staged files in STAGE_DIR (default: $%TEMP%\BusterVPN-v2.1-stage).

Unicode true
SetCompressor /SOLID lzma
SetCompressorDictSize 32

!include "MUI2.nsh"
!include "LogicLib.nsh"
!include "x64.nsh"

!ifndef APP_VERSION
  !define APP_VERSION "2.1"
!endif
!ifndef VI_PRODUCT_VERSION
  !define VI_PRODUCT_VERSION "2.1.0.0"
!endif
!ifndef STAGE_DIR
  !define STAGE_DIR "$%TEMP%\BusterVPN-v2.1-stage"
!endif
!ifndef OUT_FILE
  !define OUT_FILE "..\BusterVPN_Setup_v${APP_VERSION}.exe"
!endif

!define APP_NAME "BusterVPN"
!define APP_PUBLISHER "ReinQQ"
!define APP_EXE "BusterVPN.exe"
!define UNINSTALL_REG_KEY "Software\Microsoft\Windows\CurrentVersion\Uninstall\BusterVPN"
!define LEGACY_INNO_KEY "Software\Microsoft\Windows\CurrentVersion\Uninstall\BusterVPN_is1"
!define LEGACY_TAURI_KEY "Software\Microsoft\Windows\CurrentVersion\Uninstall\app.bustervpn.client"
!define SERVICE_NAME "BusterVPNService"

Var PREV_INSTALL_DIR

Name "${APP_NAME} ${APP_VERSION}"
OutFile "${OUT_FILE}"
InstallDir "$LOCALAPPDATA\Programs\BusterVPN"
RequestExecutionLevel admin
ShowInstDetails show
ShowUnInstDetails show

; Branding & icons
!define MUI_ICON "..\assets\icons\buster.ico"
!define MUI_UNICON "..\assets\icons\buster.ico"
!define MUI_ABORTWARNING

; Installer pages
!insertmacro MUI_PAGE_WELCOME
!define MUI_PAGE_CUSTOMFUNCTION_LEAVE OnDirectoryLeave
!insertmacro MUI_PAGE_DIRECTORY
!insertmacro MUI_PAGE_INSTFILES
!define MUI_FINISHPAGE_RUN "$INSTDIR\${APP_EXE}"
!define MUI_FINISHPAGE_RUN_TEXT "$(FINISH_RUN_TEXT)"
!insertmacro MUI_PAGE_FINISH

; Uninstaller pages
!insertmacro MUI_UNPAGE_CONFIRM
!insertmacro MUI_UNPAGE_INSTFILES

; Languages
!insertmacro MUI_LANGUAGE "Russian"
!insertmacro MUI_LANGUAGE "English"

LangString FINISH_RUN_TEXT ${LANG_RUSSIAN} "Запустить ${APP_NAME} ${APP_VERSION}"
LangString FINISH_RUN_TEXT ${LANG_ENGLISH} "Launch ${APP_NAME} ${APP_VERSION}"

; Version metadata
VIProductVersion "${VI_PRODUCT_VERSION}"
VIAddVersionKey /LANG=${LANG_ENGLISH} "ProductName" "${APP_NAME}"
VIAddVersionKey /LANG=${LANG_ENGLISH} "CompanyName" "${APP_PUBLISHER}"
VIAddVersionKey /LANG=${LANG_ENGLISH} "FileDescription" "${APP_NAME} Setup"
VIAddVersionKey /LANG=${LANG_ENGLISH} "FileVersion" "${APP_VERSION}"
VIAddVersionKey /LANG=${LANG_ENGLISH} "ProductVersion" "${APP_VERSION}"
VIAddVersionKey /LANG=${LANG_ENGLISH} "LegalCopyright" "© ${APP_PUBLISHER}"

!macro _CleanAllShortcuts
  SetShellVarContext current
  Delete "$SMPROGRAMS\${APP_NAME}.lnk"
  Delete "$SMPROGRAMS\${APP_NAME}\*.lnk"
  RMDir /r "$SMPROGRAMS\${APP_NAME}"
  Delete "$SMPROGRAMS\buster-app.lnk"
  Delete "$DESKTOP\${APP_NAME}.lnk"

  SetShellVarContext all
  Delete "$SMPROGRAMS\${APP_NAME}.lnk"
  Delete "$SMPROGRAMS\${APP_NAME}\*.lnk"
  RMDir /r "$SMPROGRAMS\${APP_NAME}"
  Delete "$SMPROGRAMS\buster-app.lnk"
  Delete "$DESKTOP\${APP_NAME}.lnk"
!macroend

!macro _PurgeUninstallRegKeys
  SetRegView 32
  DeleteRegKey HKLM "${UNINSTALL_REG_KEY}"
  DeleteRegKey HKCU "${UNINSTALL_REG_KEY}"
  DeleteRegKey HKLM "${LEGACY_INNO_KEY}"
  DeleteRegKey HKCU "${LEGACY_INNO_KEY}"
  DeleteRegKey HKLM "${LEGACY_TAURI_KEY}"
  DeleteRegKey HKCU "${LEGACY_TAURI_KEY}"

  SetRegView 64
  DeleteRegKey HKLM "${UNINSTALL_REG_KEY}"
  DeleteRegKey HKCU "${UNINSTALL_REG_KEY}"
  DeleteRegKey HKLM "${LEGACY_INNO_KEY}"
  DeleteRegKey HKCU "${LEGACY_INNO_KEY}"
  DeleteRegKey HKLM "${LEGACY_TAURI_KEY}"
  DeleteRegKey HKCU "${LEGACY_TAURI_KEY}"
!macroend

!macro _RefreshShellIconCache
  System::Call 'shell32::SHChangeNotify(i 0x08000000, i 0, p 0, p 0)'
  nsExec::ExecToStack '"$SYSDIR\ie4uinit.exe" -show'
  Pop $0
  Pop $1
!macroend

; Strips surrounding quotes/spaces and trailing backslashes; returns "" if invalid chars remain.
Function SanitizeDirPath
  Exch $R0
  Push $R1
  Push $R2
  Push $R3

  ; Trim leading spaces and double quotes
  ${Do}
    StrCpy $R1 $R0 1
    ${If} $R1 == " "
    ${OrIf} $R1 == '$\"'
    ${OrIf} $R1 == "$\t"
      StrCpy $R0 $R0 "" 1
    ${Else}
      ${ExitDo}
    ${EndIf}
  ${Loop}

  ; Trim trailing spaces, double quotes, and backslashes
  ${Do}
    StrLen $R2 $R0
    ${If} $R2 == 0
      ${ExitDo}
    ${EndIf}
    StrCpy $R1 $R0 1 -1
    ${If} $R1 == " "
    ${OrIf} $R1 == '$\"'
    ${OrIf} $R1 == "$\t"
    ${OrIf} $R1 == "\"
      StrCpy $R0 $R0 -1
    ${Else}
      ${ExitDo}
    ${EndIf}
  ${Loop}

  ; Reject empty, drive-root, or relative paths (must be at least "X:\a" and contain no forbidden chars)
  StrLen $R2 $R0
  ${If} $R2 < 4
    StrCpy $R0 ""
  ${Else}
    StrCpy $R1 $R0 2 1
    ${If} $R1 != ":\"
      StrCpy $R0 ""
    ${EndIf}
  ${EndIf}

  ${If} $R0 != ""
    StrLen $R2 $R0
    StrCpy $R3 0
    ${DoWhile} $R3 < $R2
      StrCpy $R1 $R0 1 $R3
      ${If} $R1 == '$\"'
      ${OrIf} $R1 == "<"
      ${OrIf} $R1 == ">"
      ${OrIf} $R1 == "|"
      ${OrIf} $R1 == "?"
      ${OrIf} $R1 == "*"
        StrCpy $R0 ""
        ${ExitDo}
      ${EndIf}
      IntOp $R3 $R3 + 1
    ${Loop}
  ${EndIf}

  Pop $R3
  Pop $R2
  Pop $R1
  Exch $R0
FunctionEnd

; Extracts the parent directory from an UninstallString value (stripping quotes and arguments).
Function ParentDirFromUninstallString
  Exch $R0
  Push $R1
  Push $R2
  Push $R3

  ; Trim leading spaces
  ${Do}
    StrCpy $R1 $R0 1
    ${If} $R1 == " "
    ${OrIf} $R1 == "$\t"
      StrCpy $R0 $R0 "" 1
    ${Else}
      ${ExitDo}
    ${EndIf}
  ${Loop}

  ; If quoted, extract inside the first pair of quotes; otherwise strip after ".exe"
  StrCpy $R1 $R0 1
  ${If} $R1 == '$\"'
    StrCpy $R0 $R0 "" 1
    StrLen $R2 $R0
    StrCpy $R3 0
    ${DoWhile} $R3 < $R2
      StrCpy $R1 $R0 1 $R3
      ${If} $R1 == '$\"'
        StrCpy $R0 $R0 $R3
        ${ExitDo}
      ${EndIf}
      IntOp $R3 $R3 + 1
    ${Loop}
  ${Else}
    StrLen $R2 $R0
    StrCpy $R3 0
    ${DoWhile} $R3 < $R2
      StrCpy $R1 $R0 4 $R3
      ${If} $R1 == ".exe"
        IntOp $R3 $R3 + 4
        StrCpy $R0 $R0 $R3
        ${ExitDo}
      ${EndIf}
      IntOp $R3 $R3 + 1
    ${Loop}
  ${EndIf}

  ; Strip filename back to last backslash
  ${Do}
    StrLen $R2 $R0
    ${If} $R2 == 0
      ${ExitDo}
    ${EndIf}
    StrCpy $R1 $R0 1 -1
    ${If} $R1 == "\"
      StrCpy $R0 $R0 -1
      ${ExitDo}
    ${EndIf}
    StrCpy $R0 $R0 -1
  ${Loop}

  Pop $R3
  Pop $R2
  Pop $R1
  Exch $R0
FunctionEnd

!macro _RejectForbiddenDir dirExpr
  ${If} $R0 != ""
    Push "${dirExpr}"
    Call SanitizeDirPath
    Pop $R1
    ${If} $R1 != ""
      StrCmp $R0 $R1 0 +2
        StrCpy $R0 ""
    ${EndIf}
  ${EndIf}
!macroend

; Returns "" on stack if path points to user-data or system root dirs; otherwise returns sanitized path.
Function AcceptSafeInstallDir
  Exch $R0
  Push $R1

  Push $R0
  Call SanitizeDirPath
  Pop $R0

  !insertmacro _RejectForbiddenDir "$LOCALAPPDATA\BusterVPN"
  !insertmacro _RejectForbiddenDir "$LOCALAPPDATA\app.bustervpn.client"
  !insertmacro _RejectForbiddenDir "$LOCALAPPDATA"
  !insertmacro _RejectForbiddenDir "$LOCALAPPDATA\Programs"
  !insertmacro _RejectForbiddenDir "$PROGRAMFILES64"
  !insertmacro _RejectForbiddenDir "$PROGRAMFILES"
  !insertmacro _RejectForbiddenDir "$WINDIR"
  !insertmacro _RejectForbiddenDir "$PROFILE"

  Pop $R1
  Exch $R0
FunctionEnd

; Cleanly removes old BusterVPN application binaries and WinAppSDK payload from a validated directory.
; NEVER touches %LOCALAPPDATA%\BusterVPN\ or any user data files (settings.json, profiles.dat, subscriptions.dat).
; Stack input: target directory path.
Function CleanOldInstallDir
  Exch $R0
  Push $R1
  Push $R2
  Push $R3

  Push $R0
  Call AcceptSafeInstallDir
  Pop $R0
  ${If} $R0 == ""
    Goto done
  ${EndIf}

  ; Only clean directories that actually contain a BusterVPN installation marker.
  StrCpy $R1 "0"
  ${If} ${FileExists} "$R0\${APP_EXE}"
  ${OrIf} ${FileExists} "$R0\buster-app.exe"
  ${OrIf} ${FileExists} "$R0\buster-service.exe"
  ${OrIf} ${FileExists} "$R0\buster_ffi.dll"
  ${OrIf} ${FileExists} "$R0\Uninstall.exe"
  ${OrIf} ${FileExists} "$R0\unins000.exe"
    StrCpy $R1 "1"
  ${EndIf}
  ${If} $R1 != "1"
    Goto done
  ${EndIf}

  DetailPrint "Удаление файлов предыдущей установки: $R0"

  ; Stop service cleanly via existing busterctl if present in this directory.
  ${If} ${FileExists} "$R0\busterctl.exe"
    nsExec::Exec '"$R0\busterctl.exe" service stop'
    Pop $R1
  ${EndIf}

  ; Remove WinAppSDK locale subdirectories (identified by *.mui or *.pri inside the subfolder).
  FindFirst $R1 $R2 "$R0\*.*"
  ${DoWhile} $R2 != ""
    ${If} $R2 != "."
    ${AndIf} $R2 != ".."
      ${If} ${FileExists} "$R0\$R2\*.mui"
      ${OrIf} ${FileExists} "$R0\$R2\*.pri"
        RMDir /r "$R0\$R2"
      ${EndIf}
    ${EndIf}
    FindNext $R1 $R2
  ${Loop}
  FindClose $R1

  ; Remove old application folders
  RMDir /r "$R0\assets"
  RMDir /r "$R0\cores"
  RMDir /r "$R0\runtimes"
  RMDir /r "$R0\EBWebView"
  RMDir /r "$R0\Microsoft.UI.Xaml"

  ; Remove old application executables, WinAppSDK DLLs, resources, and legacy files
  Delete "$R0\${APP_EXE}"
  Delete "$R0\buster-app.exe"
  Delete "$R0\BusterVPN.WinUI.exe"
  Delete "$R0\buster-service.exe"
  Delete "$R0\busterctl.exe"
  Delete "$R0\RestartAgent.exe"
  Delete "$R0\Uninstall.exe"
  Delete "$R0\unins000.*"
  Delete "$R0\*.dll"
  Delete "$R0\*.pri"
  Delete "$R0\*.xbf"
  Delete "$R0\*.xaml"
  Delete "$R0\WindowsAppRuntime.png"
  Delete "$R0\*.mui"
  Delete "$R0\*.winmd"
  Delete "$R0\*.pdb"
  Delete "$R0\*.deps.json"
  Delete "$R0\*.runtimeconfig.json"

  ; Remove directory itself ONLY if empty and distinct from current $INSTDIR
  Push $INSTDIR
  Call SanitizeDirPath
  Pop $R3
  ${If} $R0 != $R3
    RMDir "$R0"
  ${EndIf}

done:
  Pop $R3
  Pop $R2
  Pop $R1
  Pop $R0
FunctionEnd

; Purges legacy v2.0.0 self-contained WinUI 3 binaries/WinAppSDK payload left inside %LOCALAPPDATA%\BusterVPN\.
; CRITICAL: Runs ONLY when $INSTDIR != "$LOCALAPPDATA\BusterVPN" and NEVER deletes user data:
;   settings.json, profiles.dat, profiles.json, subscriptions.dat, subscriptions.json, *.log, logs\, runtime\.
Function CleanLegacyLocalAppData
  Push $R0
  Push $R1
  Push $R2
  Push $R3

  Push "$LOCALAPPDATA\BusterVPN"
  Call SanitizeDirPath
  Pop $R0
  ${If} $R0 == ""
    Goto done
  ${EndIf}

  Push $INSTDIR
  Call SanitizeDirPath
  Pop $R1
  ${If} $R0 == $R1
    Goto done
  ${EndIf}

  ${IfNot} ${FileExists} "$R0\*.*"
    Goto done
  ${EndIf}

  DetailPrint "Очистка устаревших исполняемых файлов в $R0 (данные пользователя сохраняются)..."

  ; Stop service cleanly if legacy busterctl.exe still sits in %LOCALAPPDATA%\BusterVPN
  ${If} ${FileExists} "$R0\busterctl.exe"
    nsExec::Exec '"$R0\busterctl.exe" service stop'
    Pop $R1
  ${EndIf}

  ; Delete legacy executables and WinAppSDK payload files (strictly preserving *.json, *.dat, *.log)
  Delete "$R0\${APP_EXE}"
  Delete "$R0\buster-app.exe"
  Delete "$R0\BusterVPN.WinUI.exe"
  Delete "$R0\buster-service.exe"
  Delete "$R0\busterctl.exe"
  Delete "$R0\buster_ffi.dll"
  Delete "$R0\RestartAgent.exe"
  Delete "$R0\uninstall.exe"
  Delete "$R0\Uninstall.exe"
  Delete "$R0\unins000.exe"
  Delete "$R0\unins000.dat"
  Delete "$R0\resources.pri"
  Delete "$R0\hysteria.exe"
  Delete "$R0\hysteria_config.yaml"
  Delete "$R0\geoip.dat"
  Delete "$R0\geosite.dat"
  Delete "$R0\WebView2Loader.dll"
  Delete "$R0\WindowsAppRuntime.png"
  Delete "$R0\*.dll"
  Delete "$R0\*.pri"
  Delete "$R0\*.xbf"
  Delete "$R0\*.winmd"
  Delete "$R0\*.mui"
  Delete "$R0\*.xaml"
  Delete "$R0\*.deps.json"
  Delete "$R0\*.runtimeconfig.json"

  ; Delete legacy app payload subfolders ONLY (never logs\ or runtime\)
  RMDir /r "$R0\assets"
  RMDir /r "$R0\cores"
  RMDir /r "$R0\runtimes"
  RMDir /r "$R0\EBWebView"
  RMDir /r "$R0\Microsoft.UI.Xaml"

  ; Delete Microsoft.* and WinAppSDK locale subfolders (*.mui / *.pri), skipping logs and runtime
  FindFirst $R1 $R2 "$R0\*.*"
  ${DoWhile} $R2 != ""
    ${If} $R2 != "."
    ${AndIf} $R2 != ".."
    ${AndIf} $R2 != "logs"
    ${AndIf} $R2 != "runtime"
      StrCpy $R3 $R2 10
      ${If} $R3 == "Microsoft."
      ${OrIf} ${FileExists} "$R0\$R2\*.mui"
      ${OrIf} ${FileExists} "$R0\$R2\*.pri"
        RMDir /r "$R0\$R2"
      ${EndIf}
    ${EndIf}
    FindNext $R1 $R2
  ${Loop}
  FindClose $R1

done:
  Pop $R3
  Pop $R2
  Pop $R1
  Pop $R0
FunctionEnd

Function OnDirectoryLeave
  Push $0
  Push $1

  Push $INSTDIR
  Call SanitizeDirPath
  Pop $0
  ${If} $0 == ""
    MessageBox MB_ICONEXCLAMATION|MB_OK "Указан недопустимый путь установки. Выберите другую папку (например, $LOCALAPPDATA\Programs\BusterVPN)."
    StrCpy $INSTDIR "$LOCALAPPDATA\Programs\BusterVPN"
    Pop $1
    Pop $0
    Abort
  ${EndIf}

  Push $0
  Call AcceptSafeInstallDir
  Pop $1
  ${If} $1 == ""
    MessageBox MB_ICONEXCLAMATION|MB_OK "Нельзя устанавливать BusterVPN в папку данных пользователя ($LOCALAPPDATA\BusterVPN). Выберите другую папку, чтобы сохранить ваши профили и настройки."
    StrCpy $INSTDIR "$LOCALAPPDATA\Programs\BusterVPN"
    Pop $1
    Pop $0
    Abort
  ${EndIf}

  StrCpy $INSTDIR $1
  Pop $1
  Pop $0
FunctionEnd

!macro _TryReadInstallLoc regView hive key
  ${If} $0 == ""
    SetRegView ${regView}
    ReadRegStr $0 ${hive} "${key}" "InstallLocation"
    ${If} $0 != ""
      Push $0
      Call AcceptSafeInstallDir
      Pop $0
    ${EndIf}
  ${EndIf}
!macroend

!macro _TryReadUninstallDir regView hive key
  ${If} $0 == ""
    SetRegView ${regView}
    ReadRegStr $0 ${hive} "${key}" "UninstallString"
    ${If} $0 != ""
      Push $0
      Call ParentDirFromUninstallString
      Call AcceptSafeInstallDir
      Pop $0
    ${EndIf}
  ${EndIf}
!macroend

Function .onInit
  ${IfNot} ${RunningX64}
    MessageBox MB_ICONSTOP|MB_OK "BusterVPN ${APP_VERSION} requires 64-bit Windows (x64)."
    Abort
  ${EndIf}

  ; Always start from the clean unquoted default outside the user-data directory.
  StrCpy $INSTDIR "$LOCALAPPDATA\Programs\BusterVPN"
  StrCpy $PREV_INSTALL_DIR ""
  StrCpy $0 ""

  ; Detect an existing installation across both 64-bit and 32-bit registry views safely.
  !insertmacro _TryReadInstallLoc 64 HKLM "${UNINSTALL_REG_KEY}"
  !insertmacro _TryReadInstallLoc 64 HKCU "${UNINSTALL_REG_KEY}"
  !insertmacro _TryReadInstallLoc 32 HKLM "${UNINSTALL_REG_KEY}"
  !insertmacro _TryReadInstallLoc 32 HKCU "${UNINSTALL_REG_KEY}"
  !insertmacro _TryReadInstallLoc 64 HKLM "${LEGACY_INNO_KEY}"
  !insertmacro _TryReadInstallLoc 64 HKCU "${LEGACY_INNO_KEY}"
  !insertmacro _TryReadInstallLoc 32 HKLM "${LEGACY_INNO_KEY}"
  !insertmacro _TryReadInstallLoc 64 HKLM "${LEGACY_TAURI_KEY}"
  !insertmacro _TryReadInstallLoc 64 HKCU "${LEGACY_TAURI_KEY}"

  ; Fallback to UninstallString parent directory if InstallLocation was empty or rejected.
  !insertmacro _TryReadUninstallDir 64 HKLM "${UNINSTALL_REG_KEY}"
  !insertmacro _TryReadUninstallDir 64 HKCU "${UNINSTALL_REG_KEY}"
  !insertmacro _TryReadUninstallDir 32 HKLM "${UNINSTALL_REG_KEY}"
  !insertmacro _TryReadUninstallDir 64 HKLM "${LEGACY_INNO_KEY}"
  !insertmacro _TryReadUninstallDir 32 HKLM "${LEGACY_INNO_KEY}"
  !insertmacro _TryReadUninstallDir 64 HKCU "${LEGACY_TAURI_KEY}"

  SetRegView 64
  ${If} $0 != ""
    StrCpy $PREV_INSTALL_DIR $0
    StrCpy $INSTDIR $0
  ${EndIf}
FunctionEnd

Section "Main" SEC_MAIN
  SectionIn RO

  ; 1. Stop BusterVPNService and running processes before cleaning or overwriting binaries.
  DetailPrint "Остановка службы ${SERVICE_NAME} и запущенных процессов..."
  ${If} ${FileExists} "$INSTDIR\busterctl.exe"
    nsExec::Exec '"$INSTDIR\busterctl.exe" service stop'
    Pop $0
  ${EndIf}
  nsExec::Exec 'sc.exe stop ${SERVICE_NAME}'
  Pop $0
  Sleep 1500
  nsExec::Exec 'taskkill /F /IM ${APP_EXE} /IM buster-app.exe /IM BusterVPN.WinUI.exe /IM buster-service.exe /IM busterctl.exe /IM RestartAgent.exe /IM sing-box.exe /IM xray.exe /IM hysteria.exe /T'
  Pop $0
  Sleep 800

  ; 2. Remove stale WebView2 caches and legacy obsolete core/temp files ONLY.
  ; CRITICAL: Never delete %LOCALAPPDATA%\BusterVPN\ settings.json, profiles.dat/json, subscriptions.dat/json, *.log, logs\, or runtime\.
  RMDir /r "$LOCALAPPDATA\app.bustervpn.client\EBWebView"
  Delete "$LOCALAPPDATA\BusterVPN\*.tmp"
  Delete "$LOCALAPPDATA\BusterVPN\*.bak"
  Delete "$LOCALAPPDATA\BusterVPN\session.json"
  Delete "$LOCALAPPDATA\BusterVPN\proxy_journal.json"
  Delete "$LOCALAPPDATA\BusterVPN\killswitch_journal.json"
  Delete "$LOCALAPPDATA\BusterVPN\runtime\hysteria.exe"
  Delete "$LOCALAPPDATA\BusterVPN\runtime\geoip.dat"
  Delete "$LOCALAPPDATA\BusterVPN\runtime\geosite.dat"
  Delete "$LOCALAPPDATA\BusterVPN\runtime\hysteria_config.yaml"
  ReadEnvStr $1 "ProgramData"
  ${If} $1 != ""
    Delete "$1\BusterVPN\runtime\hysteria.exe"
    Delete "$1\BusterVPN\runtime\geoip.dat"
    Delete "$1\BusterVPN\runtime\geosite.dat"
    Delete "$1\BusterVPN\runtime\hysteria_config.yaml"
  ${EndIf}

  ; 3. Purge legacy v2.0.0 WinUI 3 payload left inside %LOCALAPPDATA%\BusterVPN\ (preserving user data).
  Call CleanLegacyLocalAppData

  ; 4. Cleanly remove previous installation binaries/folders from $INSTDIR and any legacy install paths.
  Push "$INSTDIR"
  Call CleanOldInstallDir

  ${If} $PREV_INSTALL_DIR != ""
    Push "$PREV_INSTALL_DIR"
    Call CleanOldInstallDir
  ${EndIf}

  Push "$PROGRAMFILES64\BusterVPN"
  Call CleanOldInstallDir

  Push "$PROGRAMFILES\BusterVPN"
  Call CleanOldInstallDir

  Push "$LOCALAPPDATA\Programs\BusterVPN"
  Call CleanOldInstallDir

  ; Remove duplicate/stale uninstall registry keys and legacy Run entry
  !insertmacro _PurgeUninstallRegKeys
  DeleteRegValue HKCU "Software\Microsoft\Windows\CurrentVersion\Run" "${APP_NAME}"

  ; 5. Copy fresh staged v2.1 application payload (excluding debug/dev/log artifacts).
  SetOutPath "$INSTDIR"
  File /r /x *.pdb /x *.lib /x *.exp /x *.winmd /x *.iobj /x *.ipdb /x *.log "${STAGE_DIR}\*.*"

  ; 6. Register (or update binPath) and start BusterVPNService cleanly.
  DetailPrint "Регистрация и запуск службы ${SERVICE_NAME}..."
  ${If} ${FileExists} "$INSTDIR\busterctl.exe"
    nsExec::ExecToLog '"$INSTDIR\busterctl.exe" service install'
    Pop $0
    nsExec::Exec 'sc.exe config ${SERVICE_NAME} binPath= "\"$INSTDIR\buster-service.exe\"" start= auto DisplayName= "BusterVPN Background Service"'
    Pop $0
    nsExec::ExecToLog '"$INSTDIR\busterctl.exe" service start'
    Pop $0
    ${If} $0 != 0
      nsExec::Exec 'sc.exe start ${SERVICE_NAME}'
      Pop $0
    ${EndIf}
  ${ElseIf} ${FileExists} "$INSTDIR\buster-service.exe"
    nsExec::Exec 'sc.exe create ${SERVICE_NAME} binPath= "\"$INSTDIR\buster-service.exe\"" start= auto DisplayName= "BusterVPN Background Service"'
    Pop $0
    nsExec::Exec 'sc.exe config ${SERVICE_NAME} binPath= "\"$INSTDIR\buster-service.exe\"" start= auto DisplayName= "BusterVPN Background Service"'
    Pop $0
    nsExec::Exec 'sc.exe start ${SERVICE_NAME}'
    Pop $0
  ${EndIf}

  ; If autostart Task Scheduler task already exists, update its target to the new $INSTDIR\BusterVPN.exe.
  nsExec::Exec 'schtasks.exe /Query /TN "${APP_NAME}"'
  Pop $0
  ${If} $0 == 0
    nsExec::Exec 'schtasks.exe /Create /TN "${APP_NAME}" /TR "\"$INSTDIR\${APP_EXE}\" --minimized" /SC ONLOGON /RL HIGHEST /F'
    Pop $0
  ${EndIf}

  ; 7. Remove all stale Start Menu / Desktop shortcuts across BOTH user & all-users contexts,
  ;    then create a SINGLE flat Start Menu shortcut and Desktop shortcut with explicit icon index 0.
  !insertmacro _CleanAllShortcuts
  SetShellVarContext all
  CreateShortCut "$SMPROGRAMS\${APP_NAME}.lnk" "$INSTDIR\${APP_EXE}" "" "$INSTDIR\${APP_EXE}" 0
  CreateShortCut "$DESKTOP\${APP_NAME}.lnk" "$INSTDIR\${APP_EXE}" "" "$INSTDIR\${APP_EXE}" 0

  ; 8. Write uninstaller and canonical 64-bit Add/Remove Programs metadata.
  WriteUninstaller "$INSTDIR\Uninstall.exe"
  SetRegView 64
  WriteRegStr HKLM "${UNINSTALL_REG_KEY}" "DisplayName" "${APP_NAME}"
  WriteRegStr HKLM "${UNINSTALL_REG_KEY}" "DisplayVersion" "${APP_VERSION}"
  WriteRegStr HKLM "${UNINSTALL_REG_KEY}" "Publisher" "${APP_PUBLISHER}"
  WriteRegStr HKLM "${UNINSTALL_REG_KEY}" "InstallLocation" "$INSTDIR"
  WriteRegStr HKLM "${UNINSTALL_REG_KEY}" "DisplayIcon" "$INSTDIR\${APP_EXE},0"
  WriteRegStr HKLM "${UNINSTALL_REG_KEY}" "UninstallString" '"$INSTDIR\Uninstall.exe"'
  WriteRegStr HKLM "${UNINSTALL_REG_KEY}" "QuietUninstallString" '"$INSTDIR\Uninstall.exe" /S'
  WriteRegDWORD HKLM "${UNINSTALL_REG_KEY}" "NoModify" 1
  WriteRegDWORD HKLM "${UNINSTALL_REG_KEY}" "NoRepair" 1

  ; 9. Refresh Windows shell icon cache so crisp v2.1 icons appear immediately.
  !insertmacro _RefreshShellIconCache
SectionEnd

Section "Uninstall"
  ; Stop and uninstall background service cleanly. NEVER delete %LOCALAPPDATA%\BusterVPN\ user data.
  DetailPrint "Остановка и удаление службы ${SERVICE_NAME}..."
  ${If} ${FileExists} "$INSTDIR\busterctl.exe"
    nsExec::ExecToLog '"$INSTDIR\busterctl.exe" service stop'
    Pop $0
    Sleep 800
    nsExec::ExecToLog '"$INSTDIR\busterctl.exe" service uninstall'
    Pop $0
    Sleep 800
  ${Else}
    nsExec::Exec 'sc.exe stop ${SERVICE_NAME}'
    Pop $0
    Sleep 1000
    nsExec::Exec 'sc.exe delete ${SERVICE_NAME}'
    Pop $0
  ${EndIf}
  nsExec::Exec 'taskkill /F /IM ${APP_EXE} /IM buster-app.exe /IM BusterVPN.WinUI.exe /IM buster-service.exe /IM busterctl.exe /IM RestartAgent.exe /IM sing-box.exe /IM xray.exe /IM hysteria.exe /T'
  Pop $0
  Sleep 500

  ; Remove shortcuts across both current and all-users contexts
  !insertmacro _CleanAllShortcuts

  ; Remove uninstall registry entries, legacy Run entry, and autostart task
  !insertmacro _PurgeUninstallRegKeys
  DeleteRegValue HKCU "Software\Microsoft\Windows\CurrentVersion\Run" "${APP_NAME}"
  nsExec::Exec 'schtasks.exe /Delete /TN "${APP_NAME}" /F'
  Pop $0

  ; Remove installed files and directory (preserving %LOCALAPPDATA%\BusterVPN\ profiles/subscriptions/settings)
  RMDir /r "$INSTDIR\assets"
  RMDir /r "$INSTDIR\cores"
  Delete "$INSTDIR\Uninstall.exe"
  RMDir /r "$INSTDIR"

  !insertmacro _RefreshShellIconCache
SectionEnd
