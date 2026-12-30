; installer.nsi
; Universal Windows Installer (64-bit + 32-bit) for ASUS A42F / ATK0100 Fn Listener
; Built with NSIS 3.x (MUI2, Unicode, HiDPI Manifest, Custom Fluent Bitmaps, LZMA)

Unicode True
SetCompressor /SOLID lzma
ManifestDPIAware true
ManifestSupportedOS all
InstProgressFlags smooth

!include "MUI2.nsh"
!include "x64.nsh"
!include "FileFunc.nsh"

!define APP_NAME        "ASUS Fn Listener"
!define APP_EXE         "AsusFnListener.exe"
!define APP_VERSION     "1.2.0"
!define APP_PUBLISHER   "MCrganMan / ASUS ATK0100 Fn Utility"
!define APP_REPO_URL    "https://github.com/MCrganMan/asus-a42-k42_hotkeystuff"
!define APP_REG_RUN     "Software\Microsoft\Windows\CurrentVersion\Run"
!define APP_REG_RUN_VAL "AsusFnListener"
!define APP_REG_UNINST  "Software\Microsoft\Windows\CurrentVersion\Uninstall\AsusFnListener"
!define APP_WND_CLASS   "AsusFnListenerTopWnd"

Name "${APP_NAME} ${APP_VERSION}"
OutFile "AsusFnListenerSetup.exe"
InstallDir "$PROGRAMFILES\${APP_NAME}"
RequestExecutionLevel admin
ShowInstDetails nevershow
ShowUninstDetails nevershow
BrandingText " "

; Version info metadata on the installer .exe
VIProductVersion "1.2.0.0"
VIAddVersionKey "ProductName" "${APP_NAME}"
VIAddVersionKey "FileDescription" "${APP_NAME} Universal Setup (64-bit / 32-bit)"
VIAddVersionKey "FileVersion" "${APP_VERSION}"
VIAddVersionKey "ProductVersion" "${APP_VERSION}"
VIAddVersionKey "CompanyName" "${APP_PUBLISHER}"
VIAddVersionKey "LegalCopyright" "Uses official ASUS-signed ATK0100 driver package"

; ---- Modern UI 2 Fluent Visual Styling ----
!define MUI_ABORTWARNING
!define MUI_ICON "asus_fn.ico"
!define MUI_UNICON "asus_fn.ico"
!define MUI_BGCOLOR "FFFFFF"

!define MUI_HEADERIMAGE
!define MUI_HEADERIMAGE_RIGHT
!define MUI_HEADERIMAGE_BITMAP "wizard_header.bmp"
!define MUI_HEADERIMAGE_UNBITMAP "wizard_header.bmp"
!define MUI_HEADER_TRANSPARENT_TEXT

!define MUI_WELCOMEFINISHPAGE_BITMAP "wizard_sidebar.bmp"
!define MUI_UNWELCOMEFINISHPAGE_BITMAP "wizard_sidebar.bmp"
!define MUI_WELCOMEPAGE_TITLE_3LINES
!define MUI_FINISHPAGE_TITLE_3LINES
!define MUI_COMPONENTSPAGE_SMALLDESC

!define MUI_WELCOMEPAGE_TITLE "Welcome to ${APP_NAME}"
!define MUI_WELCOMEPAGE_TEXT "Setup will install ${APP_NAME} v${APP_VERSION} for your ASUS laptop (ATK0100), set up automatic startup with Windows, and install the official ASUS-signed driver if needed.$\r$\n$\r$\nWhat you get:$\r$\n  • Silent System Tray app with zero console windows$\r$\n  • Native Windows flyouts (Volume, Brightness, Media, Project, Airplane Mode)$\r$\n  • Physical Wireless LED sync & Fn+F2 Airplane Mode$\r$\n  • 100% official ASUS-signed ATK0100 driver — no unsigned drivers"

!define MUI_COMPONENTSPAGE_TEXT_TOP "Choose the components you want to install. Recommended options are pre-selected."
!define MUI_DIRECTORYPAGE_TEXT_TOP "Setup will install ${APP_NAME} into the folder below. Click Install to begin."
!define MUI_INSTFILESPAGE_FINISHHEADER_TEXT "Installation Complete"
!define MUI_INSTFILESPAGE_FINISHHEADER_SUBTEXT "${APP_NAME} is ready to use."

