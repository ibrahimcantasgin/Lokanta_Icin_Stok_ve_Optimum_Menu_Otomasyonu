@echo off
setlocal
chcp 65001 >nul
pushd "%~dp0" || exit /b 1
title BMT317 - Menu optimizasyonu
if not exist "lokanta_app.exe" goto hata
cls
"lokanta_app.exe" --demo
if errorlevel 1 goto hata
echo.
echo  Ikinci senaryo icin bir tusa basin.
pause >nul
cls
"lokanta_app.exe" --demo --scenario2
if errorlevel 1 goto hata
echo.
echo  Testleri gostermek icin bir tusa basin.
pause >nul
cls
"lokanta_app.exe" --test
if errorlevel 1 goto hata
echo.
echo  Sunumu kapatmak icin bir tusa basin.
pause >nul
popd
exit /b 0
:hata
echo  Programi, data ve tests klasorlerini ayni klasore cikartin.
pause
popd
exit /b 1
