# NFSMW Stat Console

In-game ImGui overlay ASI plugin for **Need for Speed: Most Wanted (2005)**.
Press **F11** to show or hide the ReShade-style menu and mouse/keyboard
interaction. Built on the vendored nfsmw-2005-sdk and Dear ImGui 1.91.6.

## Overlay

The overlay is rendered through the game's Direct3D 9 EndScene hook and contains:

- **Player > Overview** — quick mass, peak torque, combined grip, steering,
  final gear, and braking controls. Detailed values can be set, adjusted by a
  signed delta, or reset to the value captured by the current vehicle scan.
- **Player > Chassis** — aero CG/coefficient, drag coefficient, front axle,
  front weight bias, render motion, track width, wheelbase, and mass.
- **Player > Suspension** — ride height, spring stiffness, and shock stiffness.
- **Player > Handling** — aspect ratio, dynamic grip, grip scale, rim size,
  section width, static grip, steering, yaw control, and yaw speed.
- **Player > Engine** — engine braking, flywheel mass, idle, max RPM, redline,
  speed limiter, and peak torque.
- **Player > Transmission** — clutch slip, differential, final gear, three
  gear-efficiency entries, seven gear ratios, optimal shift, shift speed,
  torque converter, and torque split.
- **Player > Turbo** — high/low boost, PSI, spool response, spool-down time,
  spool-up time, and vacuum.
- **Police** — cop mass, health, damage multiplier, ram-force multiplier, max
  heat, respawn time, the SkipFE police toggle, plus per-vehicle access to
  linked mass, health, torque, grip, steering, engine RPM/speed limiter,
  all gear-efficiency/ratio slots, and induction/boost values.
- **AI Racers** — one catch-up enable toggle. Disabling snapshots and zeros the
  verified CatchUp, CatchUpIntegral, CatchUpDerivative, and CatchUpSpread
  attributes; newly loaded target collections are picked up automatically.
- **Traffic** — density, SkipFE traffic toggle, street speed, and highway
  speed.
- **Paint** — preview-only HSV body paint and window-tint picker. Live Apply is
  explicitly disabled until the SDK exposes a verified active `RideInfo`
  pointer and RGB/ARGB material representation.
- **Appearance** — embedded Droid Sans font scale, key text/background/accent/
  border colors, apply/reset controls, and explicit geometry saving.
- **About** — hotkey, category, reset, and shared-vault behavior notes.

The menu captures mouse and keyboard window messages while visible so text
entry and controls are usable without interacting with the game's menus.
Press **F11** again to return control to the game.

Data tables use fixed initial column widths rather than content-proportional
stretch sizing, so DELTA and other boundaries do not recalculate when digits
change. Drag any vertical table border to resize that column; drag the short
horizontal grip below a table to change all of its row heights. Both column
geometry and row heights persist beside the ASI and change only from an
explicit drag or a reset action.

Stat values live in the engine's attribute database:

| Control | Attribute behavior |
|---|---|
| Mass | `pvehicle.MASS` |
| Peak torque / acceleration | Scales `engine.TORQUE[0..8]` as one curve |
| Grip | Shifts `tires.STATIC_GRIP` and `DYNAMIC_GRIP` for both axles |
| Steering / turn | `tires.STEERING` |
| Final gear | `transmission.FINAL_GEAR` |
| Police health | `damagespecs.HIT_POINTS` |
| Array values | Explicit indexes for transmission efficiency/ratio slots |

Suspension values use the linked suspension collection and support both axle
pair and scalar storage shapes. Every AI Racer control resolves only named
`aivehicle` collections and logs how many writable targets were found or why
the apply failed.

The Suspension tab now tries all linked/front/rear suspension references, then
the exact vehicle, `default`, and `player` collections. Its resolver validates a
readable value and a writable target before enabling each row; hover a disabled
row for the reason or use **Rescan linked suspension**.

AI Racer values are rescanned from both `aivehicle` and `racetable` classes.
The tab exposes a single **Enable AI racer catch-up** toggle. Disabling stores
each resolved pointer's original value and sets all four catch-up attributes
to zero; enabling restores those snapshots. A one-second lifecycle check
discovers newly recreated targets and writes only values not already zero.

## Paint limitation

The **Reset vehicle** control is intentionally disabled: the bundled SDK
exposes `ResetCar::Construct`, which creates a reset behavior from a
`BehaviorParams`, but does not expose a verified command or message that safely
resets the active player. Injecting/constructing that behavior without the
game-owned parameter/state object is unsafe.

