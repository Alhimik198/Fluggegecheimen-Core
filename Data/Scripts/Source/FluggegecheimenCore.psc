Scriptname FluggegecheimenCore Hidden
{FluggegecheimenCore: break objects from scripts.
 All Break functions ignore the object's HP and return True if the break was queued
 (it happens on the next frame). Event when something breaks:
   RegisterForModEvent("FluggegecheimenCore_OnBroken", "OnFgBroken")
   Event OnFgBroken(string eventName, string kind, float branchOnly, Form brokenRef)
 kind: Tree, Bush, Rock, Furniture, Container, Pottery, Generic; branchOnly: 1.0 = only one bough came off.
 Event when a worn piece is worn through (version 3; it stays on the actor, dented):
   RegisterForModEvent("FluggegecheimenCore_OnGearBroken", "OnFgGearBroken")
   Event OnFgGearBroken(string eventName, string slot, float armorFormID, Form actor)
 slot: Body, Head, Hands, Feet, Shield. armorFormID is exact only for forms of the game itself (a float holds 24 bits):
 for armour from other plugins ask the actor what is worn in that slot.
 Elements: 0 = none, 1 = fire, 2 = frost, 3 = shock. Gear slots: 0 = body, 1 = head, 2 = hands, 3 = feet, 4 = shield.
 Switches: 0 = game hits break objects, 1 = elements, 2 = gear damage, 3 = game hits wear gear, 4 = player's gear, 5 = small pieces fly off gear,
 6 = hits that do not break a prop leave dents.}

; API version (5 since FluggegecheimenCore 1.8.1)
Int Function GetVersion() global native

; Breaks the object at once. afForce scales the push on the pieces (1.0 = normal).
Bool Function BreakRef(ObjectReference akRef, Float afForce = 1.0) global native

; Same, with a world-space hit point and direction (direction 0,0,0 = automatic).
Bool Function BreakRefAt(ObjectReference akRef, Float afX, Float afY, Float afZ, Float afDirX = 0.0, Float afDirY = 0.0, Float afDirZ = 0.0, Float afForce = 1.0) global native

; Knocks one random bough off a tree or bush; the plant stays.
Bool Function BreakBranch(ObjectReference akRef, Float afForce = 1.0) global native

; Knocks off the bough nearest to the given world-space point.
Bool Function BreakBranchAt(ObjectReference akRef, Float afX, Float afY, Float afZ, Float afForce = 1.0) global native

; True if the object can break (category on, not protected, size in range...)
Bool Function CanBreak(ObjectReference akRef) global native

; "OK" or why the object cannot break (e.g. PersistentScripted, CategoryDisabled, TooLarge)
String Function GetBreakReason(ObjectReference akRef) global native

; True if the object was broken and is still gone
Bool Function IsBroken(ObjectReference akRef) global native

; Brings a broken object back and removes its debris
Bool Function RestoreRef(ObjectReference akRef) global native

; Breaks the first breakable object on the line from (afX1,afY1,afZ1) to (afX2,afY2,afZ2), where the line meets it.
; Also finds bushes, grass and other plants that have no collision. abBranchOnly: on trees/bushes only knock off
; the bough there (anything else breaks whole). Returns the object that broke, or None.
ObjectReference Function BreakAlongRay(Float afX1, Float afY1, Float afZ1, Float afX2, Float afY2, Float afZ2, Float afForce = 1.0, Bool abBranchOnly = False) global native

; The first breakable object on the line, or None. Nothing breaks. Hit point: GetLastRayHitPoint().
ObjectReference Function FindBreakableAlongRay(Float afX1, Float afY1, Float afZ1, Float afX2, Float afY2, Float afZ2) global native

; [x, y, z] where the last FindBreakableAlongRay met its object
Float[] Function GetLastRayHitPoint() global native

; How many boughs a tree/bush has lost (kept in the save)
Int Function GetBrokenBranchCount(ObjectReference akRef) global native

; Undo everything the mod keeps in the save (broken objects come back, trees regain boughs).
; Returns how many it restores. Call it and save before uninstalling the mod.
Int Function RestoreAll() global native

; ---- Version 3 ----

; Damage that uses the object's HP (and the element's effect); it breaks only when its HP runs out.
; Works even when the game's own hits are switched off (switch 0).
Bool Function DamageRef(ObjectReference akRef, Float afDamage, Int aiElement = 0) global native
Bool Function DamageRefAt(ObjectReference akRef, Float afDamage, Int aiElement, Float afX, Float afY, Float afZ) global native

; HP left / full HP; -1.0 if the object cannot break
Float Function GetRefHealth(ObjectReference akRef) global native
Float Function GetRefMaxHealth(ObjectReference akRef) global native

; Wears out the piece worn in that slot: a dent, sometimes a chip. Worn through at 0 (never taken off). False if nothing is worn there.
Bool Function DamageGear(Actor akActor, Int aiSlot, Float afDamage, Int aiElement = 0) global native

; Wears the piece in that slot through at once (heavy dents and chips)
Bool Function BreakGear(Actor akActor, Int aiSlot) global native

; Durability left / full durability of the piece worn in that slot; -1.0 if nothing is worn there
Float Function GetGearDurability(Actor akActor, Int aiSlot) global native
Float Function GetGearMaxDurability(Actor akActor, Int aiSlot) global native

; Runtime switches (until the game is closed or the ini is reloaded; the ini is not rewritten)
Bool Function GetToggle(Int aiSwitch) global native
Function SetToggle(Int aiSwitch, Bool abOn) global native

; ---- Version 4: dents ----

; A dent in the object (furniture, crates, fences, rocks...; not trees/bushes). The object stays; saved with the game.
; afRadius 0 = the ini's fPropDentSize. abChips: small pieces fly off. Ignores HP and switch 6.
Bool Function DentRef(ObjectReference akRef, Float afRadius = 0.0, Bool abChips = True) global native

; Same at a world-space point, pressed along the direction (0,0,0 = from the player)
Bool Function DentRefAt(ObjectReference akRef, Float afX, Float afY, Float afZ, Float afDirX = 0.0, Float afDirY = 0.0, Float afDirZ = 0.0, Float afRadius = 0.0, Bool abChips = True) global native

; How many dents the object has
Int Function GetDentCount(ObjectReference akRef) global native

; The object looks whole again; its dents are forgotten
Bool Function ClearDents(ObjectReference akRef) global native

; ---- Version 5: gear repair ----

; The piece worn in that slot gets its full durability back and loses its dents. False if nothing is worn there.
Bool Function RepairGear(Actor akActor, Int aiSlot) global native
