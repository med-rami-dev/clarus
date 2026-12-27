; Installer hooks for Clarus (Tauri's NSIS installer).
;
; 1. Uninstalling (not updating) also removes the startup entry's on/off switch.
; 2. VB-CABLE, the virtual mic: when it isn't installed yet, the installer offers to
;    install VB-Audio's own package, shipped unchanged in $INSTDIR\vbcable (see
;    tools\vbcable.ps1). Windows asks for permission, because it's a driver. Silent
;    runs (updates) never install it: Clarus itself offers it then.
;    Uninstalling Clarus leaves VB-CABLE installed; VB-Audio's own setup removes it.

Var ClarusCable
Var ClarusCableLog

; Writes one line to %LOCALAPPDATA%\Clarus\logs\vbcable-install.log (Clarus:
; Settings > Reset > Open log folder), and to the installer's details.
!macro CLARUS_CABLE_LOG text
  DetailPrint "${text}"
  FileWrite $ClarusCableLog "${text}$\r$\n"
!macroend

; Is VB-CABLE installed? Looks for what Windows shows once it is: a recording
; device whose driver is "VB-Audio Virtual Cable" (the regular VB-CABLE: the
; A+B and C+D cables are "VB-Audio Cable A/B..."). Before 1.7.17 this looked for
; the driver file in System32\drivers, where newer VB-CABLE packs don't put it,
; so a VB-CABLE that had installed fine was reported as failed.
Function ClarusFindVbCable
  StrCpy $ClarusCable 0
  SetRegView 64
  StrCpy $R5 0
  clarus_find_loop:
    EnumRegKey $R6 HKLM "SOFTWARE\Microsoft\Windows\CurrentVersion\MMDevices\Audio\Capture" $R5
    StrCmp $R6 "" clarus_find_done
    IntOp $R5 $R5 + 1
    ReadRegStr $R4 HKLM "SOFTWARE\Microsoft\Windows\CurrentVersion\MMDevices\Audio\Capture\$R6\Properties" "{b3f8fa53-0004-438e-9003-51a46e139bfc},6"
    StrCmp $R4 "VB-Audio Virtual Cable" 0 clarus_find_loop
    ReadRegDWORD $R4 HKLM "SOFTWARE\Microsoft\Windows\CurrentVersion\MMDevices\Audio\Capture\$R6" "DeviceState"
    ; 1 = active, 4 = not present (left over from an uninstalled copy)
    IntCmp $R4 4 clarus_find_loop
    StrCpy $ClarusCable 1
  clarus_find_done:
  SetRegView lastused
FunctionEnd

!macro CLARUS_INSTALL_VBCABLE
  CreateDirectory "$LOCALAPPDATA\Clarus\logs"
  FileOpen $ClarusCableLog "$LOCALAPPDATA\Clarus\logs\vbcable-install.log" w
  Call ClarusFindVbCable
  ${If} $ClarusCable == 1
    !insertmacro CLARUS_CABLE_LOG "VB-CABLE is already installed"
  ${Else}
    StrCpy $R7 ""
    ${If} ${RunningX64}
    ${AndIf} ${FileExists} "$INSTDIR\vbcable\VBCABLE_Setup_x64.exe"
      StrCpy $R7 "$INSTDIR\vbcable\VBCABLE_Setup_x64.exe"
    ${ElseIf} ${FileExists} "$INSTDIR\vbcable\VBCABLE_Setup.exe"
      StrCpy $R7 "$INSTDIR\vbcable\VBCABLE_Setup.exe"
    ${EndIf}
    ${If} $R7 == ""
      !insertmacro CLARUS_CABLE_LOG "VB-CABLE isn't installed, and this installer has no VB-CABLE setup in $INSTDIR\vbcable"
    ${ElseIf} ${Silent}
      !insertmacro CLARUS_CABLE_LOG "VB-CABLE isn't installed; silent install (an update), so it's left to Clarus"
    ${Else}
      MessageBox MB_YESNO|MB_ICONQUESTION "Clarus sends your voice to games and Discord through a virtual mic.$\r$\n$\r$\nVirtual mic powered by VB-CABLE, a donationware by VB-Audio. All participations are welcome: www.vb-cable.com$\r$\n$\r$\nInstall VB-CABLE now? Windows asks for permission, because it's an audio driver." IDNO clarus_cable_declined
      !insertmacro CLARUS_CABLE_LOG "Installing VB-CABLE with $R7 -i -h"
      ; Through PowerShell, so Windows' permission prompt appears and VB-Audio's
      ; setup's own exit code comes back (1223 = the prompt was turned down)
      nsExec::Exec `"$SYSDIR\WindowsPowerShell\v1.0\powershell.exe" -NoProfile -NonInteractive -ExecutionPolicy Bypass -Command "try { $$p = Start-Process -FilePath '$R7' -ArgumentList '-i','-h' -Verb RunAs -Wait -PassThru; exit $$p.ExitCode } catch { exit 1223 }"`
      Pop $R3
      !insertmacro CLARUS_CABLE_LOG "VB-CABLE setup returned: $R3"
      ; Windows can take a few seconds to show the new device: look for up to 20 s
      StrCpy $R2 0
      ${Do}
        Call ClarusFindVbCable
        ${If} $ClarusCable == 1
          ${Break}
        ${EndIf}
        Sleep 1000
        IntOp $R2 $R2 + 1
      ${LoopUntil} $R2 >= 20
      ${If} $ClarusCable == 1
        !insertmacro CLARUS_CABLE_LOG "VB-CABLE is installed: CABLE Output is in Windows' recording devices"
        MessageBox MB_OK|MB_ICONINFORMATION "VB-CABLE is installed. If CABLE Output doesn't show up in a game or app yet, restart Windows."
      ${ElseIf} $R3 == "1223"
        !insertmacro CLARUS_CABLE_LOG "Windows' permission prompt was turned down; nothing was installed"
        MessageBox MB_OK|MB_ICONINFORMATION "VB-CABLE wasn't installed, because Windows' permission prompt was turned down. You can install it later from Clarus: Settings > Virtual mic."
      ${Else}
        !insertmacro CLARUS_CABLE_LOG "CABLE Output didn't show up within 20 seconds"
        MessageBox MB_OK|MB_ICONEXCLAMATION "VB-CABLE's setup ran, but the virtual mic (CABLE Output) hasn't shown up yet. Restart Windows and check again. If it's still missing, install it from Clarus: Settings > Virtual mic, or from www.vb-cable.com."
      ${EndIf}
      Goto clarus_cable_done
      clarus_cable_declined:
      !insertmacro CLARUS_CABLE_LOG "VB-CABLE install declined in the installer"
    ${EndIf}
  ${EndIf}
  clarus_cable_done:
  FileClose $ClarusCableLog
!macroend

!macro NSIS_HOOK_POSTINSTALL
  !insertmacro CLARUS_INSTALL_VBCABLE
!macroend

!macro NSIS_HOOK_POSTUNINSTALL
  ${If} $UpdateMode <> 1
    DeleteRegValue HKCU "Software\Microsoft\Windows\CurrentVersion\Explorer\StartupApproved\Run" "Clarus"
  ${EndIf}
!macroend
