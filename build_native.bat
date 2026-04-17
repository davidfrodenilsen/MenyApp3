@echo off
echo Building MenyAppNative...

set "MINGW_GPP=C:\Perl\c\bin\g++.exe"
set "MINGW_WINDRES=C:\Perl\c\bin\windres.exe"
set "TARGET_EXE=MenyAppNative.exe"
set "TEMP_EXE=MenyAppNative.new.exe"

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
if exist "%MINGW_GPP%" if exist "%MINGW_WINDRES%" goto :mingw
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
if exist "%TEMP_EXE%" del /F /Q "%TEMP_EXE%"
cl.exe /O2 /EHsc /D_UNICODE /DUNICODE MenyAppNative.cpp app.res /link /OUT:%TEMP_EXE% User32.lib Gdi32.lib Shell32.lib Ole32.lib Shlwapi.lib Gdiplus.lib d2d1.lib dwrite.lib winmm.lib /SUBSYSTEM:WINDOWS
if %errorlevel% neq 0 goto :fail

if exist "%TARGET_EXE%" move /Y "%TEMP_EXE%" "%TARGET_EXE%" >nul 2>nul
if %errorlevel% neq 0 (
echo.
echo Build successful, but %TARGET_EXE% is in use.
echo Close the running app and rename %TEMP_EXE% to %TARGET_EXE%, or run the script again.
pause
exit /b 1
)

echo.
echo ==========================================
echo BUILD SUCCESS!
echo ==========================================
echo Output: MenyAppNative.exe
echo.
echo Starting App...
start MenyAppNative.exe
exit /b 0

:mingw
echo Found MinGW-w64 fallback. Building portable executable...
"%MINGW_WINDRES%" app.rc -o app_res.o
if %errorlevel% neq 0 goto :fail

echo.
echo Compiling Native C++ with static runtime...
if exist "%TEMP_EXE%" del /F /Q "%TEMP_EXE%"
"%MINGW_GPP%" -fdiagnostics-color=always -O2 -std=c++17 MenyAppNative.cpp app_res.o -o %TEMP_EXE% -mwindows -static -static-libgcc -static-libstdc++ -lgdiplus -ld2d1 -ldwrite -lole32 -loleaut32 -lshlwapi -lwinmm -lcomctl32 -lshell32 -lgdi32 -luuid
if %errorlevel% neq 0 goto :fail

if exist "%TARGET_EXE%" move /Y "%TEMP_EXE%" "%TARGET_EXE%" >nul 2>nul
if %errorlevel% neq 0 (
echo.
echo Build successful, but %TARGET_EXE% is in use.
echo Close the running app and rename %TEMP_EXE% to %TARGET_EXE%, or run the script again.
pause
exit /b 1
)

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
