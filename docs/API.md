# FluggegecheimenCore API

The API is served by FluggegecheimenCore (`FluggegecheimenCore.ini`). The full Fluggegecheimen mod (1.4.0-1.8.0, no longer
released) serves the same API; if it is still installed, Core stays idle: remove it. `GetAPI()` finds either one.
Break calls ignore the object's HP and are queued to the main thread. To respect HP use `DamageRef` (version 3).

## SKSE plugins (C++)
Copy `include/FluggegecheimenAPI.h` (MIT) into your project.
```cpp
#include "FluggegecheimenAPI.h"
// kDataLoaded or later
if (auto* fg = FluggegecheimenAPI::GetAPI()) {
    fg->BreakRef(ref->GetFormID(), nullptr, nullptr, 1.0f);          // whole object
    const float p[3]{ x, y, z };
    fg->BreakBranch(tree->GetFormID(), p, nullptr, 1.0f);             // one bough nearest to p
    fg->AddBrokenListener([](std::uint32_t id, FluggegecheimenAPI::Kind k, bool branchOnly, void*) { /* ... */ }, nullptr);
}
```
Results: `Queued`, `InvalidRef`, `NotLoaded`, `NotBreakable`, `AlreadyBroken`, `NotATree`, `Disabled`.
`NotATree` from BreakBranch also means a plant whose model has no boughs to take off (known after the first try): break it whole instead.

## Papyrus
Script `FluggegecheimenCore`: `BreakRef`, `BreakRefAt`, `BreakBranch`, `BreakBranchAt`, `CanBreak`,
`GetBreakReason`, `IsBroken`, `RestoreRef`, `GetVersion`.
```papyrus
FluggegecheimenCore.BreakRef(akTree)
FluggegecheimenCore.BreakBranchAt(akTree, x, y, z)
RegisterForModEvent("FluggegecheimenCore_OnBroken", "OnFgBroken")
Event OnFgBroken(string eventName, string kind, float branchOnly, Form brokenRef)
EndEvent
```

## ini
`bGameHitDetection` (true): objects also break from the game's own hits, using HP. false = API only.
`bSingleBranchOnHit` (false): non-lethal hits on trees/bushes knock off one bough each.

Note: a tree that lost boughs is shown as a runtime copy until it is felled, the cell unloads or `RestoreRef`
is called; then it is whole again (lost boughs are not saved).

## Version 2: rays and boughs

`GetAPI()` returns `IV2*` (a superset of IV1; `RequestPluginAPI(1)` still returns IV1).

```cpp
const float a[3]{ x1, y1, z1 }, b[3]{ x2, y2, z2 };
fg->BreakAlongRay(a, b, 1.0f, /*branchOnly*/ true);      // any thread, queued
std::uint32_t id = fg->FindBreakableAlongRay(a, b, hit); // MAIN THREAD only; hit = float[3] or null
int lost = fg->GetBrokenBranchCount(treeId);
```

The ray finds what a weapon would hit, plus bushes/grass/plants that have no collision. With branchOnly on
something that is not a tree/bush, that object breaks whole.

Papyrus:

```papyrus
ObjectReference r = FluggegecheimenCore.BreakAlongRay(x1, y1, z1, x2, y2, z2, 1.0, True)
ObjectReference t = FluggegecheimenCore.FindBreakableAlongRay(x1, y1, z1, x2, y2, z2)
Float[] p = FluggegecheimenCore.GetLastRayHitPoint()
Int n = FluggegecheimenCore.GetBrokenBranchCount(t)
```

Lost boughs are saved (with bPersistDestroyedAcrossSaves) and rebuilt when the plant loads again.

### RestoreAll (v2)
`RestoreAll()` (C++ `IV2`, Papyrus `FluggegecheimenCore.RestoreAll()`) undoes everything the mod keeps in the save:
every broken object comes back, every tree regains its boughs, all pieces are removed. Returns how many objects
and trees it restores.

**Uninstalling:** call `RestoreAll()`, save, then remove the mod. Broken objects are disabled through the game itself,
so without this step they stay gone in that save after the mod is removed.


## Version 3 (Fluggegecheimen / Core 1.6.0): damage, elements, gear, switches
Use `FluggegecheimenAPI::GetAPI3()` (null on older versions; `GetAPI()` keeps returning IV2 for old mods).
```cpp
if (auto* fg = FluggegecheimenAPI::GetAPI3()) {
    fg->SetToggle(FluggegecheimenAPI::Toggle::GameHitDetection, false);   // your own system decides
    fg->SetToggle(FluggegecheimenAPI::Toggle::GameGearDetection, false);
    fg->DamageRef(ref->GetFormID(), 40.0f, FluggegecheimenAPI::Element::Fire, nullptr, nullptr);  // uses HP
    float maxHp = 0.0f;
    const float hp = fg->GetRefHealth(ref->GetFormID(), &maxHp);
    fg->DamageGear(actor->GetFormID(), FluggegecheimenAPI::GearSlot::Shield, 25.0f, FluggegecheimenAPI::Element::None);
    fg->AddGearBrokenListener([](std::uint32_t actor, std::uint32_t armor, FluggegecheimenAPI::GearSlot, void*) { /* ... */ }, nullptr);
}
```
- `DamageRef`: damage through the object's HP with the element's effect (fire sets wood and plants burning, frost makes
  things brittle, lightning splits trees); breaks only when HP runs out. Works with `GameHitDetection` off.
