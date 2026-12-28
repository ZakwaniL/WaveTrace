; 使用 UCRT64 的 64 位 NSIS 编译，供当前用户安装。
Unicode true
RequestExecutionLevel user
ManifestDPIAware true
SetCompressor /SOLID lzma
SetCompressorDictSize 32
CRCCheck force

!include "MUI2.nsh"
!include "LogicLib.nsh"
!include "x64.nsh"
!define HOME "https://github.com/ZakwaniL/WaveTrace"
!define REGKEY "Software\Microsoft\Windows\CurrentVersion\Uninstall\WaveTrace"
Name "WaveTrace ${VERSION}"
Caption "WaveTrace ${VERSION} 安装向导"
BrandingText "WaveTrace  ·  Windows x64"
OutFile "${OUTPUT}"
InstallDir "$LOCALAPPDATA\Programs\WaveTrace"
InstallDirRegKey HKCU "${REGKEY}" "InstallLocation"
VIProductVersion "${VERSION}.0"
VIAddVersionKey "ProductName" "WaveTrace"
VIAddVersionKey "FileDescription" "WaveTrace 安装程序"
VIAddVersionKey "CompanyName" "ZakwaniL"
VIAddVersionKey "LegalCopyright" "WaveTrace contributors"
VIAddVersionKey "FileVersion" "${VERSION}"
VIAddVersionKey "ProductVersion" "${VERSION}"

!define MUI_ICON "..\assets\wavetrace.ico"
!define MUI_UNICON "..\assets\wavetrace.ico"
!define MUI_ABORTWARNING
!define MUI_WELCOMEFINISHPAGE_BITMAP "sidebar.bmp"
!define MUI_WELCOMEFINISHPAGE_BITMAP_STRETCH FitControl
!define MUI_WELCOMEPAGE_TITLE "安装 WaveTrace ${VERSION}"
!define MUI_WELCOMEPAGE_TEXT "在终端收发串口数据、测量波形和查看三轴姿态。其他调试工具可以从工具箱固定到侧栏。$\r$\n$\r$\n本程序仅为当前用户安装，无需管理员权限。运行 WaveTrace 需要 Microsoft Edge WebView2 运行时。$\r$\n$\r$\n如已打开 WaveTrace，请先保存数据并退出，再继续安装。"
!insertmacro MUI_PAGE_WELCOME
!define MUI_PAGE_CUSTOMFUNCTION_LEAVE ValidateFolder
!insertmacro MUI_PAGE_DIRECTORY
!insertmacro MUI_PAGE_INSTFILES
!define MUI_FINISHPAGE_TITLE "WaveTrace 已安装"
!define MUI_FINISHPAGE_TEXT "你可以从开始菜单打开 WaveTrace。没有开发板时，进入「工具箱 → 录制与回放」查看电压跌落样例。"
!define MUI_FINISHPAGE_RUN "$INSTDIR\WaveTrace.exe"
!define MUI_FINISHPAGE_RUN_TEXT "启动 WaveTrace"
!define MUI_FINISHPAGE_SHOWREADME
!define MUI_FINISHPAGE_SHOWREADME_TEXT "创建桌面快捷方式"
!define MUI_FINISHPAGE_SHOWREADME_FUNCTION CreateDesktop
!define MUI_FINISHPAGE_SHOWREADME_NOTCHECKED
!define MUI_FINISHPAGE_LINK "查看使用说明"
!define MUI_FINISHPAGE_LINK_LOCATION "${HOME}#readme"
!insertmacro MUI_PAGE_FINISH
!insertmacro MUI_UNPAGE_CONFIRM
!insertmacro MUI_UNPAGE_INSTFILES
!insertmacro MUI_LANGUAGE "SimpChinese"

Function .onInit
    SetShellVarContext current
    SetRegView 64
    ${IfNot} ${RunningX64}
        MessageBox MB_OK|MB_ICONSTOP "WaveTrace 需要 64 位 Windows。" /SD IDOK
        SetErrorLevel 2
        Abort
    ${EndIf}
FunctionEnd

; 避免把运行库混入其他应用目录。已安装时只允许在原路径更新。
Function ValidateFolder
    ReadRegStr $0 HKCU "${REGKEY}" "InstallLocation"
    ${If} $0 != ""
    ${AndIf} ${FileExists} "$0\Uninstall.exe"
        ${If} $0 != $INSTDIR
            MessageBox MB_OK|MB_ICONEXCLAMATION "已安装在 $0。请使用原目录，或先卸载再更改位置。" /SD IDOK
            SetErrorLevel 2
            Abort
        ${EndIf}
    ${Else}
        FindFirst $1 $2 "$INSTDIR\*"
        ${DoWhile} $2 != ""
            ${If} $2 != "."
            ${AndIf} $2 != ".."
                FindClose $1
                MessageBox MB_OK|MB_ICONEXCLAMATION "请选择空文件夹，或新建一个 WaveTrace 文件夹。" /SD IDOK
                SetErrorLevel 2
                Abort
            ${EndIf}
            FindNext $1 $2
        ${Loop}
        FindClose $1
    ${EndIf}
    SetErrorLevel 0
