# MenyApp Native

A lightweight, customizable desktop application launcher for Windows, built in C++ with Win32, Direct2D, and DirectWrite.

![MenyApp Screenshot](icon.png)

## Features

- **Tabbed interface** - Organize shortcuts and files across multiple tabs
- **Drag & drop** - Drop files and shortcuts directly onto the window to create launcher icons
- **Custom icons** - Supports custom images, auto-detected file type icons, and extracted system icons
- **Resizable window** - Drag edges to resize; minimum size adapts to icon positions
- **Keyboard navigation** - Arrow keys to select, Enter to launch
- **Editable icons** - Right-click to edit path, description, icon image, size, and launch options
- **Grid cells** - Visual grouping areas with descriptions
- **Custom open commands** - Configure custom executables or command-line arguments per icon
- **Python support** - Automatic detection of Python installations via `py.exe` launcher

### Physics Engine

Icons respond to interaction with a spring-mass-damper physics simulation:

- **Pulse animation** - Icons bounce when selected or clicked, with natural damping
- **Wave propagation** - Neighboring icons react to waves with distance-based delay
- **Magnetic cursor** - Icons are attracted to the mouse cursor with inverse-square force
- **Resonance** - Clicking in phase amplifies oscillation; anti-phase dampens it
- **Size-dependent mass** - Larger icons are heavier, oscillate slower, and create bigger waves

### Performance

- **GPU-accelerated rendering** via Direct2D (hardware-accelerated, falls back to WARP)
- **DirectWrite** text rendering with sub-pixel positioning
- **Background image loading** - UI appears instantly; icons load on a separate thread
- **High-precision physics** - `QueryPerformanceCounter` timing with 4ms sub-stepping
- **Memory efficient** - CPU bitmaps freed after GPU upload

## Building

Prefers Visual Studio 2022 (or any version with MSVC C++ compiler), but the included scripts can also fall back to the bundled MinGW-w64 toolchain and produce a portable executable.

### Option 1: Build Script (recommended)
```
cd MenyApp3
compile_debug.bat
```

This script locates Visual Studio automatically. If Visual Studio is not installed, it falls back to the bundled MinGW-w64 compiler and links the runtime statically so the exe still starts without `libgcc_s_seh-1.dll`, `libstdc++-6.dll`, or `libwinpthread-1.dll`.

### Option 2: Developer Command Prompt
```
cd MenyApp3
build_native.bat
```

### Option 3: Any terminal with vcvarsall
```
call "C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvarsall.bat" x64
cd MenyApp3
build_native.bat
```

### Dependencies

All dependencies are built into Windows (no third-party libraries required):

- Win32 API (User32, Gdi32, Shell32, Ole32, Shlwapi)
- GDI+ (image loading and format conversion)
- Direct2D (GPU rendering)
- DirectWrite (text rendering)
- COM/IShellLink (shortcut resolution)

Do not use a generic MinGW/GCC build task for distribution unless it links the runtime statically or you also package its runtime DLLs (`libgcc_s_seh-1.dll`, `libstdc++-6.dll`, `libwinpthread-1.dll`). The checked-in VS Code task goes through the project build script for this reason.

## Configuration

Settings are stored in `menyapp_config.json` alongside the executable. The file is auto-generated on first run and updated when you move/resize the window or edit icons.

Custom file type icons can be placed in the `Ikoner/` folder (PNG format).

## License

MIT
