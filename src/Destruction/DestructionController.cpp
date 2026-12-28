#include <limits>
#include <unordered_set>
#include "Destruction/DestructionController.h"
#include "Destruction/BreakHighlighter.h"
#include "Destruction/GearDamage.h"
#include "Destruction/PlanWorker.h"
#include "Geometry/BranchSplitter.h"
#include "Geometry/ConvexHull.h"
#include "Geometry/FloorGuard.h"

#include "Destruction/PersistenceStore.h"
#include "Engine/GroundDents.h"
#include "Engine/MeshExtractor.h"
#include "Engine/PlantTrimmer.h"
#include "Engine/RuntimeMeshBuilder.h"
#include "Geometry/MeshDent.h"
#include "Geometry/PlaneSlicer.h"
#include "Physics/HavokBridge.h"
#include "Physics/ShardManager.h"

#include <d3d11.h>

#include <algorithm>
#include <thread>
#include <cctype>
#include <cmath>

namespace Fluggegecheimen
{
    namespace
    {
        bool IsDecorationOn(RE::TESObjectREFR* decoration, RE::TESObjectREFR* support);
        LightRole GetLightRole(RE::TESObjectREFR* r);
        bool LightWorldBox(RE::TESObjectREFR* r, Geom::Vec3& lo, Geom::Vec3& hi);
        bool HasRecordBounds(RE::TESObjectREFR* r);
        bool IsOverFootprint(RE::TESObjectREFR* support, const Geom::Vec3& worldPoint);
        bool HasOtherSupport(RE::TESObjectREFR* light, const Geom::Vec3& lo, const Geom::Vec3& hi, Attachment how, RE::FormID brokenID,
                             float reachDown, RE::FormID* outHolder = nullptr);

        bool FallsWhole(RE::TESObjectREFR* r)
        {
            Geom::Vec3  lo, hi;
            auto*       base = r->GetBaseObject();
            const auto* model = base ? base->As<RE::TESModel>() : nullptr;
            if (!model || !LightWorldBox(r, lo, hi)) {
                return false;
            }
            // Its copy cannot be opened, so a container with something in it breaks and spills
            if (base->Is(RE::FormType::Container)) {
                for (const auto& [item, data] : r->GetInventory()) {
                    if (item && data.first > 0 && !item->Is(RE::FormType::LeveledItem)) {
                        return false;
                    }
                }
            }
            const char* edid = base->GetFormEditorID();
            const char* path = model->GetModel();
            return ObjectClassifier::FallsWhole(edid ? edid : "", path ? path : "", hi - lo);
        }

        Geom::Vec3 ToGeom(const RE::NiPoint3& p) noexcept
        {
            return { p.x, p.y, p.z };
        }

        RE::NiPoint3 ToNi(const Geom::Vec3& v) noexcept
        {
            return { v.x, v.y, v.z };
        }

        Geom::Vec3 TransformPoint(const RE::NiTransform& tf, const Geom::Vec3& localPt) noexcept
        {
            const RE::NiPoint3 wp = tf * ToNi(localPt);
            return ToGeom(wp);
        }

        Geom::Vec3 RotateDir(const RE::NiMatrix3& r, const Geom::Vec3& dir) noexcept
        {
            const RE::NiPoint3 d = r * ToNi(dir);
            return ToGeom(d).Normalized(dir);
        }

        RE::NiNode* ResolveAttachParent(RE::TESObjectCELL* cell, RE::NiAVObject* fallbackObj)
        {
            if (cell) {
                if (auto* ld = cell->GetRuntimeData().loadedData; ld && ld->cell3D) {
                    // Interiors split into rooms only draw what hangs under a visible room (or is otherwise known to
                    // the portal graph). Pieces put straight under the cell were never drawn there, so they go
                    // where the object itself was.
                    if (ld->portalGraph && !ld->portalGraph->rooms.empty() && fallbackObj && fallbackObj->parent) {
                        for (auto* node = fallbackObj->parent; node; node = node->parent) {
                            if (netimmerse_cast<RE::BSMultiBoundRoom*>(node)) {
                                return node;
                            }
                        }
                        // Objects in no room are registered one by one to be drawn; new pieces are not. Put them in the
                        // room they are in, else in the player's (that one is drawn).
                        const auto RoomAt = [&](const RE::NiPoint3& p) -> RE::NiNode* {
                            for (const auto& room : ld->portalGraph->rooms) {
                                const auto* bound = room ? room->GetRuntimeData().multiBound.get() : nullptr;
                                if (bound && bound->data && bound->data->GetWithinPoint(p)) {
                                    return room.get();
                                }
                            }
                            return nullptr;
                        };
                        if (auto* room = RoomAt(fallbackObj->worldBound.center)) {
                            return room;
                        }
                        if (auto* player = RE::PlayerCharacter::GetSingleton()) {
                            if (auto* room = RoomAt(player->GetPosition() + RE::NiPoint3{ 0.0f, 0.0f, 60.0f })) {
                                return room;
                            }
                        }
                        return fallbackObj->parent;
                    }
                    return ld->cell3D.get();
                }
            }
            if (fallbackObj && fallbackObj->parent) {
                return fallbackObj->parent;
            }
            return nullptr;
        }

        std::string ToLower(std::string_view sv)
        {
            std::string out{ sv };
            for (char& ch : out) {
                ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
            }
            return out;
        }
    }

    DestructionController& DestructionController::GetSingleton()
    {
        static DestructionController& instance = *new DestructionController();  // never destroyed: at exit the game and D3D are gone before our DLL
        return instance;
    }

    void DestructionController::OnDataLoaded()
    {
        if (formsDiscovered_) {
            return;
        }
        auto* dh = RE::TESDataHandler::GetSingleton();
        if (!dh) {
            return;
        }

        // Direct Skyrim.esm vanilla FormIDs (runtime SE/AE strips most EditorIDs from non-debug forms)
        firewoodForm_ = dh->LookupForm<RE::TESObjectMISC>(0x0006F993, "Skyrim.esm");
        stoneOrOreForm_ = dh->LookupForm<RE::TESObjectMISC>(0x00071CF3, "Skyrim.esm");
        woodBreakSound_ = dh->LookupForm<RE::BGSSoundDescriptorForm>(0x0006C390, "Skyrim.esm");
        stoneBreakSound_ = dh->LookupForm<RE::BGSSoundDescriptorForm>(0x0003EA9C, "Skyrim.esm");
        potteryBreakSound_ = dh->LookupForm<RE::BGSSoundDescriptorForm>(0x0004D2AF, "Skyrim.esm");

        // Fallback scan only if any vanilla FormID lookup failed (e.g. non-standard ESM setup)
        if (!firewoodForm_ || !stoneOrOreForm_) {
            for (auto* misc : dh->GetFormArray<RE::TESObjectMISC>()) {
                if (!misc) {
                    continue;
                }
                const std::string name = misc->GetFullName() ? ToLower(misc->GetFullName()) : "";
                const std::string edid = misc->GetFormEditorID() ? ToLower(misc->GetFormEditorID()) : "";
                if (!firewoodForm_ && (edid == "firewood01" || name == "firewood" ||
                    (edid.find("firewood") != std::string::npos && edid.find("bundle") == std::string::npos))) {
                    firewoodForm_ = misc;
                } else if (!stoneOrOreForm_ && (edid == "oreiron" || edid.find("quarriedstone") != std::string::npos || name.find("iron ore") != std::string::npos)) {
                    stoneOrOreForm_ = misc;
                }
            }
        }

        if (!woodBreakSound_ || !stoneBreakSound_ || !potteryBreakSound_) {
            for (auto* snd : dh->GetFormArray<RE::BGSSoundDescriptorForm>()) {
                if (!snd) {
                    continue;
                }
                const std::string edid = snd->GetFormEditorID() ? ToLower(snd->GetFormEditorID()) : "";
                if (edid.empty()) {
                    continue;
                }
                if (!woodBreakSound_ && (edid.find("impwood") != std::string::npos || edid.find("objbarrelbreak") != std::string::npos || edid.find("woodchop") != std::string::npos)) {
                    woodBreakSound_ = snd;
                } else if (!stoneBreakSound_ && (edid.find("impstone") != std::string::npos || edid.find("rockfall") != std::string::npos)) {
                    stoneBreakSound_ = snd;
                } else if (!potteryBreakSound_ && (edid.find("potbreak") != std::string::npos || edid.find("ceramic") != std::string::npos || edid.find("glassbreak") != std::string::npos)) {
                    potteryBreakSound_ = snd;
                }
            }
        }

        Engine::MeshExtractor::GetSingleton().SetLiveTagProvider([](std::vector<std::uint64_t>& out) {
            Physics::ShardManager::GetSingleton().CollectShaderTags(out);
        });

        formsDiscovered_ = true;
        spdlog::info(
            "DestructionController: resolved vanilla rewards/sounds (firewood=0x{:08X}, ore=0x{:08X}, woodSnd=0x{:08X}, stoneSnd=0x{:08X}, potterySnd=0x{:08X}).",
            firewoodForm_ ? firewoodForm_->GetFormID() : 0,
            stoneOrOreForm_ ? stoneOrOreForm_->GetFormID() : 0,
            woodBreakSound_ ? woodBreakSound_->GetFormID() : 0,
            stoneBreakSound_ ? stoneBreakSound_->GetFormID() : 0,
            potteryBreakSound_ ? potteryBreakSound_->GetFormID() : 0);
    }

    void DestructionController::OnPreLoadGame()
    {
        BreakHighlighter::GetSingleton().Forget();
        Engine::GroundDents::GetSingleton().Forget();
        highlightApplied_ = false;
        // Show the hidden originals again before their stand-ins go (a tree left culled = invisible after loading)
        RevealCarvedRocks();
        Engine::PlantTrimmer::GetSingleton().RestoreAll();
        std::scoped_lock lock(mutex_);
        branchSplits_.clear();
        branchSplitPending_.clear();
        modelSplitWaiters_.clear();  // a split still running is kept for its model, its old jobs are dropped
        ++loadGeneration_;
        branchRebuildAccum_ = 0.0f;
        healthMap_.clear();
        dentMarks_.clear();
        dentReplay_.clear();
        dentReplayFailed_.clear();
        noBoughRefs_.clear();
        ElementTracker::GetSingleton().Clear();
        asyncPendingJobs_.clear();
        finishedPlans_.clear();
        ++planGeneration_;
        breakQueue_.Clear();
        loggedBacklog_ = false;
        carvedRocks_.clear();
        activeWobbles_.clear();
        Physics::ShardManager::GetSingleton().ClearAllShards();
        // Cloned prototype materials of the previous session are no longer needed
        Engine::MeshExtractor::GetSingleton().ClearCache();
        HitDetector::GetSingleton().ResetTracking();
    }

    void DestructionController::OnPostLoadGame()
    {
        HitDetector::GetSingleton().RegisterSinks();
        if (!Config::GetSingleton().GetSettings().persistDestroyedAcrossSaves) {
            RestoreAllBrokenObjects();
            return;
        }
        ApplyPersistedBrokenInLoadedCells();
    }

    ObjectDescriptor DestructionController::BuildDescriptor(RE::TESObjectREFR* ref) const
    {
        ObjectDescriptor desc{};
        if (!ref) {
            return desc;
        }
        auto* base = ref->GetBaseObject();
        auto* obj3D = ref->Get3D();
        auto* cell = ref->GetParentCell();

        desc.refFormType = static_cast<std::uint8_t>(ref->GetFormType());
        desc.isCreatedInGame = ref->IsDynamicForm();
        desc.hasMesh3D = (obj3D != nullptr);
        desc.isInteriorCell = cell ? cell->IsInteriorCell() : false;
        desc.isDisabled = ref->IsDisabled() || ref->IsMarkedForDeletion();
        desc.isPersistentRef = ref->IsPersistent();
        desc.isQuestObject = ref->HasQuestObject() || ref->extraList.HasQuestObjectAlias();
        {
            // Something in the game depends on this ref: a script on it, a quest alias, an enable parent.
            const auto& xl = ref->extraList;
            bool tied = xl.HasType(RE::ExtraDataType::kEnableStateParent) || xl.HasType(RE::ExtraDataType::kAliasInstanceArray);
            if (!tied) {
                if (auto* vm = RE::BSScript::Internal::VirtualMachine::GetSingleton()) {
                    if (auto* policy = vm->GetObjectHandlePolicy()) {
                        const auto handle = policy->GetHandleForObject(ref->GetFormType(), ref);
                        if (handle != policy->EmptyHandle()) {
                            RE::BSSpinLockGuard lk(vm->attachedScriptsLock);
                            if (auto it = vm->attachedScripts.find(handle); it != vm->attachedScripts.end() && !it->second.empty()) {
                                tied = true;
                            }
                        }
                    }
                }
            }
            desc.isTiedToGame = tied;
            // Persistent refs also count links to other refs (mods place plain props as persistent too)
            desc.isScriptedOrLinked = tied || (desc.isPersistentRef && (xl.HasType(RE::ExtraDataType::kLinkedRef) ||
                                                                       xl.HasType(RE::ExtraDataType::kActivateRef)));
            desc.isLocked = ref->IsLocked();
        }
        desc.isProjectile = ref->GetBaseObject() && (ref->GetBaseObject()->Is(RE::FormType::Projectile) || ref->GetBaseObject()->Is(RE::FormType::Explosion) ||
                                                     ref->GetBaseObject()->Is(RE::FormType::Hazard));
        desc.isLoadDoor = ref->extraList.HasType(RE::ExtraDataType::kTeleport);
        desc.isActor = ref->Is(RE::FormType::ActorCharacter);

        if (base) {
            desc.formType = static_cast<std::uint8_t>(base->GetFormType());
            if (const char* edid = base->GetFormEditorID(); edid && *edid) {
                desc.editorId = edid;
            }
            if (const auto* model = base->As<RE::TESModel>()) {
                desc.modelPath = model->GetModel();
            }
            desc.isMarkerForm = (base->Is(RE::FormType::Static) || base->Is(RE::FormType::Activator)) && (base->GetFormFlags() & (1u << 23)) != 0;
            if (base->Is(RE::FormType::Furniture)) {
                const auto low = ToLower(desc.editorId) + " " + ToLower(desc.modelPath);
                if (low.find("bed") != std::string::npos ||
                    low.find("bedroll") != std::string::npos ||
                    low.find("anvil") != std::string::npos ||
                    low.find("workbench") != std::string::npos ||
                    low.find("grindstone") != std::string::npos ||
                    low.find("sharpeningwheel") != std::string::npos ||
                    low.find("alchemy") != std::string::npos ||
                    low.find("enchant") != std::string::npos ||
                    low.find("smelter") != std::string::npos ||
                    low.find("tanning") != std::string::npos ||
                    low.find("forge") != std::string::npos) {
                    desc.isOwnedBedOrStation = true;
                }
            }
        }
        if (desc.editorId.empty()) {
            if (const char* refEdid = ref->GetFormEditorID(); refEdid && *refEdid) {
                desc.editorId = refEdid;
            }
        }
        if (const char* name = ref->GetDisplayFullName(); name && *name) {
            desc.displayName = name;
        }

        if (obj3D) {
            desc.diagonalExtent = std::max(obj3D->worldBound.radius * 2.0f, 1.0f);
        }
        if (auto* bo = base ? base->As<RE::TESBoundObject>() : nullptr) {
            const float hz = static_cast<float>(bo->boundData.boundMax.z - bo->boundData.boundMin.z);
            if (hz > 0.0f) {
                desc.height = hz * ref->GetScale();
            }
        }
        return desc;
    }

    void DestructionController::ProcessImpact(const ImpactEvent& impact)
    {
        if (!impact.viaApi && !Config::GetSingleton().GetSettings().gameHitDetection) {
            return;  // framework set up for API-only use: other mods decide what breaks
        }
        if (impact.targetShardBody) {
            HandleShardImpact(impact);
            return;
        }
        if (impact.targetRef) {
            HandleRefImpact(impact);
        }
    }

    void DestructionController::HandleShardImpact(const ImpactEvent& impact)
    {
        const auto settings = Config::GetSingleton().GetSettings();
        if (!settings.enabled || !settings.recursiveShardBreaking) {
            return;
        }

        std::uint64_t shardId = 0;
        if (!Physics::ShardManager::GetSingleton().TryFindShardByRigidBody(impact.targetShardBody, shardId)) {
            return;
        }
        // A hit on a carved rock's stand-in is a hit on the rock itself (never shatter the stand-in)
        if (RE::FormID rockId = 0; Physics::ShardManager::GetSingleton().IsVisualOnly(shardId, rockId)) {
            if (auto* rock = RE::TESForm::LookupByID<RE::TESObjectREFR>(rockId)) {
                ImpactEvent redirected = impact;
                redirected.targetShardBody = nullptr;
                redirected.targetRef = rock;
                HandleRefImpact(redirected);
            }
            return;
        }

        // Physical impulse immediately for responsive feedback (under the world lock, only while the body is in it)
        if (auto* player = RE::PlayerCharacter::GetSingleton()) {
            if (auto* pcell = player->GetParentCell()) {
                if (auto* world = pcell->GetbhkWorld(); world && impact.targetShardBody->world == world->GetWorld1()) {
                    RE::BSWriteLockGuard lock(world->worldLock);
                    Physics::HavokBridge::ApplyImpulse(
                        impact.targetShardBody,
                        impact.hitDirWorld * (impact.damage * 2.5f * settings.impulseMultiplier));
                }
            }
        }

        bool shouldSplit = false;
        if (!Physics::ShardManager::GetSingleton().ApplyShardDamage(shardId, impact.damage, shouldSplit) || !shouldSplit) {
            return;
        }

        Geom::RawMesh          mesh;
        Geom::DestructibleKind kind{};
        Geom::ShardRole        role{};
        int                    depth = 0;
        int                    chipCount = 0;
        RE::FormID             srcRefId = 0;
        RE::NiTransform        worldTf{};
        if (!Physics::ShardManager::GetSingleton().TryCopyShardSnapshot(
                shardId, mesh, kind, role, depth, chipCount, srcRefId, worldTf)) {
            return;
        }

        if (role == Geom::ShardRole::Stump) {
            return;
        }
        if (role == Geom::ShardRole::CoreChunk) {
            if (!settings.enableRockChipping || chipCount >= 12) {
                return;
            }
        } else {
            if (role == Geom::ShardRole::Trunk && !settings.chopFallenTrunkIntoLogs) {
                return;
            }
            if (depth >= settings.maxRecursionDepth) {
                return;
            }
        }

        const RE::NiPointer<RE::NiNode> shardParent = Physics::ShardManager::GetSingleton().GetShardParent(shardId);
        Physics::ShardManager::GetSingleton().RemoveShard(shardId);

        const float impScale = impact.isExplosion ? settings.explosionImpulseMultiplier : settings.impulseMultiplier;
        ExecuteAsyncShardSplit(
            shardId,
            mesh,
            kind,
            role,
            depth,
            chipCount,
            srcRefId,
            worldTf,
            impact.hitPointWorld,
            impact.hitDirWorld,
            impScale,
            shardParent.get());
    }

