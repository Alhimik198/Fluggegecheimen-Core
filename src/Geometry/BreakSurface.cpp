#include "Geometry/BreakSurface.h"

namespace Fluggegecheimen::Geom
{
    namespace
    {
        float Lattice(std::int32_t x, std::int32_t y, std::uint32_t seed) noexcept
        {
            std::uint32_t h = static_cast<std::uint32_t>(x) * 374761393u + static_cast<std::uint32_t>(y) * 668265263u + seed * 2246822519u;
            h = (h ^ (h >> 13)) * 1274126177u;
            h ^= h >> 16;
            return static_cast<float>(h & 0xFFFFFFu) * (1.0f / 16777215.0f);
        }

        // 0..1. Straight lines between the lattice points on purpose: smoothed noise looks like dough, not like a break
        template <class Shape>
        float Noise(float x, float y, std::uint32_t seed, Shape shape) noexcept
        {
            const float fx = std::floor(std::clamp(x, -1e6f, 1e6f)), fy = std::floor(std::clamp(y, -1e6f, 1e6f));
            const auto  ix = static_cast<std::int32_t>(fx), iy = static_cast<std::int32_t>(fy);
            const float tx = std::clamp(x - fx, 0.0f, 1.0f), ty = std::clamp(y - fy, 0.0f, 1.0f);
            const float a = shape(Lattice(ix, iy, seed)), b = shape(Lattice(ix + 1, iy, seed));
            const float c = shape(Lattice(ix, iy + 1, seed)), d = shape(Lattice(ix + 1, iy + 1, seed));
            return (a + (b - a) * tx) * (1.0f - ty) + (c + (d - c) * tx) * ty;
        }
    }

    BreakSurface::BreakSurface(const Plane& cut, float height, float toothSize, BreakStyle breakStyle, const Vec3& grain, std::uint32_t noiseSeed) noexcept
        : plane(cut), amplitude(std::max(height, 0.0f)), cell(std::max(toothSize, 0.1f)), style(breakStyle), seed(noiseSeed)
    {
        BuildOrthonormalBasis(plane.normal, u, v);
        const float gu = grain.Dot(u), gv = grain.Dot(v);
        const float in = std::sqrt(gu * gu + gv * gv);
        if (style == BreakStyle::Wood && in > 0.05f) {
            grainU = gu / in;
            grainV = gv / in;
            grainInPlane = std::min(in, 1.0f);
        }
    }

    float BreakSurface::Height(const Vec3& p) const noexcept
    {
        float x = p.Dot(u) / cell, y = p.Dot(v) / cell;
        const auto even = [](float r) { return r; };
        float      h = 0.0f;  // 0..1
        float      scale = 1.0f;
        switch (style) {
        case BreakStyle::Wood: {
            if (grainInPlane > 0.0f) {
                // Split along the grain: ridges that run with it, and lower ones
                const float along = x * grainU + y * grainV;
                const float across = y * grainU - x * grainV;
                x = along / (1.0f + 3.0f * grainInPlane);
                y = across;
                scale = 1.0f - 0.45f * grainInPlane;
            }
            const auto splinter = [](float r) { return r * r; };  // a few stick out far
            h = 0.72f * Noise(x, y, seed, splinter) + 0.28f * Noise(x * 2.3f, y * 2.3f, seed + 17u, even);
            break;
        }
        case BreakStyle::Pottery:
            h = 0.8f * Noise(x, y, seed, even) + 0.2f * Noise(x * 3.1f, y * 3.1f, seed + 17u, even);
            break;
        default:
            h = 0.55f * Noise(x * 0.4f, y * 0.4f, seed, even) + 0.3f * Noise(x, y, seed + 17u, even) + 0.15f * Noise(x * 2.1f, y * 2.1f, seed + 41u, even);
            break;
        }
        return (h * 2.0f - 1.0f) * amplitude * scale;
    }
}
