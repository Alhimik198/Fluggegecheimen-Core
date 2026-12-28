#include "Destruction/HitDetector.h"
#include "Engine/GroundDents.h"

#include "Config/Config.h"
#include "Destruction/DestructionController.h"
#include "Destruction/StructureGroups.h"
#include "Physics/ShardManager.h"
#include "Physics/HavokBridge.h"

#include <algorithm>
#include <cmath>

namespace Fluggegecheimen
{
    namespace
    {
        Geom::Vec3 ToGeom(const RE::NiPoint3& p) noexcept
        {
            return { p.x, p.y, p.z };
        }

        Geom::Vec3 GetPlayerAimDir(RE::PlayerCharacter* player) noexcept
        {
            if (const auto* cam = RE::PlayerCamera::GetSingleton(); cam && cam->cameraRoot) {
                // In Skyrim NiCamera/PlayerCamera world matrix, column 1 (Y axis) points forward
                const auto forward = cam->cameraRoot->world.rotate.GetVectorY();
                const Geom::Vec3 v{ forward.x, forward.y, forward.z };
                if (v.LengthSq() > 1e-4f) {
                    return v.Normalized();
                }
            }
            const float yaw = player->GetAngleZ();
            const float pitch = player->GetAngleX();
            return Geom::Vec3{
                std::sin(yaw) * std::cos(pitch),
                std::cos(yaw) * std::cos(pitch),
                -std::sin(pitch)
            }.Normalized();
        }

        // The attack the game has running, by its own data
        bool IsPowerAttackRunning(const RE::PlayerCharacter* player)
        {
            const auto* process = player->GetActorRuntimeData().currentProcess;
            const auto* data = process && process->high ? process->high->attackData.get() : nullptr;
            return (data && data->data.flags.any(RE::AttackData::AttackFlag::kPowerAttack)) || player->IsPowerAttacking();
        }

        float ComputePlayerMeleeDamage(RE::PlayerCharacter* player, bool isPowerOrBash)
        {
            // Bare hands: weaker than any weapon, unless the character is made for it (claws, gauntlets)
            float baseDmg = std::clamp(player->AsActorValueOwner()->GetActorValue(RE::ActorValue::kUnarmedDamage), 8.0f, 60.0f);
            if (const auto* weap = player->GetEquippedObject(false) ? player->GetEquippedObject(false)->As<RE::TESObjectWEAP>() : nullptr) {
                baseDmg = std::max<float>(static_cast<float>(weap->attackDamage), 10.0f);
                const auto wtype = weap->GetWeaponType();
                if (wtype == RE::WEAPON_TYPE::kTwoHandAxe || wtype == RE::WEAPON_TYPE::kTwoHandSword) {
                    baseDmg *= 1.45f;
                }
            } else if (const auto* leftWeap = player->GetEquippedObject(true) ? player->GetEquippedObject(true)->As<RE::TESObjectWEAP>() : nullptr) {
                baseDmg = std::max<float>(static_cast<float>(leftWeap->attackDamage), 10.0f);
            }
            if (isPowerOrBash) {
                baseDmg *= 1.65f;
            }
            return std::clamp(baseDmg, 8.0f, 350.0f);
        }
    }

    HitDetector& HitDetector::GetSingleton()
    {
        static HitDetector& instance = *new HitDetector();  // never destroyed: at exit the game and D3D are gone before our DLL
        return instance;
    }

    namespace
    {
        const char* ModelOf(const RE::TESObjectREFR* ref)
        {
            const auto* base = ref ? ref->GetBaseObject() : nullptr;
            const auto* model = base ? base->As<RE::TESModel>() : nullptr;
            return model && model->GetModel() ? model->GetModel() : "";
        }
    }

    namespace
    {
        bool Shoots(const RE::TESForm* held)
        {
            const auto* weapon = held ? held->As<RE::TESObjectWEAP>() : nullptr;
            return weapon && (weapon->IsBow() || weapon->IsCrossbow() || weapon->IsStaff());
        }

        bool IsMeleeSource(RE::FormID id, bool bash)
        {
            const auto* form = id ? RE::TESForm::LookupByID(id) : nullptr;
            if (!form) {
                return false;
            }
            if (form->Is(RE::FormType::Weapon)) {
                return bash || !Shoots(form);
            }
            if (form->Is(RE::FormType::Enchantment)) {
                const auto* player = RE::PlayerCharacter::GetSingleton();
                return player && !Shoots(player->GetEquippedObject(false)) && !Shoots(player->GetEquippedObject(true));
            }
            return form->Is(RE::FormType::Armor);  // a shield
        }
    }

    void HitDetector::RegisterSinks()
    {
        if (auto* holder = RE::ScriptEventSourceHolder::GetSingleton()) {
            holder->AddEventSink<RE::TESHitEvent>(this);
            holder->AddEventSink<RE::TESSpellCastEvent>(this);
        }
        if (auto* player = RE::PlayerCharacter::GetSingleton()) {
            if (!playerSinkAttached_) {
                playerSinkAttached_ = player->AddAnimationGraphEventSink(this);
            }
        }
    }

    void HitDetector::ResetTracking()
    {
        std::scoped_lock lock(mutex_);
        playerSinkAttached_ = false;
        meleeCooldown_ = 0.0f;
        pendingSwing_.store(0);
        powerSwing_ = false;
        swings_[0] = swings_[1] = {};
        swingTarget_.reset();
        blowFilter_ = {};
        gameHits_.clear();
        pendingProjWindow_.store(false);
        explosionScanAccumulator_ = 0.0f;
        activeProjWindowSec_ = 0.0f;
        projScanAccumulator_ = 0.0f;
        trackedProjectiles_.clear();
        seenExplosions_.clear();
    }

    RE::BSEventNotifyControl HitDetector::ProcessEvent(
        const RE::BSAnimationGraphEvent* a_event,
        RE::BSTEventSource<RE::BSAnimationGraphEvent>*)
    {
        if (!a_event || !a_event->tag.c_str()) {
            return RE::BSEventNotifyControl::kContinue;
        }
        const std::string_view tag = a_event->tag.c_str();
        // The game keeps one copy of a text whatever its case: compare without it
        const auto is = [&](std::string_view name) {
            return tag.size() == name.size() && _strnicmp(tag.data(), name.data(), name.size()) == 0;
        };
        // Breaking objects touches Havok, the scene graph and forms: done on the main thread in PollMainUpdate.
        if (is("weaponSwing")) {
            pendingSwing_.fetch_or(kSwingRight);
        } else if (is("weaponLeftSwing")) {
            pendingSwing_.fetch_or(kSwingLeft);
        } else if (is("bashRelease")) {
            pendingSwing_.fetch_or(kSwingBash);
        } else if (is("Collision_Add")) {
            // Animations made for Precision mark the dangerous part of the swing themselves; the payload names the bone
            const std::string_view bone = a_event->payload.c_str() ? a_event->payload.c_str() : "";
            if (bone.find("WEAPON") != std::string_view::npos) {
                pendingSwing_.fetch_or(kSwingRight);
            } else if (bone.find("SHIELD") != std::string_view::npos) {
                pendingSwing_.fetch_or(kSwingLeft);
            }
        } else if (is("HitFrame")) {
            pendingSwing_.fetch_or(kSwingHitFrame);
        } else if (is("attackStop") || is("staggerStart")) {
            pendingSwing_.fetch_or(kSwingEnd);
        } else if (is("BowRelease")) {
            pendingProjWindow_.store(true);
        }
        return RE::BSEventNotifyControl::kContinue;
    }

