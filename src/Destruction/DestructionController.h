#pragma once

#include <deque>

#include "Config/Config.h"
#include "Destruction/BreakQueue.h"
#include "Destruction/HitDetector.h"
#include "Destruction/ObjectClassifier.h"
#include "Geometry/BranchSplitter.h"
#include "Geometry/FracturePlanner.h"

#define FLUGGEGECHEIMEN_API_IMPL
#include "FluggegecheimenAPI.h"

#include <atomic>
#include <memory>
#include <chrono>
#include <cstdint>
#include <mutex>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace Fluggegecheimen
{
    struct PendingRefDestruction
    {
        RE::FormID             refFormID{ 0 };
        RE::FormID             cellFormID{ 0 };
        std::chrono::steady_clock::time_point queuedAt{ std::chrono::steady_clock::now() };
        bool cutting{ false };  // on the worker, which always answers: it may wait long, but is never lost
        Geom::DestructibleKind kind{ Geom::DestructibleKind::GenericProp };
        Geom::Vec3             hitPointLocal{};
        Geom::Vec3             hitDirLocal{};
        RE::NiTransform        refWorldTransform{};
        float                  impactForceScale{ 1.0f };
        std::uint64_t          seed{ 0 };
        bool                   flakeOnly{ false };       // knock flakes off a rock, leave the rock in place
        bool                   fallWhole{ false };       // its support broke: it falls in one piece
        bool                   mustGo{ false };          // its support broke: if it cannot be cut into pieces, it vanishes
        bool                   rockFullShatter{ false }; // final break of a flaked rock: plain shatter, no core
        bool                   branchOnly{ false };      // knock one bough off a tree/bush, the plant stays
        bool                   randomBranch{ false };    // branchOnly without a hit point: any bough
        bool                   branchRebuild{ false };   // rebuild a plant's saved lost boughs (no new break)
        bool                   dentOnly{ false };        // a dent in an object that stays (props; flakeOnly is set too)
        bool                   dentReplay{ false };      // press a saved dent again: nothing flies off, not recorded again
        bool                   dentChips{ true };        // small pieces fly off the dent
        float                  dentRadius{ 0.0f };       // 0 = from the settings
    };

    // A dent kept for an object (its own frame, unscaled), so it can be pressed again after the cell reloads
    struct DentMark
    {
        Geom::Vec3 point{};
        Geom::Vec3 dir{};
        float      radius{ 0.0f };
    };

    struct CrosshairTargetInfo
    {
        bool                   hasTarget{ false };
        bool                   zeroCollisionFallback{ false };
        RE::FormID             refFormID{ 0 };
        std::string            editorId;
        std::string            modelPath;
        std::uint8_t           formType{ 0 };
        Geom::DestructibleKind kind{ Geom::DestructibleKind::None };
        bool                   destructible{ false };
        std::string            reason;
        float                  diagonalExtent{ 0.0f };
        float                  currentHp{ 0.0f };
        float                  maxHp{ 0.0f };
        bool                   chipsOnly{ false };  // a big rock: only pieces come off
    };

    // A breakable (or blacklisted) object near the player, for the inspector overlay
    struct HighlightMark
    {
        RE::FormID   refFormID{ 0 };
        RE::NiPoint3 pos{};
        float        radius{ 0.0f };
        bool         breakable{ false };
    };

    class DestructionController
    {
    public:
        static DestructionController& GetSingleton();

        void OnDataLoaded();
        void OnPreLoadGame();
        void OnPostLoadGame();

        void ProcessImpact(const ImpactEvent& impact);
        void TickMainUpdate(float deltaSeconds);

        // Enforce persisted destroyed state when loading saves or entering loaded cells
        void ApplyPersistedBrokenInLoadedCells();

        // User-triggered maintenance & diagnostics from Settings UI
        void                 RestoreAllBrokenObjects();
        void                 ClearAllActiveShards();
        ClassificationResult ClassifyReference(RE::TESObjectREFR* ref, ObjectDescriptor* outDesc = nullptr) const;
        CrosshairTargetInfo  InspectCrosshairTarget() const;
        CrosshairTargetInfo  InspectRef(RE::TESObjectREFR* ref) const;
        // Inspector highlight: markers over breakable objects in range (refreshed on the main thread)
        void                            SetHighlightEnabled(bool on, bool showProtected = false, float range = 2500.0f);
        [[nodiscard]] bool              IsHighlightEnabled() const { return highlightEnabled_.load(); }
        [[nodiscard]] std::vector<HighlightMark> GetHighlightMarks() const;
        void                            SetSelectedRef(RE::FormID id) { selectedRef_.store(id); }
        // Public API (FluggegecheimenAPI.h / Papyrus). execute = false only validates (any thread);
        // execute = true must run on the main thread and starts the break.
        FluggegecheimenAPI::Result ApiBreak(RE::TESObjectREFR* ref, const Geom::Vec3* hitPoint, const Geom::Vec3* hitDir,
                                            float force, bool branchOnly, bool execute);
        bool                       ApiRestore(RE::TESObjectREFR* ref);  // main thread
        // Dents (API v4). ApiDent: main thread, ignores HP; radius 0 = from the settings.
        FluggegecheimenAPI::Result ApiDent(RE::TESObjectREFR* ref, const Geom::Vec3* hitPoint, const Geom::Vec3* hitDir, float radius, bool chips, bool execute);
        std::int32_t               GetDentCount(RE::FormID refId);
        bool                       ClearDents(RE::TESObjectREFR* ref);  // main thread: the object looks whole again
        // Co-save
        std::vector<std::pair<RE::FormID, std::vector<DentMark>>> SnapshotDents();
        void                                                    RestoreDents(std::vector<std::pair<RE::FormID, std::vector<DentMark>>>&& dents);
        [[nodiscard]] static bool DentsKind(Geom::DestructibleKind k) noexcept;
        // Worn gear chips (main thread): each mesh is in the frame worldTf, flies off along dirWorld
        std::size_t SpawnLooseChips(RE::TESObjectREFR* source, const RE::NiTransform& worldTf, std::vector<Geom::RawMesh>& meshes,
                                    const Geom::Vec3& dirWorld, float impulse);
        // First breakable object on the segment (havok + collision-less plants); main thread. Null if none.
        RE::TESObjectREFR*         ApiFindAlongRay(const Geom::Vec3& from, const Geom::Vec3& to, Geom::Vec3* outHitPoint);
        [[nodiscard]] int          GetBrokenBranchCount(RE::FormID refId) const;
        void AddBrokenListener(FluggegecheimenAPI::BrokenCallback cb, void* userData);
        void RemoveBrokenListener(FluggegecheimenAPI::BrokenCallback cb, void* userData);

        // Model path of the last breakable object that was hit (for the blacklist button)
        [[nodiscard]] std::string GetLastHitModel() const;

    private:
        DestructionController() = default;

        void CollectSupported(RE::TESObjectREFR* ref, std::vector<RE::TESObjectREFR*>& loose, std::vector<RE::TESObjectREFR*>& statics) const;
        // The intact, breakable post this sign hangs on (nullptr: not a sign, or nothing holds it)
        RE::TESObjectREFR* FindSignPost(RE::TESObjectREFR* sign, const RE::TESObjectREFR* ignore = nullptr) const;
        // The signs hanging on this post
        std::vector<RE::TESObjectREFR*> CollectHangingSigns(RE::TESObjectREFR* post) const;
        // Torches and candles that only this object holds up
        std::vector<RE::TESObjectREFR*> CollectHeldLights(RE::TESObjectREFR* support) const;
        // Fire, smoke and glow that are placed on this object as objects of their own
        std::vector<RE::TESObjectREFR*> CollectFlames(RE::TESObjectREFR* ref) const;
        // Takes an object away without pieces; it comes back like a broken one
        void                       RemoveQuietly(RE::TESObjectREFR* ref);
        void                       RemoveUnbreakable(RE::FormID refFormID);
        void                       RefreshHighlightMarks();
        static bool                ChipsOnly(const ClassificationResult& cls, const ObjectDescriptor& desc, const Settings& settings);
        std::atomic<bool>          highlightEnabled_{ false };
        std::atomic<bool>          highlightProtected_{ false };  // tint also what does not break
        std::atomic<float>         highlightRange_{ 2500.0f };
        std::atomic<RE::FormID>    selectedRef_{ 0 };
        bool                       highlightApplied_{ false };
        float                      highlightTimer_{ 0.0f };
        mutable std::mutex         highlightMutex_;
        std::vector<HighlightMark> highlightMarks_;

        mutable std::mutex lastHitMutex_;
        std::string        lastHitModel_;

        ObjectDescriptor BuildDescriptor(RE::TESObjectREFR* ref) const;
        void HandleRefImpact(const ImpactEvent& impact);
        void HandleShardImpact(const ImpactEvent& impact);

        void BeginFractureRef(
            RE::TESObjectREFR*     ref,
            Geom::DestructibleKind kind,
            const Geom::Vec3&      hitPointWorld,
            const Geom::Vec3&      hitDirWorld,
            float                  impactScale,
            bool                   flakeOnly = false,
            bool                   rockFullShatter = false,
            bool                   branchOnly = false,
            bool                   randomBranch = false,
            bool                   branchRebuild = false,
            const PendingRefDestruction* dentOpts = nullptr,
            bool                   mustGo = false,
            bool                   fallWhole = false);
        // What stood on or hung from a broken object: falls whole, breaks or (protected) stays. Returns 'f', 'b' or 's'.
        char LoseSupport(RE::TESObjectREFR* ref, RE::FormID supportID, bool isLight, bool isDecoration, bool fallsWhole);

        // Reads the object's mesh and breaks it, now or when the mesh arrives
        void StartFracture(PendingRefDestruction job);
        void StartQueuedFractures();
        bool ForgetPendingJob(RE::FormID refFormID);

        void NotifyBroken(RE::FormID refId, Geom::DestructibleKind kind, bool branchOnly);
        mutable std::mutex brokenListenersMutex_;
        std::vector<std::pair<FluggegecheimenAPI::BrokenCallback, void*>> brokenListeners_;

        void ExecuteFractureWithMesh(
            const PendingRefDestruction& job,
            const Geom::RawMesh&         mesh);

        // An object that has been cut on the worker, waiting for the main thread
        struct FinishedPlan
        {
            PendingRefDestruction           job;
            std::vector<Geom::PlannedShard> planned;
            float                           cutZ{ 0.0f };
            std::size_t                     triangles{ 0 };
            float                           planMs{ 0.0f };
            std::uint32_t                   generation{ 0 };
        };
        std::deque<FinishedPlan>   finishedPlans_;       // under mutex_
        std::atomic<std::uint32_t> planGeneration_{ 0 };  // bumped when all jobs are dropped

        void TickFinishedPlans();
        // Main thread: the object goes, its pieces come
        void FinishFracture(FinishedPlan plan);

        void ExecuteAsyncShardSplit(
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
            RE::NiNode*            sourceParent);

        std::size_t SpawnPlannedShards(
            ID3D11Device*                        device,
            RE::bhkWorld*                        bhkWorld,
            RE::TESObjectCELL*                   cell,
            RE::NiNode*                          parentNode,
            const RE::NiTransform&               worldTransform,
            std::vector<Geom::PlannedShard>&     planned,
            RE::FormID                           sourceRefFormID,
            Geom::DestructibleKind               kind,
            const Settings&                      settings,
            bool                                 isSubSplit,
            bool                                 wasCoreChunk,
            int                                  recursionDepth,
            int                                  chipCount,
            bool&                                outHasStump);

        void ApplyWobbleVisual(RE::TESObjectREFR* ref, const Geom::Vec3& dirWorld);
        void SpillContainerLoot(RE::TESObjectREFR* ref, const Geom::Vec3& dropCenter);
        void SpawnCategoryLoot(RE::TESObjectREFR* ref, Geom::DestructibleKind kind, Geom::ShardRole role, const Geom::Vec3& posWorld);
        void PlayBreakSoundAndEffects(RE::TESObjectREFR* ref, Geom::DestructibleKind kind, const Geom::Vec3& posWorld);

        struct RefHealthState
        {
            float currentHp{ 50.0f };
            float maxHp{ 50.0f };
            std::chrono::steady_clock::time_point lastHit{};  // the game's own hits only
            float                                 blowDamage{ 0.0f };  // strongest report of that blow so far
        };

        struct ActiveWobble
        {
            RE::FormID    refFormID{ 0 };
            RE::NiMatrix3 originalRotate{};
            Geom::Vec3    axisLocal{ 1.0f, 0.0f, 0.0f };
            float         elapsed{ 0.0f };
            float         duration{ 0.28f };
            float         amplitudeRad{ 0.035f };
        };

        mutable std::mutex mutex_;
        std::unordered_map<RE::FormID, RefHealthState> healthMap_;
        std::unordered_map<std::uint64_t, PendingRefDestruction> asyncPendingJobs_;
        BreakQueue<PendingRefDestruction>                        breakQueue_;  // main thread only
        bool                                                     loggedBacklog_{ false };

        // Rocks being chipped away: current carved mesh (source frame, already scaled) per reference
        struct CarvedRock
        {
            Geom::RawMesh mesh;
            int           carves{ 0 };
        };
        std::unordered_map<RE::FormID, CarvedRock> carvedRocks_;
        std::unordered_map<RE::FormID, std::vector<DentMark>> dentMarks_;  // saved; pressed again on reload
        std::unordered_map<RE::FormID, std::size_t>          dentReplay_; // next mark to press again per object
        std::unordered_map<RE::FormID, int>                  dentReplayFailed_;  // failed tries; after some the object stays whole until it reloads
        float                                                dentTick_{ 0.0f };
        void                                                 TickDentReplays(float dt);
        void                                       RevealCarvedRocks();

        // Branch split of each plant that lost boughs (from its original mesh), reused for every later bough
        struct BranchCache
        {
            std::shared_ptr<const Geom::BranchSplit> split;
            std::uint32_t                            meshSig{ 0 };
        };
        std::unordered_map<RE::FormID, BranchCache> branchSplits_;
        float                                       branchRebuildAccum_{ 0.0f };
        std::unordered_set<RE::FormID>              branchSplitPending_;  // split running on a worker thread
        // Splits per plant model (mesh signature + scale + settings), shared by every plant of that model
        std::unordered_map<std::uint64_t, std::shared_ptr<const Geom::BranchSplit>> modelSplits_;
        std::unordered_set<RE::FormID> noBoughRefs_;  // plants whose model splits into no boughs
        std::unordered_map<std::uint64_t, std::vector<std::pair<PendingRefDestruction, Geom::RawMesh>>> modelSplitWaiters_;
        std::atomic<std::uint32_t>                  loadGeneration_{ 0 };  // bumped on every load: stale results are dropped
        void                                        TickBranchRebuilds(float deltaSeconds);
        void                                        ForgetBranches(RE::FormID refId);
        std::vector<ActiveWobble> activeWobbles_;
        float respawnCheckAccum_{ 0.0f };
        std::uint64_t asyncJobSeq_{ 1 };

        // Discovered runtime vanilla reward/sound forms (never hardcoded blindly)
        RE::TESBoundObject*          firewoodForm_{ nullptr };
        RE::TESBoundObject*          stoneOrOreForm_{ nullptr };
        RE::BGSSoundDescriptorForm*  woodBreakSound_{ nullptr };
        RE::BGSSoundDescriptorForm*  stoneBreakSound_{ nullptr };
        RE::BGSSoundDescriptorForm*  potteryBreakSound_{ nullptr };
        bool                         formsDiscovered_{ false };
    };
}