    void DestructionController::HandleRefImpact(const ImpactEvent& impact)
    {
        auto* ref = impact.targetRef;
        if (!ref || ref->IsDisabled() || ref->IsMarkedForDeletion()) {
            return;
        }
        const RE::FormID refId = ref->GetFormID();
        if (PersistenceStore::GetSingleton().IsDestroyed(refId)) {
            return;
        }

        const auto settings = Config::GetSingleton().GetSettings();
        const auto overrides = Config::GetSingleton().GetOverrides();
        const auto desc = BuildDescriptor(ref);
        auto cls = ObjectClassifier::Classify(desc, settings, overrides);
        if (cls.destructible && !impact.viaApi && ObjectClassifier::IsScriptPlaced(desc)) {
            cls = { false, Geom::DestructibleKind::None, 0.0f, "CreatedDuringPlay" };  // another mod's: its API calls still work
        }
        if (!cls.destructible) {
            // Once per object, so it is clear from the log why something does not break
            static std::unordered_set<RE::FormID> s_loggedRejects;
            if (impact.isPlayerCause && s_loggedRejects.size() < 4096 && s_loggedRejects.insert(refId).second) {
                spdlog::info("Impact ignored: ref=0x{:08X} src={} reason={} edid='{}' model='{}' extent={:.0f} persistent={}",
                             refId, impact.source, cls.reason, desc.editorId, desc.modelPath, desc.diagonalExtent, desc.isPersistentRef);
            }
            return;
        }
        {
            std::scoped_lock lock(lastHitMutex_);
            lastHitModel_ = desc.modelPath;
        }
        spdlog::info("Impact: ref=0x{:08X} src={} dmg={:.1f} player={} model='{}'",
                     refId, impact.source, impact.damage, impact.isPlayerCause, desc.modelPath);

        // ICARUS-style rocks: every hit knocks flakes off; medium rocks shatter after N hits, huge ones never.
        const bool flakeRock = settings.rockFlakes && cls.kind == Geom::DestructibleKind::Rock &&
                               desc.diagonalExtent >= settings.rockFullShatterSize;

        // Elements: fire burns wood and plants, frost makes things brittle, lightning splits trees
        float dmg = impact.damage;
        if (settings.elementEffects) {
            dmg *= ElementEffects::DamageMultiplier(impact.element, cls.kind);
            if (impact.element == Element::None) {
                dmg *= ElementTracker::GetSingleton().BrittleFactor(refId, settings);
            }
        }

        bool lethal = false;
        bool chipNow = false;
        bool sameBlow = false;
        {
            std::scoped_lock lock(mutex_);
            // A dent or break of it is still being prepared: the damage counts, a second job is not started
            bool       busy = false;
            const auto nowQ = std::chrono::steady_clock::now();
            for (auto it = asyncPendingJobs_.begin(); it != asyncPendingJobs_.end();) {
                if (it->second.refFormID == refId && !it->second.cutting && nowQ - it->second.queuedAt > std::chrono::seconds(5)) {
                    spdlog::warn("DestructionController: break of ref=0x{:08X} never finished; dropped.", refId);
                    it = asyncPendingJobs_.erase(it);
                } else {
                    busy = busy || it->second.refFormID == refId;
                    ++it;
                }
            }

            auto& st = healthMap_[refId];
            // One blow often arrives twice (TESHitEvent + the weapon's or arrow's own hit a few ms later): it counts
            // once, with the stronger of the two damages. Scripts' hits and burn ticks are never merged.
            const auto nowHit = std::chrono::steady_clock::now();
            if (!impact.viaApi) {
                if (st.maxHp > 0.0f && nowHit - st.lastHit < std::chrono::milliseconds(150)) {
                    sameBlow = true;
                    if (dmg <= st.blowDamage || settings.oneHitBreak) {
                        return;
                    }
                    const float rest = dmg - st.blowDamage;
                    st.blowDamage = dmg;
                    dmg = rest;
                } else {
                    st.blowDamage = dmg;
                    st.lastHit = nowHit;
                }
            }
            if (st.maxHp <= 0.0f) {
                st.maxHp = cls.maxHealth;
                st.currentHp = cls.maxHealth;
            } else if (std::abs(st.maxHp - cls.maxHealth) > 0.01f) {
                // HP settings changed since the last hit: keep the same fraction of health left
                st.currentHp = st.currentHp / st.maxHp * cls.maxHealth;
                st.maxHp = cls.maxHealth;
            }
            const float hpBefore = st.currentHp;
            if (busy) {
                st.currentHp = std::max(0.5f, st.currentHp - std::max(dmg, 1.0f));  // the next hit finishes it
            } else if (flakeRock) {
                // Rocks are never shattered: each time the damage adds up to one chip's HP, a crater is carved
                st.maxHp = std::max(1.0f, cls.maxHealth);
                st.currentHp -= settings.oneHitBreak ? st.maxHp : std::max(dmg, 1.0f);
                if (st.currentHp > 0.0f) {
                    chipNow = false;
                } else {
                    chipNow = true;
                    st.currentHp = st.maxHp;
                }
            } else {
                st.currentHp -= settings.oneHitBreak ? (st.maxHp + 1.0f) : std::max(dmg, 1.0f);
            }
            spdlog::info("  HP: {:.1f} -> {:.1f} / {:.1f} (oneHit={}, kind={}, element={}, dmg={:.1f})", hpBefore, std::max(st.currentHp, 0.0f), st.maxHp,
                         settings.oneHitBreak, static_cast<int>(cls.kind), ElementEffects::Name(impact.element), dmg);
            if (!flakeRock && st.currentHp <= 0.0f) {
                lethal = true;
                healthMap_.erase(refId);
            }
            if (busy) {
                return;
            }
        }
        if (settings.elementEffects && impact.element != Element::None) {
            if (lethal) {
                ElementTracker::GetSingleton().Forget(refId);
            } else {
                ElementTracker::GetSingleton().OnElementHit(ref, cls.kind, impact.element, impact.isPlayerCause, settings);
            }
        }

        if (sameBlow && !lethal && !chipNow) {
            return;  // its dent, sound and wobble were already done for the first report
        }

        const float impScaleEarly = impact.isExplosion ? settings.explosionImpulseMultiplier : settings.impulseMultiplier;
        // TESHitEvent reports the object's origin, not where it was hit (big rocks: crater in the wrong place;
        // trees: cut at the wrong height). Find the real spot with a ray along the player's aim.
        Geom::Vec3 hitPt = impact.hitPointWorld;
        Geom::Vec3 hitDir = impact.hitDirWorld;
        if (std::string_view(impact.source) == "TESHitEvent" && impact.isPlayerCause) {
            auto* player = RE::PlayerCharacter::GetSingleton();
            auto* pcell = player ? player->GetParentCell() : nullptr;
            if (pcell && pcell->GetbhkWorld()) {
                const auto&      pp = player->GetPosition();
                const Geom::Vec3 eye{ pp.x, pp.y, pp.z + (player->IsSneaking() ? 72.0f : 108.0f) };
                const Geom::Vec3 aim = HitDetector::ComputePlayerAimDir(player);
                ImpactEvent probe{};
                if (HitDetector::GetSingleton().CastWorldOrBushRay(pcell->GetbhkWorld(), player, eye + aim * 12.0f, eye + aim * 8000.0f,
                                                                   probe, 0.0f, true, false)) {
                    bool onThisRock = probe.targetRef == ref;
                    if (!onThisRock && probe.targetShardBody) {
                        // the ray met the carved stand-in that covers this rock
                        std::uint64_t sid = 0;
                        RE::FormID    owner = 0;
                        onThisRock = Physics::ShardManager::GetSingleton().TryFindShardByRigidBody(probe.targetShardBody, sid) &&
                                     Physics::ShardManager::GetSingleton().IsVisualOnly(sid, owner) && owner == ref->GetFormID();
                    }
                    if (onThisRock) {
                        hitPt = probe.hitPointWorld;
                        hitDir = aim;
                    }
                }
            }
        }
        if (settings.playEffectsAndSounds && !impact.quiet) {
            PlayBreakSoundAndEffects(ref, cls.kind, impact.hitPointWorld);
        }
        if (flakeRock) {
            if (chipNow) {
                BeginFractureRef(ref, cls.kind, hitPt, hitDir, impScaleEarly, true, false);
            }
            return;
        }

        if (!lethal && settings.singleBranchOnHit &&
            (cls.kind == Geom::DestructibleKind::Tree || cls.kind == Geom::DestructibleKind::Bush)) {
            BeginFractureRef(ref, cls.kind, hitPt, hitDir, impScaleEarly, false, false, true, false);
            return;
        }
        if (!lethal && settings.propDents && DentsKind(cls.kind) && !impact.quiet) {
            if (settings.hitWobbleFeedback) {
                ApplyWobbleVisual(ref, impact.hitDirWorld);
            }
            PendingRefDestruction opts{};
            opts.dentChips = settings.propDentChips;
            BeginFractureRef(ref, cls.kind, hitPt, hitDir, impScaleEarly, true, false, false, false, false, &opts);
            return;
        }
        if (!lethal) {
            if (settings.hitWobbleFeedback && !impact.quiet) {
                ApplyWobbleVisual(ref, impact.hitDirWorld);
            }
            // Pre-warm mesh cache on non-lethal first hit!
            if (auto* base = ref->GetBaseObject(); base && ref->Get3D()) {
                Geom::RawMesh unused;
                std::vector<RE::NiPointer<RE::BSLightingShaderProperty>> us;
                std::vector<RE::NiPointer<RE::NiAlphaProperty>> ua;
                Engine::MeshExtractor::GetSingleton().ExtractOrQueue(
                    ref->Get3D(), base->GetFormID(), true, unused, us, ua, nullptr);
            }
            return;
        }

        const float impScale = impact.isExplosion ? settings.explosionImpulseMultiplier : settings.impulseMultiplier;
        BeginFractureRef(ref, cls.kind, hitPt, hitDir, impScale, false, flakeRock);
    }

    void DestructionController::BeginFractureRef(
        RE::TESObjectREFR*     ref,
        Geom::DestructibleKind kind,
        const Geom::Vec3&      hitPointWorld,
        const Geom::Vec3&      hitDirWorld,
        float                  impactScale,
        bool                   flakeOnly,
        bool                   rockFullShatter,
        bool                   branchOnly,
        bool                   randomBranch,
        bool                   branchRebuild,
        const PendingRefDestruction* dentOpts,
        bool                   mustGo,
        bool                   fallWhole)
    {
        auto* obj3D = ref->Get3D();
        auto* base = ref->GetBaseObject();
        auto* cell = ref->GetParentCell();
        if (!obj3D || !base || !cell) {
            return;
        }

        const RE::NiTransform refTf = obj3D->world;
        const RE::NiTransform invTf = refTf.Invert();
        const RE::NiPoint3 localHitNi = invTf * ToNi(hitPointWorld);
        const RE::NiMatrix3 invRot = refTf.rotate.Transpose();
        const RE::NiPoint3 localDirNi = invRot * ToNi(hitDirWorld);

        PendingRefDestruction job{};
        job.refFormID = ref->GetFormID();
        job.cellFormID = cell->GetFormID();
        job.kind = kind;
        job.hitPointLocal = ToGeom(localHitNi);
        job.hitDirLocal = ToGeom(localDirNi).Normalized({ 1.0f, 0.0f, 0.0f });
        job.refWorldTransform = refTf;
        job.impactForceScale = impactScale;
        job.flakeOnly = flakeOnly;
        job.rockFullShatter = rockFullShatter;
        job.branchOnly = branchOnly;
        job.randomBranch = randomBranch;
        job.branchRebuild = branchRebuild;
        if (dentOpts) {
            job.dentOnly = true;
            job.flakeOnly = true;
            job.dentReplay = dentOpts->dentReplay;
            job.dentChips = dentOpts->dentChips;
            job.dentRadius = dentOpts->dentRadius;
            if (dentOpts->dentReplay) {
                job.hitPointLocal = dentOpts->hitPointLocal;  // saved in the object's own frame
                job.hitDirLocal = dentOpts->hitDirLocal;
            }
        }
        job.seed = (static_cast<std::uint64_t>(job.refFormID) << 32) ^
                   static_cast<std::uint64_t>(base->GetFormID()) ^
                   static_cast<std::uint64_t>(asyncJobSeq_);

        if (job.flakeOnly || job.branchOnly) {
            StartFracture(std::move(job));  // dents, chips and boughs are small and never wait
            return;
        }
        // A whole object breaks: a few per frame, the others follow in the next frames
        job.mustGo = mustGo;
        job.fallWhole = fallWhole;
        {
            std::scoped_lock lock(mutex_);
            for (const auto& [jid, pending] : asyncPendingJobs_) {
                if (pending.refFormID == job.refFormID && !pending.flakeOnly && !pending.branchOnly) {
                    return;  // already on its way (two broken objects can have held up the same one)
                }
            }
            asyncPendingJobs_[asyncJobSeq_++] = job;
        }
        if (mustGo) {
            breakQueue_.PushFront(std::move(job));
        } else {
            breakQueue_.Push(std::move(job));
        }
    }

    char DestructionController::LoseSupport(RE::TESObjectREFR* ref, RE::FormID supportID, bool isLight, bool isDecoration, bool fallsWhole)
    {
        auto  desc = BuildDescriptor(ref);
        desc.isDecorationOnBroken = isDecoration;
        desc.isLightOnBroken = isLight;
        const auto settings = Config::GetSingleton().GetSettings();
        const auto overrides = Config::GetSingleton().GetOverrides();
        auto       cls = ObjectClassifier::Classify(desc, settings, overrides);
        if (fallsWhole && !cls.destructible && isDecoration) {
            // Too small, or of a kind that is not to be broken: falling is not breaking. Quest, scripted and blacklisted ones still stay.
            desc.isFalling = true;
            cls = ObjectClassifier::Classify(desc, settings, overrides);
        }
        if (cls.destructible && ObjectClassifier::IsScriptPlaced(desc)) {
            cls = { false, Geom::DestructibleKind::None, 0.0f, "CreatedDuringPlay" };
        }
        spdlog::info("DestructionController: 0x{:08X} on broken 0x{:08X} {}{} model='{}'.", ref->GetFormID(), supportID,
                     cls.destructible ? (fallsWhole ? "falls" : "breaks") : "stays although what it stood on broke: reason=",
                     cls.destructible ? "" : cls.reason, desc.modelPath);
        if (!cls.destructible) {
            return 's';
        }
        auto kind = cls.kind;
        if (fallsWhole && (kind == Geom::DestructibleKind::Tree || kind == Geom::DestructibleKind::Rock)) {
            kind = Geom::DestructibleKind::GenericProp;  // hit again on the floor, it must not leave a stump or a fixed core
        }
        const auto& p = ref->GetPosition();
        BeginFractureRef(ref, kind, Geom::Vec3{ p.x, p.y, p.z }, Geom::Vec3{ 0.0f, 0.0f, -1.0f }, 0.5f, false, false, false, false, false,
                         nullptr, true, fallsWhole);
        return fallsWhole ? 'f' : 'b';
    }

    // False if there was none: the break has been called off meanwhile
    bool DestructionController::ForgetPendingJob(RE::FormID refFormID)
    {
        std::scoped_lock lock(mutex_);
        return std::erase_if(asyncPendingJobs_, [&](const auto& kv) { return kv.second.refFormID == refFormID; }) > 0;
    }

    void DestructionController::StartQueuedFractures()
    {
        while (auto job = breakQueue_.TakeNext()) {
            if (job->fallWhole) {
                breakQueue_.StartedCheap();
            }
            StartFracture(std::move(*job));
        }
        const bool backlog = breakQueue_.Size() > 0;
        if (backlog && !loggedBacklog_) {
            spdlog::info("DestructionController: many objects broke at once, {} wait for the next frames.", breakQueue_.Size());
        }
        loggedBacklog_ = backlog;
    }

    void DestructionController::StartFracture(PendingRefDestruction job)
    {
        const bool queued = !job.flakeOnly && !job.branchOnly;
        // It may have waited a few frames: the object can be gone or unloaded by now, or have moved
        auto* ref = RE::TESForm::LookupByID<RE::TESObjectREFR>(job.refFormID);
        auto* obj3D = ref ? ref->Get3D() : nullptr;
        auto* base = ref ? ref->GetBaseObject() : nullptr;
        if (!obj3D || !base || ref->IsDisabled() || ref->IsMarkedForDeletion()) {
            if (queued) {
                ForgetPendingJob(job.refFormID);
            }
            return;
        }
        job.refWorldTransform = obj3D->world;
        // The pieces copy the object's shaders: take our inspector tint off first
        BreakHighlighter::GetSingleton().ClearRef(job.refFormID);

        Geom::RawMesh syncMesh;
        std::vector<RE::NiPointer<RE::BSLightingShaderProperty>> dummyShaders;
        std::vector<RE::NiPointer<RE::NiAlphaProperty>> dummyAlphas;

        const bool sync = Engine::MeshExtractor::GetSingleton().ExtractOrQueue(
            obj3D,
            base->GetFormID(),
            true,
            syncMesh,
            dummyShaders,
            dummyAlphas,
            [this, job, queued](std::uint64_t, bool ok, Geom::RawMesh asyncMesh) {
                if (ok) {
                    if (!queued || breakQueue_.TryBreak(job.fallWhole)) {
                        ExecuteFractureWithMesh(job, asyncMesh);
                    } else {
                        breakQueue_.PushFront(job);  // next frame; the mesh is in the cache now
                    }
                } else {
                    // Without this the failed job stayed queued and the object could never break again.
                    ForgetPendingJob(job.refFormID);
                    const auto* failedRef = RE::TESForm::LookupByID<RE::TESObjectREFR>(job.refFormID);
                    const auto* failedBase = failedRef ? failedRef->GetBaseObject() : nullptr;
                    const auto* failedModel = failedBase ? failedBase->As<RE::TESModel>() : nullptr;
                    spdlog::warn("DestructionController: mesh readback failed for ref=0x{:08X} model='{}'.", job.refFormID,
                                 failedModel && failedModel->GetModel() ? failedModel->GetModel() : "");
                    if (job.mustGo) {
                        RemoveUnbreakable(job.refFormID);
                    }
                }
            });

        if (sync) {
            if (!queued || breakQueue_.TryBreak(job.fallWhole)) {
                ExecuteFractureWithMesh(job, syncMesh);
            } else {
                breakQueue_.PushFront(std::move(job));
            }
        } else if (!queued) {
            std::scoped_lock lock(mutex_);
            asyncPendingJobs_[asyncJobSeq_++] = job;
        }
    }

    namespace
    {
        // Identifies a mesh's layout (FNV-1a over submesh sizes and rounded bounds)
        std::uint32_t MeshSignature(const Geom::RawMesh& m)
        {
            std::uint32_t h = 2166136261u;
            auto mix = [&](std::uint32_t v) {
                for (int i = 0; i < 4; ++i) {
                    h = (h ^ ((v >> (i * 8)) & 0xFFu)) * 16777619u;
                }
            };
            mix(static_cast<std::uint32_t>(m.submeshes.size()));
            for (const auto& sm : m.submeshes) {
                mix(static_cast<std::uint32_t>(sm.vertices.size()));
                mix(static_cast<std::uint32_t>(sm.indices.size()));
            }
            return h;
        }
    }