- `GetRefHealth`: HP left (full for an object never hit), -1 if it cannot break.
- `DamageGear` / `BreakGear` / `GetGearDurability`: worn armour and shields (slots Body, Head, Hands, Feet, Shield).
  Since 1.7.0 gear is never taken off: damage presses dents (and sometimes knocks small pieces out); `BreakGear`
  wears a piece through at once (heavy dents); the gear listener fires when a piece is worn through.
  Need `GearDamage` on; work with `GameGearDetection` off. 
- `AddGearBrokenListener`: main thread, when a piece is worn through (durability 0); it stays on the actor.
- Switches (`GetToggle`/`SetToggle`): GameHitDetection, ElementEffects, GearDamage, GameGearDetection, GearDamagePlayer,
  GearShatter. They last until the game is closed or the ini is reloaded; the ini is not rewritten. While the
  settings panel of the full mod is open, its own values are applied every frame.

Papyrus (script `FluggegecheimenCore`, `GetVersion()` returns 3): `DamageRef`, `DamageRefAt`, `GetRefHealth`,
`GetRefMaxHealth`, `DamageGear`, `BreakGear`, `GetGearDurability`, `GetGearMaxDurability`, `GetToggle`, `SetToggle`.
Elements 0 none, 1 fire, 2 frost, 3 shock; slots 0 body, 1 head, 2 hands, 3 feet, 4 shield;
switches 0..5 in the order above.
```papyrus
RegisterForModEvent("FluggegecheimenCore_OnGearBroken", "OnFgGearBroken")
Event OnFgGearBroken(string eventName, string slot, float armorFormID, Form akActor)
EndEvent
```
`armorFormID` is a float and exact only up to 0x00FFFFFF (the game's own forms). For armour from other plugins it is rounded:
ask the actor what is worn in `slot`, or use the C++ listener, which gets the exact FormID.

An unknown slot number is refused (false, or -1 for the durability). `DamageRef` and `DentRef` answer like `BreakRef`:
NotLoaded, NotBreakable (since 1.12.2).


## Version 4 (1.8.0): dents in objects
`FluggegecheimenAPI::GetAPI4()` (null on older versions).
- `DentRef(ref, hitPoint, hitDir, radius, chips)`: a dent where hitPoint is (null = middle of the object), along hitDir
  (null = from the player); radius 0 = `fPropDentSize`; chips = small pieces fly off. Ignores HP and the PropDents
  switch; the object stays. Furniture, containers, fences, other props, rocks; trees and bushes: NotBreakable.
  Saved with the game and pressed again when the cell loads. One dent at a time per object.
- `GetDentCount(ref)`, `ClearDents(ref)` (the object looks whole again).
- Switch `Toggle::PropDents` (Papyrus 6): hits that do not break a prop leave dents.

Papyrus (`GetVersion()` returns 4): `DentRef(akRef, afRadius = 0.0, abChips = True)`,
`DentRefAt(akRef, x, y, z, dirX = 0, dirY = 0, dirZ = 0, afRadius = 0.0, abChips = True)`, `GetDentCount`, `ClearDents`.

## Version 5 (1.8.1): gear repair
`FluggegecheimenAPI::GetAPI5()` (null on older versions).
- `RepairGear(actor, slot)`: the piece worn in that slot gets its full durability back and loses its dents.

Papyrus (`GetVersion()` returns 5): `RepairGear(akActor, aiSlot)`. Slots as in version 3.

`GetVersion()` of the C++ interfaces always answers 2, also on IV6; what is served shows in GetAPI3()...GetAPI6().

## Version 6 (1.9.0): settings, inspector, highlight, exclusions
`FluggegecheimenAPI::GetAPI6()` (null on older versions, and before Core has handled kDataLoaded: ask in an SKSE task queued
from your kDataLoaded handler, or later). C++ only, no Papyrus functions. The mod FluggegecheimenPanel uses nothing else.
- Settings by ini key: `GetSettingCount`, `GetSettingInfo` (section, type, range, default), `GetSetting`, `SetSetting`
  (applies at once, clamped), `SaveSettings` (writes only the changed keys, comments stay), `ReloadSettings`, `ResetSettings`.
  A game load saves unsaved changes and reads the ini again.
- `GetCrosshairRef()`, `GetRefInfo(ref, &info)`: MAIN THREAD ONLY. Set `info.structSize = sizeof(info)` first.
  Kind, health, size, dents, model, and the reason if it does not break.
- `SetHighlight(flags, range)`: tints objects around the player: green breaks, yellow only chips, violet excluded, red does
  not break. `SetSelectedRef` (cyan), `GetHighlightMarks` (positions, for picking with the mouse).
- Exclusions (models that never break, kept in `FluggegecheimenCore_blacklist.txt`): `AddExclusion`, `RemoveExclusion`,
  `GetExclusionCount`, `GetExclusion`.
- `GetStats`, `ClearPieces` (removes debris).