!define MUI_FINISHPAGE_TITLE "${APP_NAME} is Ready"
!define MUI_FINISHPAGE_TEXT "${APP_NAME} has been installed and configured to start automatically whenever Windows boots.$\r$\n$\r$\nLook for the blue Fn icon in your System Tray (right-click it anytime for settings or Wireless LED diagnostics)."
!define MUI_FINISHPAGE_RUN
!define MUI_FINISHPAGE_RUN_TEXT "Launch ${APP_NAME} now"
!define MUI_FINISHPAGE_RUN_FUNCTION "LaunchAppUnelevated"
!define MUI_FINISHPAGE_LINK "Visit project on GitHub"
!define MUI_FINISHPAGE_LINK_LOCATION "${APP_REPO_URL}"

; Installer pages
!insertmacro MUI_PAGE_WELCOME
!insertmacro MUI_PAGE_COMPONENTS
!insertmacro MUI_PAGE_DIRECTORY
!insertmacro MUI_PAGE_INSTFILES
!insertmacro MUI_PAGE_FINISH

; Uninstaller pages
!insertmacro MUI_UNPAGE_WELCOME
!insertmacro MUI_UNPAGE_CONFIRM
!insertmacro MUI_UNPAGE_INSTFILES
!insertmacro MUI_UNPAGE_FINISH

!insertmacro MUI_LANGUAGE "English"

; ---- Helper: Gracefully stop any running ASUS Fn Listener instance ----

!macro STOP_RUNNING_INSTANCE un
Function ${un}StopRunningApp
  ; Send WM_CLOSE (0x0010) to our hidden controller window class
  FindWindow $0 "${APP_WND_CLASS}" ""
  ${If} $0 != 0
    SendMessage $0 0x0010 0 0
    Sleep 600
  ${EndIf}
  ; Fallback: ensure the target binary is not locked before replacing/removing
  nsExec::ExecToStack '"$SYSDIR\taskkill.exe" /F /IM ${APP_EXE}'
  Pop $1
  Pop $2
  Sleep 200
FunctionEnd
!macroend

!insertmacro STOP_RUNNING_INSTANCE ""
!insertmacro STOP_RUNNING_INSTANCE "un."

; ---- Init callbacks (select native 64-bit Program Files & Registry on x64 Windows) ----

Function .onInit
  ${If} ${RunningX64}
    SetRegView 64
    ${If} $INSTDIR == "$PROGRAMFILES\${APP_NAME}"
      StrCpy $INSTDIR "$PROGRAMFILES64\${APP_NAME}"
    ${EndIf}
  ${Else}
    SetRegView 32
  ${EndIf}

  ; Preserve previous installation directory on upgrades
  ReadRegStr $0 HKLM "${APP_REG_UNINST}" "InstallLocation"
  ${If} $0 != ""
    StrCpy $INSTDIR $0
  ${EndIf}
FunctionEnd

Function un.onInit
  ${If} ${RunningX64}
    SetRegView 64
  ${Else}
    SetRegView 32
  ${EndIf}
FunctionEnd

; Launch unelevated via explorer.exe so tray icon & Windows shell flyouts run at Medium IL
Function LaunchAppUnelevated
  Exec '"$WINDIR\explorer.exe" "$INSTDIR\${APP_EXE}"'
FunctionEnd

; ---- Installer Sections ----

Section "${APP_NAME} (Required)" SecCore
  SectionIn RO

  DetailPrint "Stopping any running instance of ${APP_NAME}..."
  Call StopRunningApp

  SetOutPath "$INSTDIR"
  ${If} ${RunningX64}
    DetailPrint "Detected 64-bit Windows - installing 64-bit binary..."
    File "/oname=${APP_EXE}" "asus_fn_listener_x64.exe"
  ${Else}
    DetailPrint "Detected 32-bit Windows - installing 32-bit binary..."
    File "/oname=${APP_EXE}" "asus_fn_listener_x86.exe"
  ${EndIf}

  File "README.md"
  WriteUninstaller "$INSTDIR\Uninstall.exe"

  ; Compute installed size in KB for Windows Apps & Features
  ${GetSize} "$INSTDIR" "/S=0K" $0 $1 $2
  IntFmt $0 "0x%08X" $0

  ; Register in Windows Installed Apps / Add or Remove Programs
  WriteRegStr   HKLM "${APP_REG_UNINST}" "DisplayName" "${APP_NAME}"
  WriteRegStr   HKLM "${APP_REG_UNINST}" "DisplayVersion" "${APP_VERSION}"
  WriteRegStr   HKLM "${APP_REG_UNINST}" "Publisher" "${APP_PUBLISHER}"
  WriteRegStr   HKLM "${APP_REG_UNINST}" "URLInfoAbout" "${APP_REPO_URL}"
  WriteRegStr   HKLM "${APP_REG_UNINST}" "DisplayIcon" "$INSTDIR\${APP_EXE},0"
  WriteRegStr   HKLM "${APP_REG_UNINST}" "InstallLocation" "$INSTDIR"
  WriteRegStr   HKLM "${APP_REG_UNINST}" "UninstallString" '"$INSTDIR\Uninstall.exe"'
  WriteRegStr   HKLM "${APP_REG_UNINST}" "QuietUninstallString" '"$INSTDIR\Uninstall.exe" /S'
  WriteRegDWORD HKLM "${APP_REG_UNINST}" "NoModify" 1
  WriteRegDWORD HKLM "${APP_REG_UNINST}" "NoRepair" 1
  WriteRegDWORD HKLM "${APP_REG_UNINST}" "EstimatedSize" $0
