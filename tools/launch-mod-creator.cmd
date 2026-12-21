@echo off
setlocal
pushd "%~dp0.." || exit /b 1
where py >nul 2>nul
if errorlevel 1 (
    echo Python 3.10 or newer with the Windows py launcher is required.
    echo Install Python from python.org, then run this file again.
    pause
    popd
    exit /b 1
)
py -3 -B tools\mod_wizard.py
if errorlevel 1 pause
popd
