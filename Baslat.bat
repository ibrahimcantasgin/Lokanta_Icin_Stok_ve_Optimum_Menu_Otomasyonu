@echo off
setlocal
chcp 65001 >nul
pushd "%~dp0" || exit /b 1
title BMT317 - Lokanta
"lokanta_app.exe"
if errorlevel 1 pause
popd
