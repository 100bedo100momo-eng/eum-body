; EUM Emulator - NSIS installer.
; Goals: small, no bundled junk, clean uninstall, signature-ready.
; Build:  makensis /DVERSION=0.1.0 /DOUTDIR=..\dist installer\eum.nsi
; Sign:   signtool sign /fd SHA256 /tr http://timestamp.digicert.com /td SHA256 eum-setup.exe

Unicode true
!include "MUI2.nsh"
!include "LogicLib.nsh"
!include "x64.nsh"

!ifndef VERSION
  !define VERSION "0.1.0"
!endif
!ifndef OUTDIR
  !define OUTDIR "..\dist"
!endif

!define APP_NAME "EUM"
!define APP_EXE "eum_ui.exe"
!define PUBLISHER "EUM Project"
!define REGKEY "Software\Microsoft\Windows\CurrentVersion\Uninstall\EUM"

Name "${APP_NAME} ${VERSION}"
OutFile "${OUTDIR}\eum-setup-${VERSION}.exe"
InstallDir "$PROGRAMFILES64\EUM"
InstallDirRegKey HKLM "Software\EUM" "InstallDir"
RequestExecutionLevel admin
SetCompressor /SOLID lzma
SetCompressorDictSize 32

VIProductVersion "0.1.0.0"
VIAddVersionKey "ProductName" "${APP_NAME}"
VIAddVersionKey "CompanyName" "${PUBLISHER}"
VIAddVersionKey "FileDescription" "${APP_NAME} Android VM"
VIAddVersionKey "FileVersion" "${VERSION}"
VIAddVersionKey "LegalCopyright" "QEMU is GPLv2 - full source is shipped in SOURCE/ and offered at https://example.invalid/eum/source"

!define MUI_ABORTWARNING
!define MUI_WELCOMEPAGE_TITLE "EUM ${VERSION}"
!define MUI_WELCOMEPAGE_TEXT "EUM is a low-latency Android VM for Windows.$\r$\n$\r$\nNo ads. No telemetry. No game modifications.$\r$\n$\r$\nPUBG Mobile is a trademark of Tencent; EUM is not affiliated with Tencent and does not hide that it is an emulator."
!insertmacro MUI_PAGE_WELCOME
!insertmacro MUI_PAGE_COMPONENTS
!insertmacro MUI_PAGE_DIRECTORY
!insertmacro MUI_PAGE_INSTFILES
!insertmacro MUI_PAGE_FINISH

!insertmacro MUI_UNPAGE_CONFIRM
!insertmacro MUI_UNPAGE_INSTFILES

!insertmacro MUI_LANGUAGE "English"
!insertmacro MUI_LANGUAGE "Arabic"

Section "EUM core (required)" SEC_CORE
  SectionIn RO
  SetOutPath "$INSTDIR"
  ; Binaries ------------------------------------------------------------
  File "${OUTDIR}\app\eum_ui.exe"
  File "${OUTDIR}\app\eum.exe"
  File "${OUTDIR}\app\*.dll"
  SetOutPath "$INSTDIR\qemu"
  File "${OUTDIR}\app\qemu\*.*"
  SetOutPath "$INSTDIR\licenses"
  File "${OUTDIR}\licenses\*.*"

  ; Registry / uninstaller ----------------------------------------------
  WriteRegStr HKLM "Software\EUM" "InstallDir" "$INSTDIR"
  WriteRegStr HKLM "Software\EUM" "Version" "${VERSION}"
  WriteRegStr HKLM "${REGKEY}" "DisplayName" "${APP_NAME}"
  WriteRegStr HKLM "${REGKEY}" "DisplayVersion" "${VERSION}"
  WriteRegStr HKLM "${REGKEY}" "Publisher" "${PUBLISHER}"
  WriteRegStr HKLM "${REGKEY}" "UninstallString" '"$INSTDIR\uninstall.exe"'
  WriteRegStr HKLM "${REGKEY}" "NoModify" "1"
  WriteRegStr HKLM "${REGKEY}" "NoRepair" "1"
  WriteRegDWORD HKLM "${REGKEY}" "EstimatedSize" 1200

  WriteUninstaller "$INSTDIR\uninstall.exe"

  CreateDirectory "$SMPROGRAMS\EUM"
  CreateShortcut "$SMPROGRAMS\EUM\EUM.lnk" "$INSTDIR\${APP_EXE}"
  CreateShortcut "$SMPROGRAMS\EUM\Uninstall.lnk" "$INSTDIR\uninstall.exe"
  CreateShortcut "$DESKTOP\EUM.lnk" "$INSTDIR\${APP_EXE}"
