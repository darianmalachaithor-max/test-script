# NFSMW Stat Console

ASI plugin for **Need for Speed: Most Wanted (2005)** that opens a console at game launch for scanning and tweaking vehicle stats. Built on the [nfsmw-2005-sdk](https://github.com/s-b-repo/nfsmw-2005-sdk) (BSD-3, vendored here); attribute names/layouts come from the [nfsmw decomp](https://github.com/dbalatoni13/nfsmw).

## Console

```
> scan
Scan: vehicle found (bmwm3gtre46)
  mass   Mass: 1800.000
  accel  Acceleration (peak torque): ...
  grip   Grip: ...
  turn   Turn radius (steering): ...
  gear   Final gear ratio: ...
> mass
Change: -100
Updated mass: 1800.000 - 1700.000
```

| Command | Effect |
|---|---|
| `scan` | Find the player vehicle, list stats |
| `car <name>` | Set the vehicle collection name manually (e.g. `bmwm3gtre46`), then scans |
| `mass` `accel` `grip` `turn` `gear` `[amount]` | Add a signed amount to the stat (prompts if omitted) |
| `police` | Scan police vehicles (mass + health) |
| `copmass` `cophealth` `[amount]` | Add a signed amount to all scanned police vehicles |

How stats map to the game's attribute database:

- **mass** – `pvehicle.MASS`
- **accel** – peak of `engine.TORQUE[0..8]`; the whole curve is scaled
- **grip** – average of `tires.STATIC_GRIP`; static and dynamic grip (both axles) are shifted equally
- **turn** – `tires.STEERING`
- **gear** – `transmission.FINAL_GEAR`
- **cop health** – `damagespecs.HIT_POINTS` (linked from the cop's `pvehicle`)

## Install

Needs an ASI loader (e.g. Ultimate ASI Loader as `dinput8.dll`) next to `speed.exe`. Copy `NFSMWStatConsole.asi` into the game's `scripts/` (or game) folder.

## Build

**Visual Studio:** open `stat_console/vs/NFSMWStatConsole.vcxproj` (Win32/x86 only), build; output is `NFSMWStatConsole.asi`.

**CMake / MinGW (Linux or Windows):**
```
cmake -S . -B build -DCMAKE_TOOLCHAIN_FILE=cmake/nfsmw-toolchain-mingw-i686.cmake
cmake --build build
```

## Known limitations (read before use)

- **Untested in-game.** Compiles and hashes are verified against the decomp, but it hasn't been run against a real `speed.exe`.
- The SDK only exposes the player car name via `SkipFEPlayerCar`, which is set only when the frontend is skipped. In normal play use `car <name>`.
- Edits change shared attribute collections; they affect cars spawned afterwards and every car sharing the same tires/engine/transmission/damage collection.
- The cop list is a fixed set of known `pvehicle` names; missing ones are skipped.