The SDK verifies `CarSlotId_BasePaint`, `CarSlotId_WindowTint`,
`RideInfo::GetPart`, and `RideInfo::SetRandomPaint`, but `CarPart` stores part
hashes/IDs rather than RGB/ARGB values and no verified live player `RideInfo`
pointer is available. The Paint tab therefore provides a wheel/preset preview
and clearly disables live Apply rather than writing guessed render memory.

All writes are checked for readable/writable memory and finite values before
mutation. Multi-point and bulk updates validate the complete target set first
to avoid partial writes caused by bad addresses.

## Install

1. Install an ASI loader (for example, Ultimate ASI Loader as `dinput8.dll`)
   next to `speed.exe`.
2. Copy `NFSMWStatConsole.asi` to the game's `scripts/` directory.
3. Start the game and press **F11**.

Install **only `NFSMWStatConsole.asi`** for an ASI-loader setup. Do not also copy
`NFSMWStatConsole.dll`; the `.asi` is the complete Win32 module with the static
MSVC runtime and all ImGui code linked in. The DLL output is retained only for
BepInEx/native-loader workflows. Dear ImGui and its Win32/DirectX 9 backends
are vendored under `extern/imgui/`. Droid Sans 18 px is embedded from
`extern/fonts/`; no machine-absolute or external runtime font path is used.

The main window is moved and resized only by the user. Geometry is persisted
in `NFSMWStatConsole.imgui.ini` beside the ASI. Font scale and colors are saved
in `NFSMWStatConsole.appearance.ini` only when Apply or Reset is used. Applying
appearance settings does not rebuild the font atlas or move/resize the panel.

The menu starts hidden. **F11** shows it and then edge-toggles it on/off.
Holding F11 does not repeatedly toggle the overlay. Mouse and keyboard input
are captured only while the menu is visible, and D3D9 Reset/device changes do
not alter the visibility state.

## Troubleshooting no-overlay loads

The ASI writes a small, event-only `NFSMWStatConsole.log` beside the ASI. It
does not log every frame. A healthy load reaches these events in order:

```text
ASI plugin main entered in speed.exe
D3D9 hook worker waiting for a live device
D3D9 dual Present/EndScene monitor attached
D3D9 first render callback received device=0x...
D3D loading indicator drawn before ImGui backend ready
Win32 window subclass installed
WndProc is authoritative F11 source hwnd=0x... thread=...
ImGui Win32/DX9 initialized hwnd=0x... device=0x...
WndProc: F11 overlay visible
Overlay frame entering ImGui::NewFrame
ImGui overlay frame valid=1 draw_lists=... vertices=... indices=...
ImGui DX9 DrawData submitted in active EndScene
```

If the embedded Droid Sans DX9 texture cannot be created, the ASI retries once
with ImGui's known-working default font. It never reports a ready backend
until the font atlas has a non-null DX9 texture ID. A persistent font/init
failure draws a small red square in the upper-left and logs either
`Droid Sans DX9 font texture creation failed` or
`Default font DX9 texture creation failed`.

Both vtable slots remain attached and are monitored. EndScene becomes the
renderer while recurring; Present activates only if EndScene has stopped for
the fallback window. This prevents double rendering while guaranteeing a
continuously invoked path. The first 20 `Present` and `EndScene` callback
counts, then one heartbeat at least every 5 seconds while each callback keeps
running, are logged to prove hook persistence. A
`slot externally owned`, `device pointer changed`, or `slot repaired` line means
the monitor detected another component/device lifecycle transition.

While the D3D callback exists but ImGui is not ready, three cyan/orange bars
appear at the top center of the game window.
The subclassed game-window `WndProc` is the only authoritative F11 source.
`GetAsyncKeyState` is used only until the WndProc has observed its first F11
message. This prevents duplicate physical-key events from toggling the menu
more than once.

If the file is absent, the ASI loader did not load the module or the game
executable did not pass the `speed.exe` target check. If it stops at `waiting
for a live device`, verify the expected 32-bit retail executable and ASI
loader. No render callback means the chosen Present/EndScene vtable is not being
called. A callback but no `ImGui ... initialized` line means window/backend
initialization failed; the three-bar indicator should remain visible. If
`ImGui first overlay frame rendered` is absent after pressing F11, check the
F11 source log and DrawData counts. Keep the log with the ASI when reporting.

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