    RE::BSEventNotifyControl HitDetector::ProcessEvent(
        const RE::TESHitEvent* a_event,
        RE::BSTEventSource<RE::TESHitEvent>*)
    {
        if (!a_event || !a_event->target) {
            return RE::BSEventNotifyControl::kContinue;
        }
        auto* target = a_event->target.get();
        if (!target || target->Is(RE::FormType::ActorCharacter)) {
            return RE::BSEventNotifyControl::kContinue;
        }
        // A hit with no weapon, spell or projectile is a body bump, not an attack
        if (a_event->source == 0 && a_event->projectile == 0) {
            return RE::BSEventNotifyControl::kContinue;
        }

        const auto settings = Config::GetSingleton().GetSettings();
        if (!settings.enabled) {
            return RE::BSEventNotifyControl::kContinue;
        }

        const bool byPlayer = (a_event->cause && a_event->cause->IsPlayerRef());
        if (settings.playerOnly && !byPlayer) {
            return RE::BSEventNotifyControl::kContinue;
        }

        ImpactEvent ev{};
        ev.targetRef = target;
        ev.hitPointWorld = ToGeom(target->GetPosition());
        if (a_event->cause) {
            ev.hitDirWorld = (ev.hitPointWorld - ToGeom(a_event->cause->GetPosition())).Normalized();
        }
        ev.damage = 32.0f;
        ev.isExplosion = false;  // a shield/pommel bash is a melee hit, not an explosion
        ev.isPlayerCause = byPlayer;
        ev.source = "TESHitEvent";
        ev.element = ElementEffects::FromFormID(a_event->source);
        if (const auto* causeActor = a_event->cause ? a_event->cause->As<RE::Actor>() : nullptr) {
            if (causeActor == RE::PlayerCharacter::GetSingleton()) {
                ev.damage = ComputePlayerMeleeDamage(RE::PlayerCharacter::GetSingleton(), a_event->flags.any(RE::TESHitEvent::Flag::kPowerAttack));
            }
        }
        // The player's own weapon, fists or shield, and the enchantment on them (arrows and spells come with a projectile
        // or as a spell, and are not tied to a swing)
        const bool melee = byPlayer && a_event->projectile == 0 && IsMeleeSource(a_event->source, a_event->flags.any(RE::TESHitEvent::Flag::kBashAttack));
        // Event sinks may run off the main thread: do the work (Havok, scene graph, forms) in a main-thread task
        const RE::FormID targetId = target->GetFormID();
        if (auto* tasks = SKSE::GetTaskInterface()) {
            tasks->AddTask([this, ev, targetId, melee]() mutable {
                auto* ref = RE::TESForm::LookupByID<RE::TESObjectREFR>(targetId);
                if (!ref || ref->IsDisabled()) {
                    return;
                }
                ev.targetRef = ref;
                if (melee) {
                    // For things the event does not say that the attack was a power one
                    auto* player = RE::PlayerCharacter::GetSingleton();
                    if (powerSwing_ || IsPowerAttackRunning(player)) {
                        ev.damage = ComputePlayerMeleeDamage(player, true);
                    }
                    OnGameMeleeHit(ev);
                } else {
                    DestructionController::GetSingleton().ProcessImpact(ev);
                }
            });
        }
        return RE::BSEventNotifyControl::kContinue;
    }

    RE::BSEventNotifyControl HitDetector::ProcessEvent(
        const RE::TESSpellCastEvent* a_event,
        RE::BSTEventSource<RE::TESSpellCastEvent>*)
    {
        if (!a_event) {
            return RE::BSEventNotifyControl::kContinue;
        }
        const bool byPlayer = (a_event->object && a_event->object->IsPlayerRef());
        if (!byPlayer && Config::GetSingleton().GetSettings().playerOnly) {
            return RE::BSEventNotifyControl::kContinue;
        }

        const RE::FormID spellId = a_event->spell;
        auto* tasks = SKSE::GetTaskInterface();
        if (!tasks) {
            return RE::BSEventNotifyControl::kContinue;
        }
        tasks->AddTask([this, byPlayer, spellId]() {
            activeProjWindowSec_ = std::max(activeProjWindowSec_, 4.5f);
            if (!byPlayer || spellId == 0) {
                return;
            }
            const auto* spellForm = RE::TESForm::LookupByID<RE::SpellItem>(spellId);
            if (!spellForm || spellForm->GetSpellType() != RE::MagicSystem::SpellType::kVoicePower) {
                return;
            }
            // Only force shouts (Unrelenting Force: stagger, Disarm) break things; Aura Whisper, Whirlwind
            // Sprint, Become Ethereal etc. are shouts too and must not.
            bool pushes = false;
            for (const auto* eff : spellForm->effects) {
                const auto* mgef = eff ? eff->baseEffect : nullptr;
                if (mgef && (mgef->GetArchetype() == RE::EffectArchetypes::ArchetypeID::kStagger ||
                             mgef->GetArchetype() == RE::EffectArchetypes::ArchetypeID::kDisarm)) {
                    pushes = true;
                    break;
                }
            }
            if (pushes) {
                PerformShoutConeSweep(160.0f);
            }
        });
        return RE::BSEventNotifyControl::kContinue;
    }

