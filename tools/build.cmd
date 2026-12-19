@echo off
setlocal
rem Builds the drop-in plugin: build\ShiftWorks.asi, for ViceHook's plugins folder.
rem /MT so the .asi carries no CRT dependency; LSW_WITH_VH is what switches on the game's natives.
rem user32.lib is for GetForegroundWindow, which decides when the keys have to be forgotten; nothing
rem else is imported outside kernel32 and ViceHook, and every game process already has user32 mapped.
call "C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
cd /d "%~dp0.."
if not exist build mkdir build
if not exist build\asi mkdir build\asi

cl /nologo /std:c++17 /EHsc /W4 /O2 /MT /DLSW_WITH_VH /D_CRT_SECURE_NO_WARNINGS ^
   /I SDK\inc /Fobuild\asi\ /Fdbuild\asi\ShiftWorks.pdb ^
   /Febuild\ShiftWorks.asi ^
   src\lsw_plugin.cpp src\lsw_loop.cpp src\lsw_bridge.cpp src\lsw_gbx.cpp src\lsw_hook.cpp ^
   src\lsw_padmask.cpp src\lsw_find.cpp src\lsw_sim.cpp src\lsw_input.cpp src\lsw_nat.cpp src\lsw_cfg.cpp src\lsw_ui.cpp ^
   /link /DLL SDK\lib\ViceHook.lib user32.lib || exit /b 1

echo [ok] build\ShiftWorks.asi
exit /b 0
