@echo off
setlocal
pushd "%~dp0"
if errorlevel 1 exit /b 1

if exist "build" rmdir /s /q "build"
if exist "OUTPUT" rmdir /s /q "OUTPUT"
if exist "src\shaders.gen.h" del /q "src\shaders.gen.h"
if exist "src\icons.gen.h" del /q "src\icons.gen.h"

echo ==== CLEAN ====
popd
exit /b 0
