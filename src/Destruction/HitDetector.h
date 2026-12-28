#pragma once

#include "Destruction/BlowFilter.h"
#include "Destruction/SwingTimer.h"
#include "Destruction/ElementEffects.h"
#include "Geometry/Math3D.h"

#include <cstdint>
#include <atomic>
#include <mutex>
#include <unordered_map>

namespace Fluggegecheimen
{
    struct ImpactEvent
    {
        RE::TESObjectREFR* targetRef{ nullptr };
        RE::hkpRigidBody*  targetShardBody{ nullptr };
        Geom::Vec3         hitPointWorld{};
        Geom::Vec3         hitDirWorld{ 1.0f, 0.0f, 0.0f };
        float              damage{ 25.0f };
        bool               isExplosion{ false };
        bool               isPlayerCause{ false };
        bool               isNonLethalSpell{ false };
        const char*        source{ "?" };  // for the log: what produced this impact
        Element            element{ Element::None };
        bool               quiet{ false };
        bool               viaApi{ false };  // from another mod (DamageRef) or a consequence of one: passes bGameHitDetection=false  // no sound / wobble (burning ticks)
    };

    class HitDetector :
        public RE::BSTEventSink<RE::BSAnimationGraphEvent>,
        public RE::BSTEventSink<RE::TESHitEvent>,
        public RE::BSTEventSink<RE::TESSpellCastEvent>
    {
    public:
        static HitDetector& GetSingleton();

        void RegisterSinks();
        void PollMainUpdate(float deltaSeconds);
        void ResetTracking();

        [[nodiscard]] static Geom::Vec3 ComputePlayerAimDir(RE::PlayerCharacter* player) noexcept;

        bool FindZeroCollisionTargetAlongRay(
            RE::TESObjectREFR* rangeOrigin,
            const Geom::Vec3&  fromWorld,
            const Geom::Vec3&  toWorld,
            float              maxT,
            ImpactEvent&       outImpact,
            float              baseDamage,
            bool               isPlayerCause,
            bool               isExplosion,
            float*             outHitFrac = nullptr,
            bool               includeAllForDiagnostics = false);

        bool CastDownForGround(RE::bhkWorld* world, const Geom::Vec3& fromWorld, const Geom::Vec3& toWorld,
                               Geom::Vec3& outPt, int& outLayer, RE::TESObjectREFR*& outRef);
        // First solid thing along the segment on the game's own line-of-sight layer (walls, ground,
        // statics, actors): unaffected by other mods resetting our piece layers.
        bool CastBlocker(RE::bhkWorld* world, const Geom::Vec3& fromWorld, const Geom::Vec3& toWorld,
                         Geom::Vec3& outPt, RE::TESObjectREFR*& outRef);
        bool CastWorldOrBushRay(
            RE::bhkWorld*     world,
            RE::TESObjectREFR* rangeOrigin,
            const Geom::Vec3&  fromWorld,
            const Geom::Vec3&  toWorld,
            ImpactEvent&       outImpact,
            float              baseDamage,
            bool               isPlayerCause,
            bool               isExplosion,
            bool*              outUsedZeroCollision = nullptr,
            bool               includeAllForDiagnostics = false);

        RE::BSEventNotifyControl ProcessEvent(
            const RE::BSAnimationGraphEvent*                a_event,
            RE::BSTEventSource<RE::BSAnimationGraphEvent>* a_source) override;

        RE::BSEventNotifyControl ProcessEvent(
            const RE::TESHitEvent*                a_event,
            RE::BSTEventSource<RE::TESHitEvent>* a_source) override;

        RE::BSEventNotifyControl ProcessEvent(
            const RE::TESSpellCastEvent*                a_event,
            RE::BSTEventSource<RE::TESSpellCastEvent>* a_source) override;

    private:
        HitDetector() = default;

        // What the player's blow would meet now, along the view and a little around it
        struct MeleeAim
        {
            RE::bhkWorld* world{ nullptr };
            Geom::Vec3    aim{}, rayDir{};
            ImpactEvent   impact{};
            Geom::Vec3    point{};         // on the object, or on the ground in front of the player
            bool          object{ false };
            bool          ground{ false };
        };
        bool AimPlayerMelee(MeleeAim& out, bool strike);  // strike: rays that meet bare ground press a crater
        void TickPlayerSwings(float deltaSeconds);
        void PerformPlayerMeleeSweep();
        // The game says the player's weapon hit something: kept until it is clear what the swing was aimed at
        void OnGameMeleeHit(const ImpactEvent& hit);
        // How far from the aim (radians) the reported object was met; nothing if no ray around the aim meets it
        std::optional<float> OffAim(RE::TESObjectREFR* ref);
        // A crater in the landscape below a point (nothing if a road, floor or object lies there)
        bool DentGroundBelow(RE::bhkWorld* world, const Geom::Vec3& at, float up, float down, const Geom::Vec3& dir, float sizeFactor,
                             const char* source);
        void PerformShoutConeSweep(float forceMagnitude);
        void TrackAndSweepProjectiles(float deltaSeconds);
        bool CastSingleWorldRay(
            RE::bhkWorld*   world,
            const Geom::Vec3& fromWorld,
            const Geom::Vec3& toWorld,
            ImpactEvent&      outImpact,
            float             baseDamage,
            bool              isPlayerCause,
            bool              isExplosion,
            float*            outRawHitFrac = nullptr);

        struct TrackedProjectile
        {
            RE::FormID id{ 0 };
            Geom::Vec3 lastPos{};
            Geom::Vec3 lastVel{};
            float      damage{ 25.0f };
            bool       isPlayerCause{ false };
            Element    element{ Element::None };
        };

        std::mutex mutex_;
        bool       playerSinkAttached_{ false };
        bool       rayMetActor_{ false };  // main thread: a ray since the last reset ended at an actor
        // Animation events can arrive off the main thread: they only raise these, PollMainUpdate acts on them
        enum : std::uint32_t { kSwingRight = 1, kSwingLeft = 2, kSwingBash = 4, kSwingHitFrame = 8, kSwingEnd = 16 };
        std::atomic<std::uint32_t> pendingSwing_{ 0 };
        bool                       powerSwing_{ false };  // the running attack is a power attack
        std::atomic<bool> pendingProjWindow_{ false };
        float      explosionScanAccumulator_{ 0.0f };
        float      meleeCooldown_{ 0.0f };
        SwingTimer swings_[2];                    // main thread: right hand (and bashes), left hand
        bool       bashing_{ false };
        std::optional<Geom::Vec3> swingTarget_;   // where the running swing will land
        float      swingAimAge_{ 0.0f };
        BlowFilter blowFilter_;                   // main thread
        std::unordered_map<RE::FormID, ImpactEvent> gameHits_;  // the reports blowFilter_ still weighs
        float      activeProjWindowSec_{ 0.0f };
        float      projScanAccumulator_{ 0.0f };
        std::unordered_map<RE::FormID, TrackedProjectile> trackedProjectiles_;
        RE::FormID                                        lastProjectileCell_{ 0 };
        std::unordered_set<RE::FormID> seenExplosions_;
    };
}
