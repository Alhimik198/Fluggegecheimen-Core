#pragma once

#include "Geometry/RawMesh.h"

#include <vector>

namespace Fluggegecheimen::Geom
{
    // A few outer points of a piece (at most 26), for a collision shape that follows it. Empty when the piece is too flat
    // or mostly leaves: then a box does.
    // shell: Havok adds this much around the shape, so the points move in by it. minHalf: thinnest half size allowed.
    [[nodiscard]] std::vector<Vec3> HullPoints(const RawMesh& mesh, float shell, float minHalf);

    // The faces of the convex body around these points; normals point out, inside is negative. Empty if they lie in a plane.
    [[nodiscard]] std::vector<Plane> HullPlanes(const std::vector<Vec3>& points);

    // Centre of its volume
    [[nodiscard]] Vec3 HullCentroid(const std::vector<Vec3>& points, const std::vector<Plane>& planes);

    // How far the points reach from the origin along a direction
    [[nodiscard]] float HullReach(const std::vector<Vec3>& points, const Vec3& dir) noexcept;
}
