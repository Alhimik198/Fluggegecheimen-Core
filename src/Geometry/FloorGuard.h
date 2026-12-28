#pragma once

#include "Geometry/Math3D.h"

#include <algorithm>
#include <cmath>
#include <cstdint>

// Keeps pieces above thin floors (no engine types: unit-tested). The landscape is solid all the way down, but the
// floors of interiors are sheets of triangles: a piece that starts inside one, or crosses it, falls for ever.
namespace Fluggegecheimen::Geom
{
    // How far a rotated box reaches below its centre. rowZ = world Z part of the box's three axes.
    [[nodiscard]] inline float BoxReachDown(const Vec3& rowZ, const Vec3& halfExtents) noexcept
    {
        return std::abs(rowZ.x) * halfExtents.x + std::abs(rowZ.y) * halfExtents.y + std::abs(rowZ.z) * halfExtents.z;
    }

    // How far to raise a piece so that it starts on the floor instead of in it
    [[nodiscard]] inline float FloorLift(float centerZ, float reachDown, float floorZ) noexcept
    {
        constexpr float kGap = 0.5f;
        constexpr float kMaxLift = 80.0f;
        return std::clamp(floorZ + kGap - (centerZ - reachDown), 0.0f, kMaxLift);
    }

    // Where the search for the floor starts: just above the lowest point of the broken object. Higher up it would find
    // what stands on or next to the object, and raise the pieces onto that.
    [[nodiscard]] inline float FloorSearchTop(float lowestPieceZ) noexcept
    {
        constexpr float kDeepestSunk = 16.0f;  // objects are often placed a little into the floor
        return lowestPieceZ + kDeepestSunk;
    }

    // Can a piece whose layer meets the layers in layerMask be stopped by something on 'surfaceLayer'? If not, putting
    // it back only makes it fall through again.
    // Havok system groups as the game's filter reads them: 0 = the layer masks are skipped, 1 = the landscape.
    // The game hands out new groups from 10 up, so 9 is free for our rays.
    inline constexpr std::uint16_t kSpareSystemGroup = 9;
    [[nodiscard]] constexpr bool   UsableSystemGroup(std::uint16_t group) noexcept { return group > 1; }

    [[nodiscard]] inline bool LayerStops(std::uint64_t layerMask, std::uint32_t surfaceLayer) noexcept
    {
        return surfaceLayer < 64 && ((layerMask >> surfaceLayer) & 1u) != 0;
    }

    // How far a rotated box reaches from its centre along a direction. rowX/Y/Z: the world X, Y, Z parts of its axes.
    [[nodiscard]] inline float BoxReachAlong(const Vec3& rowX, const Vec3& rowY, const Vec3& rowZ, const Vec3& halfExtents, const Vec3& dir) noexcept
    {
        return BoxReachDown(rowX * dir.x + rowY * dir.y + rowZ * dir.z, halfExtents);
    }

    // Does a piece that crosses a surface come out of a solid it started in, rather than fall through a floor? Then it is let
    // go. Rays report either side of a face alike, so it shows in two ways: put back clear of the same surface before, it came
    // through again (a floor would have held it); or the same object is also just behind it, so that it lies within.
    [[nodiscard]] inline bool LeavesSolid(bool sameObjectAsBefore, const Vec3& normalBefore, const Vec3& normal, bool sameObjectBehind) noexcept
    {
        return sameObjectBehind || (sameObjectAsBefore && normalBefore.Dot(normal) > 0.7f);
    }

    // Where to put a piece whose centre went from 'from' through a surface: back on the side it came from. 'clearance' must
    // be how far the piece reaches towards the surface: any less and it is put back into it, and falls through again.
    [[nodiscard]] inline Vec3 BackThroughSurface(const Vec3& from, const Vec3& hitPoint, const Vec3& hitNormal, float clearance) noexcept
    {
        Vec3 n = hitNormal.Normalized({ 0.0f, 0.0f, 1.0f });
        if (n.Dot(from - hitPoint) < 0.0f) {
            n = n * -1.0f;
        }
        return hitPoint + n * clearance;
    }
}
