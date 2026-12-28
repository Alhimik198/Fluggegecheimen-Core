#include "Geometry/ConvexHull.h"

namespace Fluggegecheimen::Geom
{
    namespace
    {
        AABB BoundsOf(const std::vector<Vec3>& points)
        {
            AABB box{};
            for (const auto& p : points) {
                box.Expand(p);
            }
            return box;
        }
    }

    std::vector<Vec3> HullPoints(const RawMesh& mesh, float shell, float minHalf)
    {
        std::vector<Vec3> all;
        std::size_t       leaves = 0;
        for (const auto& sm : mesh.submeshes) {
            if (sm.isFoliage || sm.alphaTest) {
                leaves += sm.vertices.size();
                continue;
            }
            for (const auto& v : sm.vertices) {
                if (v.pos.IsFinite()) {
                    all.push_back(v.pos);
                }
            }
        }
        if (all.size() < 4 || leaves > all.size()) {
            return {};
        }
        const AABB box = BoundsOf(all);
        const Vec3 he = box.HalfExtents(), mid = box.Center();
        if (std::min({ he.x, he.y, he.z }) < 0.05f) {
            return {};
        }

        // The outermost point in each of 26 directions, measured in the space where the box is a cube
        std::vector<Vec3> points;
        for (int x = -1; x <= 1; ++x) {
            for (int y = -1; y <= 1; ++y) {
                for (int z = -1; z <= 1; ++z) {
                    if (x == 0 && y == 0 && z == 0) {
                        continue;
                    }
                    const Vec3  dir{ static_cast<float>(x) / he.x, static_cast<float>(y) / he.y, static_cast<float>(z) / he.z };
                    const Vec3* best = &all.front();
                    float       bestDot = -std::numeric_limits<float>::max();
                    for (const auto& p : all) {
                        if (const float d = p.Dot(dir); d > bestDot) {
                            bestDot = d;
                            best = &p;
                        }
                    }
                    const float same = 0.02f * std::max({ he.x, he.y, he.z });
                    if (std::none_of(points.begin(), points.end(), [&](const Vec3& q) { return (q - *best).LengthSq() < same * same; })) {
                        points.push_back(*best);
                    }
                }
            }
        }
        const auto shrink = [&](float half) { return std::max(half - shell, std::max(minHalf - shell, 0.1f)) / half; };
        const Vec3 s{ shrink(he.x), shrink(he.y), shrink(he.z) };
        for (auto& p : points) {
            const Vec3 d = p - mid;
            p = mid + Vec3{ d.x * s.x, d.y * s.y, d.z * s.z };
        }
        if (HullPlanes(points).size() < 4) {
            return {};
        }
        return points;
    }

    std::vector<Plane> HullPlanes(const std::vector<Vec3>& points)
    {
        std::vector<Plane> planes;
        const float        size = BoundsOf(points).Diagonal();
        if (points.size() < 4 || !(size > 0.0f)) {
            return planes;
        }
        const float eps = size * 1e-4f;
        for (std::size_t i = 0; i < points.size(); ++i) {
            for (std::size_t j = i + 1; j < points.size(); ++j) {
                for (std::size_t k = j + 1; k < points.size(); ++k) {
                    const Vec3 n = (points[j] - points[i]).Cross(points[k] - points[i]);
                    if (n.LengthSq() < size * size * size * size * 1e-8f) {
                        continue;
                    }
                    Plane plane = Plane::FromPointNormal(points[i], n);
                    bool  above = false, below = false;
                    for (const auto& p : points) {
                        const float d = plane.SignedDistance(p);
                        above = above || d > eps;
                        below = below || d < -eps;
                        if (above && below) {
                            break;
                        }
                    }
                    if (above == below) {
                        if (!above) {
                            return {};  // all points in one plane
                        }
                        continue;
                    }
                    if (above) {
                        plane = { -plane.normal, -plane.d };
                    }
                    if (std::none_of(planes.begin(), planes.end(), [&](const Plane& q) {
                            return q.normal.Dot(plane.normal) > 0.9999f && std::abs(q.d - plane.d) < eps * 20.0f;
                        })) {
                        planes.push_back(plane);
                    }
                }
            }
        }
        return planes;
    }

    Vec3 HullCentroid(const std::vector<Vec3>& points, const std::vector<Plane>& planes)
    {
        const AABB    box = BoundsOf(points);
        const Vec3    size = box.HalfExtents() * 2.0f;
        constexpr int kSteps = 10;
        Vec3          sum{};
        int           n = 0;
        for (int x = 0; x < kSteps; ++x) {
            for (int y = 0; y < kSteps; ++y) {
                for (int z = 0; z < kSteps; ++z) {
                    const Vec3 p = box.min + Vec3{ size.x * (static_cast<float>(x) + 0.5f) / kSteps, size.y * (static_cast<float>(y) + 0.5f) / kSteps,
                                                   size.z * (static_cast<float>(z) + 0.5f) / kSteps };
                    if (std::all_of(planes.begin(), planes.end(), [&](const Plane& f) { return f.SignedDistance(p) <= 0.0f; })) {
                        sum += p;
                        ++n;
                    }
                }
            }
        }
        return n > 0 ? sum / static_cast<float>(n) : box.Center();
    }

    float HullReach(const std::vector<Vec3>& points, const Vec3& dir) noexcept
    {
        float reach = 0.0f;
        for (const auto& p : points) {
            reach = std::max(reach, p.Dot(dir));
        }
        return reach;
    }
}