    void HitDetector::PollMainUpdate(float deltaSeconds)
    {
        if (meleeCooldown_ > 0.0f) {
            meleeCooldown_ = std::max(0.0f, meleeCooldown_ - deltaSeconds);
        }
        TickPlayerSwings(deltaSeconds);
        if (pendingProjWindow_.exchange(false)) {
            activeProjWindowSec_ = std::max(activeProjWindowSec_, 4.5f);
        }

        if (!playerSinkAttached_) {
            if (auto* player = RE::PlayerCharacter::GetSingleton(); player && player->Get3D()) {
                playerSinkAttached_ = player->AddAnimationGraphEventSink(this);
            }
        }

        if (auto* player = RE::PlayerCharacter::GetSingleton()) {
            if (player->AsActorState() && player->AsActorState()->IsWeaponDrawn()) {
                activeProjWindowSec_ = std::max(activeProjWindowSec_, 0.5f);
            }
        }

        if (activeProjWindowSec_ > 0.0f) {
            activeProjWindowSec_ = std::max(0.0f, activeProjWindowSec_ - deltaSeconds);
            projScanAccumulator_ += deltaSeconds;
            if (projScanAccumulator_ >= 0.03f) {
                const float dt = projScanAccumulator_;
                projScanAccumulator_ = 0.0f;
                TrackAndSweepProjectiles(dt);
            }
        } else if (!trackedProjectiles_.empty() || !seenExplosions_.empty()) {
            TrackAndSweepProjectiles(deltaSeconds);
            if (trackedProjectiles_.empty()) {
                seenExplosions_.clear();
            }
        }
    }

    Geom::Vec3 HitDetector::ComputePlayerAimDir(RE::PlayerCharacter* player) noexcept
    {
        return GetPlayerAimDir(player);
    }

    bool HitDetector::CastSingleWorldRay(
        RE::bhkWorld*     world,
        const Geom::Vec3& fromWorld,
        const Geom::Vec3& toWorld,
        ImpactEvent&      outImpact,
        float             baseDamage,
        bool              isPlayerCause,
        bool              isExplosion,
        float*            outRawHitFrac)
    {
        if (outRawHitFrac) {
            *outRawHitFrac = 1.0f;
        }
        if (!world) {
            return false;
        }
        auto* hkWorld = world->GetWorld1();
        if (!hkWorld) {
            return false;
        }

        const float scale = RE::bhkWorld::GetWorldScale();
        RE::hkpWorldRayCastInput input{};
        input.from = RE::hkVector4(fromWorld.x * scale, fromWorld.y * scale, fromWorld.z * scale, 0.0f);
        input.to = RE::hkVector4(toWorld.x * scale, toWorld.y * scale, toWorld.z * scale, 0.0f);
        input.enableShapeCollectionFilter = true;
        Physics::HavokBridge::EnsurePieceLayers(world);
        input.filterInfo.SetCollisionLayer(static_cast<RE::COL_LAYER>(Physics::HavokBridge::kLayerPieceQuery));
        // The player's own group: a blow aimed down passes his own body and weapon on its way to the ground
        input.filterInfo.SetSystemGroup(Physics::HavokBridge::RaySystemGroup(isPlayerCause ? RE::PlayerCharacter::GetSingleton() : nullptr));

        RE::hkpWorldRayCastOutput output{};
        {
            RE::BSReadLockGuard lock(world->worldLock);
            hkWorld->CastRay(input, output);
        }

        if (!output.HasHit() || !output.rootCollidable) {
            return false;
        }

        const float frac = std::clamp(output.hitFraction, 0.0f, 1.0f);
        if (outRawHitFrac) {
            *outRawHitFrac = frac;
        }
        const Geom::Vec3 dir = (toWorld - fromWorld).Normalized();
        const Geom::Vec3 hitPt = Geom::Lerp(fromWorld, toWorld, frac);

        std::uint64_t shardId = 0;
        RE::hkpRigidBody* shardBody = nullptr;
        if (Physics::ShardManager::GetSingleton().TryFindShardByCollidable(output.rootCollidable, shardId, shardBody)) {
            outImpact.targetRef = nullptr;
            outImpact.targetShardBody = shardBody;
            outImpact.hitPointWorld = hitPt;
            outImpact.hitDirWorld = dir;
            outImpact.damage = baseDamage;
            outImpact.isPlayerCause = isPlayerCause;
            outImpact.isExplosion = isExplosion;
            return true;
        }

        RE::TESObjectREFR* hitRef = RE::TESHavokUtilities::FindCollidableRef(*output.rootCollidable);
        if (!hitRef) {
            // Landscape: optional crater (player's hits only; the crosshair probe passes no damage)
            if (isPlayerCause && baseDamage > 0.0f) {
                const auto settings = Config::GetSingleton().GetSettings();
                if (settings.enabled && settings.groundDents) {
                    // Ground = the hit point lies on the landscape height (layer ids differ between setups)
                    const auto layer = output.rootCollidable->GetCollisionLayer();
                    float      landZ = 0.0f;
                    auto*      tes = RE::TES::GetSingleton();
                    const bool onLand = tes && tes->GetLandHeight(RE::NiPoint3{ hitPt.x, hitPt.y, hitPt.z + 50.0f }, landZ) &&
                                        std::abs(landZ - hitPt.z) < 24.0f;
                    if (onLand || layer == RE::COL_LAYER::kTerrain || layer == RE::COL_LAYER::kGround) {
                        Engine::GroundDents::GetSingleton().AddDent(hitPt, dir, settings.groundDentRadius, settings.groundDentMax);
                    } else {
                        static int s_logged = 0;
                        if (s_logged++ < 20) {
                            spdlog::info("GroundDents: no-ref hit not on land (layer={}, z={:.0f}, landZ={:.0f}).",
                                         static_cast<int>(layer), hitPt.z, landZ);
                        }
                    }
                }
            }
            return false;
        }
        if (hitRef->IsPlayerRef() || hitRef->Is(RE::FormType::ActorCharacter)) {
            rayMetActor_ = true;
            return false;
        }

        outImpact.targetRef = hitRef;
        outImpact.targetShardBody = nullptr;
        outImpact.hitPointWorld = hitPt;
        outImpact.hitDirWorld = dir;
        outImpact.damage = baseDamage;
        outImpact.isPlayerCause = isPlayerCause;
        outImpact.isExplosion = isExplosion;
        return true;
    }

    bool HitDetector::CastDownForGround(RE::bhkWorld* world, const Geom::Vec3& fromWorld, const Geom::Vec3& toWorld,
                                        Geom::Vec3& outPt, int& outLayer, RE::TESObjectREFR*& outRef)
    {
        auto* hkWorld = world ? world->GetWorld1() : nullptr;
        if (!hkWorld) {
            return false;
        }
        const float scale = RE::bhkWorld::GetWorldScale();
        RE::hkpWorldRayCastInput input{};
        input.from = RE::hkVector4(fromWorld.x * scale, fromWorld.y * scale, fromWorld.z * scale, 0.0f);
        input.to = RE::hkVector4(toWorld.x * scale, toWorld.y * scale, toWorld.z * scale, 0.0f);
        input.enableShapeCollectionFilter = true;
        Physics::HavokBridge::EnsurePieceLayers(world);
        input.filterInfo.SetCollisionLayer(static_cast<RE::COL_LAYER>(Physics::HavokBridge::kLayerPieceQuery));
        input.filterInfo.SetSystemGroup(Physics::HavokBridge::RaySystemGroup(RE::PlayerCharacter::GetSingleton()));
        RE::hkpWorldRayCastOutput output{};
        {
            RE::BSReadLockGuard lock(world->worldLock);
            hkWorld->CastRay(input, output);
        }
        if (!output.HasHit() || !output.rootCollidable) {
            return false;
        }
        outPt = Geom::Lerp(fromWorld, toWorld, std::clamp(output.hitFraction, 0.0f, 1.0f));
        outLayer = static_cast<int>(output.rootCollidable->GetCollisionLayer());
        outRef = RE::TESHavokUtilities::FindCollidableRef(*output.rootCollidable);
        return true;
    }

