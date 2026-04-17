@echo off
echo Searching for Visual Studio compiler...

set "MINGW_GPP=C:\Perl\c\bin\g++.exe"
set "MINGW_WINDRES=C:\Perl\c\bin\windres.exe"
set "TARGET_EXE=MenyAppNative.exe"
set "TEMP_EXE=MenyAppNative.new.exe"

rem Try to find and run vcvars64.bat
if exist "C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat" (
    call "C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat"
    goto :build
)

if exist "C:\Program Files\Microsoft Visual Studio\2022\Professional\VC\Auxiliary\Build\vcvars64.bat" (
    call "C:\Program Files\Microsoft Visual Studio\2022\Professional\VC\Auxiliary\Build\vcvars64.bat"
    goto :build
)

if exist "C:\Program Files\Microsoft Visual Studio\2022\Enterprise\VC\Auxiliary\Build\vcvars64.bat" (
    call "C:\Program Files\Microsoft Visual Studio\2022\Enterprise\VC\Auxiliary\Build\vcvars64.bat"
    goto :build
)

if exist "C:\Program Files (x86)\Microsoft Visual Studio\2019\Community\VC\Auxiliary\Build\vcvars64.bat" (
    call "C:\Program Files (x86)\Microsoft Visual Studio\2019\Community\VC\Auxiliary\Build\vcvars64.bat"
    goto :build
)

echo ERROR: Could not find Visual Studio installation
if exist "%MINGW_GPP%" if exist "%MINGW_WINDRES%" goto :mingw
pause
exit /b 1

:build
echo Building with debug visualization...
echo Compiling resource file...
rc.exe app.rc
if %ERRORLEVEL% NEQ 0 (
    echo Resource compilation failed!
    pause
    exit /b 1
)

echo Compiling application...
if exist "%TEMP_EXE%" del /F /Q "%TEMP_EXE%"
cl.exe /EHsc /O2 /W3 /std:c++17 MenyAppNative.cpp app.res /Fe:%TEMP_EXE% ^
    /link gdiplus.lib user32.lib gdi32.lib shell32.lib ole32.lib shlwapi.lib ^
    /SUBSYSTEM:WINDOWS

if %ERRORLEVEL% EQU 0 (
    if exist "%TARGET_EXE%" move /Y "%TEMP_EXE%" "%TARGET_EXE%" >nul 2>nul
    if %ERRORLEVEL% NEQ 0 (
        echo.
        echo Build successful, but %TARGET_EXE% is in use.
        echo Close the running app and rename %TEMP_EXE% to %TARGET_EXE%, or run the script again.
        pause
        exit /b 1
    )
    echo.
    echo Build successful! Starting %TARGET_EXE%...
    start %TARGET_EXE%
) else (
    echo.
    echo Build failed!
    pause
)
exit /b %ERRORLEVEL%

:mingw
echo Visual Studio not found. Falling back to MinGW-w64 static build...
"%MINGW_WINDRES%" app.rc -o app_res.o
if %ERRORLEVEL% NEQ 0 (
    echo Resource compilation failed!
    pause
    exit /b 1
)

if exist "%TEMP_EXE%" del /F /Q "%TEMP_EXE%"
"%MINGW_GPP%" -fdiagnostics-color=always -O2 -std=c++17 MenyAppNative.cpp app_res.o -o %TEMP_EXE% ^
    -mwindows -static -static-libgcc -static-libstdc++ ^
    -lgdiplus -ld2d1 -ldwrite -lole32 -loleaut32 -lshlwapi -lwinmm -lcomctl32 -lshell32 -lgdi32 -luuid

if %ERRORLEVEL% EQU 0 (
    if exist "%TARGET_EXE%" move /Y "%TEMP_EXE%" "%TARGET_EXE%" >nul 2>nul
    if %ERRORLEVEL% NEQ 0 (
        echo.
        echo Build successful, but %TARGET_EXE% is in use.
        echo Close the running app and rename %TEMP_EXE% to %TARGET_EXE%, or run the script again.
        pause
        exit /b 1
    )
    echo.
    echo Portable MinGW build successful! Starting %TARGET_EXE%...
    start %TARGET_EXE%
) else (
    echo.
    echo MinGW build failed!
    pause
)
