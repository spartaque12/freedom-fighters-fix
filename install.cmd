@echo off
rem Copies the fix into the game folder.  Usage: install.cmd "C:\path\to\Freedom Fighters"
rem Uninstall: delete dinput8.dll and ffhfr.ini there.
if "%~1"=="" (
    echo Usage: install.cmd "C:\path\to\Freedom Fighters"
    exit /b 1
)
set GAME=%~1
if not exist "%GAME%\Freedom.Exe" (
    echo Freedom.Exe not found in "%GAME%"
    exit /b 1
)
copy /y "%~dp0src\dinput8.dll" "%GAME%\" || exit /b 1
if not exist "%GAME%\ffhfr.ini" copy "%~dp0src\ffhfr.ini" "%GAME%\"
