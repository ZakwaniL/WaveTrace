@echo off
setlocal EnableExtensions
cd /d "%~dp0" || exit /b 1
if not "%~1"=="" set "UCRT64_ROOT=%~1"
if not defined UCRT64_ROOT set "UCRT64_ROOT=D:\Envi\msys64\ucrt64"
if not exist "%UCRT64_ROOT%\bin\makensis.exe" (
    echo Install mingw-w64-ucrt-x86_64-nsis in MSYS2 UCRT64 first.
    exit /b 1
)
set "PATH=%UCRT64_ROOT%\bin;%PATH%"
call Build-UCRT64.cmd || exit /b 1
cmake.exe "-DNSIS=%UCRT64_ROOT%\bin\makensis.exe" -P cmake/BuildSetup.cmake || exit /b 1