    namespace
    {
        // A cached plant split may come from another tree of the same model; its material tags then point
        // at that tree's (possibly released) materials. Re-point them at this plant's own, by shape name.
        Geom::RawMesh RetagFrom(Geom::RawMesh m, const Geom::RawMesh& own)
        {
            if (own.submeshes.empty()) {
                return m;
            }
            for (auto& sm : m.submeshes) {
                const Geom::SubMesh* src = &own.submeshes.front();
                for (const auto& o : own.submeshes) {
                    if (o.name == sm.name) {
                        src = &o;
                        break;
                    }
                }
                sm.shaderTag = src->shaderTag;
                sm.alphaPropTag = src->alphaPropTag;
            }
            return m;
        }
    }

    namespace
    {
        // The collision follows the shape of the piece. Leaves, trunks with a crown and what stands still keep a box.
        bool HasShapedCollision(Geom::DestructibleKind kind, const Geom::PlannedShard& piece)
        {
            return kind != Geom::DestructibleKind::Bush && !piece.visualOnly && !piece.sinkThrough &&
                   (piece.role == Geom::ShardRole::Debris || piece.role == Geom::ShardRole::Log || piece.role == Geom::ShardRole::Whole);
        }

        // Empty = a box
        std::vector<Geom::Vec3> CollisionHull(Geom::DestructibleKind kind, const Geom::PlannedShard& piece)
        {
            const float shell = Physics::HavokBridge::HullShell(), thin = Physics::HavokBridge::HullMinHalf();
            if (piece.role == Geom::ShardRole::Stump) {
                // Its box reached up to the highest splinter: the trunk stood on that, and blows between them met it
                return Geom::HullPoints(Geom::StumpCollisionMesh(piece), shell, thin);
            }
            return HasShapedCollision(kind, piece) ? Geom::HullPoints(piece.mesh, shell, thin) : std::vector<Geom::Vec3>{};
        }
    }