    bool HitDetector::DentGroundBelow(RE::bhkWorld* world, const Geom::Vec3& at, float up, float down, const Geom::Vec3& dir,
                                      float sizeFactor, const char* source)
    {
        const auto settings = Config::GetSingleton().GetSettings();
        if (!settings.enabled || !settings.groundDents) {
            return false;
        }
        Geom::Vec3         pt{};
        int                layer = -1;
        RE::TESObjectREFR* ref = nullptr;
        const bool         hit = CastDownForGround(world, at + Geom::Vec3{ 0.0f, 0.0f, up }, at - Geom::Vec3{ 0.0f, 0.0f, down }, pt, layer, ref);
        // No reference: the landscape, or one of our own pieces (those lie on their own layers)
        if (hit && !ref && layer != static_cast<int>(Physics::HavokBridge::kLayerPieces) &&
            layer != static_cast<int>(Physics::HavokBridge::kLayerSolidPieces)) {
            return Engine::GroundDents::GetSingleton().AddDent(pt, dir, std::min(settings.groundDentRadius * sizeFactor, 120.0f), settings.groundDentMax);
        }
        if (hit && settings.pavingDents && IsPaving(ModelOf(ref))) {
            return Engine::GroundDents::GetSingleton().AddPavingDent(ref, pt, dir, std::min(settings.groundDentRadius * sizeFactor, 120.0f),
                                                                     settings.groundDentMax);
        }
        static int s_logged = 0;
        if (s_logged++ < 200) {
            spdlog::info("GroundDents: {} at ({:.0f},{:.0f},{:.0f}): no landscape there, hit={} layer={} ref=0x{:08X} model='{}'.", source, at.x, at.y,
                         at.z, hit, layer, ref ? ref->GetFormID() : 0, ModelOf(ref));
        }
        return false;
    }

    bool HitDetector::CastBlocker(RE::bhkWorld* world, const Geom::Vec3& fromWorld, const Geom::Vec3& toWorld,
                                  Geom::Vec3& outPt, RE::TESObjectREFR*& outRef)
    {
        outRef = nullptr;
        auto* hkWorld = world ? world->GetWorld1() : nullptr;
        if (!hkWorld) {
            return false;
        }
        const float scale = RE::bhkWorld::GetWorldScale();
        RE::hkpWorldRayCastInput input{};
        input.from = RE::hkVector4(fromWorld.x * scale, fromWorld.y * scale, fromWorld.z * scale, 0.0f);
        input.to = RE::hkVector4(toWorld.x * scale, toWorld.y * scale, toWorld.z * scale, 0.0f);
        input.enableShapeCollectionFilter = true;
        input.filterInfo.SetCollisionLayer(RE::COL_LAYER::kLOS);
        input.filterInfo.SetSystemGroup(Physics::HavokBridge::RaySystemGroup(RE::PlayerCharacter::GetSingleton()));
        RE::hkpWorldRayCastOutput output{};
        {
            RE::BSReadLockGuard lock(world->worldLock);
            hkWorld->CastRay(input, output);
        }
        if (!output.HasHit() || !output.rootCollidable) {
            return false;
        }
        outPt = Geom::Lerp(fromWorld, toWorld, std::clamp(output.hitFraction, 0.0f, 1.0f));
        outRef = RE::TESHavokUtilities::FindCollidableRef(*output.rootCollidable);
        return true;
    }

    bool HitDetector::FindZeroCollisionTargetAlongRay(
        RE::TESObjectREFR* rangeOrigin,
        const Geom::Vec3&  fromWorld,
        const Geom::Vec3&  toWorld,
        float              maxT,
        ImpactEvent&       outImpact,
        float              baseDamage,
        bool               isPlayerCause,
        bool               isExplosion,
        float*             outHitFrac,
        bool               includeAllForDiagnostics)
    {
        if (outHitFrac) {
            *outHitFrac = 1.0f;
        }
        auto* tes = RE::TES::GetSingleton();
        auto* origin = rangeOrigin ? rangeOrigin : RE::PlayerCharacter::GetSingleton();
        if (!tes || !origin) {
            return false;
        }

        const Geom::Vec3 rayVec = toWorld - fromWorld;
        const float rayLen = rayVec.Length();
        if (rayLen < 1.0f) {
            return false;
        }
        const Geom::Vec3 unitDir = rayVec / rayLen;
        const float clampedMaxT = std::clamp(maxT, 0.0f, 1.0f);
        const float maxDist = clampedMaxT * rayLen;
        if (maxDist < 1.0f) {
            return false;
        }

        const Geom::Vec3 rayMid = fromWorld + unitDir * (maxDist * 0.5f);
        const Geom::Vec3 originPos = ToGeom(origin->GetPosition());
        const float searchRadius = std::clamp((rayMid - originPos).Length() + maxDist * 0.5f + 220.0f, 250.0f, 3600.0f);

        auto& controller = DestructionController::GetSingleton();
        RE::TESObjectREFR* bestRef = nullptr;
        float bestFrac = clampedMaxT + 1.0f;
        Geom::Vec3 bestHitPt{};

        tes->ForEachReferenceInRange(origin, searchRadius, [&](RE::TESObjectREFR* ref) {
            if (!ref || ref->IsDisabled() || ref->IsMarkedForDeletion() || !ref->Is3DLoaded() ||
                ref->IsPlayerRef() || ref->Is(RE::FormType::ActorCharacter)) {
                return RE::BSContainer::ForEachResult::kContinue;
            }
            const auto* base = ref->GetBaseObject();
            auto* obj3D = ref->Get3D();
            if (!base || !obj3D) {
                return RE::BSContainer::ForEachResult::kContinue;
            }

            const auto ft = base->GetFormType();
            if (ft != RE::FormType::Flora &&
                ft != RE::FormType::Tree &&
                ft != RE::FormType::Static &&
                ft != RE::FormType::MovableStatic &&
                ft != RE::FormType::Activator) {
                return RE::BSContainer::ForEachResult::kContinue;
            }

            const auto cls = controller.ClassifyReference(ref);
            if (!includeAllForDiagnostics) {
                if (!cls.destructible || cls.kind != Geom::DestructibleKind::Bush) {
                    return RE::BSContainer::ForEachResult::kContinue;
                }
            } else if (cls.kind != Geom::DestructibleKind::Bush && cls.kind != Geom::DestructibleKind::Tree) {
                return RE::BSContainer::ForEachResult::kContinue;
            }

            const float rawRadius = obj3D->worldBound.radius;
            const float effRadius = std::clamp(rawRadius > 2.0f ? rawRadius : 34.0f, 18.0f, 260.0f);
            Geom::Vec3 sphereCenter = ToGeom(obj3D->worldBound.center);
            const Geom::Vec3 refPos = ToGeom(ref->GetPosition());
            // Guard against stale local zero worldBound center by anchoring around reference world origin
            if (!sphereCenter.IsFinite() ||
                (sphereCenter - refPos).LengthSq() > (effRadius * effRadius * 4.0f + 40000.0f)) {
                sphereCenter = refPos + Geom::Vec3{ 0.0f, 0.0f, effRadius * 0.55f };
            }

            const float proj = (sphereCenter - fromWorld).Dot(unitDir);
            if (proj < -effRadius * 0.5f || proj > maxDist + effRadius * 0.35f) {
                return RE::BSContainer::ForEachResult::kContinue;
            }

            const float clampedProj = std::clamp(proj, 0.0f, maxDist);
            const Geom::Vec3 closest = fromWorld + unitDir * clampedProj;
            const float distSq = (closest - sphereCenter).LengthSq();
            if (distSq <= effRadius * effRadius) {
                const float frac = std::clamp(clampedProj / rayLen, 0.0f, 1.0f);
                if (frac < bestFrac) {
                    bestFrac = frac;
                    bestRef = ref;
                    bestHitPt = closest;
                }
            }
            return RE::BSContainer::ForEachResult::kContinue;
        });

        if (!bestRef) {
            return false;
        }

        if (outHitFrac) {
            *outHitFrac = bestFrac;
        }
        outImpact.targetRef = bestRef;
        outImpact.targetShardBody = nullptr;
        outImpact.hitPointWorld = bestHitPt;
        outImpact.hitDirWorld = unitDir;
        outImpact.damage = baseDamage;
        outImpact.isPlayerCause = isPlayerCause;
        outImpact.isExplosion = isExplosion;
        return true;
    }

