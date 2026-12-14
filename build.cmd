@echo off

setlocal

set "ROOT=%~dp0"
set "PRESET=x64"
set "BUILD_DIR=%ROOT%build\x64"

set "CONFIG=release"
set "REBUILD=0"

if "%~1"=="" goto build
if /I "%~1"=="generate" goto generate
if /I "%~1"=="all" goto all
if /I "%~1"=="clean" goto clean

if /I "%~1"=="rebuild" (
    set "REBUILD=1"
    if "%~2"=="" (
        set "CONFIG=release"
    ) else (
        set "CONFIG=%~2"
    )
    goto build
)

set "CONFIG=%~1"
goto build

:generate
echo.
echo Configuring SoftwareRasterizer...
cmake --preset %PRESET%
if errorlevel 1 goto error

echo.
echo Opening Visual Studio...
start "" "%ROOT%SoftwareRasterizer.sln"
exit /b 0

:all
call "%~f0" debug
if errorlevel 1 exit /b 1

call "%~f0" release
if errorlevel 1 exit /b 1

call "%~f0" profile
if errorlevel 1 exit /b 1

exit /b 0

:build
if /I "%CONFIG%"=="debug" set "BUILD_PRESET=x64-debug"
if /I "%CONFIG%"=="release" set "BUILD_PRESET=x64-release"
if /I "%CONFIG%"=="profile" set "BUILD_PRESET=x64-profile"

if not defined BUILD_PRESET goto usage

echo.
echo ========================================
echo Building %CONFIG%
echo ========================================

if "%REBUILD%"=="1" (
    echo Cleaning previous build...
    cmake --build --preset %BUILD_PRESET% --target clean
    if errorlevel 1 goto error
)

cmake --build --preset %BUILD_PRESET%
if errorlevel 1 goto error

echo.
echo Build successful.
exit /b 0

:clean
echo Cleaning build artifacts...
cmake --build --preset x64-debug --target clean
if errorlevel 1 goto error
exit /b 0

:usage
echo.
echo Usage:
echo   build                  Build Release
echo   build debug            Build Debug
echo   build release          Build Release
echo   build profile          Build Profile
echo   build all              Build all configurations
echo   build rebuild          Clean and rebuild Release
echo   build rebuild debug    Clean and rebuild Debug
echo   build rebuild profile  Clean and rebuild Profile
echo   build clean            Clean build artifacts
echo   build generate         Configure and open Visual Studio
exit /b 1

:error
echo.
echo BUILD FAILED!
exit /b 1
