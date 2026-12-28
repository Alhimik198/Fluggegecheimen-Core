# Fluggegecheimen

> Since 1.8.1 only **FluggegecheimenCore** (no settings panel, API, ini) is released. The panel's code stays in `src/UI` and builds with `-DFLUGGEGECHEIMEN_BUILD_FULL=ON`.

GPL-3.0-or-later SKSE64 procedural 3D mesh destruction and tree felling plugin for **Skyrim SE 1.5.97** and **AE 1.6.1170** (single Address Library DLL, zero `.esp` required).

## Features
- **True Procedural 3D Geometry Slicing**: Reads live geometry (`BSGraphics::TriShape` CPU or D3D11 staging buffer), slices along impact-driven planes, closes open cut faces with planar-UV ear-triangulated caps, and spawns independent `BSTriShape` visuals backed by `hkpRigidBody` + `hkpBoxShape`.
- **Tree Felling & Recursive Log Chopping**: Trees split cleanly near the axe/spell strike into a grounded static stump (`kFixed`) and a falling dynamic trunk (`kBoxInertia`) with topple torque; chopped trunks can be cut again into individual rolling logs and firewood.
- **Branch-Aware Plant Breaking**: Bushes fly apart as their real boughs, fronds and leaf clusters, and a felled tree sheds part of its crown (`bBranchBreak`, `iMaxBranchPieces`, `fTreeBranchShare`). The plant analysis comes from [Interactive Foliage](https://github.com/saruzoru/InteractivePlants) by Saruzoru (GPL-3.0-or-later).
- **Universal Object Categories**: Handles trees, bushes/shrubs/flora (including zero-collision meshes via ray-sphere fallback), boulders/rocks (repeatable surface chipping on large boulders into a static core + flying chips), furniture (tables/chairs/benches), containers (barrels/crates/chests with loot spill), pottery/clutter, and generic static props.
- **Safety Protections**: Ignores actors, quest objects, load doors, persistent refs, disabled objects, craft stations/beds, oversized architecture/terrain (`Fluggegecheimen_overrides.json` + heuristic filtering).
- **Persistence & Timed Respawn**: Stores broken objects in SKSE co-saves (`'SKFR'`) and automatically restores them after configurable `fRespawnDays` or via the in-game Restore action.
- **Settings panel (`Ctrl+F11`)**: a mod of its own, FluggegecheimenPanel, English and Russian. Core works without it.

## Elements and gear (1.5.0)
- Fire burns wood and plants, frost makes objects brittle, lightning splits trees (`[Elements]`).
- Worn armour and shields get dents where blows land and small pieces knocked out; nothing is taken off (`[Gear]`; NPCs only by default; kept in the save; off when Procedural Armor Destruction is installed).

## API for other mods
Since 1.4.0 the full mod also serves the FluggegecheimenCore API (SKSE plugins and the `FluggegecheimenCore` Papyrus script), so mods built for the framework, such as Projectile Wind Physics, work with it too. Install either this mod or FluggegecheimenCore, not both. See `API.md`.

## Build
Visual Studio 2022, CMake, vcpkg (`VCPKG_ROOT`; spdlog, imgui, triplet `x64-windows-static`) and
[CommonLibSSE-NG](https://github.com/alandtse/CommonLibVR) tag v4.39.3 with `patches/CommonLibSSE-NG-4.39.3.patch` applied, in a folder
`CommonLibSSE-NG` beside this one (or `-DCOMMONLIB_SSE_FOLDER=...`). The patch corrects a wrong virtual table and a wrong call: without it the
game crashes.
```bat
build.bat Release
```
Builds `Fluggegecheimen.dll` and `FluggegecheimenCore.dll` (framework build without the panel) from the same sources, runs `FluggegecheimenTests.exe` and, with `-DDEPLOY_CORE_DIR_AE=...`, copies the build to a mod folder.

## License
GPL-3.0-or-later, see `LICENSE`. `src/ThirdParty/IFol/` (plant analysis) is from Interactive Foliage, Copyright (C) 2026 Saruzoru, GPL-3.0-or-later. See `THIRD_PARTY_LICENSES.txt`.