    bool HitDetector::CastWorldOrBushRay(
        RE::bhkWorld*      world,
        RE::TESObjectREFR* rangeOrigin,
        const Geom::Vec3&  fromWorld,
        const Geom::Vec3&  toWorld,
        ImpactEvent&       outImpact,
        float              baseDamage,
        bool               isPlayerCause,
        bool               isExplosion,
        bool*              outUsedZeroCollision,
        bool               includeAllForDiagnostics)
    {
        if (outUsedZeroCollision) {
            *outUsedZeroCollision = false;
        }
        ImpactEvent havokImpact{};
        float havokFrac = 1.0f;
        const bool havokHit = CastSingleWorldRay(
            world,
            fromWorld,
            toWorld,
            havokImpact,
            baseDamage,
            isPlayerCause,
            isExplosion,
            &havokFrac);

        ImpactEvent bushImpact{};
        float bushFrac = 1.0f;
        const bool bushHit = FindZeroCollisionTargetAlongRay(
            rangeOrigin,
            fromWorld,
            toWorld,
            havokFrac,
            bushImpact,
            baseDamage,
            isPlayerCause,
            isExplosion,
            &bushFrac,
            includeAllForDiagnostics);

        if (bushHit && (!havokHit || bushFrac <= havokFrac + 0.02f)) {
            outImpact = bushImpact;
            if (outUsedZeroCollision) {
                *outUsedZeroCollision = true;
            }
            return true;
        }
        if (havokHit) {
            outImpact = havokImpact;
            return true;
        }
        return false;
    }

    void HitDetector::TickPlayerSwings(float deltaSeconds)
    {
        const auto events = pendingSwing_.exchange(0);
        auto*      player = RE::PlayerCharacter::GetSingleton();
        if (!player || !player->Get3D()) {
            swings_[0].Cancel();
            swings_[1].Cancel();
            return;
        }
        if ((events & kSwingEnd) && !(events & kSwingHitFrame)) {
            swings_[0].Cancel();
            swings_[1].Cancel();
        }
        // IsPowerAttacking says no by the time the blow lands: remember it from the start of the attack to its end.
        // Not by the event PowerAttack_Start_end: some animation packs send it for every blow.
        if ((events & kSwingEnd) && !(events & kSwingHitFrame)) {
            powerSwing_ = false;
        }
        powerSwing_ = powerSwing_ || IsPowerAttackRunning(player);
        const bool wasIdle = !swings_[0].Active() && !swings_[1].Active();
        // Only if the animation has no HitFrame and the blade tells nothing
        constexpr float kSwingTimeout = 0.5f;
        if (events & (kSwingRight | kSwingBash)) {
            swings_[0].Start((events & kSwingBash) ? 0.25f : kSwingTimeout);
            bashing_ = (events & kSwingBash) != 0;
        }
        if (events & kSwingLeft) {
            swings_[1].Start(kSwingTimeout);
        }
        const bool active = swings_[0].Active() || swings_[1].Active();

        swingAimAge_ += deltaSeconds;
        if (active && (wasIdle || swingAimAge_ >= 0.05f)) {
            swingAimAge_ = 0.0f;
            const auto old = wasIdle ? std::nullopt : swingTarget_;
            MeleeAim   aim{};
            swingTarget_.reset();
            if (AimPlayerMelee(aim, false) && (aim.object || aim.ground)) {
                swingTarget_ = aim.point;
            }
            if (!old || !swingTarget_ || (*old - *swingTarget_).Length() > 25.0f) {
                swings_[0].Retarget();
                swings_[1].Retarget();
            }
        }

        const auto* camera = RE::PlayerCamera::GetSingleton();
        const bool  firstPerson = camera && camera->IsInFirstPerson();
        bool        hitFrame = (events & kSwingHitFrame) != 0;
        for (int hand = 0; hand < 2; ++hand) {
            auto&                swing = swings_[hand];
            std::optional<float> distance;
            if (swing.Active() && swingTarget_ && !(hand == 0 && bashing_)) {
                // The weapon lies along the Y axis of its bone
                auto*       root = player->Get3D(firstPerson);
                const auto* bone = root ? root->GetObjectByName(hand == 0 ? "WEAPON" : "SHIELD") : nullptr;
                const auto* held = player->GetEquippedObject(hand == 1);
                const auto* weapon = held ? held->As<RE::TESObjectWEAP>() : nullptr;
                if (bone && weapon) {
                    const float length = std::clamp(weapon->GetReach() * 70.0f, 35.0f, 130.0f) * bone->world.scale;
                    const auto  tip = bone->world.translate + bone->world.rotate * RE::NiPoint3{ 0.0f, length, 0.0f };
                    distance = DistanceToBlade(*swingTarget_, ToGeom(bone->world.translate), ToGeom(tip));
                }
            }
            const bool  mine = hitFrame && swing.Active();
            const float age = swing.Age();
            const auto  strike = swing.Step(deltaSeconds, distance, mine);
            if (strike == SwingTimer::Strike::No) {
                continue;
            }
            hitFrame = hitFrame && !mine;  // one HitFrame, one hand
            static int s_logged = 0;
            if (s_logged++ < 200) {
                static constexpr const char* kWhy[]{ "", "blade touches", "blade closest", "HitFrame", "timeout" };
                const bool power = powerSwing_ || IsPowerAttackRunning(player);
                spdlog::info("Melee: {} hand lands {:.2f} s after the swing began ({}, blade {:.0f} from the target, first person: {}, power attack: {}, damage {:.0f}).",
                             hand == 0 ? "right" : "left", age, kWhy[static_cast<int>(strike)], distance.value_or(-1.0f), firstPerson, power, ComputePlayerMeleeDamage(player, power));
            }
            if (meleeCooldown_ <= 0.0f) {
                meleeCooldown_ = 0.14f;
                PerformPlayerMeleeSweep();
            }
        }

        const auto fallback = blowFilter_.Step(deltaSeconds, swings_[0].Active() || swings_[1].Active());
        if (fallback) {
            if (const auto it = gameHits_.find(*fallback); it != gameHits_.end()) {
                ImpactEvent hit = it->second;
                hit.targetRef = RE::TESForm::LookupByID<RE::TESObjectREFR>(*fallback);
                gameHits_.clear();
                if (hit.targetRef && !hit.targetRef->IsDisabled()) {
                    DestructionController::GetSingleton().ProcessImpact(hit);
                }
            }
        }
    }

