!macro customInit
  ; 1. Stop BusterVPNService cleanly before replacing binaries
  nsExec::Exec 'sc.exe stop BusterVPNService'
  Sleep 1500

  ; 2. Terminate running client/legacy processes (never touch user data files)
  nsExec::Exec 'taskkill /F /IM buster-app.exe /IM BusterVPN.exe /IM BusterVPN.WinUI.exe /IM buster-service.exe /IM sing-box.exe /IM xray.exe /IM hysteria.exe /T'
  Sleep 500

  ; 3. Wipe stale WebView2 caches (obsolete once WinUI 3 replaces Tauri)
  RMDir /r "$LOCALAPPDATA\BusterVPN\EBWebView"
  RMDir /r "$LOCALAPPDATA\app.bustervpn.client\EBWebView"

  ; 4. Clean legacy logs/temp/journals and legacy core binaries ONLY
  ; CRITICAL: Never delete profiles.dat, subscriptions.dat, settings.json, or xray.exe
  Delete "$LOCALAPPDATA\BusterVPN\*.log"
  Delete "$LOCALAPPDATA\BusterVPN\*.txt"
  Delete "$LOCALAPPDATA\BusterVPN\*.config"
  Delete "$LOCALAPPDATA\BusterVPN\*.xml"
  Delete "$LOCALAPPDATA\BusterVPN\*.tmp"
  Delete "$LOCALAPPDATA\BusterVPN\*.bak"
  Delete "$LOCALAPPDATA\BusterVPN\session.json"
  Delete "$LOCALAPPDATA\BusterVPN\proxy_journal.json"
  Delete "$LOCALAPPDATA\BusterVPN\killswitch_journal.json"
  Delete "$LOCALAPPDATA\BusterVPN\runtime\hysteria.exe"
  Delete "$LOCALAPPDATA\BusterVPN\runtime\geoip.dat"
  Delete "$LOCALAPPDATA\BusterVPN\runtime\geosite.dat"
  Delete "$LOCALAPPDATA\BusterVPN\runtime\hysteria_config.yaml"
!macroend

!macro customInstall
  ; 5. If legacy Inno Setup uninstaller exists in $INSTDIR or Program Files, execute it silently
  ${If} ${FileExists} "$INSTDIR\unins000.exe"
    ExecWait '"$INSTDIR\unins000.exe" /VERYSILENT /SUPPRESSMSGBOXES /NORESTART'
    Sleep 1000
  ${EndIf}
  ${If} ${FileExists} "$PROGRAMFILES64\BusterVPN\unins000.exe"
    ExecWait '"$PROGRAMFILES64\BusterVPN\unins000.exe" /VERYSILENT /SUPPRESSMSGBOXES /NORESTART'
    Sleep 1000
  ${EndIf}

  ; 6. Clean Inno Setup uninstall registry entries
  DeleteRegKey HKLM "Software\Microsoft\Windows\CurrentVersion\Uninstall\BusterVPN_is1"
  DeleteRegKey HKCU "Software\Microsoft\Windows\CurrentVersion\Uninstall\BusterVPN_is1"
  DeleteRegKey HKLM "Software\WOW6432Node\Microsoft\Windows\CurrentVersion\Uninstall\BusterVPN_is1"
  DeleteRegKey HKLM "Software\Microsoft\Windows\CurrentVersion\Uninstall\BusterVPN"
  DeleteRegKey HKCU "Software\Microsoft\Windows\CurrentVersion\Uninstall\BusterVPN"

  ; 7. Purge legacy .NET 8 / C# binaries and obsolete core files from $INSTDIR and ProgramData
  Delete "$INSTDIR\BusterVPN.deps.json"
  Delete "$INSTDIR\BusterVPN.runtimeconfig.json"
  Delete "$INSTDIR\*.deps.json"
  Delete "$INSTDIR\*.runtimeconfig.json"
  Delete "$INSTDIR\*.pdb"
  Delete "$INSTDIR\unins000.*"
  Delete "$INSTDIR\wpfgfx_cor3.dll"
  Delete "$INSTDIR\PresentationNative_cor3.dll"
  Delete "$INSTDIR\clr*.dll"
  Delete "$INSTDIR\coreclr.dll"
  Delete "$INSTDIR\System.*.dll"
  Delete "$INSTDIR\Microsoft.*.dll"
  Delete "$INSTDIR\mscordaccore.dll"
  Delete "$INSTDIR\mscorrc.dll"
  Delete "$INSTDIR\hostfxr.dll"
  Delete "$INSTDIR\hostpolicy.dll"
  Delete "$INSTDIR\cores\hysteria.exe"
  Delete "$INSTDIR\cores\geoip.dat"
  Delete "$INSTDIR\cores\geosite.dat"
  Delete "$INSTDIR\cores\hysteria_config.yaml"
  Delete "$LOCALAPPDATA\BusterVPN\runtime\hysteria.exe"
  Delete "$LOCALAPPDATA\BusterVPN\runtime\geoip.dat"
  Delete "$LOCALAPPDATA\BusterVPN\runtime\geosite.dat"
  Delete "$LOCALAPPDATA\BusterVPN\runtime\hysteria_config.yaml"
  Delete "$COMMONAPPDATA\BusterVPN\runtime\hysteria.exe"
  Delete "$COMMONAPPDATA\BusterVPN\runtime\geoip.dat"
  Delete "$COMMONAPPDATA\BusterVPN\runtime\geosite.dat"
  Delete "$COMMONAPPDATA\BusterVPN\runtime\hysteria_config.yaml"
  RMDir /r "$INSTDIR\runtimes"
!macroend

!macro customPostInstall
  ; 8. Register (or update binPath) and start background service
  ${If} ${FileExists} "$INSTDIR\buster-service.exe"
    nsExec::Exec 'sc.exe create BusterVPNService binPath= "\"$INSTDIR\buster-service.exe\"" start= auto DisplayName= "BusterVPN Background Service"'
    nsExec::Exec 'sc.exe config BusterVPNService binPath= "\"$INSTDIR\buster-service.exe\"" start= auto'
    nsExec::Exec 'sc.exe start BusterVPNService'
  ${EndIf}
!macroend

!macro customPreUnInstall
  ; Stop and delete background service
  nsExec::Exec 'sc.exe stop BusterVPNService'
  Sleep 1000
  nsExec::Exec 'sc.exe delete BusterVPNService'
  nsExec::Exec 'taskkill /F /IM buster-service.exe /IM busterctl.exe /IM sing-box.exe /IM xray.exe /IM hysteria.exe /T'
!macroend

!macro customUnInstall
  ; Complete cleanup on explicit uninstallation
  RMDir /r "$LOCALAPPDATA\BusterVPN"
  RMDir /r "$LOCALAPPDATA\app.bustervpn.client"
  RMDir /r "$PROGRAMDATA\BusterVPN"
!macroend

!macro NSIS_HOOK_PREINSTALL
  !insertmacro customInit
  !insertmacro customInstall
!macroend

!macro NSIS_HOOK_POSTINSTALL
  !insertmacro customPostInstall
!macroend

!macro NSIS_HOOK_PREUNINSTALL
  !insertmacro customPreUnInstall
!macroend

!macro NSIS_HOOK_POSTUNINSTALL
  !insertmacro customUnInstall
!macroend
