# FluggegecheimenCore

The Fluggegecheimen destruction engine without the in-game settings panel, with an API that lets other SKSE plugins and Papyrus scripts break objects (whole, or one tree bough at a time). Settings: `SKSE/Plugins/FluggegecheimenCore.ini`. API: [API.md](API.md).

Settings in the game: install the separate mod FluggegecheimenPanel (1.9.0+ of this framework). Core works without it.

This is the released version of Fluggegecheimen since 1.8.1. If you have the full mod (`Fluggegecheimen.dll`, up to 1.8.0), remove it: while it is installed this one stays idle. Broken objects, dents and settings of the full mod are not carried over.

---

# Fluggegecheimen

GPL-3.0-or-later SKSE64 procedural 3D mesh destruction and tree felling plugin for **Skyrim SE 1.5.97** and **AE 1.6.1170** (single Address Library DLL, zero `.esp` required).

## Features
- **True Procedural 3D Geometry Slicing**: Reads live geometry (`BSGraphics::TriShape` CPU or D3D11 staging buffer), slices along impact-driven planes, closes open cut faces with planar-UV ear-triangulated caps, and spawns independent `BSTriShape` visuals backed by `hkpRigidBody` + `hkpBoxShape`.
- **Tree Felling & Recursive Log Chopping**: Trees split cleanly near the axe/spell strike into a grounded static stump (`kFixed`) and a falling dynamic trunk (`kBoxInertia`) with topple torque; chopped trunks can be cut again into individual rolling logs and firewood.
- **Branch-Aware Plant Breaking**: Bushes fly apart as their real boughs, fronds and leaf clusters, and a felled tree sheds part of its crown (`bBranchBreak`, `iMaxBranchPieces`, `fTreeBranchShare`). The plant analysis comes from [Interactive Foliage](https://github.com/saruzoru/InteractivePlants) by Saruzoru (GPL-3.0-or-later).
- **Universal Object Categories**: Handles trees, bushes/shrubs/flora (including zero-collision meshes via ray-sphere fallback), boulders/rocks (repeatable surface chipping on large boulders into a static core + flying chips), furniture (tables/chairs/benches), containers (barrels/crates/chests with loot spill), pottery/clutter, and generic static props.
- **Things on Broken Objects**: What stood on a broken table or shelf falls down whole, breaks or drops; torches, candles and signs go with what held them.
- **Dents and Craters**: Hits dent props, rocks, the ground, worn armour and shields (visual only).
- **Safety Protections**: Ignores actors, quest objects, load doors, persistent refs, disabled objects, craft stations/beds, oversized architecture/terrain (`FluggegecheimenCore_overrides.json` + heuristic filtering).
- **Persistence & Timed Respawn**: Stores broken objects in SKSE co-saves (`'FGCR'`) and automatically restores them after configurable `fRespawnDays` or through the API.

## Keep an object from breaking
- With FluggegecheimenPanel: look at it and press **Shift + Delete**, or use the Exclusions tab.
- Without the panel: write the path of its model, one per line, into `SKSE/Plugins/FluggegecheimenCore_blacklist.txt`, for example `clutter\barrel01.nif`.
- Whole kinds are switched off in `[Categories]` of the ini.

An exclusion is for the model: every object that looks the same stops breaking.

## Uninstall
Restore everything first: Papyrus `FluggegecheimenCore.RestoreAll()`, then save and remove the mod. Otherwise broken objects stay gone in that save.

## Build
Visual Studio 2022, CMake, vcpkg (`VCPKG_ROOT`; spdlog, imgui, triplet `x64-windows-static`) and
[CommonLibSSE-NG](https://github.com/alandtse/CommonLibVR) tag v4.39.3 with `patches/CommonLibSSE-NG-4.39.3.patch` applied, in a folder
`CommonLibSSE-NG` beside this one (or `-DCOMMONLIB_SSE_FOLDER=...`). The patch corrects a wrong virtual table and a wrong call: without it the
game crashes.
```bat
build.bat Release
```
Builds `FluggegecheimenCore.dll`, runs `FluggegecheimenTests.exe` and, with `-DDEPLOY_CORE_DIR_AE=...`, copies the build to a mod folder.

## License
GPL-3.0-or-later, see `LICENSE`. `src/ThirdParty/IFol/` (plant analysis) is from Interactive Foliage, Copyright (C) 2026 Saruzoru, GPL-3.0-or-later. See `THIRD_PARTY_LICENSES.txt`.
