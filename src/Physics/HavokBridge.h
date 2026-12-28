#pragma once

#include "Geometry/Math3D.h"

#include <cstdint>
#include <vector>

namespace Fluggegecheimen::Physics
{
    struct alignas(16) HkpRigidBodyCinfo
    {
        std::uint32_t     collisionFilterInfo{ 0 };
        std::uint32_t     pad04{ 0 };
        const RE::hkpShape* shape{ nullptr };
        void*             localFrame{ nullptr };
        std::int8_t       collisionResponse{ 1 };
        std::uint8_t      pad19{ 0 };
        std::uint16_t     contactPointCallbackDelay{ 0xFFFF };
        std::uint32_t     pad1C{ 0 };
        RE::hkVector4     position{};
        RE::hkQuaternion  rotation{};
        RE::hkVector4     linearVelocity{};
        RE::hkVector4     angularVelocity{};
        RE::hkMatrix3     inertiaTensor{};
        RE::hkVector4     centerOfMass{};
        float             mass{ 10.0f };
        float             linearDamping{ 0.04f };
        float             angularDamping{ 0.08f };
        float             timeFactor{ 1.0f };
        float             gravityFactor{ 1.0f };
        float             friction{ 0.65f };
        float             rollingFrictionMultiplier{ 0.0f };
        float             restitution{ 0.22f };
        float             maxLinearVelocity{ 104.4f };
        float             maxAngularVelocity{ 31.57f };
        float             allowedPenetrationDepth{ -1.0f };
        std::uint8_t      motionType{ 3 };
        std::uint8_t      enableDeactivation{ 1 };
        std::int8_t       solverDeactivation{ 2 };
        std::int8_t       qualityType{ -1 };
        std::uint8_t      autoRemoveLevel{ 0 };
        std::uint8_t      responseModifierFlags{ 0 };
        std::int8_t       numShapeKeysInContactPointProperties{ 0 };
        std::uint8_t      forceCollideOntoPpu{ 0 };
        std::uint8_t      padD4[12]{};
    };
    static_assert(sizeof(HkpRigidBodyCinfo) == 0xE0);
    static_assert(offsetof(HkpRigidBodyCinfo, shape) == 0x08);
    static_assert(offsetof(HkpRigidBodyCinfo, position) == 0x20);
    static_assert(offsetof(HkpRigidBodyCinfo, inertiaTensor) == 0x60);
    static_assert(offsetof(HkpRigidBodyCinfo, mass) == 0xA0);
    static_assert(offsetof(HkpRigidBodyCinfo, motionType) == 0xCC);

    struct BodySpawnDesc
    {
        Geom::Vec3   worldPosSkyrim{};
        RE::NiMatrix3 worldRotSkyrim{};
        Geom::Vec3   halfExtentsSkyrim{ 5.0f, 5.0f, 5.0f };
        std::vector<Geom::Vec3> hull;  // points of a convex shape around the body's origin (Geom::HullPoints); empty = a box
        Geom::Vec3   linearVelocitySkyrim{};
        Geom::Vec3   angularVelocityRad{};
        float        massKg{ 10.0f };
        float        friction{ 0.65f };
        float        restitution{ 0.22f };
        bool         isStatic{ false };
        std::uint32_t collisionLayer{ 4 };  // kClutter by default
        std::uint16_t systemGroup{ 0 };
        bool          fullSize{ false };   // the collider is as big as the object (pieces get a smaller one: they start side by side)
        bool          continuous{ true };  // never skips through a thin floor; false for pieces that start inside something solid
    };

    struct SolidHit
    {
        Geom::Vec3 point{};
        Geom::Vec3 normal{};
        int        layer{ -1 };
        RE::FormID refFormID{ 0 };  // 0: landscape, or none of the game's objects
    };

