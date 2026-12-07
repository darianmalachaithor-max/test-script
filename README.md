# NFSMW Stat Console

In-game ImGui overlay ASI plugin for **Need for Speed: Most Wanted (2005)**.
Press **F11** to show or hide the ReShade-style menu and mouse/keyboard
interaction. Built on the vendored nfsmw-2005-sdk and Dear ImGui 1.91.6.

## Overlay

The overlay is rendered through the game's Direct3D 9 EndScene hook and contains:

- **Player** — detect or enter a vehicle collection, display its live values,
  set absolute values, or apply signed deltas for mass, peak torque,
  grip, steering, and final gear.
- **Police** — scan the known police collections and apply mass or health
  deltas. Shared damage collections are updated only once.
- **AI & Traffic** — read/apply the SkipFE police/traffic toggles and traffic
  density, or force/release player AI control through verified game functions.
- **About** — hotkey and shared-vault behavior notes.

The menu captures mouse and keyboard window messages while visible so text
entry and controls are usable without interacting with the game's menus.
Press **F11** again or close the window to return control to the game.

Stat values live in the engine's attribute database:

| Control | Attribute behavior |
|---|---|
| Mass | `pvehicle.MASS` |
| Peak torque / acceleration | Scales `engine.TORQUE[0..8]` as one curve |
| Grip | Shifts `tires.STATIC_GRIP` and `DYNAMIC_GRIP` for both axles |
| Steering / turn | `tires.STEERING` |
| Final gear | `transmission.FINAL_GEAR` |
| Police health | `damagespecs.HIT_POINTS` |

All writes are checked for readable/writable memory and finite values before
mutation. Multi-point and bulk updates validate the complete target set first
to avoid partial writes caused by bad addresses.

## Install

1. Install an ASI loader (for example, Ultimate ASI Loader as `dinput8.dll`)
   next to `speed.exe`.
2. Copy `NFSMWStatConsole.asi` to the game's `scripts/` directory.
3. Start the game and press **F11**.

No external ImGui runtime files are required. Dear ImGui and its Win32/DirectX 9
backends are vendored under `extern/imgui/`.

## Build

The retail game is 32-bit, so every build must target **Win32/x86**.

**Visual Studio 2019/2022:** open
`stat_console/vs/NFSMWStatConsole.vcxproj`, select Win32, and build. The project
links the required `d3d9`, `user32`, `gdi32`, and `dwmapi` libraries.
If the project was already open while these sources were added, choose
**Reload Project**, then **Clean** and **Rebuild** it once so stale object/link
state is discarded. The ASI is written to
`stat_console/vs/bin/Release/NFSMWStatConsole.asi`.

**CMake / MinGW:**

```text
cmake -S . -B build -DCMAKE_TOOLCHAIN_FILE=cmake/nfsmw-toolchain-mingw-i686.cmake
cmake --build build --config Release
```

The build produces `NFSMWStatConsole.dll` and copies it to
`NFSMWStatConsole.asi`.

The complete vendored source/dependency inventory, licenses, build entry
points, and output paths are documented in [SOURCES.md](SOURCES.md).

## Limitations

- In-game behavior depends on the retail NFSMW executable and has not been
  exercised by the compile-only checks in this repository.
- The automatic player name comes from `SkipFEPlayerCar`, which is normally
  populated only in SkipFE setups. Use a vehicle collection name such as
  `bmwm3gtre46` in normal play.
- Edits affect shared attribute collections, newly spawned vehicles, and every
  vehicle that shares an edited engine, tires, transmission, or damage object.
- The police scan uses a fixed list of known `pvehicle` names; unavailable
  collections are omitted.
- AI/traffic globals are intended to affect later spawning or state updates,
  not retroactively replace already-spawned actors.
