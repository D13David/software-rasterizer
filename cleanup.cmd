@echo off
setlocal

set "ROOT=%~dp0"

echo.
echo ========================================
echo Cleaning SoftwareRasterizer
echo ========================================
echo.

if exist "%ROOT%build" (
    echo Removing build directory...
    rmdir /S /Q "%ROOT%build"
)

if exist "%ROOT%CMakeFiles" (
    rmdir /S /Q "%ROOT%CMakeFiles"
)

if exist "%ROOT%CMakeCache.txt" (
    del /F /Q "%ROOT%CMakeCache.txt"
)

if exist "%ROOT%cmake_install.cmake" (
    del /F /Q "%ROOT%cmake_install.cmake"
)

if exist "%ROOT%Makefile" (
    del /F /Q "%ROOT%Makefile"
)

if exist "%ROOT%pjd_engine.slnx" (
    del /F /Q "%ROOT%pjd_engine.slnx"
)

for /D /R "%ROOT%" %%D in (CMakeFiles) do (
    if exist "%%D" rmdir /S /Q "%%D"
)

for /R "%ROOT%" %%F in (*.vcxproj *.vcxproj.filters *.vcxproj.user *.pdb *.ilk *.obj *.lib *.exe) do (
    if exist "%%F" del /F /Q "%%F"
)

echo.
echo Cleanup complete.
echo.
exit /b 0