    void DestructionController::ExecuteFractureWithMesh(
        const PendingRefDestruction& job,
        const Geom::RawMesh&         mesh)
    {
        {
            std::scoped_lock lock(mutex_);
            bool             wanted = job.flakeOnly || job.branchOnly;
            for (auto it = asyncPendingJobs_.begin(); it != asyncPendingJobs_.end(); ++it) {
                if (it->second.refFormID == job.refFormID) {
                    asyncPendingJobs_.erase(it);
                    wanted = true;
                    break;
                }
            }
            if (!wanted) {
                return;  // restored while its mesh was being read
            }
        }

        auto* ref = RE::TESForm::LookupByID<RE::TESObjectREFR>(job.refFormID);
        if (!ref || ref->IsDisabled() || ref->IsMarkedForDeletion()) {
            return;
        }
        auto* cell = RE::TESForm::LookupByID<RE::TESObjectCELL>(job.cellFormID);
        if (!cell || !cell->IsAttached()) {
            cell = ref->GetParentCell();
        }
        auto* bhkWorld = cell ? cell->GetbhkWorld() : nullptr;
        auto* device = reinterpret_cast<ID3D11Device*>(RE::BSGraphics::Renderer::GetDevice());
        if (!cell || !bhkWorld || !device) {
            return;
        }

        const auto settings = Config::GetSingleton().GetSettings();
        const float refScale = std::max(job.refWorldTransform.scale, 0.1f);
        Geom::RawMesh scaledMesh = mesh;
        if (std::abs(refScale - 1.0f) > 1e-3f) {
            for (auto& sm : scaledMesh.submeshes) {
                for (auto& v : sm.vertices) {
                    v.pos *= refScale;
                }
            }
            scaledMesh.RecomputeBounds();
        }

        Geom::FastRng rng(job.seed);
        const int targetShards = static_cast<int>(rng.NextRange(
            static_cast<float>(settings.minShards),
            static_cast<float>(settings.maxShards) + 0.99f));

        Geom::FractureParams fparams{};
        fparams.kind = job.kind;
        fparams.hitPointLocal = job.hitPointLocal * refScale;
        fparams.hitDirLocal = job.hitDirLocal;
        // A small light: a table can hold many, they must not push its own pieces out of the limit
        fparams.shardCount = job.mustGo && GetLightRole(ref) == LightRole::Fixture ? std::min(targetShards, 4) : targetShards;
        fparams.maxShardsPerBreak = settings.maxShardsPerBreak;
        fparams.subBreakShards = settings.subBreakShards;
        fparams.cutJitter = settings.cutJitter;
        fparams.breakRoughness = settings.breakRoughness;
        fparams.maxShardTriangles = settings.maxShardTriangles;
        fparams.capUVScale = settings.capUVScale;
        fparams.massScale = settings.shardMassScale;
        fparams.impulseScale = job.impactForceScale;
        fparams.trunkToppleForce = settings.trunkToppleForce;
        fparams.leaveTreeStump = settings.leaveTreeStump;
        fparams.isFallenTrunk = false;
        fparams.rockChippingMode = settings.enableRockChipping;
        fparams.rockChipsPerHit = settings.rockChipsPerHit;
        fparams.rockChipSizeRatio = settings.rockChipSizeRatio;
        fparams.rockFullShatterSize = settings.rockFullShatterSize;
        fparams.rockFlakeSize = settings.rockFlakeSize;
        fparams.branchBreak = settings.branchBreak;
        fparams.treeBranchesSink = settings.treeBranchesSink;
        fparams.maxBranchPieces = settings.maxBranchPieces;
        fparams.treeBranchShare = settings.treeBranchShare;
        fparams.recursionDepth = 0;
        if (const auto* model = ref->GetBaseObject() ? ref->GetBaseObject()->As<RE::TESModel>() : nullptr; model && model->GetModel()) {
            fparams.deadWood = job.kind == Geom::DestructibleKind::Furniture && ObjectClassifier::IsDeadWood(model->GetModel());
        }
        fparams.seed = job.seed;
        if (job.rockFullShatter) {
            fparams.rockChippingMode = false;  // the flaked rock goes in one plain shatter, no static core left
        }

        if (job.branchOnly) {
            // The split is always made from the original plant, so the same bough has the same index every time
            // and the lost ones can be stored in the save and rebuilt.
            const bool isTree = job.kind == Geom::DestructibleKind::Tree;
            // The mesh reader does not always return the shapes in the same order: sort them so the split (and the
            // saved bough indices) come out the same after a reload.
            std::stable_sort(scaledMesh.submeshes.begin(), scaledMesh.submeshes.end(), [](const auto& l, const auto& r) {
                if (l.name != r.name) {
                    return l.name < r.name;
                }
                if (l.vertices.size() != r.vertices.size()) {
                    return l.vertices.size() < r.vertices.size();
                }
                return l.indices.size() < r.indices.size();
            });
            const std::uint32_t sig = MeshSignature(scaledMesh);
            std::shared_ptr<const Geom::BranchSplit> split;
            {
                std::scoped_lock lock(mutex_);
                if (auto it = branchSplits_.find(job.refFormID); it != branchSplits_.end() && it->second.meshSig == sig) {
                    split = it->second.split;
                }
            }
            const int           maxPieces = std::max(settings.maxBranchPieces, 4);
            // Same model, scale and settings = same split: trees of one kind share it
            const std::uint64_t modelKey = (static_cast<std::uint64_t>(sig) << 32) ^
                                           (static_cast<std::uint64_t>(std::lround(refScale * 1000.0f)) << 8) ^
                                           (static_cast<std::uint64_t>(maxPieces) << 1) ^ (isTree ? 1u : 0u);
            if (!split) {
                std::scoped_lock lock(mutex_);
                if (auto it = modelSplits_.find(modelKey); it != modelSplits_.end()) {
                    split = it->second;
                    branchSplits_[job.refFormID] = { split, sig };
                }
            }
            if (!split) {
                // The plant analysis takes up to a few hundred ms on big trees: run it on a worker thread, then
                // repeat the waiting jobs on the main thread with the result cached.
                {
                    std::scoped_lock lock(mutex_);
                    if (!branchSplitPending_.insert(job.refFormID).second) {
                        spdlog::info("DestructionController: ref=0x{:08X} is still being split; request dropped.", job.refFormID);
                        return;
                    }
                    auto& waiters = modelSplitWaiters_[modelKey];
                    const bool running = !waiters.empty();
                    waiters.emplace_back(job, mesh);
                    if (running) {
                        return;  // another plant of this model is being split: this one waits for it
                    }
                }
                const std::uint32_t gen = loadGeneration_.load();
                std::thread([this, modelKey, gen, sig, maxPieces, isTree, sorted = std::move(scaledMesh)]() mutable {
                    auto fresh = std::make_shared<Geom::BranchSplit>(Geom::BranchSplitter::Split(sorted, maxPieces, isTree));
                    for (auto& pc : fresh->pieces) {
                        pc.mesh.RecomputeBounds();
                    }
                    const std::size_t shapes = sorted.submeshes.size();
                    const std::size_t tris = sorted.TotalTriangles();
                    auto* tasks = SKSE::GetTaskInterface();
                    if (!tasks) {
                        return;
                    }
                    tasks->AddTask([this, modelKey, gen, sig, fresh, shapes, tris]() {
                        std::vector<std::pair<PendingRefDestruction, Geom::RawMesh>> waiters;
                        {
                            std::scoped_lock lock(mutex_);
                            modelSplits_[modelKey] = fresh;  // valid for any save
                            if (gen != loadGeneration_.load()) {
                                return;  // a save was loaded meanwhile: whoever waits now belongs to a newer split
                            }
                            if (auto it = modelSplitWaiters_.find(modelKey); it != modelSplitWaiters_.end()) {
                                waiters = std::move(it->second);
                                modelSplitWaiters_.erase(it);
                            }
                            for (const auto& w : waiters) {
                                branchSplitPending_.erase(w.first.refFormID);
                            }
                            for (const auto& w : waiters) {
                                branchSplits_[w.first.refFormID] = { fresh, sig };
                            }
                        }
                        spdlog::info("DestructionController: plant model split: {} boughs, {:.1f} ms (worker), sig={:08X}, shapes={}, tris={}, plants waiting={}.",
                                     fresh->pieces.size(), fresh->millis, sig, shapes, tris, waiters.size());
                        for (const auto& w : waiters) {
                            ExecuteFractureWithMesh(w.first, w.second);
                        }
                    });
                }).detach();
                return;
            }
            auto& store = PersistenceStore::GetSingleton();
            auto  reveal = [&]() {
                if (auto* o3 = ref->Get3D()) {
                    o3->SetAppCulled(false);
                }
            };
            if (split->pieces.empty()) {
                bool firstTime = false;
                {
                    std::scoped_lock lock(mutex_);
                    firstTime = noBoughRefs_.insert(job.refFormID).second;
                }
                if (firstTime) {
                    std::string shapes;
                    for (const auto& sm : scaledMesh.submeshes) {
                        bool wind = false;
                        for (const auto& v : sm.vertices) {
                            if (v.color[3] != 255) {
                                wind = true;
                                break;
                            }
                        }
                        shapes += fmt::format(" [{} v={} t={} card={} wind={} colors={}]", sm.name, sm.vertices.size(), sm.TriangleCount(),
                                              sm.alphaTest, wind, sm.hasVertexColors);
                    }
                    spdlog::info("DestructionController: no bough to break off ref=0x{:08X} (mesh not readable as a plant); shapes:{}",
                                 job.refFormID, shapes);
                }
                if (job.branchRebuild) {
                    store.RemoveBranchRecord(job.refFormID);
                    reveal();
                }
                return;
            }
            const std::size_t pieceCount = split->pieces.size();
            BranchRecord      rec{};
            bool              had = store.GetBranchRecord(job.refFormID, rec);
            if (had && (rec.meshSig != sig || rec.pieceCount != pieceCount)) {
                spdlog::info("DestructionController: saved boughs of ref=0x{:08X} no longer match its mesh (sig {:08X}/{:08X}, pieces {}/{}): plant restored whole.",
                             job.refFormID, rec.meshSig, sig, rec.pieceCount, pieceCount);
                store.RemoveBranchRecord(job.refFormID);
                rec = {};
                had = false;
            }
            if (job.branchRebuild && !had) {
                reveal();
                return;
            }
            std::vector<bool> gone(pieceCount, false);
            for (const auto idx : rec.broken) {
                if (idx < pieceCount) {
                    gone[idx] = true;
                }
            }
            std::size_t pick = pieceCount;
            if (!job.branchRebuild) {
                std::vector<std::size_t> left;
                for (std::size_t i = 0; i < pieceCount; ++i) {
                    if (!gone[i]) {
                        left.push_back(i);
                    }
                }
                if (left.empty()) {
                    spdlog::info("DestructionController: ref=0x{:08X} has no boughs left to break off.", job.refFormID);
                    return;
                }
                if (job.randomBranch) {
                    pick = left[std::min(left.size() - 1, static_cast<std::size_t>(rng.NextFloat01() * static_cast<float>(left.size())))];
                } else {
                    float best = std::numeric_limits<float>::max();
                    for (const std::size_t i : left) {
                        const auto& bb = split->pieces[i].mesh.bounds;
                        const Geom::Vec3 c{ std::clamp(fparams.hitPointLocal.x, bb.min.x, bb.max.x),
                                            std::clamp(fparams.hitPointLocal.y, bb.min.y, bb.max.y),
                                            std::clamp(fparams.hitPointLocal.z, bb.min.z, bb.max.z) };
                        const float d = (c - fparams.hitPointLocal).Length();
                        if (d < best) {
                            best = d;
                            pick = i;
                        }
                    }
                }
                gone[pick] = true;
            }

            std::size_t goneCount = 0;
            std::vector<std::vector<std::uint32_t>> removed(scaledMesh.submeshes.size());
            for (std::size_t i = 0; i < pieceCount; ++i) {
                if (!gone[i]) {
                    continue;
                }
                ++goneCount;
                for (const auto& [sub, tris] : split->pieces[i].sourceTris) {
                    if (sub < removed.size()) {
                        removed[sub].insert(removed[sub].end(), tris.begin(), tris.end());
                    }
                }
            }

            RE::NiNode* attach = ResolveAttachParent(cell, ref->Get3D());
            bool unusedStump = false;
            // Preferred: take the boughs out of the plant's own model (keeps wind, LOD fade and lighting)
            const bool trimmed = Engine::PlantTrimmer::GetSingleton().Apply(ref, scaledMesh, removed);
            if (trimmed) {
                Physics::ShardManager::GetSingleton().RemoveCoreShardsForRef(job.refFormID);
                {
                    std::scoped_lock lock(mutex_);
                    carvedRocks_.erase(job.refFormID);
                }
                reveal();  // an older stand-in may have hidden the whole plant
            } else {
                // Fallback: a static stand-in of the plant without its lost boughs; the original keeps its collision
                spdlog::info("DestructionController: ref=0x{:08X} cannot be trimmed in place, using a stand-in.", job.refFormID);
                Geom::RawMesh remaining = split->core;  // retagged below
                for (std::size_t i = 0; i < pieceCount; ++i) {
                    if (!gone[i]) {
                        const auto& subs = split->pieces[i].mesh.submeshes;
                        remaining.submeshes.insert(remaining.submeshes.end(), subs.begin(), subs.end());
                    }
                }
                remaining.RecomputeBounds();
                if (remaining.IsEmpty()) {
                    spdlog::info("DestructionController: bough break skipped for ref=0x{:08X}: nothing would be left.", job.refFormID);
                    return;
                }
                Geom::FastRng crng(job.seed ^ 0xB0A6ull);
                std::vector<Geom::PlannedShard> core;
                core.push_back(Geom::FracturePlanner::FinalizeShard(RetagFrom(remaining, scaledMesh), Geom::ShardRole::CoreChunk, fparams, {}, crng));
                core.back().visualOnly = true;
                Physics::ShardManager::GetSingleton().RemoveCoreShardsForRef(job.refFormID);
                const std::size_t standIn = SpawnPlannedShards(device, bhkWorld, cell, attach, job.refWorldTransform, core, job.refFormID,
                                                               job.kind, settings, false, false, 0, 0, unusedStump);
                if (standIn == 0) {
                    spdlog::info("DestructionController: bough break skipped for ref=0x{:08X}: stand-in could not be built.", job.refFormID);
                    reveal();
                    return;
                }
                if (auto* obj3D = ref->Get3D()) {
                    obj3D->SetAppCulled(true);
                }
                std::scoped_lock lock(mutex_);
                auto& cr = carvedRocks_[job.refFormID];
                cr.mesh = std::move(remaining);
                cr.carves = static_cast<int>(goneCount);
            }
            if (job.branchRebuild) {
                spdlog::info("DestructionController: rebuilt ref=0x{:08X} without its {} lost boughs ({}).", job.refFormID, goneCount,
                             trimmed ? "trimmed in place" : "stand-in");
                return;
            }

            const auto& piece = split->pieces[pick];
            std::vector<Geom::PlannedShard> bough;
            bough.push_back(Geom::FracturePlanner::FinalizeShard(RetagFrom(piece.mesh, scaledMesh), Geom::ShardRole::Debris, fparams, piece.pivot, rng));
            const std::size_t n = SpawnPlannedShards(device, bhkWorld, cell, attach, job.refWorldTransform, bough, job.refFormID, job.kind,
                                                     settings, false, false, 0, 0, unusedStump);
            {  // always recorded, so it can be restored; with bPersistDestroyedAcrossSaves off a game load restores it
                rec.refFormID = job.refFormID;
                rec.kind = job.kind;
                rec.meshSig = sig;
                rec.pieceCount = static_cast<std::uint16_t>(pieceCount);
                rec.broken.push_back(static_cast<std::uint16_t>(pick));
                store.SetBranchRecord(rec);
            }
            spdlog::info("DestructionController: bough off ref=0x{:08X} piece {}/{} tris={} spawned={} lost={} ({}).",
                         job.refFormID, pick + 1, pieceCount, piece.mesh.TotalTriangles(), n, goneCount,
                         trimmed ? "trimmed in place" : "stand-in");
            if (settings.playEffectsAndSounds) {
                PlayBreakSoundAndEffects(ref, job.kind, TransformPoint(job.refWorldTransform, piece.pivot));
            }
            NotifyBroken(job.refFormID, job.kind, true);
            return;
        }

        // A plant that lost boughs shatters without them
        {
            BranchRecord brec{};
            std::shared_ptr<const Geom::BranchSplit> bsplit;
            if (PersistenceStore::GetSingleton().GetBranchRecord(job.refFormID, brec)) {
                std::scoped_lock lock(mutex_);
                if (auto it = branchSplits_.find(job.refFormID); it != branchSplits_.end()) {
                    bsplit = it->second.split;
                }
            }
            if (bsplit && bsplit->pieces.size() == brec.pieceCount && !brec.broken.empty()) {
                std::vector<bool> gone(bsplit->pieces.size(), false);
                for (const auto idx : brec.broken) {
                    if (idx < gone.size()) {
                        gone[idx] = true;
                    }
                }
                Geom::RawMesh rest = bsplit->core;
                for (std::size_t i = 0; i < gone.size(); ++i) {
                    if (!gone[i]) {
                        const auto& subs = bsplit->pieces[i].mesh.submeshes;
                        rest.submeshes.insert(rest.submeshes.end(), subs.begin(), subs.end());
                    }
                }
                rest.RecomputeBounds();
                if (!rest.IsEmpty()) {
                    scaledMesh = RetagFrom(std::move(rest), scaledMesh);
                }
            }
        }

        // A rock that was already chipped continues from its carved shape (if its stand-in still exists:
        // leaving the cell drops it and the rock comes back whole).
        bool haveCarved = false;
        Geom::RawMesh carvedMesh;
        int carves = 0;
        {
            std::scoped_lock lock(mutex_);
            if (auto it = carvedRocks_.find(job.refFormID); it != carvedRocks_.end()) {
                if (Physics::ShardManager::GetSingleton().HasCoreShardForRef(job.refFormID)) {
                    carvedMesh = it->second.mesh;
                    carves = it->second.carves;
                    haveCarved = true;
                } else {
                    carvedRocks_.erase(it);
                }
            }
        }
        if (haveCarved) {
            scaledMesh = std::move(carvedMesh);
        }

        if (job.flakeOnly) {
            const int kMaxCarves = job.dentOnly ? std::clamp(settings.propDentMax, 1, 64) : 24;  // the carved mesh grows with every cut
            Geom::RawMesh remaining;
            const bool dent = job.dentOnly || settings.rockDents;
            std::vector<Geom::PlannedShard> flakes;
            float      propR = 0.0f;
            float      carveR = 0.0f;  // radius actually carved (saved with the dent)
            if (job.dentOnly) {
                // Props: a dent sized from the settings (or the caller), kept inside thin boards
                scaledMesh.RecomputeBounds();
                const Geom::Vec3 ext0 = scaledMesh.bounds.max - scaledMesh.bounds.min;
                const float      diag0 = ext0.Length();
                propR = job.dentRadius > 0.0f ? job.dentRadius : settings.propDentSize;
                propR = std::clamp(propR, 1.5f, std::max(1.5f, diag0 * 0.25f));
                if (job.dentChips && !job.dentReplay && carves < kMaxCarves) {
                    auto fp2 = fparams;
                    fp2.rockFlakeSize = propR * 0.8f;
                    fp2.rockChipsPerHit = 2;
                    flakes = Geom::FracturePlanner::PlanRockFlakes(scaledMesh, fp2, nullptr);
                }
                if (carves >= kMaxCarves) {
                    return;  // enough dents on this one
                }
            } else {
                flakes = Geom::FracturePlanner::PlanRockFlakes(scaledMesh, fparams, (!dent && carves < kMaxCarves) ? &remaining : nullptr);
                if (flakes.empty()) {
                    return;
                }
            }
            if (dent && carves < kMaxCarves) {
                // Round crater where the flakes came from (sphere subtracted from the rock's surface)
                remaining = scaledMesh;
                remaining.RecomputeBounds();
                const float diag = (remaining.bounds.max - remaining.bounds.min).Length();
                float r = job.dentOnly ? propR : std::clamp(settings.rockFlakeSize, 4.0f, std::max(4.0f, diag * 0.2f)) * 1.25f;
                Geom::Vec3 c{}, surf{}, n{};
                // Too little rock left for a bowl: only flakes come off
                const Geom::Vec3 ext = remaining.bounds.max - remaining.bounds.min;
                const float thinnest = std::min({ ext.x, ext.y, ext.z });
                if (job.dentOnly) {
                    r = std::min(r, std::max(1.0f, thinnest * 0.9f));  // a board: a shallow dent, not through it
                }
                carveR = r;
                if ((job.dentOnly ? thinnest > 1.0f : thinnest > r * 1.6f) &&
                    Geom::PickDentSphere(remaining, fparams.hitPointLocal, fparams.hitDirLocal, r, c, surf, n)) {
                    const auto dr = Geom::CarveSphere(remaining, c, r, 0.3f, 5, 60000, 0.85f, &n);
                    if (dr.movedVertices == 0) {
                        remaining = {};
                    }
                } else {
                    remaining = {};
                }
            }
            RE::NiNode* attach = ResolveAttachParent(cell, ref->Get3D());
            bool unusedStump = false;
            const std::size_t standInTris = remaining.TotalTriangles();
            std::size_t standInSpawned = 0;
            if (!remaining.IsEmpty()) {
                // Swap the visible rock for its carved copy; the original keeps providing collision.
                Geom::FastRng crng(job.seed ^ 0xC0DEull);
                std::vector<Geom::PlannedShard> core;
                core.push_back(Geom::FracturePlanner::FinalizeShard(Geom::RawMesh(remaining), Geom::ShardRole::CoreChunk, fparams, {}, crng));
                core.back().visualOnly = true;
                Physics::ShardManager::GetSingleton().RemoveCoreShardsForRef(job.refFormID);
                standInSpawned = SpawnPlannedShards(device, bhkWorld, cell, attach, job.refWorldTransform, core, job.refFormID, job.kind,
                                                    settings, false, false, 0, 0, unusedStump);
                if (standInSpawned > 0) {
                    if (auto* obj3D = ref->Get3D()) {
                        obj3D->SetAppCulled(true);
                    }
                    std::scoped_lock lock(mutex_);
                    auto& cr = carvedRocks_[job.refFormID];
                    cr.mesh = std::move(remaining);
                    cr.carves = carves + 1;
                    if (!job.dentReplay) {
                        dentMarks_[job.refFormID].push_back({ job.hitPointLocal, job.hitDirLocal, carveR });
                    }
                }
            }
            const std::size_t n = flakes.empty() ? 0 : SpawnPlannedShards(
                device, bhkWorld, cell, attach, job.refWorldTransform,
                flakes, job.refFormID, job.kind, settings, false, false, 0, 0, unusedStump);
            spdlog::info("DestructionController: {} ref=0x{:08X} spawned={} carves={} srcTris={} carvedTris={} standIn={}.",
                         job.dentOnly ? (job.dentReplay ? "dent again" : "dent") : "rock flakes",
                         job.refFormID, n, carves + 1, scaledMesh.TotalTriangles(), standInTris, standInSpawned);
            return;
        }

        FinishedPlan plan{};
        plan.job = job;
        plan.cutZ = fparams.hitPointLocal.z;
        plan.triangles = scaledMesh.TotalTriangles();
        plan.generation = planGeneration_.load();
        {
            // Still on its way: no second break, no dents. FinishFracture takes it out, and does nothing if it is gone.
            std::scoped_lock lock(mutex_);
            auto&            pending = asyncPendingJobs_[asyncJobSeq_++];
            pending = job;
            pending.cutting = true;
        }
        if (job.fallWhole) {
            if (!scaledMesh.IsEmpty()) {
                plan.planned.push_back(Geom::FracturePlanner::PlanWhole(scaledMesh, fparams));
            }
            FinishFracture(std::move(plan));
            return;
        }
        PlanWorker::GetSingleton().Push([this, plan = std::move(plan), source = std::move(scaledMesh), fparams]() mutable {
            const auto start = std::chrono::steady_clock::now();
            try {
                plan.planned = Geom::FracturePlanner::PlanFracture(source, fparams);
                for (auto& piece : plan.planned) {
                    piece.hull = CollisionHull(plan.job.kind, piece);
                }
            } catch (const std::exception& e) {
                spdlog::error("DestructionController: cutting ref=0x{:08X} failed: {}.", plan.job.refFormID, e.what());
                plan.planned.clear();
            } catch (...) {
                spdlog::error("DestructionController: cutting ref=0x{:08X} failed.", plan.job.refFormID);
                plan.planned.clear();
            }
            plan.planMs = std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - start).count();
            std::scoped_lock lock(mutex_);
            finishedPlans_.push_back(std::move(plan));
        });
    }

    void DestructionController::TickFinishedPlans()
    {
        // At least one per frame, more while they are cheap
        const auto start = std::chrono::steady_clock::now();
        do {
            FinishedPlan plan{};
            {
                std::scoped_lock lock(mutex_);
                if (finishedPlans_.empty()) {
                    return;
                }
                plan = std::move(finishedPlans_.front());
                finishedPlans_.pop_front();
            }
            if (plan.generation == planGeneration_.load()) {
                FinishFracture(std::move(plan));
            }
        } while (std::chrono::steady_clock::now() - start < std::chrono::milliseconds(4));
    }

    void DestructionController::FinishFracture(FinishedPlan plan)
    {
        const auto start = std::chrono::steady_clock::now();
        auto&      job = plan.job;
        auto&      planned = plan.planned;
        if (!ForgetPendingJob(job.refFormID)) {
            return;  // restored while it was being cut
        }

        // Some frames have passed: it can be gone or unloaded, or have moved
        auto* ref = RE::TESForm::LookupByID<RE::TESObjectREFR>(job.refFormID);
        if (!ref || ref->IsDisabled() || ref->IsMarkedForDeletion() || !ref->Get3D()) {
            return;
        }
        auto* cell = ref->GetParentCell();
        auto* bhkWorld = cell && cell->IsAttached() ? cell->GetbhkWorld() : nullptr;
        auto* device = reinterpret_cast<ID3D11Device*>(RE::BSGraphics::Renderer::GetDevice());
        if (!bhkWorld || !device) {
            return;
        }
        job.refWorldTransform = ref->Get3D()->world;
        const auto settings = Config::GetSingleton().GetSettings();

        if (planned.empty()) {
            spdlog::warn("DestructionController: no pieces could be cut from ref=0x{:08X} (kind={}, tris={}).",
                         job.refFormID, static_cast<int>(job.kind), plan.triangles);
            if (job.mustGo) {
                RemoveUnbreakable(job.refFormID);
            }
            return;
        }
        // A chipped or dented one: its stand-in goes, the pieces were cut from the carved shape
        Physics::ShardManager::GetSingleton().RemoveCoreShardsForRef(job.refFormID);
        {
            std::scoped_lock lock(mutex_);
            carvedRocks_.erase(job.refFormID);
            dentMarks_.erase(job.refFormID);  // broken: its dents go with it
            dentReplay_.erase(job.refFormID);
        }

        const Geom::Vec3 worldCenter = TransformPoint(job.refWorldTransform, {});

        // By its record: an urn is a container too, but counts as pottery
        if (settings.spillContainerContents && !job.fallWhole &&
            (job.kind == Geom::DestructibleKind::Container || (ref->GetBaseObject() && ref->GetBaseObject()->Is(RE::FormType::Container)))) {
            SpillContainerLoot(ref, worldCenter);
        }
        if (!job.fallWhole) {
            SpawnCategoryLoot(ref, job.kind, Geom::ShardRole::Trunk, worldCenter);
        }
        if (settings.playEffectsAndSounds && !job.fallWhole) {
            PlayBreakSoundAndEffects(ref, job.kind, worldCenter);
        }

        // What stands on this object (collected before it goes, acted on after)
        std::vector<RE::TESObjectREFR*> looseOnTop, staticsOnTop;
        const auto* baseModel = ref->GetBaseObject() ? ref->GetBaseObject()->As<RE::TESModel>() : nullptr;
        const char* modelPath = baseModel ? baseModel->GetModel() : nullptr;
        if ((settings.dropSupportedItems || settings.breakSupportedStatics || settings.supportedObjectsFall) &&
            ObjectClassifier::CanSupportObjects(job.kind, modelPath ? modelPath : "")) {
            CollectSupported(ref, looseOnTop, staticsOnTop);
        }
        std::vector<RE::TESObjectREFR*> hangingSigns;
        if (settings.breakSupportedStatics && !job.fallWhole) {
            hangingSigns = CollectHangingSigns(ref);
            std::erase_if(staticsOnTop, [&](auto* st) { return std::find(hangingSigns.begin(), hangingSigns.end(), st) != hangingSigns.end(); });
        }

        std::vector<RE::TESObjectREFR*> heldLights, flames;
        if (settings.lightsBreakWithSupport) {
            if (ObjectClassifier::CanSupportObjects(job.kind, modelPath ? modelPath : "")) {
                heldLights = CollectHeldLights(ref);
                flames = CollectFlames(ref);
            }
            const auto handled = [&](auto* r) {
                return std::find(heldLights.begin(), heldLights.end(), r) != heldLights.end() ||
                       std::find(flames.begin(), flames.end(), r) != flames.end();
            };
            std::erase_if(staticsOnTop, handled);
            std::erase_if(hangingSigns, handled);
        }

        std::unordered_set<RE::FormID> decorations;  // asked now: the bounds need the 3D
        for (auto* st : staticsOnTop) {
            if (IsDecorationOn(st, ref)) {
                decorations.insert(st->GetFormID());
            }
        }
        std::unordered_set<RE::FormID> fallWhole;
        if (settings.supportedObjectsFall) {
            for (auto* list : { &staticsOnTop, &heldLights }) {
                for (auto* r : *list) {
                    if (FallsWhole(r)) {
                        fallWhole.insert(r->GetFormID());
                    }
                }
            }
        }

        // Critical physics sequence: remove intact object's collision & hide BEFORE spawning shard rigid bodies!
        RE::NiNode* parentNode = ResolveAttachParent(cell, ref->Get3D());
        Physics::HavokBridge::RemoveRefCollisionFromWorld(ref);
        if (auto* obj3D = ref->Get3D()) {
            obj3D->SetAppCulled(true);
        }
        ref->Disable();

        if (settings.dropSupportedItems) {
            for (auto* it : looseOnTop) {
                // also items placed with "don't settle" (fixed motion) would hang in the air
                it->SetMotionType(RE::hkpMotion::MotionType::kDynamic, true);
            }
        }
        int fell = 0, broke = 0, stayed = 0;
        const auto count = [&](char what) { ++(what == 'f' ? fell : what == 'b' ? broke : stayed); };
        for (auto* st : staticsOnTop) {
            const bool falls = fallWhole.contains(st->GetFormID());
            if (falls || settings.breakSupportedStatics) {
                count(LoseSupport(st, job.refFormID, false, decorations.contains(st->GetFormID()), falls));
            }
        }
        for (auto* sign : hangingSigns) {
            const auto cls = ClassifyReference(sign);
            const bool held = FindSignPost(sign, ref) != nullptr;  // by a second post
            spdlog::info("DestructionController: post 0x{:08X} broke, sign 0x{:08X} {}.", job.refFormID, sign->GetFormID(),
                         held ? "still hangs on another post" : cls.destructible ? "breaks with it" : cls.reason);
            if (!held && cls.destructible) {
                const auto& sp = sign->GetPosition();
                BeginFractureRef(sign, cls.kind, Geom::Vec3{ sp.x, sp.y, sp.z }, Geom::Vec3{ 0.0f, 0.0f, -1.0f }, 0.5f, false, false, false, false, false,
                                 nullptr, true);
            }
        }
        for (auto* light : heldLights) {
            const auto* ligh = light->GetBaseObject()->As<RE::TESObjectLIGH>();
            bool        hasBody = false;
            RE::BSVisit::TraverseScenegraphCollision(light->Get3D(), [&](RE::bhkNiCollisionObject*) {
                hasBody = true;
                return RE::BSVisit::BSVisitControl::kStop;
            });
            if (ligh && ligh->CanBeCarried() && hasBody) {
                light->SetMotionType(RE::hkpMotion::MotionType::kDynamic, true);  // a torch to pick up: it drops
                continue;
            }
            count(LoseSupport(light, job.refFormID, true, true, fallWhole.contains(light->GetFormID())));
        }
        for (auto* flame : flames) {
            RemoveQuietly(flame);
        }
        if (!heldLights.empty() || !flames.empty()) {
            spdlog::info("DestructionController: ref=0x{:08X} held {} lights, {} flames.", job.refFormID, heldLights.size(), flames.size());
        }
        if (!looseOnTop.empty() || !staticsOnTop.empty()) {
            spdlog::info("DestructionController: ref=0x{:08X} supported {} loose items, {} statics.", job.refFormID, looseOnTop.size(), staticsOnTop.size());
        }
        if (fell + broke + stayed > 0) {
            spdlog::info("DestructionController: of what ref=0x{:08X} held, {} fall whole, {} break, {} stay.", job.refFormID, fell, broke, stayed);
        }

        const auto gathered = std::chrono::steady_clock::now();
        bool hasStump = false;
        const std::size_t spawnedCount = SpawnPlannedShards(
            device,
            bhkWorld,
            cell,
            parentNode,
            job.refWorldTransform,
            planned,
            job.refFormID,
            job.kind,
            settings,
            false,
            false,
            0,
            0,
            hasStump);
        const float stumpCutZ = hasStump ? plan.cutZ : 0.0f;

        spdlog::info(
            "DestructionController: {} ref=0x{:08X} (kind={}, planned={}, spawned={}, stump={}); {} triangles, cut in {:.1f} ms (worker), in the frame {:.1f} + {:.1f} ms.",
            job.fallWhole ? "dropped" : "fractured",
            job.refFormID,
            static_cast<int>(job.kind),
            planned.size(),
            spawnedCount,
            hasStump,
            plan.triangles,
            plan.planMs,
            std::chrono::duration<float, std::milli>(gathered - start).count(),
            std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - gathered).count());

        {  // always recorded (see above): Disable() alone would keep it hidden for good
            float currentDay = 0.0f;
            if (const auto* cal = RE::Calendar::GetSingleton()) {
                currentDay = cal->GetDaysPassed();
            }
            BrokenObjectRecord rec{};
            rec.refFormID = job.refFormID;
            rec.kind = job.kind;
            rec.brokenGameDay = currentDay;
            rec.hasStump = hasStump;
            rec.stumpCutZ = stumpCutZ;
            rec.seed = job.seed;
            PersistenceStore::GetSingleton().MarkDestroyed(rec);
        }
        ForgetBranches(job.refFormID);
        NotifyBroken(job.refFormID, job.kind, false);
    }

    void DestructionController::ExecuteAsyncShardSplit(
        std::uint64_t          shardId,
        const Geom::RawMesh&   sourceMesh,
        Geom::DestructibleKind kind,
        Geom::ShardRole        role,
        int                    recursionDepth,
        int                    chipCount,
        RE::FormID             sourceRefFormID,
        const RE::NiTransform& worldTransform,
        const Geom::Vec3&      hitPointWorld,
        const Geom::Vec3&      hitDirWorld,
        float                  impactScale,
        RE::NiNode*            sourceParent)
    {
        auto* player = RE::PlayerCharacter::GetSingleton();
        auto* cell = player ? player->GetParentCell() : nullptr;
        auto* bhkWorld = cell ? cell->GetbhkWorld() : nullptr;
        auto* device = reinterpret_cast<ID3D11Device*>(RE::BSGraphics::Renderer::GetDevice());
        if (!cell || !bhkWorld || !device) {
            return;
        }

        const auto settings = Config::GetSingleton().GetSettings();
        const RE::NiTransform invTf = worldTransform.Invert();
        const RE::NiMatrix3 invRot = worldTransform.rotate.Transpose();
        const bool wasCoreChunk = (role == Geom::ShardRole::CoreChunk);
        const bool wasWhole = (role == Geom::ShardRole::Whole);  // breaks like the object it is, not like a piece

        Geom::FractureParams fparams{};
        fparams.kind = kind;
        fparams.hitPointLocal = ToGeom(invTf * ToNi(hitPointWorld));
        fparams.hitDirLocal = ToGeom(invRot * ToNi(hitDirWorld)).Normalized({ 1.0f, 0.0f, 0.0f });
        fparams.shardCount = wasCoreChunk ? std::max(settings.minShards, 3) : wasWhole ? std::clamp(settings.minShards, 3, 8) : settings.subBreakShards;
        fparams.maxShardsPerBreak = settings.maxShardsPerBreak;
        fparams.subBreakShards = settings.subBreakShards;
        fparams.cutJitter = settings.cutJitter;
        fparams.breakRoughness = settings.breakRoughness;
        fparams.maxShardTriangles = settings.maxShardTriangles;
        fparams.capUVScale = settings.capUVScale;
        fparams.massScale = settings.shardMassScale;
        fparams.impulseScale = impactScale;
        fparams.isFallenTrunk = (role == Geom::ShardRole::Trunk || role == Geom::ShardRole::Log);
        fparams.rockChippingMode = settings.enableRockChipping;
        fparams.rockChipsPerHit = settings.rockChipsPerHit;
        fparams.rockChipSizeRatio = settings.rockChipSizeRatio;
        fparams.rockFullShatterSize = settings.rockFullShatterSize;
        fparams.branchBreak = settings.branchBreak;
        fparams.maxBranchPieces = settings.maxBranchPieces;
        fparams.treeBranchShare = settings.treeBranchShare;
        fparams.recursionDepth = wasCoreChunk || wasWhole ? 0 : (recursionDepth + 1);
        fparams.seed = shardId ^ static_cast<std::uint64_t>(recursionDepth + chipCount + 17);

        auto planned = Geom::FracturePlanner::PlanFracture(sourceMesh, fparams);
        if (planned.empty()) {
            return;
        }

        if (role == Geom::ShardRole::Trunk || role == Geom::ShardRole::Log) {
            SpawnCategoryLoot(player, Geom::DestructibleKind::Tree, Geom::ShardRole::Log, hitPointWorld);
        } else if (wasCoreChunk && ((chipCount & 1) == 0)) {
            SpawnCategoryLoot(player, Geom::DestructibleKind::Rock, Geom::ShardRole::CoreChunk, hitPointWorld);
        }
        if (settings.playEffectsAndSounds) {
            PlayBreakSoundAndEffects(player, kind, hitPointWorld);
        }

        RE::NiNode* parentNode = sourceParent ? sourceParent : ResolveAttachParent(cell, player->Get3D());
        bool unusedHasStump = false;
        SpawnPlannedShards(
            device,
            bhkWorld,
            cell,
            parentNode,
            worldTransform,
            planned,
            sourceRefFormID,
            kind,
            settings,
            true,
            wasCoreChunk,
            recursionDepth,
            chipCount,
            unusedHasStump);
    }

    std::size_t DestructionController::SpawnPlannedShards(
        ID3D11Device*                    device,
        RE::bhkWorld*                    bhkWorld,
        RE::TESObjectCELL*               cell,
        RE::NiNode*                      parentNode,
        const RE::NiTransform&           worldTransform,
        std::vector<Geom::PlannedShard>& planned,
        RE::FormID                       sourceRefFormID,
        Geom::DestructibleKind           kind,
        const Settings&                  settings,
        bool                             isSubSplit,
        bool                             wasCoreChunk,
        int                              recursionDepth,
        int                              chipCount,
        bool&                            outHasStump)
    {
        outHasStump = false;
        std::size_t spawnedCount = 0;
        bool telemetryAssigned = false;
        // Pieces of one break share a Havok system group so they ignore each other for a moment and can
        // settle into a pile instead of being pushed apart by their overlapping boxes.
        const bool          sharedGroup = settings.shardSelfCollideDelay >= 0.0f;
        const std::uint16_t breakSystemGroup = Physics::HavokBridge::NewSystemGroup();

        Physics::HavokBridge::EnsurePieceLayers(bhkWorld);
        const auto PieceRotation = [&](const Geom::PlannedShard& pshard) {
            RE::NiMatrix3 pieceRot{};
            for (int i = 0; i < 3; ++i) {
                for (int j = 0; j < 3; ++j) {
                    pieceRot.entry[i][j] = pshard.localRotation.m[i][j];
                }
            }
            return worldTransform.rotate * pieceRot;
        };
        float lowestZ = std::numeric_limits<float>::max();
        for (const auto& pshard : planned) {
            const auto  rot = PieceRotation(pshard);
            const float z = (worldTransform.translate + worldTransform.rotate * ToNi(pshard.localOffset)).z;
            lowestZ = std::min(lowestZ, z - Geom::BoxReachDown({ rot.entry[2][0], rot.entry[2][1], rot.entry[2][2] }, pshard.boxHalfExtents));
        }
        const float floorSearchTop = Geom::FloorSearchTop(lowestZ);
        // A chipped rock stays, with its collision: its flakes lie on it, not in a floor
        const auto* sourceRef = RE::TESForm::LookupByID<RE::TESObjectREFR>(sourceRefFormID);
        const bool  sourceGone = !sourceRef || sourceRef->IsDisabled();
        int   liftedCount = 0;
        float maxLift = 0.0f;
        Physics::SolidHit maxLiftFloor{};

        for (auto& pshard : planned) {
            auto visual = Engine::RuntimeMeshBuilder::BuildShardNode(
                device,
                pshard.mesh,
                true,
                // The carved rock stands in for the whole original: never drop part of it
                // and an object that falls whole must not lose parts either
                pshard.visualOnly || pshard.role == Geom::ShardRole::Whole ? (1 << 22) : settings.maxShardTriangles);
            if (!visual.node) {
                continue;
            }

            Geom::Vec3 shardWorldPos = ToGeom(
                worldTransform.translate + worldTransform.rotate * ToNi(pshard.localOffset));
            const Geom::Vec3 worldLinVel = RotateDir(worldTransform.rotate, pshard.linearVelocityLocal) * pshard.linearVelocityLocal.Length();
            const Geom::Vec3 worldAngVel = RotateDir(worldTransform.rotate, pshard.angularVelocityLocal) * pshard.angularVelocityLocal.Length();

            const bool isStaticPiece = (pshard.role == Geom::ShardRole::Stump || pshard.role == Geom::ShardRole::CoreChunk);
            if (pshard.role == Geom::ShardRole::Stump) {
                outHasStump = true;
            }

            Physics::BodySpawnDesc bdesc{};
            bdesc.worldPosSkyrim = shardWorldPos;
            bdesc.worldRotSkyrim = PieceRotation(pshard);
            bdesc.halfExtentsSkyrim = pshard.boxHalfExtents;
            if (!pshard.hull.empty()) {
                bdesc.hull = std::move(pshard.hull);
            } else {
                bdesc.hull = CollisionHull(kind, pshard);
            }
            bdesc.linearVelocitySkyrim = isStaticPiece ? Geom::Vec3{} : worldLinVel;
            bdesc.angularVelocityRad = isStaticPiece ? Geom::Vec3{} : worldAngVel;
            bdesc.massKg = pshard.massKg;
            bdesc.friction = settings.shardFriction;
            bdesc.restitution = settings.shardRestitution;
            bdesc.isStatic = isStaticPiece;
            // Small pieces go on the debris layer: they hit the ground and each other's world, but the
            // player walks through them. Trunks and logs stay solid clutter.
            const bool solidPiece = (pshard.role == Geom::ShardRole::Trunk || pshard.role == Geom::ShardRole::Log);
            // Own layers (see HavokBridge::EnsurePieceLayers): weapon swings and Precision never touch our
            // wrapper-less bodies, which crashed both.
            bdesc.collisionLayer = (pshard.visualOnly || pshard.sinkThrough)
                                       ? static_cast<std::uint32_t>(RE::COL_LAYER::kNonCollidable)
                                   : (isStaticPiece || solidPiece || !settings.debrisPassThroughPlayer)
                                       ? Physics::HavokBridge::kLayerSolidPieces
                                       : Physics::HavokBridge::kLayerPieces;
            bdesc.systemGroup = isStaticPiece || !sharedGroup ? Physics::HavokBridge::NewSystemGroup() : breakSystemGroup;
            const bool landsOnFloors = !isStaticPiece && !pshard.visualOnly && !pshard.sinkThrough;
            bdesc.continuous = sourceGone;
            bdesc.fullSize = pshard.role == Geom::ShardRole::Whole;
            if (landsOnFloors && sourceGone) {
                Physics::SolidHit floorHit{};
                if (const float lift = Physics::HavokBridge::LiftOutOfFloor(bhkWorld, bdesc, floorSearchTop, sourceRefFormID, floorHit); lift > 0.0f) {
                    ++liftedCount;
                    if (lift > maxLift) {
                        maxLift = lift;
                        maxLiftFloor = floorHit;
                    }
                    shardWorldPos = bdesc.worldPosSkyrim;
                }
            }

            RE::hkpRigidBody* rb = nullptr;
            if (pshard.visualOnly) {
                // Carved-rock stand-in: just a picture. The original rock keeps its own collision; a box body
                // here stuck out of the rock, held flakes in the air and blocked the player.
                if (!parentNode) {
                    continue;
                }
                parentNode->AttachChild(visual.node.get(), true);
                auto* vn = visual.node.get();
                const RE::NiTransform& pw = parentNode->world;
                const RE::NiPoint3 wp{ shardWorldPos.x, shardWorldPos.y, shardWorldPos.z };
                const RE::NiMatrix3 invRot = pw.rotate.Transpose();
                vn->local.rotate = invRot * bdesc.worldRotSkyrim;
                vn->local.translate = invRot * (wp - pw.translate) / std::max(pw.scale, 1e-4f);
                vn->local.scale = 1.0f / std::max(pw.scale, 1e-4f);
                RE::NiUpdateData ud{};
                vn->Update(ud);
            } else {
                rb = Physics::HavokBridge::CreateRigidBody(bdesc);
                if (!rb) {
                    continue;
                }
                Physics::HavokBridge::AddRigidBodyToWorld(bhkWorld, rb);

                if (parentNode) {
                    parentNode->AttachChild(visual.node.get(), true);
                    Physics::HavokBridge::SyncRigidBodyToNode(bhkWorld, rb, visual.node.get());
                }
            }

            Physics::ActiveShard active{};
            active.sourceRefFormID = sourceRefFormID;
            active.cellFormID = cell->GetFormID();
            active.kind = kind;
            active.role = pshard.role;
            if (!isSubSplit) {
                active.recursionDepth = (pshard.role == Geom::ShardRole::Trunk || pshard.role == Geom::ShardRole::CoreChunk || pshard.role == Geom::ShardRole::Whole) ? 0 : 1;
                active.chipCount = 0;
            } else if (wasCoreChunk && pshard.role == Geom::ShardRole::CoreChunk) {
                active.recursionDepth = 0;
                active.chipCount = chipCount + 1;
            } else {
                active.recursionDepth = wasCoreChunk ? 1 : (recursionDepth + 1);
                active.chipCount = 0;
            }
            active.persistentStump = isStaticPiece;
            active.visualOnly = pshard.visualOnly;
            if (pshard.visualOnly) {
                // Follows its object: movable things get pushed around
                const RE::NiMatrix3 inv = worldTransform.rotate.Transpose();
                active.refOffset = inv * (RE::NiPoint3{ shardWorldPos.x, shardWorldPos.y, shardWorldPos.z } - worldTransform.translate);
                active.refRotation = inv * bdesc.worldRotSkyrim;
                active.lastRefWorld = worldTransform;
            }
            active.logMotionTelemetry = (!isStaticPiece && !telemetryAssigned);
            if (active.logMotionTelemetry) {
                telemetryAssigned = true;
            }
            active.spawnPosSkyrim = shardWorldPos;
            active.guarded = landsOnFloors && rb != nullptr;
            active.guardPos = shardWorldPos;
            active.rigidBody = rb;
            active.bhkWorld.reset(bhkWorld);
            active.visual = std::move(visual);
            active.parentNode.reset(parentNode);
            active.localMesh = std::move(pshard.mesh);
            active.halfExtents = pshard.boxHalfExtents;
            if (pshard.role == Geom::ShardRole::CoreChunk) {
                active.remainingHealth = std::max(25.0f, 35.0f * settings.rockHealthMultiplier * settings.healthMultiplier);
            } else if (pshard.role == Geom::ShardRole::Trunk) {
                active.remainingHealth = 35.0f;
            } else {
                active.remainingHealth = 18.0f;
            }
            const bool whole = pshard.role == Geom::ShardRole::Whole;
            active.maxLifetimeSec = isStaticPiece ? 0.0f : pshard.sinkThrough ? 3.0f : whole ? settings.fallenObjectLifetimeSec : settings.shardLifetimeSec;
            if (landsOnFloors && active.maxLifetimeSec > 0.0f) {
                // Not all at once: the pieces go one after another, each sinking away
                active.maxLifetimeSec += std::min(active.maxLifetimeSec * 0.25f, 12.0f) * static_cast<float>(spawnedCount * 7 % 16) / 15.0f;
                active.fadeSec = 1.5f;
            }
            active.siblingCollideAfterSec = (!isStaticPiece && settings.shardSelfCollideDelay > 0.0f) ? settings.shardSelfCollideDelay : 0.0f;

            Physics::ShardManager::GetSingleton().SpawnShard(std::move(active), whole ? settings.maxFallenObjects : settings.maxActiveShards);
            ++spawnedCount;
        }

        if (liftedCount > 0) {
            spdlog::info("DestructionController: {} of {} pieces started in the floor and were raised (up to {:.1f}, by layer={} of ref=0x{:08X}).",
                         liftedCount, spawnedCount, maxLift, maxLiftFloor.layer, maxLiftFloor.refFormID);
        }

        if (cell && cell->IsInteriorCell()) {
            // Reports said broken things in dungeons just vanish: log where the pieces went
            spdlog::info("Shards (interior): ref=0x{:08X} cell=0x{:08X} planned={} spawned={} parent={} '{}'.",
                         sourceRefFormID, cell->GetFormID(), planned.size(), spawnedCount,
                         parentNode && parentNode->GetRTTI() ? parentNode->GetRTTI()->name : "none",
                         parentNode && parentNode->name.c_str() ? parentNode->name.c_str() : "");
        } else {
            spdlog::debug("Shards: ref=0x{:08X} spawned={}.", sourceRefFormID, spawnedCount);
        }
        return spawnedCount;
    }

    void DestructionController::ApplyWobbleVisual(RE::TESObjectREFR* ref, const Geom::Vec3& dirWorld)
    {
        auto* obj3D = ref ? ref->Get3D() : nullptr;
        if (!obj3D) {
            return;
        }
        const Geom::Vec3 horiz = Geom::Vec3{ dirWorld.x, dirWorld.y, 0.0f }.Normalized({ 1.0f, 0.0f, 0.0f });
        const Geom::Vec3 axis = Geom::Vec3{ 0.0f, 0.0f, 1.0f }.Cross(horiz).Normalized({ 1.0f, 0.0f, 0.0f });

        std::scoped_lock lock(mutex_);
        for (auto& w : activeWobbles_) {
            if (w.refFormID == ref->GetFormID()) {
                w.elapsed = 0.0f;
                return;
            }
        }
        ActiveWobble wb{};
        wb.refFormID = ref->GetFormID();
        wb.originalRotate = obj3D->local.rotate;
        wb.axisLocal = axis;
        wb.elapsed = 0.0f;
        wb.duration = 0.28f;
        wb.amplitudeRad = 0.032f;
        activeWobbles_.push_back(wb);
    }

    void DestructionController::SpillContainerLoot(RE::TESObjectREFR* ref, const Geom::Vec3& dropCenter)
    {
        if (!ref) {
            return;
        }
        const auto inv = ref->GetInventory();
        int        slot = 0;
        for (const auto& [item, data] : inv) {
            if (!item || data.first <= 0) {
                continue;
            }
            // Quest items are dropped like the rest (nothing is lost); spread on a small circle so the items
            // don't spawn inside each other and get flung away or pushed through the floor.
            const float ang = static_cast<float>(slot) * 2.39996f;  // golden angle
            const float rad = 10.0f + 4.0f * std::sqrt(static_cast<float>(slot));
            ++slot;
            const RE::NiPoint3 pos{ dropCenter.x + std::cos(ang) * rad, dropCenter.y + std::sin(ang) * rad, dropCenter.z + 24.0f };
            const RE::NiPoint3 rot{ 0.0f, 0.0f, 0.0f };
            [[maybe_unused]] auto dropped = ref->RemoveItem(
                item,
                data.first,
                RE::ITEM_REMOVE_REASON::kDropping,
                nullptr,
                nullptr,
                &pos,
                &rot);
        }
    }

    void DestructionController::SpawnCategoryLoot(
        RE::TESObjectREFR*     ref,
        Geom::DestructibleKind kind,
        Geom::ShardRole        role,
        const Geom::Vec3&      posWorld)
    {
        const auto settings = Config::GetSingleton().GetSettings();
        auto* dropRef = ref ? ref : RE::PlayerCharacter::GetSingleton();
        if (!dropRef) {
            return;
        }

        const auto* base = ref ? ref->GetBaseObject() : nullptr;
        const auto* model = base ? base->As<RE::TESModel>() : nullptr;
        const bool  deadWood = kind == Geom::DestructibleKind::Furniture && model && model->GetModel() && ObjectClassifier::IsDeadWood(model->GetModel());
        if ((kind == Geom::DestructibleKind::Tree || deadWood) && settings.dropWoodLoot && firewoodForm_) {
            const int count = (role == Geom::ShardRole::Log) ? settings.woodPerLog : settings.woodPerTrunk;
            for (int i = 0; i < count; ++i) {
                if (auto spawned = dropRef->PlaceObjectAtMe(firewoodForm_, false)) {
                    spawned->SetPosition({ posWorld.x + (i * 18.0f - 10.0f), posWorld.y, posWorld.z + 28.0f });
                }
            }
        } else if (kind == Geom::DestructibleKind::Rock && settings.dropRockLoot && stoneOrOreForm_) {
            if (auto spawned = dropRef->PlaceObjectAtMe(stoneOrOreForm_, false)) {
                spawned->SetPosition({ posWorld.x, posWorld.y, posWorld.z + 22.0f });
            }
        }
    }

    void DestructionController::PlayBreakSoundAndEffects(
        RE::TESObjectREFR*     ref,
        Geom::DestructibleKind kind,
        const Geom::Vec3&      posWorld)
    {
        if (auto* am = RE::BSAudioManager::GetSingleton()) {
            RE::BGSSoundDescriptorForm* snd = woodBreakSound_;
            if (kind == Geom::DestructibleKind::Rock) {
                snd = stoneBreakSound_ ? stoneBreakSound_ : woodBreakSound_;
            } else if (kind == Geom::DestructibleKind::Pottery) {
                snd = potteryBreakSound_ ? potteryBreakSound_ : stoneBreakSound_;
            }
            if (snd) {
                RE::BSSoundHandle handle{};
                if (am->GetSoundHandle(handle, snd, 0x1A)) {
                    handle.SetPosition(ToNi(posWorld));
                    handle.Play();
                }
            }
        }

        if (kind == Geom::DestructibleKind::Bush) {
            return;  // Bushes shatter without rock/dust burst FX unless sound played
        }
        if (ref && ref->GetParentCell()) {
            RE::NiMatrix3 idRot{};
            [[maybe_unused]] auto* fx = ref->GetParentCell()->PlaceParticleEffect(
                1.5f,
                "Effects\\ImpactEffects\\FXDustBurstTiny.nif",
                idRot,
                ToNi(posWorld),
                1.2f,
                7,
                nullptr);
        }
    }

    void DestructionController::ApplyPersistedBrokenInLoadedCells()
    {
        const auto records = PersistenceStore::GetSingleton().GetAllRecords();
        for (const auto& rec : records) {
            if (auto* ref = RE::TESForm::LookupByID<RE::TESObjectREFR>(rec.refFormID)) {
                if (!ref->IsDisabled()) {
                    Physics::HavokBridge::RemoveRefCollisionFromWorld(ref);
                    if (auto* obj3D = ref->Get3D()) {
                        obj3D->SetAppCulled(true);
                    }
                    ref->Disable();
                }
            }
        }
    }

    void DestructionController::RestoreAllBrokenObjects()
    {
        const auto records = PersistenceStore::GetSingleton().GetAllRecords();
        const auto trees = PersistenceStore::GetSingleton().GetAllBranchRecords().size();
        Physics::ShardManager::GetSingleton().ClearAllShards();
        RevealCarvedRocks();
        Engine::PlantTrimmer::GetSingleton().RestoreAll();
        {
            std::scoped_lock lock(mutex_);
            asyncPendingJobs_.clear();
            finishedPlans_.clear();
            ++planGeneration_;
            breakQueue_.Clear();
            branchSplits_.clear();
            carvedRocks_.clear();
            healthMap_.clear();
            dentMarks_.clear();
            dentReplay_.clear();
            dentReplayFailed_.clear();
        }
        for (const auto& rec : records) {
            if (auto* ref = RE::TESForm::LookupByID<RE::TESObjectREFR>(rec.refFormID)) {
                ref->Enable(false);
                if (auto* obj3D = ref->Get3D()) {
                    obj3D->SetAppCulled(false);
                }
            }
        }
        PersistenceStore::GetSingleton().Clear();
        spdlog::info("DestructionController: restored {} broken objects and {} trees with lost boughs.", records.size(), trees);
    }

    ClassificationResult DestructionController::ClassifyReference(
        RE::TESObjectREFR* ref,
        ObjectDescriptor*  outDesc) const
    {
        const ObjectDescriptor desc = BuildDescriptor(ref);
        if (outDesc) {
            *outDesc = desc;
        }
        return ObjectClassifier::Classify(
            desc,
            Config::GetSingleton().GetSettings(),
            Config::GetSingleton().GetOverrides());
    }

    CrosshairTargetInfo DestructionController::InspectCrosshairTarget() const
    {
        CrosshairTargetInfo info{};
        auto* player = RE::PlayerCharacter::GetSingleton();
        if (!player) {
            return info;
        }

        RE::TESObjectREFR* targetRef = nullptr;
        if (auto* pick = RE::CrosshairPickData::GetSingleton()) {
            targetRef = pick->GetActiveTarget().get().get();
        }
        if (!targetRef) {
            if (auto* cell = player->GetParentCell(); cell && cell->GetbhkWorld()) {
                const float eyeZ = player->IsSneaking() ? 72.0f : 108.0f;
                const auto& ppos = player->GetPosition();
                const Geom::Vec3 pos{ ppos.x, ppos.y, ppos.z + eyeZ };
                const Geom::Vec3 aim = HitDetector::ComputePlayerAimDir(player);
                ImpactEvent probe{};
                bool zeroCol = false;
                if (HitDetector::GetSingleton().CastWorldOrBushRay(
                        cell->GetbhkWorld(),
                        player,
                        pos + aim * 12.0f,
                        pos + aim * 600.0f,
                        probe,
                        0.0f,
                        true,
                        false,
                        &zeroCol,
                        true) &&
                    probe.targetRef) {
                    targetRef = probe.targetRef;
                    info.zeroCollisionFallback = zeroCol;
                }
            }
        }
        if (!targetRef) {
            return info;
        }
        const bool zc = info.zeroCollisionFallback;
        info = InspectRef(targetRef);
        info.zeroCollisionFallback = zc;
        return info;
    }

    CrosshairTargetInfo DestructionController::InspectRef(RE::TESObjectREFR* targetRef) const
    {
        CrosshairTargetInfo info{};
        if (!targetRef) {
            return info;
        }
        ObjectDescriptor desc{};
        auto cls = ClassifyReference(targetRef, &desc);
        if (cls.destructible && ObjectClassifier::IsScriptPlaced(desc)) {
            cls = { false, Geom::DestructibleKind::None, 0.0f, "CreatedDuringPlay" };  // as for ordinary hits
        }
        info.hasTarget = true;
        info.refFormID = targetRef->GetFormID();
        info.editorId = desc.editorId;
        info.modelPath = desc.modelPath;
        info.formType = desc.formType;
        info.kind = cls.kind;
        info.destructible = cls.destructible;
        info.reason = cls.reason ? cls.reason : "";
        info.diagonalExtent = desc.diagonalExtent;
        info.chipsOnly = ChipsOnly(cls, desc, Config::GetSingleton().GetSettings());
        info.maxHp = cls.maxHealth;
        info.currentHp = cls.maxHealth;
        {
            std::scoped_lock lock(mutex_);
            if (const auto it = healthMap_.find(info.refFormID); it != healthMap_.end()) {
                info.currentHp = it->second.currentHp;
                info.maxHp = it->second.maxHp;
            }
        }
        return info;
    }

    void DestructionController::RevealCarvedRocks()
    {
        // Chipped rocks are hidden behind their carved stand-in; when the stand-ins go, show the rocks again
        std::unordered_map<RE::FormID, CarvedRock> carved;
        {
            std::scoped_lock lock(mutex_);
            carved.swap(carvedRocks_);
        }
        for (const auto& [id, cr] : carved) {
            if (auto* ref = RE::TESForm::LookupByID<RE::TESObjectREFR>(id)) {
                if (auto* o3 = ref->Get3D()) {
                    o3->SetAppCulled(false);
                }
            }
        }
    }

    void DestructionController::ClearAllActiveShards()
    {
        Physics::ShardManager::GetSingleton().ClearAllShards();
        RevealCarvedRocks();
    }

    namespace
    {
        // World AABB of a reference from its OBND, rotation and scale
        bool HasRecordBounds(RE::TESObjectREFR* r)
        {
            auto*       base = r ? r->GetBaseObject() : nullptr;
            const auto* bo = base ? base->As<RE::TESBoundObject>() : nullptr;
            if (!bo) {
                return false;
            }
            const auto& lo = bo->boundData.boundMin;
            const auto& hi = bo->boundData.boundMax;
            return hi.x > lo.x || hi.y > lo.y || hi.z > lo.z;
        }

        bool RefWorldBox(RE::TESObjectREFR* r, RE::NiPoint3& lo, RE::NiPoint3& hi)
        {
            auto* base = r ? r->GetBaseObject() : nullptr;
            auto* bo = base ? base->As<RE::TESBoundObject>() : nullptr;
            auto* o3 = r->Get3D();
            if (!bo || !o3) {
                return false;
            }
            const auto& bmin = bo->boundData.boundMin;
            const auto& bmax = bo->boundData.boundMax;
            if (!HasRecordBounds(r)) {
                // Many objects made by mods have no size in their record: measure their collision
                Geom::Vec3 l, h;
                if (!Physics::HavokBridge::GetCollisionBox(r, l, h)) {
                    return false;
                }
                lo = ToNi(l);
                hi = ToNi(h);
                return true;
            }
            const float sc = r->GetScale();
            lo = { 1e30f, 1e30f, 1e30f };
            hi = { -1e30f, -1e30f, -1e30f };
            for (int i = 0; i < 8; ++i) {
                const RE::NiPoint3 c{ static_cast<float>((i & 1) ? bmax.x : bmin.x), static_cast<float>((i & 2) ? bmax.y : bmin.y),
                                      static_cast<float>((i & 4) ? bmax.z : bmin.z) };
                const RE::NiPoint3 w = o3->world.translate + o3->world.rotate * (c * sc);
                lo = { std::min(lo.x, w.x), std::min(lo.y, w.y), std::min(lo.z, w.z) };
                hi = { std::max(hi.x, w.x), std::max(hi.y, w.y), std::max(hi.z, w.z) };
            }
            return true;
        }

        // A table runner, a candle holder: a static wholly on or in the object, not a structure it touches
        bool IsDecorationOn(RE::TESObjectREFR* decoration, RE::TESObjectREFR* support)
        {
            RE::NiPoint3 dLo, dHi, sLo, sHi;
            return RefWorldBox(decoration, dLo, dHi) && RefWorldBox(support, sLo, sHi) &&
                   ObjectClassifier::IsDecorationBox(ToGeom(dLo), ToGeom(dHi), ToGeom(sLo), ToGeom(sHi));
        }

        bool IsLooseItem(RE::TESForm* base)
        {
            switch (base->GetFormType()) {
            case RE::FormType::Misc:
            case RE::FormType::Weapon:
            case RE::FormType::Armor:
            case RE::FormType::Book:
            case RE::FormType::Ingredient:
            case RE::FormType::AlchemyItem:
            case RE::FormType::Ammo:
            case RE::FormType::KeyMaster:
            case RE::FormType::SoulGem:
            case RE::FormType::Scroll:
                return true;
            default:
                return false;
            }
        }
    }

    void DestructionController::CollectSupported(RE::TESObjectREFR* ref, std::vector<RE::TESObjectREFR*>& loose,
                                                 std::vector<RE::TESObjectREFR*>& statics) const
    {
        RE::NiPoint3 lo, hi;
        auto*        tes = RE::TES::GetSingleton();
        if (!tes || !RefWorldBox(ref, lo, hi)) {
            return;
        }
        const float radius = std::max({ hi.x - lo.x, hi.y - lo.y, hi.z - lo.z }) + 150.0f;
        // What stands at the very bottom of the object: kept apart, it may as well stand on the floor
        std::vector<RE::TESObjectREFR*> low;
        const auto Sort = [&](RE::TESObjectREFR* r, const Geom::Vec3& l2, const Geom::Vec3& h2) {
            if (IsLooseItem(r->GetBaseObject())) {
                loose.push_back(r);
            } else if (r->GetBaseObject()->GetFormType() == RE::FormType::Static ||
                       r->GetBaseObject()->GetFormType() == RE::FormType::MovableStatic ||
                       r->GetBaseObject()->GetFormType() == RE::FormType::Container) {
                const auto* model = r->GetBaseObject()->As<RE::TESModel>();
                const std::string path = model && model->GetModel() ? ToLower(model->GetModel()) : "";
                if (path.find("marker") != std::string::npos || path.find("effects\\") != std::string::npos) {
                    return RE::BSContainer::ForEachResult::kContinue;
                }
                // Neither a size nor collision, and big: a beam of light, fog
                if (RE::NiPoint3 l3, h3; !RefWorldBox(r, l3, h3) && r->Get3D()->worldBound.radius > 55.0f) {
                    return RE::BSContainer::ForEachResult::kContinue;
                }
                if (const auto* stat = r->GetBaseObject()->As<RE::TESObjectSTAT>(); stat && (stat->GetFormFlags() & (1u << 23)) != 0) {
                    return RE::BSContainer::ForEachResult::kContinue;  // an editor marker (idle spot, heading)
                }
                // A big static on top is more likely a structure our object sits under: leave those
                const bool fits = (h2.x - l2.x) < (hi.x - lo.x) * 1.5f && (h2.y - l2.y) < (hi.y - lo.y) * 1.5f;
                // The box of a shelf at an angle reaches over the shelf next to it
                if (fits && (!HasRecordBounds(ref) || IsOverFootprint(ref, (l2 + h2) * 0.5f))) {
                    statics.push_back(r);
                }
            }
            return RE::BSContainer::ForEachResult::kContinue;
        };
        tes->ForEachReferenceInRange(ref, radius, [&](RE::TESObjectREFR* r) {
            if (!r || r == ref || r->IsDisabled() || r->As<RE::Actor>() || !r->Get3D() || !r->GetBaseObject()) {
                return RE::BSContainer::ForEachResult::kContinue;
            }
            Geom::Vec3 l2, h2;
            if (!LightWorldBox(r, l2, h2)) {
                return RE::BSContainer::ForEachResult::kContinue;
            }
            // Its middle is over our footprint, and its bottom lies on our top or inside us (a shelf, a table
            // top). Things that merely hang above (a lamp, a shelf on the wall) have their bottom well higher.
            const float cx = (l2.x + h2.x) * 0.5f, cy = (l2.y + h2.y) * 0.5f;
            const bool  over = cx >= lo.x - 4.0f && cx <= hi.x + 4.0f && cy >= lo.y - 4.0f && cy <= hi.y + 4.0f;
            if (!over) {
                return RE::BSContainer::ForEachResult::kContinue;
            }
            switch (ObjectClassifier::ClassifyRestHeight(l2.z, lo.z, hi.z)) {
            case ObjectClassifier::RestHeight::On:
                return Sort(r, l2, h2);
            case ObjectClassifier::RestHeight::AtBottom:
                low.push_back(r);
                break;
            default:
                break;
            }
            return RE::BSContainer::ForEachResult::kContinue;
        });
        // The bottom board of a shelf can lie below the size its record gives: what stands there falls with
        // it, unless the floor or something else is right under it (a basket under a table)
        for (auto* r : low) {
            Geom::Vec3 l2, h2;
            if (LightWorldBox(r, l2, h2) && !HasOtherSupport(r, l2, h2, Attachment::Rests, ref->GetFormID(), 3.0f, nullptr)) {
                Sort(r, l2, h2);
            }
        }
        std::erase_if(statics, [&](RE::TESObjectREFR* r) {
            Geom::Vec3 l, h;
            RE::FormID holder = 0;
            if (!LightWorldBox(r, l, h) || !HasOtherSupport(r, l, h, Attachment::Rests, ref->GetFormID(), 3.0f, &holder)) {
                return false;
            }
            spdlog::info("DestructionController: 0x{:08X} on broken 0x{:08X} stays: it also stands on 0x{:08X}.", r->GetFormID(), ref->GetFormID(), holder);
            return true;
        });
    }

    namespace
    {
        SignRole GetSignRole(RE::TESObjectREFR* r)
        {
            auto* base = r ? r->GetBaseObject() : nullptr;
            auto* bo = base ? base->As<RE::TESBoundObject>() : nullptr;
            if (!bo) {
                return SignRole::None;
            }
            switch (base->GetFormType()) {
            case RE::FormType::Static:
            case RE::FormType::MovableStatic:
            case RE::FormType::Activator:
                break;
            default:
                return SignRole::None;
            }
            const char* edid = base->GetFormEditorID();
            const auto* model = base->As<RE::TESModel>();
            const char* path = model ? model->GetModel() : nullptr;
            const auto& lo = bo->boundData.boundMin;
            const auto& hi = bo->boundData.boundMax;
            const float sc = r->GetScale();
            return ObjectClassifier::ClassifySign(edid ? edid : "", path ? path : "", static_cast<float>(hi.x - lo.x) * sc,
                                                  static_cast<float>(hi.y - lo.y) * sc, static_cast<float>(hi.z - lo.z) * sc);
        }

        // References near this one whose bounds touch it (small gap allowed: boards are nailed on, not merged)
        std::vector<RE::TESObjectREFR*> CollectTouching(RE::TESObjectREFR* ref, SignRole role, const RE::TESObjectREFR* ignore)
        {
            constexpr float                 kGap = 10.0f;
            std::vector<RE::TESObjectREFR*> out;
            RE::NiPoint3                    lo, hi;
            auto*                           tes = RE::TES::GetSingleton();
            if (!tes || !RefWorldBox(ref, lo, hi)) {
                return out;
            }
            // Origins can be far apart: a post's is at its foot, a sign's at its nails
            tes->ForEachReferenceInRange(ref, 600.0f, [&](RE::TESObjectREFR* r) {
                if (!r || r == ref || r == ignore || r->IsDisabled() || r->IsMarkedForDeletion() || !r->Get3D() || GetSignRole(r) != role) {
                    return RE::BSContainer::ForEachResult::kContinue;
                }
                RE::NiPoint3 l2, h2;
                if (RefWorldBox(r, l2, h2) && l2.x <= hi.x + kGap && h2.x >= lo.x - kGap && l2.y <= hi.y + kGap && h2.y >= lo.y - kGap &&
                    l2.z <= hi.z + kGap && h2.z >= lo.z - kGap) {
                    out.push_back(r);
                }
                return RE::BSContainer::ForEachResult::kContinue;
            });
            return out;
        }
    }

    RE::TESObjectREFR* DestructionController::FindSignPost(RE::TESObjectREFR* sign, const RE::TESObjectREFR* ignore) const
    {
        if (GetSignRole(sign) != SignRole::Board) {
            return nullptr;
        }
        for (auto* post : CollectTouching(sign, SignRole::Post, ignore)) {
            // A post that cannot break would make the sign unbreakable for good
            if (ClassifyReference(post).destructible) {
                return post;
            }
        }
        return nullptr;
    }

    std::vector<RE::TESObjectREFR*> DestructionController::CollectHangingSigns(RE::TESObjectREFR* post) const
    {
        if (GetSignRole(post) != SignRole::Post) {
            return {};
        }
        return CollectTouching(post, SignRole::Board, nullptr);
    }

    namespace
    {
        LightRole GetLightRole(RE::TESObjectREFR* r)
        {
            auto* base = r ? r->GetBaseObject() : nullptr;
            if (!base) {
                return LightRole::None;
            }
            const char* edid = base->GetFormEditorID();
            const auto* model = base->As<RE::TESModel>();
            const char* path = model ? model->GetModel() : nullptr;
            return ObjectClassifier::ClassifyLight(static_cast<std::uint8_t>(base->GetFormType()), edid ? edid : "", path ? path : "");
        }

        // Lights do not always have bounds in their record: the mesh's own sphere does then
        bool LightWorldBox(RE::TESObjectREFR* r, Geom::Vec3& lo, Geom::Vec3& hi)
        {
            RE::NiPoint3 l, h;
            if (RefWorldBox(r, l, h)) {
                lo = ToGeom(l);
                hi = ToGeom(h);
                return true;
            }
            const auto* obj3D = r->Get3D();
            if (!obj3D || obj3D->worldBound.radius <= 0.1f) {
                return false;
            }
            const float      radius = std::min(obj3D->worldBound.radius, 60.0f);
            const Geom::Vec3 center = ToGeom(obj3D->worldBound.center);
            lo = center - Geom::Vec3{ radius, radius, radius };
            hi = center + Geom::Vec3{ radius, radius, radius };
            lo.z = std::clamp(r->GetPosition().z, lo.z, center.z);  // candles have their origin at the foot
            return true;
        }

        // World boxes are too wide for what stands at an angle: a torch on the wall can be inside a shelf's box
        bool IsOverFootprint(RE::TESObjectREFR* support, const Geom::Vec3& worldPoint)
        {
            auto*       base = support->GetBaseObject();
            const auto* bo = base ? base->As<RE::TESBoundObject>() : nullptr;
            const auto* obj3D = support->Get3D();
            if (!bo || !obj3D) {
                return false;
            }
            const float scale = std::max(support->GetScale(), 0.01f);
            const auto  local = obj3D->world.rotate.Transpose() * (ToNi(worldPoint) - obj3D->world.translate) / scale;
            const auto& lo = bo->boundData.boundMin;
            const auto& hi = bo->boundData.boundMax;
            return ObjectClassifier::IsInFootprint(ToGeom(local), { static_cast<float>(lo.x), static_cast<float>(lo.y), static_cast<float>(lo.z) },
                                                   { static_cast<float>(hi.x), static_cast<float>(hi.y), static_cast<float>(hi.z) }, 4.0f / scale);
        }

        // Is there a wall, a floor or another piece of furniture that holds this light as well?
        bool HasOtherSupport(RE::TESObjectREFR* light, const Geom::Vec3& lo, const Geom::Vec3& hi, Attachment how, RE::FormID brokenID,
                             float reachDown, RE::FormID* outHolder)
        {
            auto* cell = light->GetParentCell();
            auto* world = cell ? cell->GetbhkWorld() : nullptr;
            if (!world) {
                return false;
            }
            const auto Reaches = [&](const Geom::Vec3& from, const Geom::Vec3& to) {
                const Geom::Vec3 dir = (to - from).Normalized();
                Geom::Vec3       start = from;
                for (int i = 0; i < 8; ++i) {
                    Physics::SolidHit hit{};
                    if ((to - start).Dot(dir) <= 0.0f ||
                        !Physics::HavokBridge::CastSolid(world, start, to, static_cast<std::uint32_t>(RE::COL_LAYER::kClutter), brokenID, hit)) {
                        return false;
                    }
                    auto* hitRef = hit.refFormID ? RE::TESForm::LookupByID<RE::TESObjectREFR>(hit.refFormID) : nullptr;
                    auto* hitBase = hitRef ? hitRef->GetBaseObject() : nullptr;
                    if (hitRef != light && GetLightRole(hitRef) == LightRole::None && !(hitBase && IsLooseItem(hitBase))) {
                        if (outHolder) {
                            *outHolder = hit.refFormID;
                        }
                        return true;
                    }
                    start = hit.point + dir * 1.0f;  // itself, the candle next to it, or a plate under it
                }
                return false;
            };
            const Geom::Vec3 c = (lo + hi) * 0.5f;
            // It stands in the ground: a ray that starts below the landscape does not meet it
            float landZ = 0.0f;
            if (auto* tes = RE::TES::GetSingleton(); cell->IsExteriorCell() && tes &&
                                                     tes->GetLandHeight(RE::NiPoint3{ c.x, c.y, hi.z + 50.0f }, landZ) && landZ >= lo.z - reachDown && landZ <= hi.z + 50.0f) {
                if (outHolder) {
                    *outHolder = 0;
                }
                return true;
            }
            if (Reaches(c, { c.x, c.y, lo.z - reachDown })) {
                return true;
            }
            if (how != Attachment::Mounted) {
                return false;
            }
            constexpr float kReach = 10.0f;
            return Reaches(c, { hi.x + kReach, c.y, c.z }) || Reaches(c, { lo.x - kReach, c.y, c.z }) ||
                   Reaches(c, { c.x, hi.y + kReach, c.z }) || Reaches(c, { c.x, lo.y - kReach, c.z }) ||
                   Reaches(c, { c.x, c.y, hi.z + kReach });
        }

        template <class F>
        void ForEachLightNear(RE::TESObjectREFR* ref, const Geom::Vec3& lo, const Geom::Vec3& hi, LightRole role, F&& visit)
        {
            auto* tes = RE::TES::GetSingleton();
            if (!tes) {
                return;
            }
            const float radius = (hi - lo).Length() + 150.0f;
            tes->ForEachReferenceInRange(ref, radius, [&](RE::TESObjectREFR* r) {
                if (r && r != ref && !r->IsDisabled() && !r->IsMarkedForDeletion() && GetLightRole(r) == role) {
                    visit(r);
                }
                return RE::BSContainer::ForEachResult::kContinue;
            });
        }
    }

    std::vector<RE::TESObjectREFR*> DestructionController::CollectHeldLights(RE::TESObjectREFR* support) const
    {
        std::vector<RE::TESObjectREFR*> nearby, out;
        Geom::Vec3                      lo, hi;
        if (!LightWorldBox(support, lo, hi)) {
            return out;
        }
        ForEachLightNear(support, lo, hi, LightRole::Fixture, [&](RE::TESObjectREFR* r) { nearby.push_back(r); });
        for (auto* r : nearby) {
            Geom::Vec3 l, h;
            if (!r->Get3D() || !LightWorldBox(r, l, h)) {
                continue;
            }
            auto how = ObjectClassifier::ClassifyAttachment(l, h, lo, hi);
            if (how == Attachment::Rests && !IsOverFootprint(support, (l + h) * 0.5f)) {
                how = Attachment::Mounted;  // only beside it: a wall may hold it
            }
            if (how != Attachment::None && !HasOtherSupport(r, l, h, how, support->GetFormID(), 8.0f)) {
                out.push_back(r);
            }
        }
        return out;
    }

    std::vector<RE::TESObjectREFR*> DestructionController::CollectFlames(RE::TESObjectREFR* ref) const
    {
        std::vector<RE::TESObjectREFR*> nearby, fixtures, out;
        Geom::Vec3                      lo, hi;
        if (!LightWorldBox(ref, lo, hi)) {
            return out;
        }
        const bool isFixture = GetLightRole(ref) == LightRole::Fixture;
        ForEachLightNear(ref, lo, hi, LightRole::Flame, [&](RE::TESObjectREFR* r) { nearby.push_back(r); });
        if (nearby.empty()) {
            return out;
        }
        ForEachLightNear(ref, lo, hi, LightRole::Fixture, [&](RE::TESObjectREFR* r) { fixtures.push_back(r); });
        const Geom::Vec3 center = (lo + hi) * 0.5f;
        for (auto* flame : nearby) {
            const Geom::Vec3 p = ToGeom(flame->GetPosition());
            const auto*      base = flame->GetBaseObject();
            const bool       onlyGlow = base->Is(RE::FormType::Light);
            // A bare light source over a table can be anything; next to a candle it is the candle's
            if ((onlyGlow && !isFixture) || !ObjectClassifier::IsFlameOf(p, lo, hi, isFixture)) {
                continue;
            }
            if (!isFixture && !IsOverFootprint(ref, p)) {
                continue;  // a fire beside furniture that stands at an angle
            }
            // It goes with the torch or candle it is closest to
            const bool othersFlame = std::any_of(fixtures.begin(), fixtures.end(), [&](RE::TESObjectREFR* f) {
                Geom::Vec3 l, h;
                return LightWorldBox(f, l, h) && ObjectClassifier::IsFlameOf(p, l, h, true) &&
                       (!isFixture || ((l + h) * 0.5f - p).LengthSq() < (center - p).LengthSq());
            });
            if (othersFlame) {
                continue;
            }
            const auto desc = BuildDescriptor(flame);
            if (desc.isQuestObject || (desc.isPersistentRef && desc.isScriptedOrLinked)) {
                continue;
            }
            out.push_back(flame);
        }
        return out;
    }

    void DestructionController::RemoveQuietly(RE::TESObjectREFR* ref)
    {
        if (!ref || ref->IsDisabled()) {
            return;
        }
        Physics::HavokBridge::RemoveRefCollisionFromWorld(ref);
        if (auto* obj3D = ref->Get3D()) {
            obj3D->SetAppCulled(true);
        }
        ref->Disable();
        {  // always recorded, like a break: a script's or the user's "restore" brings it back
            BrokenObjectRecord rec{};
            rec.refFormID = ref->GetFormID();
            rec.kind = Geom::DestructibleKind::GenericProp;
            if (const auto* cal = RE::Calendar::GetSingleton()) {
                rec.brokenGameDay = cal->GetDaysPassed();
            }
            PersistenceStore::GetSingleton().MarkDestroyed(rec);
        }
    }

    void DestructionController::RemoveUnbreakable(RE::FormID refFormID)
    {
        auto* ref = RE::TESForm::LookupByID<RE::TESObjectREFR>(refFormID);
        if (!ref || ref->IsDisabled()) {
            return;
        }
        spdlog::info("DestructionController: ref=0x{:08X} cannot be cut into pieces; removed because what held it broke.", refFormID);
        if (ref->GetBaseObject() && ref->GetBaseObject()->Is(RE::FormType::Container) &&
            Config::GetSingleton().GetSettings().spillContainerContents) {
            const auto& p = ref->GetPosition();
            SpillContainerLoot(ref, { p.x, p.y, p.z });
        }
        const auto flames = CollectFlames(ref);
        NotifyBroken(refFormID, Geom::DestructibleKind::GenericProp, false);
        RemoveQuietly(ref);
        for (auto* flame : flames) {
            RemoveQuietly(flame);
        }
    }

    void DestructionController::SetHighlightEnabled(bool on, bool showProtected, float range)
    {
        highlightProtected_.store(showProtected);
        highlightRange_.store(std::isfinite(range) ? std::clamp(range, 200.0f, 6000.0f) : 2500.0f);
        highlightEnabled_.store(on);
        if (!on) {
            selectedRef_.store(0);
            std::scoped_lock lock(highlightMutex_);
            highlightMarks_.clear();
        }
    }

    std::vector<HighlightMark> DestructionController::GetHighlightMarks() const
    {
        std::scoped_lock lock(highlightMutex_);
        return highlightMarks_;
    }

    bool DestructionController::ChipsOnly(const ClassificationResult& cls, const ObjectDescriptor& desc, const Settings& settings)
    {
        return cls.destructible && cls.kind == Geom::DestructibleKind::Rock && settings.rockFlakes && desc.diagonalExtent >= settings.rockFullShatterSize;
    }

    void DestructionController::RefreshHighlightMarks()
    {
        auto* player = RE::PlayerCharacter::GetSingleton();
        auto* tes = RE::TES::GetSingleton();
        if (!player || !tes) {
            return;
        }
        std::vector<HighlightMark> marks;
        std::unordered_map<RE::FormID, HighlightRole> roles;
        const auto settings = Config::GetSingleton().GetSettings();
        const auto overrides = Config::GetSingleton().GetOverrides();
        const bool showProtected = highlightProtected_.load();
        const RE::FormID selected = selectedRef_.load();
        tes->ForEachReferenceInRange(player, highlightRange_.load(), [&](RE::TESObjectREFR* r) {
            if (!r || r == player || r->IsDisabled() || !r->Get3D() || marks.size() >= 600) {
                return RE::BSContainer::ForEachResult::kContinue;
            }
            if (r->As<RE::Actor>()) {
                return RE::BSContainer::ForEachResult::kContinue;
            }
            const ObjectDescriptor desc = BuildDescriptor(r);
            const auto cls = ObjectClassifier::Classify(desc, settings, overrides);
            const bool blacklisted = !cls.destructible && cls.reason && std::string_view(cls.reason) == "Blacklisted";
            if (!cls.destructible && !blacklisted && (!showProtected || desc.isProjectile || desc.modelPath.empty())) {
                return RE::BSContainer::ForEachResult::kContinue;
            }
            HighlightMark m{};
            m.refFormID = r->GetFormID();
            const auto& wb = r->Get3D()->worldBound;
            m.pos = wb.radius > 0.0f ? wb.center : r->GetPosition();
            m.radius = wb.radius;
            m.breakable = cls.destructible;
            marks.push_back(m);
            HighlightRole role = blacklisted ? HighlightRole::Excluded : cls.destructible ? HighlightRole::Breakable : HighlightRole::Protected;
            if (ChipsOnly(cls, desc, settings)) {
                role = HighlightRole::FlakeOnly;
            }
            if (PersistenceStore::GetSingleton().IsDestroyed(m.refFormID)) {
                return RE::BSContainer::ForEachResult::kContinue;
            }
            roles[m.refFormID] = (m.refFormID == selected) ? HighlightRole::Selected : role;
            return RE::BSContainer::ForEachResult::kContinue;
        });
        if (selected) {
            roles[selected] = HighlightRole::Selected;  // also when it does not break (to show what was clicked)
        }
        BreakHighlighter::GetSingleton().Apply(roles);
        highlightApplied_ = true;
        std::scoped_lock lock(highlightMutex_);
        highlightMarks_ = std::move(marks);
    }

    void DestructionController::TickMainUpdate(float deltaSeconds)
    {
        if (highlightEnabled_.load()) {
            highlightTimer_ += deltaSeconds;
            if (highlightTimer_ >= 0.25f) {
                highlightTimer_ = 0.0f;
                RefreshHighlightMarks();
            }
        } else if (highlightApplied_) {
            BreakHighlighter::GetSingleton().ClearAll();
            highlightApplied_ = false;
        }
        breakQueue_.BeginFrame(Config::GetSingleton().GetSettings().maxBreaksPerFrame);
        Engine::MeshExtractor::GetSingleton().ProcessCompletedOnMainThread();
        TickBranchRebuilds(deltaSeconds);
        ElementTracker::GetSingleton().Tick(deltaSeconds);
        TickDentReplays(deltaSeconds);
        GearDamage::GetSingleton().Tick(deltaSeconds);
        Engine::GroundDents::GetSingleton().Tick();
        Engine::PlantTrimmer::GetSingleton().Tick();
        HitDetector::GetSingleton().PollMainUpdate(deltaSeconds);
        StartQueuedFractures();
        TickFinishedPlans();

        float currentGameDay = 0.0f;
        if (const auto* cal = RE::Calendar::GetSingleton()) {
            currentGameDay = cal->GetDaysPassed();
        }
        Physics::ShardManager::GetSingleton().TickMainThread(currentGameDay);

        // Animate hit wobbles
        {
            std::scoped_lock lock(mutex_);
            for (std::size_t i = 0; i < activeWobbles_.size();) {
                auto& w = activeWobbles_[i];
                w.elapsed += deltaSeconds;
                if (auto* ref = RE::TESForm::LookupByID<RE::TESObjectREFR>(w.refFormID); ref && ref->Get3D()) {
                    auto* obj3D = ref->Get3D();
                    if (w.elapsed >= w.duration) {
                        obj3D->local.rotate = w.originalRotate;
                        RE::NiUpdateData ud{ 0.0f, RE::NiUpdateData::Flag::kNone };
                        obj3D->Update(ud);
                        activeWobbles_.erase(activeWobbles_.begin() + static_cast<std::ptrdiff_t>(i));
                        continue;
                    }
                    const float t = w.elapsed / w.duration;
                    const float decay = 1.0f - t;
                    const float angle = std::sin(t * 18.85f) * w.amplitudeRad * decay;
                    RE::NiMatrix3 deltaRot{};
                    deltaRot.MakeRotation(angle, w.axisLocal.x, w.axisLocal.y, w.axisLocal.z);
                    obj3D->local.rotate = w.originalRotate * deltaRot;
                    RE::NiUpdateData ud{ 0.0f, RE::NiUpdateData::Flag::kNone };
                    obj3D->Update(ud);
                    ++i;
                } else {
                    activeWobbles_.erase(activeWobbles_.begin() + static_cast<std::ptrdiff_t>(i));
                }
            }
        }

        // Periodic timed respawn check
        respawnCheckAccum_ += deltaSeconds;
        if (respawnCheckAccum_ >= 5.0f) {
            respawnCheckAccum_ = 0.0f;
            const auto settings = Config::GetSingleton().GetSettings();
            if (settings.respawnDays > 0.0f) {
                const auto expired = PersistenceStore::GetSingleton().CollectExpiredRespawns(currentGameDay, settings.respawnDays);
                for (const RE::FormID id : expired) {
                    Physics::ShardManager::GetSingleton().RemoveShardsForSourceRef(id);
                    if (auto* ref = RE::TESForm::LookupByID<RE::TESObjectREFR>(id)) {
                        ref->Enable(false);
                        if (auto* obj3D = ref->Get3D()) {
                            obj3D->SetAppCulled(false);
                        }
                        PersistenceStore::GetSingleton().RemoveRecord(id);
                    }
                }
            }
        }
    }

    std::string DestructionController::GetLastHitModel() const
    {
        std::scoped_lock lock(lastHitMutex_);
        return lastHitModel_;
    }

    // ------------------------------------------------------------------ public API

    namespace
    {
        const char* KindName(Geom::DestructibleKind k) noexcept
        {
            switch (k) {
            case Geom::DestructibleKind::Tree: return "Tree";
            case Geom::DestructibleKind::Bush: return "Bush";
            case Geom::DestructibleKind::Rock: return "Rock";
            case Geom::DestructibleKind::Furniture: return "Furniture";
            case Geom::DestructibleKind::Container: return "Container";
            case Geom::DestructibleKind::Pottery: return "Pottery";
            case Geom::DestructibleKind::GenericProp: return "Generic";
            default: return "None";
            }
        }
    }

    bool DestructionController::DentsKind(Geom::DestructibleKind k) noexcept
    {
        using K = Geom::DestructibleKind;
        return k == K::Furniture || k == K::Container || k == K::GenericProp;
    }

    FluggegecheimenAPI::Result DestructionController::ApiDent(RE::TESObjectREFR* ref, const Geom::Vec3* hitPoint, const Geom::Vec3* hitDir,
                                                              float radius, bool chips, bool execute)
    {
        using R = FluggegecheimenAPI::Result;
        const auto settings = Config::GetSingleton().GetSettings();
        if (!settings.enabled) {
            return R::Disabled;
        }
        if (!ref) {
            return R::InvalidRef;
        }
        const RE::FormID refId = ref->GetFormID();
        if (PersistenceStore::GetSingleton().IsDestroyed(refId)) {
            return R::AlreadyBroken;
        }
        if (ref->IsDisabled() || ref->IsMarkedForDeletion() || !ref->Get3D()) {
            return R::NotLoaded;
        }
        const auto cls = ClassifyReference(ref);
        if (!cls.destructible || cls.kind == Geom::DestructibleKind::Tree || cls.kind == Geom::DestructibleKind::Bush) {
            return R::NotBreakable;
        }
        if (!execute) {
            return R::Queued;
        }
        {
            std::scoped_lock lock(mutex_);
            for (const auto& [jid, job] : asyncPendingJobs_) {
                if (job.refFormID == refId) {
                    return R::Queued;  // one dent at a time per object
                }
            }
        }
        const auto& pos = ref->GetPosition();
        Geom::Vec3  pt = hitPoint ? *hitPoint : Geom::Vec3{ pos.x, pos.y, pos.z + 30.0f };
        Geom::Vec3  dir{ 0.0f, 0.0f, -1.0f };
        if (hitDir) {
            dir = hitDir->Normalized({ 0.0f, 0.0f, -1.0f });
        } else if (auto* player = RE::PlayerCharacter::GetSingleton()) {
            const auto& pp = player->GetPosition();
            dir = (pt - Geom::Vec3{ pp.x, pp.y, pp.z + 100.0f }).Normalized({ 0.0f, 0.0f, -1.0f });
        }
        PendingRefDestruction opts{};
        opts.dentChips = chips;
        opts.dentRadius = std::max(0.0f, radius);
        BeginFractureRef(ref, cls.kind, pt, dir, settings.impulseMultiplier, true, false, false, false, false, &opts);
        return R::Queued;
    }

    std::int32_t DestructionController::GetDentCount(RE::FormID refId)
    {
        std::scoped_lock lock(mutex_);
        const auto it = dentMarks_.find(refId);
        return it == dentMarks_.end() ? 0 : static_cast<std::int32_t>(it->second.size());
    }

    bool DestructionController::ClearDents(RE::TESObjectREFR* ref)
    {
        if (!ref) {
            return false;
        }
        const RE::FormID refId = ref->GetFormID();
        bool             had = false;
        {
            std::scoped_lock lock(mutex_);
            had = dentMarks_.erase(refId) > 0;
            dentReplay_.erase(refId);
            had = carvedRocks_.erase(refId) > 0 || had;
        }
        Physics::ShardManager::GetSingleton().RemoveCoreShardsForRef(refId);
        if (auto* o3 = ref->Get3D()) {
            o3->SetAppCulled(false);
        }
        return had;
    }

    std::vector<std::pair<RE::FormID, std::vector<DentMark>>> DestructionController::SnapshotDents()
    {
        std::scoped_lock lock(mutex_);
        return { dentMarks_.begin(), dentMarks_.end() };
    }

    void DestructionController::RestoreDents(std::vector<std::pair<RE::FormID, std::vector<DentMark>>>&& dents)
    {
        std::scoped_lock lock(mutex_);
        dentMarks_.clear();
        dentReplay_.clear();
        dentReplayFailed_.clear();
        for (auto& [id, marks] : dents) {
            dentMarks_[id] = std::move(marks);
        }
    }

    void DestructionController::TickDentReplays(float dt)
    {
        dentTick_ += dt;
        if (dentTick_ < 0.5f) {
            return;
        }
        dentTick_ = 0.0f;
        constexpr int kReplayTries = 5;
        const auto settings = Config::GetSingleton().GetSettings();
        if (!settings.enabled) {
            return;
        }
        struct Todo
        {
            RE::FormID id;
            DentMark   mark;
        };
        std::vector<Todo> todo;
        {
            std::scoped_lock lock(mutex_);
            if (dentMarks_.empty()) {
                return;
            }
            std::erase_if(asyncPendingJobs_, [](const auto& kv) {
                return kv.second.dentReplay && std::chrono::steady_clock::now() - kv.second.queuedAt > std::chrono::seconds(5);
            });
            for (auto& [id, marks] : dentMarks_) {
                bool busy = false;
                for (const auto& [jid, job] : asyncPendingJobs_) {
                    if (job.refFormID == id) {
                        busy = true;
                        break;
                    }
                }
                if (busy) {
                    continue;
                }
                auto it = dentReplay_.find(id);
                if (it == dentReplay_.end()) {
                    // shown (its carved stand-in is there) or not loaded: nothing to do
                    auto* ref = RE::TESForm::LookupByID<RE::TESObjectREFR>(id);
                    if (!ref || !ref->Is3DLoaded() || ref->IsDisabled() || !ref->Get3D()) {
                        dentReplayFailed_.erase(id);
                        continue;
                    }
                    // Objects show up before their cell is attached: a stand-in made then is thrown away at once
                    const auto* cell = ref->GetParentCell();
                    const auto* player = RE::PlayerCharacter::GetSingleton();
                    if (!cell || (!cell->IsAttached() && !(player && player->GetParentCell() == cell))) {
                        continue;
                    }
                    if (carvedRocks_.contains(id) && Physics::ShardManager::GetSingleton().HasCoreShardForRef(id)) {
                        continue;
                    }
                    if (const auto failed = dentReplayFailed_.find(id); failed != dentReplayFailed_.end() && failed->second >= kReplayTries) {
                        continue;
                    }
                    carvedRocks_.erase(id);
                    it = dentReplay_.emplace(id, 0).first;
                }
                if (it->second >= marks.size()) {
                    dentReplay_.erase(it);
                    if (!Physics::ShardManager::GetSingleton().HasCoreShardForRef(id)) {
                        if (auto* ref = RE::TESForm::LookupByID<RE::TESObjectREFR>(id)) {
                            if (auto* obj3D = ref->Get3D()) {
                                obj3D->SetAppCulled(false);  // hidden for a stand-in that is gone
                            }
                        }
                        const int tries = ++dentReplayFailed_[id];
                        if (tries < kReplayTries) {
                            continue;  // the object was still on its way in: again
                        }
                        spdlog::warn("DestructionController: saved dents of ref=0x{:08X} could not be pressed again; left whole until it reloads.", id);
                    }
                    continue;
                }
                todo.push_back({ id, marks[it->second++] });
            }
        }
        for (const auto& t : todo) {
            auto* ref = RE::TESForm::LookupByID<RE::TESObjectREFR>(t.id);
            if (!ref || !ref->Get3D()) {
                continue;
            }
            const auto cls = ClassifyReference(ref);
            PendingRefDestruction opts{};
            opts.dentReplay = true;
            opts.dentChips = false;
            opts.dentRadius = t.mark.radius;
            opts.hitPointLocal = t.mark.point;
            opts.hitDirLocal = t.mark.dir;
            const auto& p = ref->GetPosition();
            BeginFractureRef(ref, cls.kind, { p.x, p.y, p.z }, { 0.0f, 0.0f, -1.0f }, 0.3f, true, false, false, false, false, &opts);
        }
    }

    std::size_t DestructionController::SpawnLooseChips(RE::TESObjectREFR* source, const RE::NiTransform& worldTf, std::vector<Geom::RawMesh>& meshes,
                                                       const Geom::Vec3& dirWorld, float impulse)
    {
        auto* cell = source ? source->GetParentCell() : nullptr;
        auto* bhkWorld = cell ? cell->GetbhkWorld() : nullptr;
        auto* device = reinterpret_cast<ID3D11Device*>(RE::BSGraphics::Renderer::GetDevice());
        if (!cell || !bhkWorld || !device || meshes.empty()) {
            return 0;
        }
        const auto settings = Config::GetSingleton().GetSettings();
        Geom::FractureParams fp{};
        fp.kind = Geom::DestructibleKind::GenericProp;
        fp.impulseScale = impulse;
        fp.massScale = 0.3f;
        const RE::NiMatrix3 invRot = worldTf.rotate.Transpose();
        fp.hitDirLocal = ToGeom(invRot * ToNi(dirWorld)).Normalized({ 0.0f, 0.0f, -1.0f });
        fp.seed = static_cast<std::uint64_t>(source->GetFormID()) * 2654435761ull ^ static_cast<std::uint64_t>(meshes.size()) ^ asyncJobSeq_++;
        Geom::FastRng rng(fp.seed);
        std::vector<Geom::PlannedShard> planned;
        for (auto& m : meshes) {
            m.RecomputeBounds();
            if (m.IsEmpty()) {
                continue;
            }
            // pushed out of the surface, away from the blow
            planned.push_back(Geom::FracturePlanner::FinalizeShard(std::move(m), Geom::ShardRole::Debris, fp, fp.hitDirLocal * 20.0f, rng));
        }
        bool unusedStump = false;
        RE::NiNode* attach = ResolveAttachParent(cell, source->Get3D());
        return SpawnPlannedShards(device, bhkWorld, cell, attach, worldTf, planned, source->GetFormID(), Geom::DestructibleKind::GenericProp,
                                  settings, false, false, 0, 0, unusedStump);
    }

    FluggegecheimenAPI::Result DestructionController::ApiBreak(
        RE::TESObjectREFR* ref, const Geom::Vec3* hitPoint, const Geom::Vec3* hitDir, float force, bool branchOnly, bool execute)
    {
        using R = FluggegecheimenAPI::Result;
        const auto settings = Config::GetSingleton().GetSettings();
        if (!settings.enabled) {
            return R::Disabled;
        }
        if (!ref) {
            return R::InvalidRef;
        }
        const RE::FormID refId = ref->GetFormID();
        if (PersistenceStore::GetSingleton().IsDestroyed(refId)) {
            return R::AlreadyBroken;
        }
        if (ref->IsDisabled() || ref->IsMarkedForDeletion() || !ref->Get3D()) {
            return R::NotLoaded;
        }
        ObjectDescriptor desc{};
        const auto cls = ClassifyReference(ref, &desc);
        if (!cls.destructible) {
            return R::NotBreakable;
        }
        if (branchOnly && cls.kind != Geom::DestructibleKind::Tree && cls.kind != Geom::DestructibleKind::Bush) {
            return R::NotATree;
        }
        if (branchOnly) {
            std::scoped_lock lock(mutex_);
            if (noBoughRefs_.contains(refId)) {
                return R::NotATree;  // its model has no boughs to take off: only a whole break works
            }
        }
        if (!execute) {
            return R::Queued;
        }

        {
            std::scoped_lock lock(mutex_);
            // A break that has not come back in 5 s is lost (its readback never answered): drop it, try again
            const auto now = std::chrono::steady_clock::now();
            bool       busy = false;
            for (auto it = asyncPendingJobs_.begin(); it != asyncPendingJobs_.end();) {
                if (it->second.refFormID != refId) {
                    ++it;
                } else if (!it->second.cutting && now - it->second.queuedAt > std::chrono::seconds(5)) {
                    spdlog::warn("DestructionController: break of ref=0x{:08X} never finished; dropped, trying again.", refId);
                    it = asyncPendingJobs_.erase(it);
                } else {
                    busy = true;
                    ++it;
                }
            }
            if (busy) {
                spdlog::info("API: ref=0x{:08X} is still breaking; request ignored.", refId);
                return R::Queued;
            }
            if (!branchOnly) {
                healthMap_.erase(refId);
            }
        }

        auto* obj3D = ref->Get3D();
        const Geom::Vec3 center = hitPoint ? *hitPoint
                                           : Geom::Vec3{ obj3D->worldBound.center.x, obj3D->worldBound.center.y, obj3D->worldBound.center.z };
        Geom::Vec3 dir{ 0.0f, 0.0f, -1.0f };
        if (hitDir) {
            dir = hitDir->Normalized({ 0.0f, 0.0f, -1.0f });
        } else if (auto* player = RE::PlayerCharacter::GetSingleton()) {
            const auto& pp = player->GetPosition();
            dir = (center - Geom::Vec3{ pp.x, pp.y, pp.z + 100.0f }).Normalized({ 0.0f, 0.0f, -1.0f });
        }
        const float scale = std::clamp(force, 0.0f, 10.0f) * settings.impulseMultiplier;

        spdlog::info("API: {} ref=0x{:08X} kind={} point={} force={:.2f}", branchOnly ? "BreakBranch" : "BreakRef", refId,
                     KindName(cls.kind), hitPoint ? "given" : "auto", force);
        if (branchOnly) {
            BeginFractureRef(ref, cls.kind, center, dir, scale, false, false, true, hitPoint == nullptr);
            return R::Queued;
        }
        // Big rocks never shatter whole (same rule as for hits): they get a chip
        const bool flakeRock = settings.rockFlakes && cls.kind == Geom::DestructibleKind::Rock &&
                               desc.diagonalExtent >= settings.rockFullShatterSize;
        BeginFractureRef(ref, cls.kind, center, dir, scale, flakeRock, false);
        return R::Queued;
    }

    bool DestructionController::ApiRestore(RE::TESObjectREFR* ref)
    {
        if (!ref) {
            return false;
        }
        const RE::FormID refId = ref->GetFormID();
        // A break still on its way is called off
        breakQueue_.EraseIf([&](const auto& job) { return job.refFormID == refId; });
        bool did = ForgetPendingJob(refId);
        Physics::ShardManager::GetSingleton().RemoveShardsForSourceRef(refId);
        {
            std::scoped_lock lock(mutex_);
            did = carvedRocks_.erase(refId) > 0 || did;
            healthMap_.erase(refId);
            did = dentMarks_.erase(refId) > 0 || did;
            dentReplay_.erase(refId);
            dentReplayFailed_.erase(refId);
        }
        ForgetBranches(refId);
        if (PersistenceStore::GetSingleton().IsDestroyed(refId)) {
            PersistenceStore::GetSingleton().RemoveRecord(refId);
            ref->Enable(false);
            did = true;
        }
        if (auto* o3 = ref->Get3D()) {
            o3->SetAppCulled(false);
        }
        spdlog::info("API: RestoreRef ref=0x{:08X} restored={}", refId, did);
        return did;
    }

    void DestructionController::ForgetBranches(RE::FormID refId)
    {
        Engine::PlantTrimmer::GetSingleton().Restore(refId);
        PersistenceStore::GetSingleton().RemoveBranchRecord(refId);
        std::scoped_lock lock(mutex_);
        branchSplits_.erase(refId);
    }

    int DestructionController::GetBrokenBranchCount(RE::FormID refId) const
    {
        BranchRecord rec{};
        return PersistenceStore::GetSingleton().GetBranchRecord(refId, rec) ? static_cast<int>(rec.broken.size()) : 0;
    }

    void DestructionController::TickBranchRebuilds(float deltaSeconds)
    {
        // Plants with saved lost boughs: whenever one is loaded without its stand-in (after loading a save or
        // re-entering the cell), build the stand-in again. A couple per second keeps the cost spread out.
        branchRebuildAccum_ += deltaSeconds;
        if (branchRebuildAccum_ < 1.0f) {
            return;
        }
        branchRebuildAccum_ = 0.0f;
        const auto records = PersistenceStore::GetSingleton().GetAllBranchRecords();
        int started = 0;
        for (const auto& rec : records) {
            if (started >= 2) {
                break;
            }
            auto* ref = RE::TESForm::LookupByID<RE::TESObjectREFR>(rec.refFormID);
            if (!ref || !ref->Get3D() || ref->IsDisabled() || !ref->GetParentCell() || !ref->GetParentCell()->IsAttached()) {
                continue;
            }
            if (Engine::PlantTrimmer::GetSingleton().IsApplied(rec.refFormID, ref->Get3D()) ||
                Physics::ShardManager::GetSingleton().HasCoreShardForRef(rec.refFormID)) {
                continue;
            }
            {
                std::scoped_lock lock(mutex_);
                const bool queued = branchSplitPending_.contains(rec.refFormID) ||
                                    std::any_of(asyncPendingJobs_.begin(), asyncPendingJobs_.end(),
                                                [&](const auto& kv) { return kv.second.refFormID == rec.refFormID; });
                if (queued) {
                    continue;
                }
            }
            const auto& c = ref->GetPosition();
            BeginFractureRef(ref, rec.kind, { c.x, c.y, c.z }, { 0.0f, 0.0f, -1.0f }, 1.0f, false, false, true, false, true);
            ++started;
        }
    }

    RE::TESObjectREFR* DestructionController::ApiFindAlongRay(const Geom::Vec3& from, const Geom::Vec3& to, Geom::Vec3* outHitPoint)
    {
        auto* player = RE::PlayerCharacter::GetSingleton();
        auto* cell = player ? player->GetParentCell() : nullptr;
        auto* world = cell ? cell->GetbhkWorld() : nullptr;
        if (!world) {
            return nullptr;
        }
        const Geom::Vec3 seg = to - from;
        const float      len = seg.Length();
        if (len < 1.0f) {
            return nullptr;
        }
        const Geom::Vec3 dir = seg / len;
        Geom::Vec3       start = from;
        // The first thing a ray meets may be the player's own arm or weapon, a flying
        // projectile or an actor; step past such hits and keep looking along the ray.
        for (int step = 0; step < 8; ++step) {
            if ((to - start).Dot(dir) < 1.0f) {
                return nullptr;
            }
            // Where the ray really stops: the first wall/ground/static on the game's LOS layer. The player,
            // actors and projectiles in the way are stepped over. Nothing past the stop is searched.
            Geom::Vec3 stop = to;
            {
                Geom::Vec3 bs = start;
                for (int k = 0; k < 6; ++k) {
                    Geom::Vec3         bp{};
                    RE::TESObjectREFR* br = nullptr;
                    if (!HitDetector::GetSingleton().CastBlocker(world, bs, to, bp, br)) {
                        break;
                    }
                    if (br && (br->IsPlayerRef() || br->As<RE::Actor>() || br->AsProjectile())) {
                        bs = bp + dir * 8.0f;
                        if ((to - bs).Dot(dir) < 1.0f) {
                            break;
                        }
                        continue;
                    }
                    stop = bp + dir * 6.0f;  // a little past the surface so the blocker itself can be hit
                    if ((stop - from).Dot(dir) > len) {
                        stop = to;
                    }
                    break;
                }
            }
            if ((stop - start).Dot(dir) < 1.0f) {
                return nullptr;
            }
            ImpactEvent probe{};
            bool        sphereHit = false;
            // includeAll: the sphere fallback also covers tree crowns, not only bushes
            if (!HitDetector::GetSingleton().CastWorldOrBushRay(world, player, start, stop, probe, 0.0f, false, false, &sphereHit, true)) {
                return nullptr;
            }
            RE::TESObjectREFR* ref = probe.targetRef;
            if (!ref && probe.targetShardBody) {
                // a plant/rock stand-in stands for its original reference
                std::uint64_t sid = 0;
                RE::FormID    owner = 0;
                auto&         sm = Physics::ShardManager::GetSingleton();
                if (sm.TryFindShardByRigidBody(probe.targetShardBody, sid) && sm.IsVisualOnly(sid, owner)) {
                    ref = RE::TESForm::LookupByID<RE::TESObjectREFR>(owner);
                }
            }
            const bool passThrough = ref && (ref->IsPlayerRef() || ref->As<RE::Actor>() || ref->AsProjectile());
            const bool usable = ref && !passThrough && !ref->IsDisabled() && !ref->IsMarkedForDeletion() &&
                                ClassifyReference(ref).destructible;
            if (usable) {
                if (outHitPoint) {
                    *outHitPoint = probe.hitPointWorld;
                }
                return ref;
            }
            // walls, ground and other solid things stop the ray; only movers and
            // collision-less plant bounds are looked past
            if (!passThrough && !sphereHit) {
                return nullptr;
            }
            const float along = std::max((probe.hitPointWorld - start).Dot(dir), 0.0f);
            start = start + dir * (along + 8.0f);
        }
        return nullptr;
    }

    void DestructionController::AddBrokenListener(FluggegecheimenAPI::BrokenCallback cb, void* userData)
    {
        if (!cb) {
            return;
        }
        std::scoped_lock lock(brokenListenersMutex_);
        brokenListeners_.emplace_back(cb, userData);
    }

    void DestructionController::RemoveBrokenListener(FluggegecheimenAPI::BrokenCallback cb, void* userData)
    {
        std::scoped_lock lock(brokenListenersMutex_);
        std::erase(brokenListeners_, std::make_pair(cb, userData));
    }

    void DestructionController::NotifyBroken(RE::FormID refId, Geom::DestructibleKind kind, bool branchOnly)
    {
        std::vector<std::pair<FluggegecheimenAPI::BrokenCallback, void*>> listeners;
        {
            std::scoped_lock lock(brokenListenersMutex_);
            listeners = brokenListeners_;
        }
        for (const auto& [cb, ud] : listeners) {
            cb(refId, static_cast<FluggegecheimenAPI::Kind>(kind), branchOnly, ud);
        }
        // Papyrus: RegisterForModEvent("FluggegecheimenCore_OnBroken", ...) -> (eventName, kind, branchOnly 0/1, the reference)
        if (auto* src = SKSE::GetModCallbackEventSource()) {
            SKSE::ModCallbackEvent ev{ "FluggegecheimenCore_OnBroken", KindName(kind), branchOnly ? 1.0f : 0.0f,
                                       RE::TESForm::LookupByID(refId) };
            src->SendEvent(&ev);
        }
    }
}
