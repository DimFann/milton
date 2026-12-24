@echo off
setlocal
pushd "%~dp0"
if errorlevel 1 exit /b 1

if exist "OUTPUT" goto OUTPUT_EXISTS

set "builddir=build"

for %%F in ("%builddir%\milton.exe" "%builddir%\milton.pdb" "%builddir%\Carlito.ttf" "%builddir%\Carlito.LICENSE" "%builddir%\SDL3.LICENSE" "%builddir%\imgui.LICENSE" "Milton.iss" "%builddir%\milton_icon.ico" "LICENSE.txt") do (
    if not exist "%%~F" (
        echo ERROR: Required package file %%~F does not exist. Build Milton for x64 first.
        goto failed
    )
)

mkdir "OUTPUT"
copy /y "%builddir%\milton.exe" "OUTPUT\Milton.exe" >nul
copy /y "%builddir%\milton.pdb" "OUTPUT\Milton.pdb" >nul
copy /y "Milton.iss" "OUTPUT\Milton.iss" >nul
copy /y "%builddir%\milton_icon.ico" "OUTPUT\milton_icon.ico" >nul
copy /y "LICENSE.txt" "OUTPUT\LICENSE.txt" >nul
copy /y "%builddir%\Carlito.LICENSE" "OUTPUT\Carlito.LICENSE" >nul
copy /y "%builddir%\Carlito.ttf" "OUTPUT\Carlito.ttf" >nul

copy /y "%builddir%\SDL3.LICENSE" "OUTPUT\SDL3.LICENSE" >nul
copy /y "%builddir%\imgui.LICENSE" "OUTPUT\imgui.LICENSE" >nul
mkdir "OUTPUT\Standalone"
copy /y "OUTPUT\Milton.exe" "OUTPUT\Standalone\" >nul
copy /y "OUTPUT\milton_icon.ico" "OUTPUT\Standalone\" >nul
copy /y "OUTPUT\LICENSE.txt" "OUTPUT\Standalone\" >nul
copy /y "OUTPUT\Carlito.ttf" "OUTPUT\Standalone\" >nul
copy /y "OUTPUT\SDL3.LICENSE" "OUTPUT\Standalone\" >nul
copy /y "OUTPUT\imgui.LICENSE" "OUTPUT\Standalone\" >nul
copy /y "OUTPUT\Carlito.LICENSE" "OUTPUT\Standalone\" >nul

popd
exit /b 0

:OUTPUT_EXISTS
echo ERROR: OUTPUT already exists. Run clean.bat first.
popd
exit /b 1

:failed
if exist "OUTPUT" rmdir /s /q "OUTPUT"
popd
exit /b 1