    std::optional<float> HitDetector::OffAim(RE::TESObjectREFR* ref)
    {
        auto* player = RE::PlayerCharacter::GetSingleton();
        auto* cell = player ? player->GetParentCell() : nullptr;
        auto* world = cell ? cell->GetbhkWorld() : nullptr;
        auto* obj = ref->Get3D();
        if (!world || !obj) {
            return std::nullopt;
        }
        const Geom::Vec3 aim = GetPlayerAimDir(player);
        Geom::Vec3       right, up;
        Geom::BuildOrthonormalBasis(aim, right, up);
        if (up.z < 0.0f) {
            up = -up;
        }
        const Geom::Vec3 eye = ToGeom(player->GetPosition()) + Geom::Vec3{ 0.0f, 0.0f, player->IsSneaking() ? 72.0f : 108.0f };
        constexpr float  kReach = 230.0f;

        Geom::Vec3 lo, hi;
        if (!Physics::HavokBridge::GetCollisionBox(ref, lo, hi)) {
            // Plants without collision: no ray can meet them
            const Geom::Vec3 to = ToGeom(obj->worldBound.center) - eye;
            const float      dist = to.Length();
            if (dist - obj->worldBound.radius > kReach) {
                return std::nullopt;
            }
            const float angle = std::acos(std::clamp(to.Normalized(aim).Dot(aim), -1.0f, 1.0f));
            const float off = std::max(0.0f, angle - std::atan2(obj->worldBound.radius, std::max(dist, 1.0f)));
            return off < 0.8f ? std::optional(off) : std::nullopt;
        }
        // Wider than the blow's own rays, and further down than up: what is struck in vain stands lower than the eyes
        const bool           metActor = rayMetActor_;
        std::optional<float> best;
        for (const float ring : { 0.0f, 0.2f, 0.4f, 0.6f, 0.8f }) {
            for (int i = 0; i < (ring == 0.0f ? 1 : 12) && !best; ++i) {
                const float a = static_cast<float>(i) * 0.5235988f;
                const float y = std::sin(a);
                if (ring > 0.45f && y > -0.4f) {
                    continue;
                }
                const Geom::Vec3 dir = aim * std::cos(ring) + (right * std::cos(a) + up * y) * std::sin(ring);
                ImpactEvent      probe{};
                if (CastSingleWorldRay(world, eye + dir * 14.0f, eye + dir * kReach, probe, 0.0f, true, false) && probe.targetRef == ref) {
                    best = ring;
                }
            }
        }
        rayMetActor_ = metActor;
        return best;
    }

    void HitDetector::OnGameMeleeHit(const ImpactEvent& hit)
    {
        auto&      dc = DestructionController::GetSingleton();
        const auto id = hit.targetRef->GetFormID();
        if (!dc.ClassifyReference(hit.targetRef).destructible) {
            dc.ProcessImpact(hit);  // says in the log why not; it must not take the place of something that can break
            return;
        }
        const auto off = OffAim(hit.targetRef);
        if (off && blowFilter_.Add(id, *off)) {
            if (gameHits_.size() > 64) {
                gameHits_.clear();
            }
            gameHits_[id] = hit;
            return;
        }
        static int s_logged = 0;
        if (s_logged++ < 200) {
            spdlog::info("Melee: the game also reports a hit on ref=0x{:08X}, not counted ({}).", id, off ? "the swing had its target" : "not aimed at");
        }
    }

