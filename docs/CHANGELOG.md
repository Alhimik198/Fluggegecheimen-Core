# Changelog

## 1.13.0 (API version 6)
- Torn breaks: wood splinters, stone and pottery break unevenly instead of along a ruler. The two halves still fit together. fBreakRoughness in [Fracture] sets the height of the teeth (0 = straight cuts as before).
- Pieces collide by their own shape, no longer by a box around it: they do not float on corners that are not there, lie on their real faces and tip over their real centre of mass. Fallen trunks with a crown, boughs and stumps keep their box.
- Pieces go one after another at the end of their time, each shrinking into the ground, instead of all at once.
- Durability depends on size (bHealthBySize in [Categories], on): things much bigger than usual for their kind take up to five times more, much smaller ones down to half. Things of ordinary size keep exactly the health from the settings; plants and rocks are not affected.
- No more hitch when something big breaks: objects are cut into pieces on a thread of their own, the pieces come a few frames later. A felled pine held the game for a tenth of a second. RestoreRef calls off a break that is still on its way.
- Power attacks do their extra damage (x1.65). The game does not say so for objects and had partly forgotten it when the blow landed.
- The ground around a crater no longer turns into spikes with complex parallax for terrain (Terrain Helper).
- Dents in the hollows of a rock: only crumbs came off there.
- Stumps and fallen logs break into pieces. They were felled like trees, and the upper half of a stump stood in the air.
- Parts of a piece that do not hold together fall apart: no more walls of a hollow stump or legs of a table hanging in the air beside each other.
- Big stumps and other large wooden things break into many more pieces instead of eight huge ones.
- Pieces of stumps are solid and not black inside. Pieces with an open back are drawn from both sides: parts of them seemed to hang in the air.
- What is left of a felled tree has no invisible collision above the cut.
- Rocks that lie on the ground beside a broken stump or tree stay whole.
- Pieces of rocks are solid. The game's rocks have no bottom, so their pieces were hollow shells.
- Things are no longer taken for others because of a word inside their name: iron claymores for rocks ("ore"), street lamps for trees, Raven Rock's houses for rocks, stables for tables. Works with an old overrides file too.
- Bare hands are weaker than any weapon (they did more than a dagger or a sword). Claws and other bonuses to unarmed damage count.
- Fog, motes and other effects (models in Effects, except cobwebs), idle markers and invisible chairs no longer count as breakable.

## 1.12.3 (API version 6)
- Fixed a crash after a crater in the landscape: when fire, blood or a blow left its mark on the ground there, the game read past the end of a list. If the game's code is not as expected (an unknown version), there are no craters in the landscape instead; the log says so.
- Helmets that cover the hair and not the head, the iron one for example, wear out and take dents like the others.
- DamageGear and BreakGear answer false when nothing is worn in that slot, or when it cannot be damaged now (switched off, Procedural Armor Destruction is installed).
- Invisible markers of the editor (MarkerXHeading.nif and others) no longer count as breakable.

## 1.12.2 (API version 6)
- One swing breaks what it was aimed at, and nothing else. The game reports a hit for everything a weapon passes through, and each report broke something: with the barrel went the roof above it and the partition beside it. These reports now count only when the blow itself met nothing that can break, and then only the one nearest to the aim. A swing no longer breaks an object and one of its fresh pieces at once. Arrows, spells and other characters are not affected.
- Pieces no longer jump for seconds inside a neighbouring object. A wall that stands in a deck or a roof that runs into a house breaks into pieces that start inside the deck or the house; they fall out of it, and the guard that keeps pieces above the floor put them back inside, ten times. They are now let go. Pieces that do fall through a floor are put back as far as they reach, not partly inside it.
- Craters in the landscape failed in many places: the ground was looked for among spare shapes that are not drawn. The drawn ones are used now.
- Dents saved with the game are pressed again only when the object's area is ready, and tried again if that fails; before, the object could stay without them.
- Places where characters sit or lean (invisible furniture markers) no longer count as breakable.
- API: a gear slot that does not exist is refused; it used to mean the body. DentRef and DamageRef refuse what BreakRef refuses (not loaded, not breakable) instead of answering Queued. Positions and directions that are not numbers are refused.
- A blow at bare ground left its crater when the swing began; now when the weapon gets there.
- The log says why, when a crater in the landscape cannot be made.

