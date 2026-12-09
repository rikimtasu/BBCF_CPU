@echo off
setlocal
set "VCVARS=C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvarsall.bat"
if not exist "%VCVARS%" (
    echo ERROR: Visual Studio 2022 vcvarsall.bat not found at %VCVARS%
    exit /b 1
)
call "%VCVARS%" x86 || exit /b 1

set "LDIR=%~dp0"
if "%LDIR:~-1%"=="\" set "LDIR=%LDIR:~0,-1%"
for %%I in ("%LDIR%\..") do set "ROOT=%%~fI"

if not exist "%ROOT%\dist" mkdir "%ROOT%\dist"
if not exist "%ROOT%\work\loader_obj" mkdir "%ROOT%\work\loader_obj"

if /i "%~1"=="test" goto :test

rc /nologo /I"%LDIR%" /fo"%ROOT%\work\loader_obj\version.res" "%LDIR%\version.rc" || exit /b 1
pushd "%ROOT%" || exit /b 1
cl /nologo /O2 /MT /EHsc /utf-8 /DNDEBUG /DUNICODE /D_UNICODE /Iloader /Iloader\imgui /Fowork\loader_obj\ loader\bbcf_cpu_ai_loader.cpp loader\overlay_ui.cpp loader\imgui\imgui.cpp loader\imgui\imgui_draw.cpp loader\imgui\imgui_tables.cpp loader\imgui\imgui_widgets.cpp loader\imgui\imgui_impl_win32.cpp loader\imgui\imgui_impl_dx9.cpp work\loader_obj\version.res /link /DLL /DEF:loader\bbcf_cpu_ai_loader.def /OUT:dist\bbcf_cpu_ai_loader.dll kernel32.lib user32.lib gdi32.lib d3d9.lib
set "RESULT=%ERRORLEVEL%"
popd
if not "%RESULT%"=="0" exit /b %RESULT%

echo Built dist\bbcf_cpu_ai_loader.dll successfully!
exit /b 0

:test
cl /nologo /O2 /MT /EHsc /utf-8 /DUNICODE /D_UNICODE /Fo"%ROOT%\work\loader_obj\combos_test.obj" /Fe"%ROOT%\work\loader_obj\combos_test.exe" "%LDIR%\combos_test.cpp" kernel32.lib user32.lib || exit /b 1
pushd "%ROOT%" || exit /b 1
"%ROOT%\work\loader_obj\combos_test.exe"
set "RESULT=%ERRORLEVEL%"
popd
exit /b %RESULT%