    class HavokBridge
    {
    public:
        // Half the size of the collision box a piece really gets (smaller than the piece itself)
        static Geom::Vec3        ColliderHalfExtents(const BodySpawnDesc& desc);
        // For Geom::HullPoints, in game units: how much Havok adds around a convex shape, and the thinnest one it gets
        static float             HullShell();
        static float             HullMinHalf();
        // First floor, wall or other fixed surface between two points that stops pieces on pieceLayer; loose objects,
        // actors and the object ignoreRef are passed
        static bool              CastSolid(RE::bhkWorld* bhkWorld, const Geom::Vec3& from, const Geom::Vec3& to, std::uint32_t pieceLayer,
                                           RE::FormID ignoreRef, SolidHit& outHit);
        // Raises a new piece out of the floor, looking down from searchTopZ. Returns the lift; outHit = that floor.
        static float             LiftOutOfFloor(RE::bhkWorld* bhkWorld, BodySpawnDesc& desc, float searchTopZ, RE::FormID ignoreRef, SolidHit& outHit);
        static Geom::Vec3        GetBodyPosition(RE::bhkWorld* bhkWorld, const RE::hkpRigidBody* rb);
        // How far the piece's collision box reaches from its centre along a direction (a unit vector)
        static float             GetBodyReach(RE::bhkWorld* bhkWorld, const RE::hkpRigidBody* rb, const Geom::Vec3& pieceHalfExtents, const Geom::Vec3& dir);
        // Puts a body somewhere else, at rest. False: Havok was busy; the body leaves the world by itself soon, call again then.
        static bool              MoveBody(RE::bhkWorld* bhkWorld, RE::hkpRigidBody* rb, const Geom::Vec3& posSkyrim);
        static RE::hkpRigidBody* CreateRigidBody(const BodySpawnDesc& desc);
        static bool              AddRigidBodyToWorld(RE::bhkWorld* bhkWorld, RE::hkpRigidBody* rb);
        static bool              RemoveRigidBodyFromWorld(RE::bhkWorld* bhkWorld, RE::hkpRigidBody* rb);
        static void              ReleaseRigidBody(RE::hkpRigidBody*& rb);
        // (no game wrapper on our bodies: they live on their own layers instead, see below)

        // Own collision layers for pieces. Our bodies have no game wrapper (userData), so nothing that reads
        // it may ever touch them: the game's melee hit test (crash at SkyrimSE+6294B7) and Precision's attack
        // colliders (crash in Precision.dll) do not collide with these layers. Pieces still hit the world.
        static constexpr std::uint32_t kLayerPieces = 51;       // loose debris: world + each other, player walks through
        static constexpr std::uint32_t kLayerSolidPieces = 52;  // stumps, trunks, logs: also block the player
        static constexpr std::uint32_t kLayerPieceQuery = 53;   // our own rays: what a weapon ray sees + our pieces
        // Writes the layer masks into the game's collision filter (cheap if already in place). Main thread.
        static void              EnsurePieceLayers(RE::bhkWorld* lockWorld = nullptr);
        // The game's filter skips the layer masks when either side has system group 0: such a body or ray meets
        // everything (weapon swings, triggers, the player). So nothing of ours may ever keep group 0; group 1 is the landscape.
        static std::uint16_t     NewSystemGroup();
        static std::uint16_t     QuerySystemGroup();                    // for our own rays
        static std::uint16_t     RaySystemGroup(RE::Actor* shooter);    // the shooter's: the ray passes his own body
        // Wakes a body Havok put to sleep (pieces could stop mid-air right after spawning)
        static void              Activate(RE::bhkWorld* bhkWorld, RE::hkpRigidBody* rb);
        // Gives a piece a group of its own: from then on it meets its sibling pieces. Returns false if Havok was busy.
        static bool              LeaveSiblingGroup(RE::bhkWorld* bhkWorld, RE::hkpRigidBody* rb);

        static void              SyncRigidBodyToNode(
                                     RE::bhkWorld*           bhkWorld,
                                     const RE::hkpRigidBody* rb,
                                     RE::NiAVObject*         node,
                                     float                   scale = 1.0f,    // of the piece...
                                     float                   lowered = 0.0f); // ...and how far below its body it is shown
        static void              ApplyImpulse(RE::hkpRigidBody* rb, const Geom::Vec3& impulseWorld);
        // The box around an object's collision, in game units. False if it has none.
        static bool              GetCollisionBox(RE::TESObjectREFR* ref, Geom::Vec3& lo, Geom::Vec3& hi);
        static void              RemoveRefCollisionFromWorld(RE::TESObjectREFR* ref);

        static RE::hkQuaternion  NiMatrixToHkQuat(const RE::NiMatrix3& mat);
        static RE::NiMatrix3     HkQuatToNiMatrix(const RE::hkQuaternion& quat);
    };
}