    bool HitDetector::AimPlayerMelee(MeleeAim& out, bool strike)
    {
        auto* player = RE::PlayerCharacter::GetSingleton();
        if (!player || !player->Get3D()) {
            return false;
        }
        auto* cell = player->GetParentCell();
        auto* bhkWorld = cell ? cell->GetbhkWorld() : nullptr;
        if (!bhkWorld) {
            return false;
        }
        out.world = bhkWorld;

        const Geom::Vec3 aim = GetPlayerAimDir(player);
        Geom::Vec3 right, up;
        Geom::BuildOrthonormalBasis(aim, right, up);
        if (up.z < 0.0f) {
            up = -up;
        }

        const float eyeZ = player->IsSneaking() ? 72.0f : 108.0f;
        const Geom::Vec3 eyePos = ToGeom(player->GetPosition()) + Geom::Vec3{ 0.0f, 0.0f, eyeZ };

        float reach = 155.0f;
        if (const auto* weap = player->GetEquippedObject(false) ? player->GetEquippedObject(false)->As<RE::TESObjectWEAP>() : nullptr) {
            reach = std::clamp(weap->GetReach() * 145.0f, 125.0f, 220.0f);
        }

        const bool powerAttack = powerSwing_ || IsPowerAttackRunning(player);
        const float dmg = strike ? ComputePlayerMeleeDamage(player, powerAttack) : 0.0f;

        // Multi-ray sweep fan so axes & swords reliably hit low boulders, tables, barrels, and trunks
        static constexpr std::array<std::pair<float, float>, 5> kFanOffsets{ {
            { 0.0f, 0.0f },
            { -0.15f, -0.04f },
            { 0.15f, -0.04f },
            { 0.0f, -0.18f },
            { 0.0f, 0.12f }
        } };

        out.aim = aim;
        rayMetActor_ = false;
        for (const auto& [rx, ry] : kFanOffsets) {
            out.rayDir = (aim + right * rx + up * ry).Normalized();
            if (CastWorldOrBushRay(
                    bhkWorld,
                    player,
                    eyePos + out.rayDir * 14.0f,
                    eyePos + out.rayDir * reach,
                    out.impact,
                    dmg,
                    true,
                    false)) {
                out.object = true;
                out.point = out.impact.hitPointWorld;
                return true;
            }
        }
        // The rays start at the eyes and are as long as the weapon: they reach the ground only when looking almost
        // straight down. A blow aimed down lands on the ground in front of the player.
        Geom::Vec3 ahead{};
        if (!rayMetActor_ && Geom::GroundBlowOffset(aim, eyeZ, reach, ahead)) {
            out.ground = true;
            out.point = ToGeom(player->GetPosition()) + ahead;
        }
        return true;
    }

    void HitDetector::PerformPlayerMeleeSweep()
    {
        MeleeAim aim{};
        if (!AimPlayerMelee(aim, true)) {
            return;
        }
        if (aim.object) {
            aim.impact.source = "melee";
            auto* struckRef = aim.impact.targetRef;
            blowFilter_.OnLanded(aim.impact.targetShardBody || (struckRef && DestructionController::GetSingleton().ClassifyReference(struckRef).destructible));
            const bool paving = !rayMetActor_ && IsPaving(ModelOf(aim.impact.targetRef));
            DestructionController::GetSingleton().ProcessImpact(aim.impact);
            if (paving) {
                DentGroundBelow(aim.world, aim.impact.hitPointWorld, 20.0f, 30.0f, aim.rayDir, 1.0f, "melee");
            }
        } else if (rayMetActor_) {
            blowFilter_.OnLanded(true);  // aimed at somebody: what stands around them stays whole
        } else if (blowFilter_.OnLanded(false); aim.ground) {
            DentGroundBelow(aim.world, aim.point, 60.0f, 70.0f, aim.aim, 1.0f, "melee");
        }
    }

    void HitDetector::PerformShoutConeSweep(float forceMagnitude)
    {
        auto* player = RE::PlayerCharacter::GetSingleton();
        if (!player || !player->GetParentCell()) {
            return;
        }
        auto* bhkWorld = player->GetParentCell()->GetbhkWorld();
        if (!bhkWorld) {
            return;
        }

        const Geom::Vec3 aim = GetPlayerAimDir(player);
        Geom::Vec3 right, up;
        Geom::BuildOrthonormalBasis(aim, right, up);
        const Geom::Vec3 origin = ToGeom(player->GetPosition()) + Geom::Vec3{ 0.0f, 0.0f, 105.0f };

        std::unordered_set<RE::FormID> hitRefs;
        std::unordered_set<RE::hkpRigidBody*> hitBodies;

        for (int ix = -2; ix <= 2; ++ix) {
            for (int iy = -1; iy <= 1; ++iy) {
                const Geom::Vec3 dir = (aim + right * (ix * 0.14f) + up * (iy * 0.12f)).Normalized();
                ImpactEvent impact{};
                if (CastWorldOrBushRay(
                        bhkWorld,
                        player,
                        origin + dir * 20.0f,
                        origin + dir * 720.0f,
                        impact,
                        forceMagnitude * 0.55f,
                        true,
                        true)) {
                    impact.source = "shout";
                    if (impact.targetRef && hitRefs.insert(impact.targetRef->GetFormID()).second) {
                        DestructionController::GetSingleton().ProcessImpact(impact);
                    } else if (impact.targetShardBody && hitBodies.insert(impact.targetShardBody).second) {
                        DestructionController::GetSingleton().ProcessImpact(impact);
                    }
                }
            }
        }
    }