SectionEnd

Section "System image (Android 11, ~700 MB)" SEC_IMAGE
  ; Only shipped when the image license allows redistribution. When it does
  ; not (see docs/03-image-build.md), this section is replaced by an importer
  ; that asks the user to select an image they obtained themselves.
  SetOutPath "$INSTDIR\images"
  File "${OUTDIR}\images\system.qcow2"
SectionEnd

Section "Visual C++ runtime" SEC_VCRT
  SetOutPath "$TEMP\eum"
  File "${OUTDIR}\redist\VC_redist.x64.exe"
  ExecWait '"$TEMP\eum\VC_redist.x64.exe" /install /quiet /norestart'
  Delete "$TEMP\eum\VC_redist.x64.exe"
  RMDir "$TEMP\eum"
SectionEnd

!insertmacro MUI_FUNCTION_DESCRIPTION_BEGIN
  !insertmacro MUI_DESCRIPTION_TEXT ${SEC_CORE} "The emulator, its core libraries and the QEMU build."
  !insertmacro MUI_DESCRIPTION_TEXT ${SEC_IMAGE} "A minimal Android system image. Skip it to import your own."
  !insertmacro MUI_DESCRIPTION_TEXT ${SEC_VCRT} "Required by the Qt runtime."
!insertmacro MUI_FUNCTION_DESCRIPTION_END

Function .onInit
  ${IfNot} ${RunningX64}
    MessageBox MB_ICONSTOP "EUM requires 64-bit Windows 10 (2004+) or Windows 11."
    Abort
  ${EndIf}
  SetRegView 64

  ; Detect a running instance: installing over a live VM corrupts the overlay.
  FindWindow $0 "EUM" ""
  ${If} $0 != 0
    MessageBox MB_ICONSTOP "Close EUM (and any running instance) before installing."
    Abort
  ${EndIf}
FunctionEnd

Section "Uninstall"
  ; Kill leftovers, then remove program files.
  ExecWait 'taskkill /IM ${APP_EXE} /F'
  ExecWait 'taskkill /IM qemu-system-x86_64.exe /F'

  Delete "$INSTDIR\uninstall.exe"
  RMDir /r "$INSTDIR\qemu"
  RMDir /r "$INSTDIR\licenses"
  Delete "$INSTDIR\*.exe"
  Delete "$INSTDIR\*.dll"
  RMDir "$INSTDIR"

  Delete "$SMPROGRAMS\EUM\EUM.lnk"
  Delete "$SMPROGRAMS\EUM\Uninstall.lnk"
  RMDir "$SMPROGRAMS\EUM"
  Delete "$DESKTOP\EUM.lnk"

  DeleteRegKey HKLM "${REGKEY}"
  DeleteRegKey HKLM "Software\EUM"

  ; User data: images and profiles are large and personal -> ask.
  MessageBox MB_YESNO|MB_ICONQUESTION \
    "Also delete your images, snapshots and key-mapping profiles?$\r$\n($LOCALAPPDATA\EUM)" \
    IDNO KeepUserData
  RMDir /r "$LOCALAPPDATA\EUM"
  KeepUserData:
SectionEnd
