@echo off
setlocal
rem Host-only unit tests: no game, no ViceHook. Run build-tests.cmd hook|padmask|sim|input|gbx|bridge|cfg|nat|ui|loop|all
call "C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat" >nul
cd /d "%~dp0.."
if not exist build mkdir build

rem /Fo and /Fd keep every object and program database in build\, so a run leaves nothing in the root.
rem The plain CRT names (fopen, getenv) are what the plugin uses too, so no deprecation noise.
set CLFLAGS=/nologo /std:c++17 /EHsc /W4 /Od /Zi /FS /Fobuild\ /D_CRT_SECURE_NO_WARNINGS

set WHAT=%1
if "%WHAT%"=="" set WHAT=all

if not "%WHAT%"=="all" if not "%WHAT%"=="hook" goto skip
cl %CLFLAGS% /Febuild\test_hook.exe /Fdbuild\test_hook.pdb tests\test_hook.cpp src\lsw_hook.cpp || exit /b 1
build\test_hook.exe || exit /b 1
:skip

if not "%WHAT%"=="all" if not "%WHAT%"=="padmask" goto skipPad
cl %CLFLAGS% /Febuild\test_padmask.exe /Fdbuild\test_padmask.pdb tests\test_padmask.cpp src\lsw_padmask.cpp src\lsw_hook.cpp || exit /b 1
build\test_padmask.exe || exit /b 1
:skipPad

if not "%WHAT%"=="all" if not "%WHAT%"=="sim" goto skip2
cl %CLFLAGS% /Febuild\test_sim.exe /Fdbuild\test_sim.pdb tests\test_sim.cpp src\lsw_sim.cpp || exit /b 1
build\test_sim.exe || exit /b 1
:skip2

if not "%WHAT%"=="all" if not "%WHAT%"=="input" goto skip3
cl %CLFLAGS% /Febuild\test_input.exe /Fdbuild\test_input.pdb tests\test_input.cpp src\lsw_input.cpp || exit /b 1
build\test_input.exe || exit /b 1
:skip3

if not "%WHAT%"=="all" if not "%WHAT%"=="gbx" goto skip4
cl %CLFLAGS% /Febuild\test_gbx.exe /Fdbuild\test_gbx.pdb tests\test_gbx.cpp src\lsw_gbx.cpp src\lsw_find.cpp || exit /b 1
build\test_gbx.exe || exit /b 1
:skip4

if not "%WHAT%"=="all" if not "%WHAT%"=="cfg" goto skip6
cl %CLFLAGS% /Febuild\test_cfg.exe /Fdbuild\test_cfg.pdb tests\test_cfg.cpp src\lsw_cfg.cpp src\lsw_input.cpp src\lsw_gbx.cpp || exit /b 1
build\test_cfg.exe || exit /b 1
:skip6

if not "%WHAT%"=="all" if not "%WHAT%"=="bridge" goto skip5
cl %CLFLAGS% /Febuild\test_bridge.exe /Fdbuild\test_bridge.pdb tests\test_bridge.cpp src\lsw_bridge.cpp src\lsw_gbx.cpp src\lsw_hook.cpp || exit /b 1
build\test_bridge.exe || exit /b 1
:skip5

if not "%WHAT%"=="all" if not "%WHAT%"=="nat" goto skip7
cl %CLFLAGS% /Febuild\test_nat.exe /Fdbuild\test_nat.pdb tests\test_nat.cpp src\lsw_nat.cpp src\lsw_cfg.cpp src\lsw_input.cpp src\lsw_gbx.cpp || exit /b 1
build\test_nat.exe || exit /b 1
:skip7

if not "%WHAT%"=="all" if not "%WHAT%"=="loop" goto skip9
cl %CLFLAGS% /Febuild\test_loop.exe /Fdbuild\test_loop.pdb tests\test_loop.cpp src\lsw_loop.cpp src\lsw_bridge.cpp src\lsw_gbx.cpp src\lsw_hook.cpp src\lsw_find.cpp src\lsw_sim.cpp src\lsw_input.cpp src\lsw_nat.cpp src\lsw_cfg.cpp src\lsw_ui.cpp /link /STACK:4194304 || exit /b 1
build\test_loop.exe || exit /b 1
:skip9

if not "%WHAT%"=="all" if not "%WHAT%"=="ui" goto skip8
cl %CLFLAGS% /Febuild\test_ui.exe /Fdbuild\test_ui.pdb tests\test_ui.cpp src\lsw_ui.cpp src\lsw_nat.cpp src\lsw_cfg.cpp src\lsw_input.cpp src\lsw_gbx.cpp || exit /b 1
build\test_ui.exe || exit /b 1
:skip8

exit /b 0
