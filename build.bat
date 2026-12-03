@echo off
rem Builds r3dacted2FA.exe (x86, runs on Windows XP SP3 and later) with VS2017
rem Build Tools using the v141_xp setup: Windows 7.1A SDK + static CRT.
setlocal

set "VSDIR="
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if exist "%VSWHERE%" for /f "usebackq delims=" %%i in (`"%VSWHERE%" -version [15.0^,16.0^) -products * -property installationPath`) do set "VSDIR=%%i"
if not defined VSDIR set "VSDIR=%ProgramFiles(x86)%\Microsoft Visual Studio\2017\BuildTools"
if not exist "%VSDIR%\VC\Auxiliary\Build\vcvars32.bat" goto novs

call "%VSDIR%\VC\Auxiliary\Build\vcvars32.bat" >nul
if errorlevel 1 goto novs

set "SDK71=%ProgramFiles(x86)%\Microsoft SDKs\Windows\v7.1A"
if not exist "%SDK71%\Include\Windows.h" goto nosdk

rem Prefer the oldest Universal CRT (10240), which is the one tested with XP.
set "UCRTVER=%UCRTVersion%"
if exist "%UniversalCRTSdkDir%Lib\10.0.10240.0\ucrt\x86\libucrt.lib" set "UCRTVER=10.0.10240.0"

set "INCLUDE=%VCToolsInstallDir%include;%UniversalCRTSdkDir%Include\%UCRTVER%\ucrt;%SDK71%\Include"
set "LIB=%VCToolsInstallDir%lib\x86;%UniversalCRTSdkDir%Lib\%UCRTVER%\ucrt\x86;%SDK71%\Lib"
set "PATH=%SDK71%\Bin;%PATH%"

set "CFLAGS=/nologo /W4 /O2 /MT /GS /arch:IA32 /D_USING_V110_SDK71_ /DWINVER=0x0501 /D_WIN32_WINNT=0x0501 /DUNICODE /D_UNICODE /D_CRT_SECURE_NO_WARNINGS /D_WINSOCK_DEPRECATED_NO_WARNINGS"
set "LIBS=user32.lib gdi32.lib comctl32.lib ws2_32.lib iphlpapi.lib crypt32.lib shell32.lib advapi32.lib kernel32.lib"

cd /d "%~dp0"
if not exist build mkdir build

rc /nologo /fo build\r3dacted2fa.res src\r3dacted2fa.rc
if errorlevel 1 goto fail

cl %CFLAGS% /Fobuild\ /Febuild\r3dacted2FA.exe src\main.c src\totp.c src\ntp.c src\storage.c src\aes.c build\r3dacted2fa.res /link /SUBSYSTEM:WINDOWS,5.01 /OSVERSION:5.1 /DYNAMICBASE /NXCOMPAT /OPT:REF /OPT:ICF %LIBS%
if errorlevel 1 goto fail

rem Companion app: sets the system clock from NTP on a schedule (shares ntp.c).
if not exist build\timesync mkdir build\timesync
rc /nologo /fo build\timesync\timesync.res timesync\timesync.rc
if errorlevel 1 goto fail
cl %CFLAGS% /Isrc /Fobuild\timesync\ /Febuild\r3dactedTimeSync.exe timesync\main.c src\ntp.c build\timesync\timesync.res /link /SUBSYSTEM:WINDOWS,5.01 /OSVERSION:5.1 /DYNAMICBASE /NXCOMPAT /OPT:REF /OPT:ICF user32.lib gdi32.lib comctl32.lib ws2_32.lib iphlpapi.lib shell32.lib advapi32.lib ole32.lib uuid.lib kernel32.lib
if errorlevel 1 goto fail

echo.
echo Built build\r3dacted2FA.exe and build\r3dactedTimeSync.exe
exit /b 0

:novs
echo Visual Studio 2017 Build Tools not found.
exit /b 1
:nosdk
echo Windows 7.1A SDK not found. Install "Windows XP support for C++" in the VS2017 installer.
exit /b 1
:fail
echo Build failed.
exit /b 1
