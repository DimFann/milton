@echo off

rem === Always cd into the script's own directory first ===
pushd %~dp0

setlocal

set "platform=x64"

if /i "%~1"=="x86" set "platform=x86"

set "initializeMsvc="
where cl >nul 2>nul
if errorlevel 1 set "initializeMsvc=1"
where rc >nul 2>nul
if errorlevel 1 set "initializeMsvc=1"
if defined initializeMsvc goto initialize_msvc
goto compiler_ready

:initialize_msvc
set "vswhere=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if not exist "%vswhere%" (
   echo ERROR: Visual Studio C++ tools were not found. Install the Visual Studio C++ workload or run this from a Developer Command Prompt.
   exit /b 1
)

set "vsInstallPath="
for /f "usebackq tokens=*" %%i in (`"%vswhere%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "vsInstallPath=%%i"
if not defined vsInstallPath (
   echo ERROR: No Visual Studio installation with the C++ build tools was found.
   exit /b 1
)

if not exist "%vsInstallPath%\Common7\Tools\VsDevCmd.bat" (
   echo ERROR: Visual Studio developer command script was not found.
   exit /b 1
)

call "%vsInstallPath%\Common7\Tools\VsDevCmd.bat" -arch=%platform% -host_arch=x64
if errorlevel 1 exit /b 1

:compiler_ready
where cl >nul 2>nul
if errorlevel 1 (
   echo ERROR: cl.exe was not found after initializing Visual Studio.
   exit /b 1
)
where rc >nul 2>nul
if errorlevel 1 (
   echo ERROR: The Windows SDK resource compiler rc.exe was not found.
   exit /b 1
)

set "target=Milton"
if /i "%~1"=="test" set "target=milton_tests"
if /i "%platform%"=="x86" set "platform=Win32"
cmake -S . -B build\msvc-%platform% -A %platform%
if errorlevel 1 exit /b 1
cmake --build build\msvc-%platform% --config Release --target %target% --parallel 8
if errorlevel 1 exit /b 1
popd
exit /b 0
