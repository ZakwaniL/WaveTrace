@echo off
setlocal EnableExtensions
cd /d "%~dp0" || exit /b 1
if not "%~1"=="" set "UCRT64_ROOT=%~1"
if not defined UCRT64_ROOT set "UCRT64_ROOT=D:\Envi\msys64\ucrt64"
for %%T in (gcc.exe g++.exe cmake.exe ninja.exe ctest.exe Qt6Core.dll) do (
    if not exist "%UCRT64_ROOT%\bin\%%T" (
        echo Missing "%UCRT64_ROOT%\bin\%%T". See README.md for the MSYS2 packages.
        exit /b 1
    )
)
set "PATH=%UCRT64_ROOT%\bin;%PATH%"
set "CMAKE_PREFIX_PATH=%UCRT64_ROOT%"
set "Qt6_ROOT=%UCRT64_ROOT%"
set "QT_PLUGIN_PATH=%UCRT64_ROOT%\share\qt6\plugins"
set "QTDIR=%UCRT64_ROOT%"
cmake.exe --preset native-windows -DCMAKE_C_COMPILER="%UCRT64_ROOT%\bin\gcc.exe" -DCMAKE_CXX_COMPILER="%UCRT64_ROOT%\bin\g++.exe" -DCMAKE_MAKE_PROGRAM="%UCRT64_ROOT%\bin\ninja.exe" || exit /b 1
cmake.exe --build --preset native-windows || exit /b 1
ctest.exe --preset native-windows --output-on-failure || exit /b 1
cmake.exe --install build/native --prefix dist || exit /b 1
echo Release created in "%CD%\dist".