## 1.12.1 (API version 6)
- Melee blows land when the weapon gets there. Until now objects, bushes above all, broke as soon as the swing began, and power attacks earlier still. The blade is followed through the swing: the blow counts when it touches the target, is as close as it will get, or when the game deals its own hit (HitFrame). An interrupted attack breaks nothing.

## 1.12.0 (API version 6)
- Craters in the streets and squares of the cities and on roads (bPavingDents, on). Whiterun's streets, for example, are building models, not landscape. Only the look changes: they still never break. The struck part of the model is swapped for a copy with its own material, so snow, parallax and blending stay as they were.
- Like the craters in the landscape these are gone when the area unloads. fGroundDentRadius and iGroundDentMax apply to both.
- Fixed: ground with a crater could stay invisible after loading a save in the same place.

## 1.11.1 (API version 6)
- Craters in the ground: a blow aimed down now reaches the ground in front of the player. Before, its rays were too short unless you looked almost straight down, and then they could end at the player's own body.
- Explosions caused by the player leave a crater twice the usual size.
- Craters appear in the landscape only. In towns and on roads the ground is often a building model; the log now names it.
- Our rays and pieces no longer use Havok system group 0, for which the game skips its collision layer masks: pieces met weapon swings and Precision's attack shapes again after half a second, stumps always, and invisible trigger boxes stopped blows.
- bDebrisPassThroughPlayer works for the whole life of a piece.
- Fixed a possible crash when a broken piece could not be placed in the world, and one when the game closes.
- A blow that does not break an object no longer plays its sound twice; two lists are now cleared when another save is loaded.

## 1.11.0 (API version 6)
- More things break. Everything in the folders of buildings used to be protected; now an exact list checked against all models of the game lets through what is no part of a building:
  - bDestroyStreetProps (on): lamp and sign posts, shutters, trellises, planters, chains, nests, hanging garlic.
  - bDestroyWoodenParts (on): beams, ladders, partitions, stable doors, market stalls.
  - bDestroyWalkwaysAndWalls (off: you and NPCs can lose a path): boardwalks and docks, low stone walls of farms (large ones chip like rocks).
- Houses, city walls, bridges, terrace walls and the docks that carry Riften's houses stay protected, as do quest and scripted objects.
- Locked doors are protected even when a group or an override rule matches their name.

## 1.10.1 (API version 6)
- Dents in worn armour were far too large: actors looked like crumpled dolls. They are now about half as wide and a third as deep, never add up beyond a limit, and a piece takes at most 16. Leather dents less than plate, cloth hardly at all.
- The size of a dent depends on the blow only, no longer on fGearDurability (with a low value every hit left the largest dent).
- New setting fGearDentSize. Large dents in existing saves are reduced when the save is loaded.

## 1.10.0 (API version 6)
Fixed
- Craters in the ground never appeared: the game's own landscape vertex format was refused, and three quarters of every cell were not found at all.
- Armour and shields: dents are larger, deeper and have a clear rim; blows land on the body instead of nearly always on the hands; a worn-through piece goes on taking marks, and the blow that wears it through batters the whole piece. Shields get extra points where they are hit, so that flat plates really bend. The log says once per piece what can be dented.
- Pieces of broken objects were invisible in interiors that are divided into rooms.
- Pieces fell through thin interior floors.
- Physics bodies stayed behind in the world of an interior the player had left.
- Furniture could count as pottery ("furniture" contains "urn"). Sharpening wheels are protected as workstations.
- Urns with contents spill them.
- Flames and glows are not cut into pieces; projectiles, hazards and effects are never broken; projectiles and explosions that end while they are handled cannot crash the game.
- Statics that other mods place by script during play ignore ordinary hits (their own API calls still work).

New
- What stood on or hung from a broken object goes with it: small things fall down whole (bSupportedObjectsFall, iMaxFallenObjects, fFallenObjectLifetimeSec), torches and candles go with their flames (bLightsBreakWithSupport), signs with their post. What also stands on something else stays.
- iMaxBreaksPerFrame: many objects breaking at once are spread over several frames.

