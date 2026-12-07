# Stat Console source manifest

This repository is self-contained for the NFSMW Stat Console source
dependencies. A fresh clone needs no package download, Git submodule, or
external source tree. Only the normal 32-bit Windows toolchain is external.

## Build entry points

| Surface | Repository path | Win32 Release output |
|---|---|---|
| Visual Studio project | `stat_console/vs/NFSMWStatConsole.vcxproj` | `stat_console/vs/bin/Release/NFSMWStatConsole.asi` |
| Visual Studio filters | `stat_console/vs/NFSMWStatConsole.vcxproj.filters` | display-only project metadata |
| CMake source list | `stat_console/CMakeLists.txt` | `build/stat_console/Release/NFSMWStatConsole.asi` |
| Plugin implementation | `stat_console/main.cpp` | compiled by both project surfaces |

`stat_console/main.cpp` also owns the overlay's shared stat descriptors and UI
categories. Its Player categories are Overview, Chassis, Suspension, Handling,
Engine, Transmission, and Turbo; the other top-level tabs are Police, AI
Racers, Traffic, and About. The descriptor layer maps each control to an SDK
collection, attribute aliases, array index, numeric shape, edit step, and
player scan baseline for reset.

All project source and include paths are relative to `$(ProjectDir)` or
`CMAKE_CURRENT_SOURCE_DIR`. The build does not read the original checkout,
another repository, a global ImGui installation, or a package cache.

## Required vendor files

### Dear ImGui 1.91.6 (MIT)

License: `extern/imgui/LICENSE.txt`

Compiled core:

```text
extern/imgui/imgui.cpp
extern/imgui/imgui_draw.cpp
extern/imgui/imgui_tables.cpp
extern/imgui/imgui_widgets.cpp
```

Required headers and embedded font/text code:

```text
extern/imgui/imconfig.h
extern/imgui/imgui.h
extern/imgui/imgui_internal.h
extern/imgui/imstb_rectpack.h
extern/imgui/imstb_textedit.h
extern/imgui/imstb_truetype.h
```

Win32 / Direct3D 9 backends:

```text
extern/imgui/backends/imgui_impl_dx9.cpp
extern/imgui/backends/imgui_impl_dx9.h
extern/imgui/backends/imgui_impl_win32.cpp
extern/imgui/backends/imgui_impl_win32.h
```

`imgui_demo.cpp` and optional FreeType/renderer backends are intentionally not
vendored because the Stat Console target does not compile or reference them.

### Droid Sans (Apache-2.0)

The ImGui 1.91.6 `misc/fonts/DroidSans.ttf` is embedded as generated C source
in `extern/fonts/droid_sans_ttf.h`. It is passed to
`AddFontFromMemoryTTF()` with atlas ownership disabled, so the runtime does not
read a font path.

```text
extern/fonts/droid_sans_ttf.h
extern/fonts/DroidSans-NOTICE.txt
extern/fonts/Apache-2.0.txt
```

### MinHook 1.3.3 (BSD-2-Clause)

License: `extern/minhook/LICENSE.txt`

```text
extern/minhook/CMakeLists.txt
extern/minhook/include/MinHook.h
extern/minhook/src/buffer.c
extern/minhook/src/buffer.h
extern/minhook/src/hook.c
extern/minhook/src/trampoline.c
extern/minhook/src/trampoline.h
extern/minhook/src/hde/hde32.c
extern/minhook/src/hde/hde32.h
extern/minhook/src/hde/hde64.c
extern/minhook/src/hde/hde64.h
extern/minhook/src/hde/pstdint.h
extern/minhook/src/hde/table32.h
extern/minhook/src/hde/table64.h
```

CMake's default MinHook backend compiles the complete library from this tree.
The current standalone Visual Studio project uses the SDK's direct D3D9 vtable
hook and therefore does not need MinHook object files for this target.

### nfsmw_sdk and loader (BSD-3-Clause)

Repository license: `LICENSE`. Loader source: `src/entry.c`.

```text
include/nfsmw_sdk/_generated_addrs.h
include/nfsmw_sdk/_generated_attrs.h
include/nfsmw_sdk/_generated_enums.h
include/nfsmw_sdk/_generated_structs.h
include/nfsmw_sdk/attributes.h
include/nfsmw_sdk/d3d9_hooks.h
include/nfsmw_sdk/enums.h
include/nfsmw_sdk/events.h
include/nfsmw_sdk/functions.h
include/nfsmw_sdk/globals.h
include/nfsmw_sdk/hooks.h
include/nfsmw_sdk/hotkeys.h
include/nfsmw_sdk/iat_hook.h
include/nfsmw_sdk/input.h
include/nfsmw_sdk/lua.h
include/nfsmw_sdk/midhook.h
include/nfsmw_sdk/nfsmw_sdk.h
include/nfsmw_sdk/platform.h
include/nfsmw_sdk/scan.h
include/nfsmw_sdk/structs.h
```

Build helpers:

```text
CMakeLists.txt
cmake/nfsmw_sdkHelpers.cmake
cmake/nfsmw-toolchain-mingw-i686.cmake
```

## Fresh-clone prerequisites

The source tree is complete. The remaining prerequisites are platform tools
provided by Windows/Visual Studio, not mod source dependencies:

- Visual Studio 2022 C++ x86 tools or newer x86 MSVC toolset
- Windows 10/11 SDK with `windows.h`, Direct3D 9 headers, and C/C++ runtimes
- System import libraries: `kernel32`, `d3d9`, `user32`, `gdi32`, and `dwmapi`
- Optional for the CMake path: CMake 3.16+ and an i686 MinGW-w64 toolchain

For a direct Visual Studio build, select **Win32** and **Release**, reload the
project if it was open during update, then choose **Clean** and **Rebuild**.
