#pragma once

#include "Geometry/BreakSurface.h"
#include "Geometry/Math3D.h"
#include "Geometry/RawMesh.h"

#include <vector>

namespace Fluggegecheimen::Geom
{
    struct SliceOptions
    {
        bool  generateCaps{ true };
        float capUVScale{ 0.025f };
        float planeEpsilon{ 1e-3f };
        float weldEpsilon{ 1e-2f };
        float interiorCapDarken{ 0.72f };
        bool  dropTinyCapIslands{ true };
        // Torn instead of ruler-straight breaks. roughness: height of the teeth in units, 0 = a flat cut
        float         roughness{ 0.0f };
        float         toothSize{ 6.0f };
        BreakStyle    style{ BreakStyle::Stone };
        Vec3          grain{ 0.0f, 0.0f, 1.0f };  // wood only
        std::uint32_t seed{ 1 };
        int           maxTriangles{ 4000 };  // per piece: the extra points of a torn break stay well below
    };

    struct SliceResult
    {
        RawMesh     front;  // SignedDistance >= 0
        RawMesh     back;   // SignedDistance <= 0
        bool        didSplit{ false };
        std::size_t capTriangles{ 0 };
    };

    class PlaneSlicer
    {
    public:
        [[nodiscard]] static SliceResult SliceMesh(
            const RawMesh&      mesh,
            const Plane&        plane,
            const SliceOptions& options = {});

        // Closes holes with an even rim, such as the bottom that rocks do not have. Returns how many.
        static std::size_t CloseHoles(RawMesh& mesh, const SliceOptions& options = {});

        // Rebase all vertices so the mesh centroid sits at local (0, 0, 0).
        // Returns the centroid offset in source local space.
        static Vec3 RebaseToCentroid(RawMesh& mesh);

        // Ear-clipping triangulation of a 2D simple polygon (CCW ordering expected).
        // Exposed publicly so unit tests can exercise concave and star-shaped cap contours.
        [[nodiscard]] static std::vector<std::uint32_t> TriangulatePolygon2D(
            const std::vector<Vec2>& polygon);
    };
}