Most of the interior, support and queue work comes from the VR port by AirWolf359 and H☬SE (https://github.com/AirWolf359/Fluggegecheimen-VR).

## 1.9.0 (API version 6)
- For the new separate mod FluggegecheimenPanel (settings, inspector, exclusions in the game) and any other panel: API v6 reads, changes, saves and resets every setting, describes an object, tints breakable objects and edits the exclusions. Core still works without any panel.
- Saving settings changes only the changed values: comments, order and unknown lines of the ini stay.
- Values in the ini outside their range are brought back into it; a broken value keeps the default.
- With bPersistDestroyedAcrossSaves=false broken objects were hidden but not remembered, so nothing could bring them back. Now they return when a game is loaded, and RestoreRef / RestoreAll work.
- Highlight colours: yellow = only chips come off, violet = excluded, red = does not break.
- Messages in the game are English by default (iLanguage, [UI]); they were Russian for everyone.
- FluggegecheimenAPI.h compiles without other headers included first.

## 1.8.1 (API version 5)
- Only FluggegecheimenCore is released from now on; the settings panel will be a separate mod.
- Core: objects whose mesh is only in video memory never broke, and the video buffers of removed pieces were never freed (both ran only from the settings panel's code). Core now has its own render hook.
- One blow reported twice counts with the stronger damage, not the first one (arrows often did 10 damage instead of 45-55). API damage and burn ticks are never merged with other hits.
- Arrows no longer break arrows stuck in things.
- Dents, HP and gear wear of the previous session no longer show up in a new game.
- Saved dents that cannot be pressed again are not retried every half second.
- The dented copy of a movable object follows it, and goes away when the object does.
- Ini: HP per category, fPlantMinHeight, supported items and sinking boughs are listed; iRockHitsToBreak and fRockUnbreakableSize (did nothing) are gone; bDebugLog logs every dent and gear hit.
- API v5: RepairGear.

## 1.8.0 (API version 4)
- Dents in props: furniture, containers, fences and other props get a dent where a hit lands that does not break them, and small pieces fly off (bPropDents, fPropDentSize, iPropDentMax, bPropDentChips; menu: Fracture & Trees). Same technique as the rock craters: the object is shown as its dented copy, its own collision stays. A later breaking blow shatters the dented shape.
- Dents (props and rock craters) are kept in the save and pressed again when the cell loads; Restore world / RestoreRef / RestoreAll forget them.
- API v4 (GetAPI4, Papyrus GetVersion() = 4): DentRef / DentRefAt, GetDentCount, ClearDents, switch PropDents (6).

## 1.7.1
- Worn armour (cuirass, gauntlets, boots, helmets) gets no holes any more: nothing is drawn under it, so a hole showed empty space. A chip now leaves a deeper, sharper gouge and flies off as a copy of that spot. Shields still get holes.

## 1.7.0
- Gear no longer comes off. Every blow presses a dent into the worn piece where it landed (blocks: the shield) and sometimes knocks a small piece out that flies off as debris; the bigger the blow, the bigger the dent. A worn-through piece (durability 0) keeps its look and takes no more marks. The piece hit is the one nearest to the attacker's weapon (or the side a shot came from).
- Body armour, gauntlets, boots, helmets (skinned): own copy of the skin partition, vertices pressed in, triangles of knocked-out pieces dropped (technique of Procedural Armor Destruction by nozarashi001, GPL-3.0-or-later). Shields and other rigid parts: replaced by a dented copy.
- Dents and wear are kept in the save and pressed again when the actor's 3D is rebuilt (re-equip, cell reload).
- bGearShatter now means "small pieces fly off"; API BreakGear wears a piece through (heavy dents), the gear listener / OnGearBroken event fires when a piece is worn through.

## 1.6.0 (API version 3)
- DamageRef: damage through the object's HP with an element (fire / frost / shock); breaks only when HP runs out; works with bGameHitDetection=false.
- GetRefHealth; DamageGear / BreakGear / GetGearDurability for worn armour and shields; gear-broken listener and the Papyrus mod event FluggegecheimenCore_OnGearBroken.
- Runtime switches GetToggle / SetToggle: game hits, elements, gear damage, game hits on gear, player's gear, shatter.
- New ini key bGameGearDetection (true): false = gear wears only through the API.
- Papyrus script FluggegecheimenCore: the same functions; GetVersion() returns 3. GetAPI() (IV2) is unchanged for older mods; new mods use GetAPI3().

## 1.5.0
- One source tree: Fluggegecheimen.dll (with the settings panel) and FluggegecheimenCore.dll (framework, no panel) are built together from this project; both get every change.
- Elements: fire burns wood, plants, furniture and containers for a few seconds (fBurnSeconds, fBurnDps), frost makes objects brittle (fFrostBrittleSeconds, fFrostBrittleMult), lightning splits trees; per-kind damage multipliers (fire 2x bushes, 0.3x rocks; frost 1.5x pottery; shock 1.75x trees). Element is read from the spell, the projectile's spell or the weapon's enchantment. [Elements] in the ini, bElementEffects.
- Gear: worn armour and shields wear out from hits (blocks hit the shield, otherwise body 55% / head / hands / feet), heavy armour and armour rating last longer, fire hurts leather and cloth more. A worn-through piece is removed (quest items never) and a world copy shatters with the destruction engine. NPCs only by default (bGearDamagePlayer). Off automatically when Procedural Armor Destruction is installed. [Gear] in the ini.
- Wear on gear is kept for the session (not saved yet).

## 1.4.0
- The full mod now serves the FluggegecheimenCore API (C++ RequestPluginAPI + `FluggegecheimenCore` Papyrus script): Projectile Wind Physics and other framework users work with it. If FluggegecheimenCore is also installed it stays idle.
- Engine synced with FluggegecheimenCore: single-bough breaking, saved bough state, ray queries.
- New ini keys: bGameHitDetection (true), bSingleBranchOnHit (false).

## 1.3.4
- "Debug: 1 shot" is now off by default (it was on, so every object broke in one hit regardless of HP).
- Removed the unused per-type health multipliers (fTree/Bush/Wood/PotteryHealthMultiplier) from the ini.
- Shipped overrides json no longer scales HP down (healthScale); the per-type HP sliders are the only source.
- All per-type HP sliders go up to 1000.
- Changing HP settings applies to objects that were already hit.
- The log shows HP before/after each hit.

## Audit (1.3.2 — без изменений кода)
- Проведён полный технический аудит кодовой базы, рантайм-лога и сверка ключевых механик с GitHub-донорами (`Precision`, `Community Shaders`, `HIGGS`, `CommonLibSSE-NG`, `nifly`). Подробные результаты и приоритизированный план исправлений (P0–P3) сохранены в [AUDIT.md](AUDIT.md). Код, конфиги и сборка не изменялись.

## 1.3.3 (fixes from the audit, docs/AUDIT.md)
- Havok: every piece body leaked its 720-byte block (size stamped before the ctor overwrote it).
- Collision layers: no longer copies other mods' custom layers (Precision 56-58) from the weapon row, rows are symmetric, the matrix is changed under the world lock; repeated resets are logged once.
- Own hkpWorld::RemoveEntity call (hidden result pointer) instead of relying on a patched CommonLib header.
- Hit and shout events are handled in a main-thread task; menu buttons and the crosshair probe run on the main thread, not in the render hook.
- Only force shouts (stagger/disarm) break things; bash is no longer treated as an explosion; power attacks detected properly.
- Projectiles remembered from another cell are not traced after doors/fast travel.
- Respawn: a broken object in an unloaded cell keeps its record until it can really be enabled (was disabled forever).
- Protection: refs with a script, quest alias or enable parent; locked doors; quest clutter matched by an extra group.
- Restore world / clear shards shows chipped rocks again (they stayed invisible).
- Spilled container items are spread out; tiny plant scraps stay with the plant (were dropped).
- Mesh readbacks from a previous save are dropped; retired pieces are culled before detaching; ground-crater meshes are never force-freed while referenced.
- Hotkeys only while Skyrim is the active window (also before the menu was opened once).
- Config: safe unlock in LoadFromDisk, duplicated parser lines removed; docs: Ctrl+F11, iMaxBranchPieces 1..48.

## 1.3.2
- Crash fix, second try: the 1.3.1 game wrapper made Precision crash (it follows the wrapper further than the engine does). Wrappers removed again; instead pieces use their own collision layers (51 loose, 52 stumps/trunks/logs, 53 for the mod's own rays). They collide with the ground, statics, clutter, debris and (52 only) the player, but never with weapon swings or Precision's attack/body/recoil layers (56-58), so nothing that reads a body's wrapper ever touches them.

## 1.3.1
- Fixed a crash on melee hits (weapon swing or bow bash) against stumps, trunks and other pieces: their physics bodies had no game wrapper, and the game's melee hit test (SkyrimSE.exe+6294B7) crashed on them. Every piece now gets the engine's own bhkRigidBody + bhkCollisionObject.
- Log: a warning if a piece cannot get its wrapper (the piece is skipped), and a line for every break inside interiors (pieces spawned, parent node) to track "objects vanish in dungeons".

## 1.3.0
- Project renamed from SkyFracture to **Fluggegecheimen**: Fluggegecheimen.dll, Fluggegecheimen.ini, Fluggegecheimen_overrides.json, Fluggegecheimen_blacklist.txt, Fluggegecheimen.log. Copy your old SkyFracture.ini to the new name to keep your settings; remove the old SkyFracture.dll.
- Saves stay compatible (same co-save id 'SKFR').
- Per-category health, persistent non-scripted refs break, plant height threshold, items on a broken object fall, felled trees: trunk-only collision, boughs sink, cut at hit height.

## 1.2.2
- Rocks: each hit presses a round crater into the rock (sphere carve, idea from SkyBuild's terrain brushes) instead of a flat cut; flakes fly out of the crater (bRockDents).
- Optional ground craters from player hits (bGroundDents, off by default; visual only).
- One swing that arrives as two hit events counts once.
- Inspector: highlight breakable objects on the models themselves (X-ray style effect-shader tint): green breaks, yellow chips only, red excluded, cyan selected; click an object to select it; per-model "breaks" switch saved to the blacklist file.
- More breakable props (shelves, stools, kegs, vases, hay, firewood, banners, antlers, hives, stalagmites, crystals, gravestones, coffins, barricades, canoes, sleds...).

## 1.2.1 — 2026-12-13
- **Камень меняет форму.** На месте каждого скола остаётся выемка: видимый камень подменяется его вырезанной копией (коллизия остаётся от оригинала). При уходе из ячейки камень возвращается целым.
- **Ветки падают.** Коробка столкновений куска теперь повёрнута по его форме (главные оси) и стоит по центру куска. Раньше у длинной диагональной ветки коробка была огромной и смещённой, она упиралась углом в землю, и ветка «висела».
- **Камни как в ICARUS.** Удар откалывает от камня 1–3 небольших осколка в месте удара, сам камень остаётся целым. Средний камень раскалывается после `iRockHitsToBreak` ударов (6), камни крупнее `fRockUnbreakableSize` (400) только отщепляются. `bRockFlakes`, `fRockFlakeSize`. На камни режим «с первого удара» не действует.
- Ложные «пролёты снарядов» сквозь кусты (повторно используемые ID снарядов давали прямую через полкарты) отсеиваются: кусты больше не ломаются, когда рядом никто не стреляет.
- Свежие куски первые 4 с не засыпают: раньше Havok мог «усыпить» кусок в воздухе.
- В лог пишется причина, по которой ударенный объект не ломается (`Impact ignored: ... reason=`).
- **Новые группы ломающихся объектов**, у каждой своя галочка: заборы и ограды; телеги, тачки и лодки; мешки, корзины и стойки; фонари, жаровни и вывески; брёвна, пни, грибы, паутина, кости, сосульки; двемерские трубы и решётки. Защита квестовых, persistent- и уникальных объектов на них действует.
- **Игрок проходит сквозь мелкие обломки** (слой мелкого мусора); стволы и брёвна остаются твёрдыми. `bDebrisPassThroughPlayer` (вкл.).
- Касание куста телом больше не считается ударом: игнорируются попадания без оружия, заклинания и снаряда. В лог пишется источник каждого удара.
- Переключатель English / Русский всегда виден вверху меню.
- **Куски падают кучей.** Куски одного разрушения больше не сталкиваются друг с другом и не висят «этажеркой»; с миром, игроком и другими кусками сталкиваются как раньше. `fShardSelfCollideDelay` (0 — никогда, >0 — через N с, -1 — всегда).
- **Ломать с первого удара** для тестов: `bOneHitBreak` (вкл.), есть в меню.
- **Чёрный список моделей.** Shift+Delete добавляет объект под прицелом; в меню (вкладка фильтров) кнопки «под прицелом», «последний ударенный» и список с удалением. Хранится в `Fluggegecheimen_blacklist.txt`.

## 1.2.0 — 2026-12-13
- **Растения ломаются по веткам.** Куст разлетается своими настоящими ветками, вайями и пучками листвы, а не кусками, нарезанными плоскостями. Оставшиеся толстые стебли ломаются по-старому. У поваленного дерева при падении отлетает часть кроны.
- Настройки: `bBranchBreak` (вкл.), `iMaxBranchPieces` (10, от 1 до 24), `fTreeBranchShare` (0.5); есть в меню Shift+F11.
- Разбор растения на ветки взят из Interactive Foliage (Saruzoru, GPL-3.0-or-later), файлы в `src/ThirdParty/IFol` без изменений.
- **Лицензия проекта сменена с MIT на GPL-3.0-or-later.**
- Тест: синтетический куст делится на ветки, все треугольники сохраняются ровно один раз.

## 1.1.1 — 2026-12-13
- Объект, меш которого не удалось прочитать с видеокарты, больше не становится неразрушимым до перезагрузки (зависшая асинхронная задача снимается).
- Чтение мешей с видеокарты без простоя кадра: копия запрашивается в одном кадре, а читается в одном из следующих (раньше `Map` ждал GPU сразу после `CopyResource`).
- Повторные удары по модели, которая ещё читается, присоединяются к уже поставленному запросу, а не клонируют материалы и не копируют буферы заново.
- Утечка памяти: клонированные материалы (и их текстуры) копились всю сессию. Теперь они удаляются вместе с вытесненной из кеша моделью, если их не использует ни один живой осколок, и полностью очищаются при загрузке сохранения.
- Узлы `NiSwitchNode` (варианты со снегом, LOD, состояния): читается только активный вариант, а не все сразу друг поверх друга.
- Удаление осколков: буферы освобождаются только когда на форму больше никто не ссылается (например, список геометрии источника света), иначе возможен вылет при отрисовке освобождённой памяти.
- Удары оружием из событий анимации обрабатываются в главном потоке (события анимации могут приходить из рабочих потоков).
- Импульс по осколку применяется под блокировкой мира Havok и только пока тело в этом мире.
- Поиск снарядов через менеджер снарядов вместо обхода всех объектов в радиусе 3200 примерно 33 раза в секунду при обнажённом оружии; взрывы ищутся отдельно, 10 раз в секунду в радиусе 2500.
- Взрывы: учитывается `bPlayerOnly` (по владельцу взрыва); разрушение больше не выполняется во время обхода списка объектов ячейки.

## 1.1.0
- **Bushes, Trees, Flora & Cliff Rocks**:
  - Added dedicated `DestructibleKind::Bush` (`bDestroyBushes`, `fBushHealthMultiplier`) and unblocked `landscape\trees\` and `landscape\plants\` assets as well as `RockCliff*` boulders (`"Cliff"` removed from `protectedEditorIds`).
  - Added **zero-collision ray-sphere hit detection** (`HitDetector::FindZeroCollisionTargetAlongRay` / `CastWorldOrBushRay`) so bushes, ferns, and shrubs lacking Havok colliders can be chopped/blasted across melee sweeps, shouts, and projectile trajectories while respecting occluding walls.
  - Added furniture `modelPath` + `"bedroll"` checks in `DestructionController::BuildDescriptor`.
- **Rock Chipping Instead of Full Boulder Shatter**:
  - Added `FracturePlanner::PlanRockChipping` (`bEnableRockChipping`, `iRockChipsPerHit`, `fRockChipSizeRatio`, `fRockFullShatterSize`): boulders larger than `fRockFullShatterSize` chip `1..iRockChipsPerHit` debris pieces off the strike surface while keeping an anchored static `ShardRole::CoreChunk` that can be repeatedly chipped until small enough for radial shatter.
- **Rock & Shard Texture Fix**:
  - Fixed swapped tangent/bitangent decoding and `posIsFloat32` detection in `MeshExtractor::DecodeSubMeshBytes` (`VA_POSITION.w = bitanX`, `VA_NORMAL.w = bitanY`, `VA_BINORMAL = tan.xyz + bitanZ`), plus sibling `shaderTag` inheritance for zero-tag submeshes.
  - Dropped `VF_FULLPREC` from `BuildStandardVertexDesc32()` so shard vertex descriptors match vanilla/PGPatcher/SMIM 32-byte NIF layouts (`0x0003B00007650408`).
  - Added `SanitizeLightingShader()` to convert Complex Material (`Feature::kEnvironmentMap`), Dynamic Snow (`Feature::kMultiIndexTriShapeSnow`), parallax, and terrain-projected materials down to clean `Feature::kDefault` (`CopyBaseMembers` + `OnLoadTextureSet`) and attached child `BSTriShape` nodes prior to `DoClearRenderPasses()` / `SetupGeometry()` / `FinishSetupGeometry()`.
- **Havok Physics, Vanilla FormIDs & Diagnostics**:
  - Fixed dynamic shard `collisionLayer` (`RE::COL_LAYER::kClutter` = `4`, static pieces = `kStatic` = `1`), scaled dynamic half-extents by `0.76f` to stop frame-0 sibling interpenetration, set Havok auto `qualityType = -1`, locked `bhkWorld::worldLock` around `SyncRigidBodyToNode` with `NiUpdateData::Flag::kDirty` + `UpdateWorldBound()`, and added 0.35s physics displacement telemetry.
  - Fixed runtime reward/sound discovery via `TESDataHandler::LookupForm` on verified `Skyrim.esm` FormIDs (`Firewood01` `0x6F993`, `OreIron` `0x71CF3`, `NPCHumanWoodChopSD` `0x6C390`, `TRPRockfallReleaseSD` `0x3EA9C`, `PHYMaterialCeramicHSD` `0x4D2AF`) with EDID fallback.
  - Updated UI (`SettingsOverlay.cpp`), live `"Crosshair Target"` inspector (`InspectCrosshairTarget`), and expanded `FluggegecheimenTests.exe` to 8 passing unit test suites.

## 1.0.1
- Fixed crash in `HavokBridge::RemoveRigidBodyFromWorld` / `hkpWorld::RemoveEntity` (`RELOCATION_ID(60493, 61305)`, `SkyrimSE.exe+0B38020`): Havok's `removeEntity` returns `hkBool` via MSVC x64 hidden `sret` pointer (`RCX=world, RDX=&outResult, R8=entity`). Updated `CommonLibSSE-NG-mit/include/RE/H/hkpWorld.h` to pass the 3-argument ABI cleanly.
- Hardened `ShardManager::RetireShardLocked` to resolve a verified live `bhkWorld*` from attached cell / player cell before removing rigid bodies.
- Enabled immediate `spdlog::level::info` log flushing in `Plugin.cpp` and added fracture/retire diagnostics.

## 1.0.0
- Initial clean-room release of **Fluggegecheimen** targeting Skyrim SE 1.5.97 and AE 1.6.1170 via single Address Library DLL.
- Implemented watertight 3D mesh slicing with planar-UV ear-clipping caps and category-driven fracture plans (`Tree`, `Rock`, `Furniture`, `Container`, `Pottery`, `GenericProp`).
- Implemented tree felling (grounded `kFixed` stump + dynamic falling trunk + recursive log chopping + firewood drops).
- Added D3D11 staging readback + `NiPointer`-cached shader cloning + 32-byte `VF_FULLPREC` runtime `BSTriShape` emission + 5-frame deferred GPU buffer retirement.
- Added Havok `hkpBoxShape` / `hkpRigidBody` integration with `bhkWorld::worldLock` synchronization, static stump activation safety, and 1:1 reference scale baking.
- Added SKSE `'SKFR'` co-save persistence and timed `GameDaysPassed` respawn restoration.
- Added horizontal tabbed ImGui settings UI (`Shift+F11`, English/Russian, tooltips, hot-apply, INI save/reload, world restore).
- Added standalone C++23 test suite `FluggegecheimenTests.exe` covering geometry slicing, concave ear clipping, tree felling, classifier protections, and INI loading.
