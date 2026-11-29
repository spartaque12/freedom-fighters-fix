@echo off
rem Builds src\dinput8.dll (32-bit) with VS 2022 Build Tools.
call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvarsamd64_x86.bat" >nul 2>nul
if not defined VCToolsInstallDir exit /b 1
cd /d "%~dp0src" || exit /b 1
set IMGUI=..\third_party\imgui
cl /nologo /O2 /MT /W3 /EHsc /LD /I%IMGUI% /I..\third_party\d3d8 ^
   ffhfr.c weapon.c ui.cpp imgui_impl_dx8.cpp ^
   %IMGUI%\imgui.cpp %IMGUI%\imgui_draw.cpp %IMGUI%\imgui_tables.cpp %IMGUI%\imgui_widgets.cpp ^
   %IMGUI%\backends\imgui_impl_win32.cpp ^
   /Fe:dinput8.dll /link /DEF:dinput8.def kernel32.lib user32.lib dxguid.lib || exit /b 1
del /q *.obj *.exp *.lib 2>nul