    void HitDetector::TrackAndSweepProjectiles(float deltaSeconds)
    {
        auto* player = RE::PlayerCharacter::GetSingleton();
        auto* tes = RE::TES::GetSingleton();
        if (!player || !tes || !player->GetParentCell()) {
            return;
        }
        auto* bhkWorld = player->GetParentCell()->GetbhkWorld();
        if (!bhkWorld) {
            return;
        }
        // After a door or fast travel the remembered projectiles are from another place: their old positions
        // must not be traced in the new world.
        if (const RE::FormID cellId = player->GetParentCell()->GetFormID(); cellId != lastProjectileCell_) {
            lastProjectileCell_ = cellId;
            trackedProjectiles_.clear();
        }

        const bool playerOnly = Config::GetSingleton().GetSettings().playerOnly;
        std::unordered_map<RE::FormID, TrackedProjectile> currentFrame;
        const Geom::Vec3 playerPos = ToGeom(player->GetPosition());

        // Live projectiles come from the projectile manager: walking every reference in 3200 units
        // ~33 times a second whenever a weapon was drawn cost far more.
        auto trackProjectile = [&](RE::Projectile* proj) {
            if (!proj || !proj->Is3DLoaded() || proj->IsDisabled() || proj->IsMarkedForDeletion()) {
                return;
            }
            const Geom::Vec3 pos = ToGeom(proj->GetPosition());
            if ((pos - playerPos).LengthSq() > 3200.0f * 3200.0f) {
                return;
            }
            const auto& rt = proj->GetProjectileRuntimeData();
            bool byPlayer = false;
            if (rt.actorCause && rt.actorCause->actor.get() && rt.actorCause->actor.get()->IsPlayerRef()) {
                byPlayer = true;
            } else if (const auto shooter = rt.shooter.get(); shooter && shooter->IsPlayerRef()) {
                byPlayer = true;
            }
            if (playerOnly && !byPlayer) {
                return;
            }
            RE::NiPoint3 vel{};
            proj->GetLinearVelocity(vel);
            TrackedProjectile tp{};
            tp.id = proj->GetFormID();
            tp.lastPos = pos;
            tp.lastVel = ToGeom(vel);
            tp.isPlayerCause = byPlayer;
            tp.element = rt.spell ? ElementEffects::FromMagicItem(rt.spell) : (rt.weaponSource ? ElementEffects::FromMagicItem(rt.weaponSource->formEnchanting) : Element::None);
            tp.damage = std::clamp(22.0f + tp.lastVel.Length() * 0.012f, 20.0f, 160.0f);
            currentFrame[tp.id] = tp;
        };
        if (auto* mgr = RE::Projectile::Manager::GetSingleton()) {
            std::vector<RE::NiPointer<RE::Projectile>> live;  // held: a breaking object can end them
            {
                RE::BSSpinLockGuard lock(mgr->projectileLock);
                for (auto* list : { &mgr->limited, &mgr->unlimited }) {
                    for (auto& handle : *list) {
                        if (auto ptr = handle.get()) {
                            live.push_back(ptr);
                        }
                    }
                }
            }
            for (const auto& proj : live) {
                trackProjectile(proj.get());
            }
        }

        // Explosions are not in that manager; a slower, smaller reference scan finds them.
        explosionScanAccumulator_ += deltaSeconds;
        if (explosionScanAccumulator_ >= 0.1f) {
            explosionScanAccumulator_ = 0.0f;
            // Collected first: breaking objects (loot drops, Disable) must not run while a cell's
            // reference list is being walked.
            std::vector<RE::NiPointer<RE::TESObjectREFR>> explosions;
            tes->ForEachReferenceInRange(player, 2500.0f, [&](RE::TESObjectREFR* ref) {
                if (ref && ref->GetFormType() == RE::FormType::Explosion && ref->Is3DLoaded() &&
                    seenExplosions_.insert(ref->GetFormID()).second) {
                    explosions.emplace_back(ref);
                }
                return RE::BSContainer::ForEachResult::kContinue;
            });
            for (const auto& held : explosions) {
                auto* ref = held.get();
                bool byPlayer = false;
                if (auto* expl = ref->As<RE::Explosion>()) {
                    if (auto owner = expl->GetExplosionRuntimeData().actorOwner.get()) {
                        byPlayer = owner->IsPlayerRef();
                    }
                }
                if (playerOnly && !byPlayer) {
                    continue;
                }
                const Geom::Vec3 center = ToGeom(ref->GetPosition());
                if (byPlayer) {
                    DentGroundBelow(bhkWorld, center, 40.0f, 100.0f, { 0.0f, 0.0f, -1.0f }, 2.0f, "explosion");
                }
                std::vector<RE::NiPointer<RE::TESObjectREFR>> victims;
                tes->ForEachReferenceInRange(ref, 450.0f, [&](RE::TESObjectREFR* nearRef) {
                    if (nearRef && nearRef != ref && !nearRef->Is(RE::FormType::ActorCharacter)) {
                        victims.emplace_back(nearRef);
                    }
                    return RE::BSContainer::ForEachResult::kContinue;
                });
                for (const auto& victim : victims) {
                    auto* nearRef = victim.get();
                    const Geom::Vec3 pos = ToGeom(nearRef->GetPosition());
                    const float dist = (pos - center).Length();
                    if (dist <= 450.0f) {
                        ImpactEvent ev{};
                        ev.targetRef = nearRef;
                        ev.hitPointWorld = pos;
                        ev.hitDirWorld = (pos - center).Normalized({ 0.0f, 0.0f, 1.0f });
                        ev.damage = 75.0f * (1.0f - (dist / 500.0f));
                        ev.isExplosion = true;
                        ev.isPlayerCause = byPlayer;
                        ev.source = "explosion";
                        DestructionController::GetSingleton().ProcessImpact(ev);
                    }
                }
            }
            if (seenExplosions_.size() > 512) {
                seenExplosions_.clear();
            }
        }

        // Check active flying projectiles passing through zero-collision bushes along this frame's segment
        for (const auto& [curId, curTp] : currentFrame) {
            const auto prevIt = trackedProjectiles_.find(curId);
            if (prevIt == trackedProjectiles_.end()) {
                continue;
            }
            // Projectile form IDs get reused: a "segment" from an old arrow's spot to a new one cut straight
            // through every bush in between. Only trust a step that matches the projectile's own speed.
            const float stepLen = (curTp.lastPos - prevIt->second.lastPos).Length();
            const float speed = std::max(curTp.lastVel.Length(), prevIt->second.lastVel.Length());
            const float maxStep = speed * std::max(deltaSeconds, 0.02f) * 2.5f + 40.0f;
            if (stepLen > 2.0f && stepLen <= maxStep && speed >= 300.0f) {
                ImpactEvent bushImpact{};
                if (FindZeroCollisionTargetAlongRay(
                        player,
                        prevIt->second.lastPos,
                        curTp.lastPos,
                        1.0f,
                        bushImpact,
                        curTp.damage,
                        curTp.isPlayerCause,
                        false)) {
                    bushImpact.source = "projectile-through-bush";
                    bushImpact.element = curTp.element;
                    DestructionController::GetSingleton().ProcessImpact(bushImpact);
                }
            }
        }

        // Projectiles present last frame that vanished or stalled this frame hit something!
        for (const auto& [oldId, oldTp] : trackedProjectiles_) {
            const auto it = currentFrame.find(oldId);
            const bool vanished = (it == currentFrame.end());
            const bool stalled = (!vanished && it->second.lastVel.LengthSq() < 400.0f && oldTp.lastVel.LengthSq() > 4000.0f);

            if ((vanished || stalled) && oldTp.lastVel.LengthSq() > 100.0f) {
                const Geom::Vec3 dir = oldTp.lastVel.Normalized();
                const float sweepLen = std::clamp(oldTp.lastVel.Length() * std::max(deltaSeconds, 0.04f) + 60.0f, 70.0f, 280.0f);
                ImpactEvent impact{};
                if (CastWorldOrBushRay(
                        bhkWorld,
                        player,
                        oldTp.lastPos - dir * 18.0f,
                        oldTp.lastPos + dir * sweepLen,
                        impact,
                        oldTp.damage,
                        oldTp.isPlayerCause,
                        false)) {
                    impact.source = "projectile";
                    impact.element = oldTp.element;
                    const bool paving = oldTp.isPlayerCause && IsPaving(ModelOf(impact.targetRef));
                    DestructionController::GetSingleton().ProcessImpact(impact);
                    if (paving) {
                        DentGroundBelow(bhkWorld, impact.hitPointWorld, 20.0f, 30.0f, dir, 1.0f, "projectile");
                    }
                } else if (oldTp.isPlayerCause) {
                    // Nothing breakable there: did it land in the ground?
                    DentGroundBelow(bhkWorld, oldTp.lastPos, 40.0f, 160.0f, dir, 1.0f, "projectile");
                }
            }
        }

        trackedProjectiles_ = std::move(currentFrame);
    }
}
