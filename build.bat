@echo off
setlocal enabledelayedexpansion

set "ROOT=%~dp0"
if "%ROOT:~-1%"=="\" set "ROOT=%ROOT:~0,-1%"
set "BUILD=%ROOT%\build"
if not exist "%BUILD%" mkdir "%BUILD%"

where cl >nul 2>&1
if errorlevel 1 (
    set "VCVARS="
    set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
    if exist "!VSWHERE!" (
        for /f "usebackq delims=" %%I in (`"!VSWHERE!" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do (
            if exist "%%I\VC\Auxiliary\Build\vcvars64.bat" set "VCVARS=%%I\VC\Auxiliary\Build\vcvars64.bat"
        )
    )
    if not defined VCVARS (
        if exist "C:\BuildTools\VC\Auxiliary\Build\vcvars64.bat" set "VCVARS=C:\BuildTools\VC\Auxiliary\Build\vcvars64.bat"
    )
    if not defined VCVARS (
        echo Failed to locate Visual Studio C++ x64 Build Tools!
        exit /b 1
    )
    call "!VCVARS!" >nul
    if errorlevel 1 (
        echo Failed to initialize MSVC Build Tools!
        exit /b 1
    )
)

echo === Compiling Resources ===
rc /nologo /fo "%BUILD%\HosEWPilot.res" "%ROOT%\res\HosEWPilot.rc"
if errorlevel 1 exit /b 1

echo === Compiling HosEW Pilot (C++20 /O2 /W4 /MT) ===
cl /nologo /std:c++20 /O2 /GL /MT /W4 /EHsc /MP /DUNICODE /D_UNICODE /DNDEBUG ^
   /Fo"%BUILD%\\" /Fe"%BUILD%\HosEWPilot.exe" ^
   "%ROOT%\src\main.cpp" ^
   "%ROOT%\src\core\config.cpp" ^
   "%ROOT%\src\fs\dir_engine.cpp" ^
   "%ROOT%\src\fs\batch_rename.cpp" ^
   "%ROOT%\src\fs\transfer_engine.cpp" ^
   "%ROOT%\src\fs\shell_interop.cpp" ^
   "%ROOT%\src\fs\media_thumbs.cpp" ^
   "%ROOT%\src\fs\extra_tools.cpp" ^
   "%ROOT%\src\render\d2d_renderer.cpp" ^
   "%ROOT%\src\ui\text_input.cpp" ^
   "%ROOT%\src\ui\quick_look.cpp" ^
   "%ROOT%\src\ui\pane.cpp" ^
   "%ROOT%\src\ui\app.cpp" ^
   "%ROOT%\src\ui\app_render.cpp" ^
   "%ROOT%\src\ui\app_modals.cpp" ^
   "%BUILD%\HosEWPilot.res" ^
   /link /LTCG /SUBSYSTEM:WINDOWS /OPT:REF /OPT:ICF ^
   user32.lib gdi32.lib shell32.lib ole32.lib uuid.lib shlwapi.lib propsys.lib dwmapi.lib ^
   d3d11.lib dxgi.lib d2d1.lib dwrite.lib windowscodecs.lib advapi32.lib comctl32.lib ^
   bcrypt.lib winmm.lib mfplat.lib mfreadwrite.lib mfuuid.lib

if errorlevel 1 (
    echo BUILD FAILED!
    exit /b 1
)
echo === BUILD SUCCEEDED: %BUILD%\HosEWPilot.exe ===
dir "%BUILD%\HosEWPilot.exe"
