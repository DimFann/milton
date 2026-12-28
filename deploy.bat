@echo off
setlocal
pushd "%~dp0"
if errorlevel 1 exit /b 1

if exist "OUTPUT" goto OUTPUT_EXISTS

set "builddir=build"

for %%F in ("%builddir%\milton.exe" "%builddir%\milton.pdb" "%builddir%\Carlito.ttf" "%builddir%\Carlito.LICENSE" "%builddir%\SDL3.LICENSE" "%builddir%\imgui.LICENSE" "Milton.iss" "%builddir%\milton_icon.ico" "LICENSE.txt" "THIRD_PARTY_NOTICES.txt" "CREDITS.md") do (
    if not exist "%%~F" (
        echo ERROR: Required package file %%~F does not exist. Build Milton for x64 first.
        goto failed
    )
)

mkdir "OUTPUT"
copy /y "%builddir%\milton.exe" "OUTPUT\Milton.exe" >nul || goto failed
copy /y "%builddir%\milton.pdb" "OUTPUT\Milton.pdb" >nul || goto failed
copy /y "Milton.iss" "OUTPUT\Milton.iss" >nul || goto failed
copy /y "%builddir%\milton_icon.ico" "OUTPUT\milton_icon.ico" >nul || goto failed
copy /y "LICENSE.txt" "OUTPUT\LICENSE.txt" >nul || goto failed
copy /y "THIRD_PARTY_NOTICES.txt" "OUTPUT\THIRD_PARTY_NOTICES.txt" >nul || goto failed
copy /y "CREDITS.md" "OUTPUT\CREDITS.md" >nul || goto failed
copy /y "%builddir%\Carlito.LICENSE" "OUTPUT\Carlito.LICENSE" >nul || goto failed
copy /y "%builddir%\Carlito.ttf" "OUTPUT\Carlito.ttf" >nul || goto failed

copy /y "%builddir%\SDL3.LICENSE" "OUTPUT\SDL3.LICENSE" >nul || goto failed
copy /y "%builddir%\imgui.LICENSE" "OUTPUT\imgui.LICENSE" >nul || goto failed
mkdir "OUTPUT\Standalone"
copy /y "OUTPUT\Milton.exe" "OUTPUT\Standalone\" >nul || goto failed
copy /y "OUTPUT\milton_icon.ico" "OUTPUT\Standalone\" >nul || goto failed
copy /y "OUTPUT\LICENSE.txt" "OUTPUT\Standalone\" >nul || goto failed
copy /y "OUTPUT\THIRD_PARTY_NOTICES.txt" "OUTPUT\Standalone\" >nul || goto failed
copy /y "OUTPUT\CREDITS.md" "OUTPUT\Standalone\" >nul || goto failed
copy /y "OUTPUT\Carlito.ttf" "OUTPUT\Standalone\" >nul || goto failed
copy /y "OUTPUT\SDL3.LICENSE" "OUTPUT\Standalone\" >nul || goto failed
copy /y "OUTPUT\imgui.LICENSE" "OUTPUT\Standalone\" >nul || goto failed
copy /y "OUTPUT\Carlito.LICENSE" "OUTPUT\Standalone\" >nul || goto failed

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
