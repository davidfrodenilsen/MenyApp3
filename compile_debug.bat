@echo off
echo Searching for Visual Studio compiler...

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
cl.exe /EHsc /O2 /W3 /std:c++17 MenyAppNative.cpp app.res /Fe:MenyAppNative.exe ^
    /link gdiplus.lib user32.lib gdi32.lib shell32.lib ole32.lib shlwapi.lib ^
    /SUBSYSTEM:WINDOWS

if %ERRORLEVEL% EQU 0 (
    echo.
    echo Build successful! Starting MenyAppNative.exe...
    start MenyAppNative.exe
) else (
    echo.
    echo Build failed!
    pause
)
