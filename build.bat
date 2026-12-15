@echo off
setlocal
cd /d "%~dp0"

set "PRESET=windows"
set "CONFIG=Release"
set "FRESH="
set "CLEAN_FIRST="
set "TESTS=OFF"
set "EXTRA="

:parse_args
if "%~1"=="" goto args_done
set "ARG=%~1"
if "%ARG:~0,2%"=="-D" goto add_define
if /I "%ARG%"=="clean"          (set "FRESH=--fresh" & set "CLEAN_FIRST=--clean-first" & shift & goto parse_args)
if /I "%ARG%"=="test"           (set "TESTS=ON" & shift & goto parse_args)
if /I "%ARG%"=="tests"          (set "PRESET=windows-tests" & shift & goto parse_args)
if /I "%ARG%"=="Debug"          (set "CONFIG=Debug" & shift & goto parse_args)
if /I "%ARG%"=="Release"        (set "CONFIG=Release" & shift & goto parse_args)
if /I "%ARG%"=="RelWithDebInfo" (set "CONFIG=RelWithDebInfo" & shift & goto parse_args)
if /I "%ARG%"=="MinSizeRel"     (set "CONFIG=MinSizeRel" & shift & goto parse_args)
echo ERROR: unknown argument "%ARG%"
echo Usage: build.bat [Debug^|Release^|RelWithDebInfo^|MinSizeRel] [clean] [test^|tests] [-DVAR=VALUE ...]
exit /b 1
:args_done
goto args_parsed

:add_define
set "DEF=%ARG%"
echo(%DEF%| findstr /c:"=" >nul || (set "DEF=%DEF%=%~2" & shift)
set EXTRA=%EXTRA% "%DEF%"
shift
goto parse_args
:args_parsed

if /I "%PRESET%"=="windows-tests" (set "TESTS=ON" & goto preset_chosen)
if /I "%CONFIG%"=="Debug" set "PRESET=windows-debug"
if /I not "%CONFIG%"=="Debug" if /I not "%CONFIG%"=="Release" set EXTRA=%EXTRA% "-DCMAKE_BUILD_TYPE=%CONFIG%"
set EXTRA=%EXTRA% "-DGITTOOLS_TESTS=%TESTS%"
:preset_chosen

if defined VCToolsInstallDir goto have_msvc_env

set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if not exist "%VSWHERE%" set "VSWHERE=%ProgramFiles%\Microsoft Visual Studio\Installer\vswhere.exe"
if not exist "%VSWHERE%" (
    echo ERROR: vswhere.exe not found.
    echo Install Visual Studio Build Tools with the "Desktop development with C++" workload.
    exit /b 1
)

set "VSINSTALL="
for /f "usebackq delims=" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VSINSTALL=%%i"
if not defined VSINSTALL (
    echo ERROR: no Visual Studio installation with the C++ toolset was found.
    exit /b 1
)

call "%VSINSTALL%\VC\Auxiliary\Build\vcvars64.bat" >nul
if errorlevel 1 (
    echo ERROR: failed to initialise the MSVC x64 environment.
    exit /b 1
)
:have_msvc_env

if not defined VSINSTALL goto tools_checked
set "VSCMAKE=%VSINSTALL%\Common7\IDE\CommonExtensions\Microsoft\CMake"
where cmake >nul 2>nul || set "PATH=%VSCMAKE%\CMake\bin;%PATH%"
where ninja >nul 2>nul || set "PATH=%VSCMAKE%\Ninja;%PATH%"
:tools_checked

if defined CLANG_CL goto clang_found
if defined VSINSTALLDIR if exist "%VSINSTALLDIR%VC\Tools\Llvm\x64\bin\clang-cl.exe" set "CLANG_CL=%VSINSTALLDIR%VC\Tools\Llvm\x64\bin\clang-cl.exe"
if defined CLANG_CL goto clang_found
for /f "delims=" %%p in ('where clang-cl 2^>nul') do if not defined CLANG_CL set "CLANG_CL=%%p"
if defined CLANG_CL goto clang_found
echo ERROR: clang-cl was not found.
echo Install the "C++ Clang tools for Windows" component in the Visual Studio
echo Installer, or set CLANG_CL to the full path of clang-cl.exe.
exit /b 1
:clang_found
for %%d in ("%CLANG_CL%") do set "PATH=%%~dpd;%PATH%"
echo Using %CLANG_CL%
"%CLANG_CL%" --version | findstr /b /c:"clang version"
where ninja >nul 2>nul
if errorlevel 1 (
    echo ERROR: ninja was not found on PATH.
    echo Install the "C++ CMake tools for Windows" component, or get Ninja from
    echo https://github.com/ninja-build/ninja/releases
    exit /b 1
)
where cmake >nul 2>nul
if errorlevel 1 (
    echo ERROR: cmake was not found on PATH.
    exit /b 1
)

cmake --preset %PRESET% %FRESH%%EXTRA%
if errorlevel 1 (
    echo.
    echo ERROR: configure failed.
    exit /b 1
)

cmake --build --preset %PRESET% %CLEAN_FIRST%
if errorlevel 1 (
    echo.
    echo ERROR: build failed.
    exit /b 1
)

if "%TESTS%"=="OFF" exit /b 0
ctest --preset %PRESET%
if errorlevel 1 (
    echo.
    echo ERROR: tests failed.
    exit /b 1
)
exit /b 0
