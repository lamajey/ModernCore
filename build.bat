:: Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
@echo off
setlocal

if defined VSCMD_VER goto :have_vs

set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if exist "%VSWHERE%" (
	for /f "usebackq tokens=*" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VSDIR=%%i"
)
if defined VSDIR if exist "%VSDIR%\VC\Auxiliary\Build\vcvars32.bat" goto :init_vs

for %%d in (
	"C:\Program Files\Microsoft Visual Studio\2022\Enterprise"
	"C:\Program Files\Microsoft Visual Studio\2022\Professional"
	"C:\Program Files\Microsoft Visual Studio\2022\Community"
	"C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools"
) do (
	if exist "%%~d\VC\Auxiliary\Build\vcvars32.bat" (
		set "VSDIR=%%~d"
		goto :init_vs
	)
)

echo ERROR: Visual Studio 2022 C++ x86 tools not found.
exit /b 1

:init_vs
call "%VSDIR%\VC\Auxiliary\Build\vcvars32.bat" >nul || exit /b 1

:have_vs
cd /d "%~dp0"
set "OUT_DIR=build"
set "NET_FLAGS=/DELAYLOAD:WINHTTP.dll winhttp.lib"
set "MODE_FLAGS="
if /I "%~1"=="offline" (
	set "OUT_DIR=build\offline"
	set "NET_FLAGS="
	set "MODE_FLAGS=/DMC_OFFLINE"
) else if /I "%~1"=="nv13" (
	set "OUT_DIR=build\nv13"
	set "MODE_FLAGS=/DMC_NV13_TEST /Ibuild\nv13"
) else if not "%~1"=="" (
	echo Usage: build.bat [offline ^| nv13]
	exit /b 1
)
set "OBJ_DIR=%OUT_DIR%\obj"
set "OUT_ASI=%OUT_DIR%\ModernCore.asi"
if not exist "%OBJ_DIR%" mkdir "%OBJ_DIR%"
if exist "%OBJ_DIR%\*.obj" del /q "%OBJ_DIR%\*.obj"

if /I "%~1"=="nv13" (
	powershell -NoProfile -ExecutionPolicy Bypass -File tools\gen_nv13_shaders.ps1 -OutDir "%OUT_DIR%" || exit /b 1
)

powershell -NoProfile -ExecutionPolicy Bypass -File tools\write_msvc_sources.ps1 -RepoRoot . -OutputPath "%OUT_DIR%\compile_sources.rsp" -BuildInfoPath "%OUT_DIR%\build_identity.h" || exit /b 1

set "MC_PRECOMP_FLAGS="
if exist tools\gen_shaders.cpp (
	cl /nologo /O2 /MT /EHsc /std:c++20 /utf-8 tools\gen_shaders.cpp /Fo:build\ /Fe:build\gen_shaders.exe d3dcompiler.lib >nul || exit /b 1
	build\gen_shaders.exe build\precompiled_shaders.h || exit /b 1
	set "MC_PRECOMP_FLAGS=/DMC_HAS_PRECOMPILED_SHADERS /Ibuild"
)

cl /nologo /MP /c /O2 /GL /Gw /arch:SSE2 /MT /GR- /EHs-c- /W4 /WX /std:c++20 /utf-8 /DNDEBUG /DNOMINMAX %MC_EXTRA_CFLAGS% %MC_PRECOMP_FLAGS% %MODE_FLAGS% /FI"%CD%\%OUT_DIR%\build_identity.h" /Isrc /Fo"%OBJ_DIR%\\" @"%OUT_DIR%\compile_sources.rsp" || exit /b 1

link /nologo /DLL /LTCG /OPT:REF /OPT:ICF /INCREMENTAL:NO /OUT:"%OUT_ASI%" ^
	"%OBJ_DIR%\*.obj" ^
	/DELAYLOAD:dxgi.dll /DELAYLOAD:d3d11.dll /DELAYLOAD:D3DCOMPILER_47.dll %NET_FLAGS% ^
	delayimp.lib user32.lib gdi32.lib kernel32.lib advapi32.lib shell32.lib psapi.lib winmm.lib dxgi.lib d3d11.lib dxguid.lib d3dcompiler.lib || exit /b 1

:: WARP integration tests exercise the same proxy objects as the plugin.
if not defined MODE_FLAGS lib /nologo /out:"%OBJ_DIR%\moderncore_test.lib" "%OBJ_DIR%\*.obj" || exit /b 1
copy /y "%OUT_ASI%" "%OUT_DIR%\ModernCore(tg @softik_inquisitor).asi" >nul || exit /b 1
echo OK: "%OUT_ASI%"
