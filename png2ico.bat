@echo off
if "%~1"=="" goto :eof

:loop
magick "%~1" -background transparent -define icon:auto-resize=16,32,48,64,128,256 "%~dpn1.ico"
shift
if not "%~1"=="" goto :loop