SectionEnd

Section "Official Signed ASUS ATK0100 Driver" SecDriver
  DetailPrint "Installing/verifying official ASUS-signed ATK0100 ACPI driver..."
  nsExec::ExecToLog '"$INSTDIR\${APP_EXE}" --install-driver-only'
  Pop $0
  DetailPrint "ATK0100 driver setup returned: $0"
SectionEnd

Section "Start automatically with Windows" SecAutostart
  DetailPrint "Configuring automatic startup with Windows..."
  ; Clean any old per-user Run entry from manual portable runs to avoid duplicates
  DeleteRegValue HKCU "${APP_REG_RUN}" "${APP_REG_RUN_VAL}"
  ; Write system-wide Run entry (works for all accounts; synced with tray menu checkbox)
  WriteRegStr HKLM "${APP_REG_RUN}" "${APP_REG_RUN_VAL}" '"$INSTDIR\${APP_EXE}"'
SectionEnd

Section "Start Menu Shortcuts" SecStartMenu
  SetShellVarContext all
  CreateDirectory "$SMPROGRAMS\${APP_NAME}"
  CreateShortcut  "$SMPROGRAMS\${APP_NAME}\${APP_NAME}.lnk" "$INSTDIR\${APP_EXE}" "" "$INSTDIR\${APP_EXE}" 0
  CreateShortcut  "$SMPROGRAMS\${APP_NAME}\Uninstall ${APP_NAME}.lnk" "$INSTDIR\Uninstall.exe" "" "$INSTDIR\Uninstall.exe" 0
SectionEnd

; Component descriptions
!insertmacro MUI_FUNCTION_DESCRIPTION_BEGIN
  !insertmacro MUI_DESCRIPTION_TEXT ${SecCore} "Installs the ${APP_NAME} background tray application (automatically selects 64-bit or 32-bit for your Windows)."
  !insertmacro MUI_DESCRIPTION_TEXT ${SecDriver} "Installs the embedded official ASUS-signed ATK0100 ACPI driver so Fn keys and Wireless LED work without unsigned drivers."
  !insertmacro MUI_DESCRIPTION_TEXT ${SecAutostart} "Automatically starts ${APP_NAME} silently in the System Tray whenever Windows boots."
  !insertmacro MUI_DESCRIPTION_TEXT ${SecStartMenu} "Adds shortcuts for ${APP_NAME} and its Uninstaller to the Start Menu."
!insertmacro MUI_FUNCTION_DESCRIPTION_END

; ---- Uninstaller Section ----

Section "Uninstall"
  DetailPrint "Stopping ${APP_NAME}..."
  Call un.StopRunningApp

  ; Remove autostart entries (both HKLM native/32-bit and HKCU)
  DeleteRegValue HKLM "${APP_REG_RUN}" "${APP_REG_RUN_VAL}"
  DeleteRegValue HKCU "${APP_REG_RUN}" "${APP_REG_RUN_VAL}"
  ${If} ${RunningX64}
    SetRegView 32
    DeleteRegValue HKLM "${APP_REG_RUN}" "${APP_REG_RUN_VAL}"
    SetRegView 64
  ${EndIf}

  ; Remove Start Menu shortcuts
  SetShellVarContext all
  Delete "$SMPROGRAMS\${APP_NAME}\${APP_NAME}.lnk"
  Delete "$SMPROGRAMS\${APP_NAME}\Uninstall ${APP_NAME}.lnk"
  RMDir  "$SMPROGRAMS\${APP_NAME}"

  ; Remove installed files
  Delete "$INSTDIR\${APP_EXE}"
  Delete "$INSTDIR\README.md"
  Delete "$INSTDIR\Uninstall.exe"
  RMDir  "$INSTDIR"

  ; Remove Windows Apps & Features entry
  DeleteRegKey HKLM "${APP_REG_UNINST}"
SectionEnd
