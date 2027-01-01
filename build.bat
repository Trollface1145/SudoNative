@echo off
rem ===========================================================================
rem  SudoNative (Sn) v0.1.0-alpha  one-click build script (ASCII only)
rem  Requires: MSVC Build Tools 2022 (x64) + Qt 6 Widgets (msvc2022_64, shared)
rem  Usage: build.bat           build Release
rem         build.bat debug     build Debug
rem         build.bat clean     wipe build directory first
rem ===========================================================================
setlocal
set "ROOT=%~dp0"
set "CONFIG=Release"
if /i "%~1"=="debug" set "CONFIG=Debug"
if /i "%~1"=="clean" if exist "%ROOT%build" rmdir /s /q "%ROOT%build"

rem --- 1. locate Qt 6 msvc2022_64 -------------------------------------------
if defined QT_ROOT goto :qt_check
call :try_qt "D:\Qt_Famework\6.8.3\msvc2022_64"
call :try_qt "D:\Qt_Famework\6.7.3\msvc2022_64"
call :try_qt "D:\Qt_Famework\6.9.3\msvc2022_64"
call :try_qt "D:\Qt_Famework\6.12.1\msvc2022_64"
call :try_qt "C:\Qt\6.8.3\msvc2022_64"
call :try_qt "D:\Qt\6.8.3\msvc2022_64"

:qt_check
if not defined QT_ROOT goto :no_qt
if not exist "%QT_ROOT%\lib\cmake\Qt6\Qt6Config.cmake" goto :bad_qt
echo [1/4] QT_ROOT = %QT_ROOT%
goto :vc_env

:no_qt
echo [ERROR] Qt 6 msvc2022_64 not found. Install Qt 6.8.x msvc2022_64 or set QT_ROOT.
exit /b 1

:bad_qt
echo [ERROR] QT_ROOT invalid: %QT_ROOT% has no lib\cmake\Qt6\Qt6Config.cmake
exit /b 1

rem --- 2. MSVC 2022 x64 environment -----------------------------------------
:vc_env
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if not exist "%VSWHERE%" goto :no_vs
set "VSPATH="
for /f "usebackq tokens=*" %%I in (`"%VSWHERE%" -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath -latest`) do set "VSPATH=%%I"
if not defined VSPATH goto :no_vs
echo [2/4] VC tools = %VSPATH%
call "%VSPATH%\VC\Auxiliary\Build\vcvars64.bat" >nul
if errorlevel 1 goto :vc_fail

rem --- 3. configure + build --------------------------------------------------
echo [3/4] configure and build %CONFIG%
cmake -S "%ROOT%." -B "%ROOT%build" -G "Visual Studio 17 2022" -A x64 -DCMAKE_PREFIX_PATH="%QT_ROOT%" -DSN_BUILD_TESTS=ON
if errorlevel 1 goto :cfg_fail
cmake --build "%ROOT%build" --config %CONFIG% --parallel
if errorlevel 1 goto :build_fail

rem --- 4. deploy Qt runtime (shared, LGPLv3) ---------------------------------
set "APP=%ROOT%build\bin\%CONFIG%\SudoNative.exe"
if not exist "%APP%" set "APP=%ROOT%build\bin\SudoNative.exe"
echo [4/4] windeployqt: %APP%
"%QT_ROOT%\bin\windeployqt.exe" --release --no-translations --no-opengl-sw "%APP%"
if errorlevel 1 echo [WARN] windeployqt failed, copy Qt6*.dll next to the exe manually.

echo.
echo Build finished: %APP%
echo Qt root: %QT_ROOT%
echo Smoke test: ctest --test-dir "%ROOT%build" -C %CONFIG% --output-on-failure
exit /b 0

:no_vs
echo [ERROR] vswhere.exe not found. Install Visual Studio Build Tools 2022.
exit /b 1

:vc_fail
echo [ERROR] vcvars64.bat failed.
exit /b 1

:cfg_fail
echo [ERROR] CMake configure failed.
exit /b 1

:build_fail
echo [ERROR] compile failed.
exit /b 1

:try_qt
if defined QT_ROOT goto :eof
if exist "%~1\lib\cmake\Qt6\Qt6Config.cmake" set "QT_ROOT=%~1"
goto :eof