FunctionEnd

!macro RequireClosed program
    ${If} ${FileExists} "$INSTDIR\${program}.exe"
        retry_${program}:
        ClearErrors
        FileOpen $0 "$INSTDIR\${program}.exe" a
        ${If} ${Errors}
            MessageBox MB_RETRYCANCEL|MB_ICONEXCLAMATION "无法更新 ${program}.exe。请停止本机 MQTT 服务，退出 WaveTrace，并确认此目录可写。" /SD IDCANCEL IDRETRY retry_${program}
            SetErrorLevel 2
            Abort
        ${EndIf}
        FileClose $0
    ${EndIf}
!macroend

Section "WaveTrace"
    Call ValidateFolder
    !insertmacro RequireClosed WaveTrace
    !insertmacro RequireClosed WaveTrace-cli
    !insertmacro RequireClosed mosquitto
    SetOverwrite on
    !include /CHARSET=UTF8 "${GENERATED}\install.nsh"
    SetOutPath "$INSTDIR"
    WriteUninstaller "$INSTDIR\Uninstall.exe"
    WriteRegStr HKCU "${REGKEY}" "DisplayName" "WaveTrace"
    WriteRegStr HKCU "${REGKEY}" "DisplayVersion" "${VERSION}"
    WriteRegStr HKCU "${REGKEY}" "Publisher" "ZakwaniL"
    WriteRegStr HKCU "${REGKEY}" "InstallLocation" "$INSTDIR"
    WriteRegStr HKCU "${REGKEY}" "DisplayIcon" "$INSTDIR\WaveTrace.exe"
    WriteRegStr HKCU "${REGKEY}" "URLInfoAbout" "${HOME}"
    WriteRegStr HKCU "${REGKEY}" "UninstallString" '"$INSTDIR\Uninstall.exe"'
    WriteRegStr HKCU "${REGKEY}" "QuietUninstallString" '"$INSTDIR\Uninstall.exe" /S'
    WriteRegDWORD HKCU "${REGKEY}" "NoModify" 1
    WriteRegDWORD HKCU "${REGKEY}" "NoRepair" 1
    WriteRegDWORD HKCU "${REGKEY}" "EstimatedSize" ${SIZE_KB}
    IfFileExists "$SMPROGRAMS\WaveTrace.lnk" +3
        CreateShortcut "$SMPROGRAMS\WaveTrace.lnk" "$INSTDIR\WaveTrace.exe"
        WriteRegDWORD HKCU "${REGKEY}" "StartLink" 1
SectionEnd

Function CreateDesktop
    IfFileExists "$DESKTOP\WaveTrace.lnk" done
    CreateShortcut "$DESKTOP\WaveTrace.lnk" "$INSTDIR\WaveTrace.exe"
    WriteRegDWORD HKCU "${REGKEY}" "DesktopLink" 1
    done:
FunctionEnd

Section "Uninstall"
    SetShellVarContext current
    SetRegView 64
    ReadRegStr $0 HKCU "${REGKEY}" "InstallLocation"
    ${If} $0 != $INSTDIR
        MessageBox MB_OK|MB_ICONSTOP "安装位置与记录不符，请从 Windows 设置中卸载。" /SD IDOK
        SetErrorLevel 2
        Abort
    ${EndIf}
    !insertmacro RequireClosed WaveTrace
    !insertmacro RequireClosed WaveTrace-cli
    !insertmacro RequireClosed mosquitto
    ReadRegDWORD $0 HKCU "${REGKEY}" "DesktopLink"
    ${If} $0 == 1
        Delete "$DESKTOP\WaveTrace.lnk"
    ${EndIf}
    ReadRegDWORD $0 HKCU "${REGKEY}" "StartLink"
    ${If} $0 == 1
        Delete "$SMPROGRAMS\WaveTrace.lnk"
    ${EndIf}
    SetOutPath "$TEMP"
    !include /CHARSET=UTF8 "${GENERATED}\remove.nsh"
    Delete "$INSTDIR\Uninstall.exe"
    DeleteRegKey HKCU "${REGKEY}"
    RMDir "$INSTDIR"
SectionEnd
