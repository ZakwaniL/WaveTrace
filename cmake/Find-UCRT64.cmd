@echo off
rem The calling build script already handled its argument and UCRT64_ROOT.
rem Use the GCC on PATH only if it belongs to a UCRT64 installation.
for %%G in (gcc.exe) do set "WT_GCC=%%~$PATH:G"
if defined WT_GCC for %%G in ("%WT_GCC%") do (
    for %%R in ("%%~dpG..") do if /i "%%~nxR"=="ucrt64" set "UCRT64_ROOT=%%~fR"
)
set "WT_GCC="
if not defined UCRT64_ROOT set "UCRT64_ROOT=%SystemDrive%\msys64\ucrt64"
exit /b 0
