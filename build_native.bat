@echo off
echo Building MenyAppNative...

echo Cleaning old build artifacts...
if exist "MenyAppNative.exe" del /F /Q "MenyAppNative.exe"
if exist "resource.res" del /F /Q "resource.res"
if exist "app.res" del /F /Q "app.res"
if exist "*.obj" del /F /Q "*.obj"

:: Check for MSVC (cl.exe)
where cl >nul 2>nul
if %errorlevel% equ 0 goto :msvc

echo.
echo ******************************************************
echo * NO COMPILER FOUND                                  *
echo ******************************************************
echo.
echo Could not find 'cl.exe' (Visual Studio) in your PATH.
echo.
echo SOLUTION:
echo 1. Open Windows Start Menu
echo 2. Search for "Developer Command Prompt for VS 2022"
echo 3. Open it
echo 4. Type: cd c:\Python\MenyApp
echo 5. Type: build_native.bat
echo.
pause
exit /b 1

:msvc
echo Found Visual Studio Compiler (cl.exe).

echo Compiling Resources...
rc.exe /v app.rc
if %errorlevel% neq 0 goto :fail

echo.
echo Compiling Native C++...
cl.exe /O2 /EHsc /D_UNICODE /DUNICODE MenyAppNative.cpp app.res /link /OUT:MenyAppNative.exe User32.lib Gdi32.lib Shell32.lib Ole32.lib Shlwapi.lib Gdiplus.lib d2d1.lib dwrite.lib winmm.lib /SUBSYSTEM:WINDOWS
if %errorlevel% neq 0 goto :fail

echo.
echo ==========================================
echo BUILD SUCCESS!
echo ==========================================
echo Output: MenyAppNative.exe
echo.
echo Starting App...
start MenyAppNative.exe
exit /b 0

:fail
echo.
echo ******************************************************
echo * BUILD FAILED                                       *
echo ******************************************************
echo.
pause
exit /b 1
