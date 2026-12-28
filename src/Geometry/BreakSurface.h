#pragma once

#include "Geometry/Math3D.h"

#include <cstdint>

namespace Fluggegecheimen::Geom
{
    enum class BreakStyle : std::uint8_t
    {
        Stone,    // uneven at every scale
        Wood,     // splinters, longer along the grain
        Pottery   // long sharp zigzags, hardly any grain
    };

    // The surface along which something breaks: a height field over the cutting plane. Both halves use the same one, so
    // they still fit together. amplitude 0 = the plane itself.
    struct BreakSurface
    {
        Plane         plane{};
        Vec3          u{ 1.0f, 0.0f, 0.0f };
        Vec3          v{ 0.0f, 1.0f, 0.0f };
        float         amplitude{ 0.0f };
        float         cell{ 1.0f };  // size of one tooth
        BreakStyle    style{ BreakStyle::Stone };
        std::uint32_t seed{ 1 };
        // Wood: direction of the grain within the plane (0: the break runs across the grain)
        float         grainU{ 0.0f };
        float         grainV{ 0.0f };
        float         grainInPlane{ 0.0f };

        BreakSurface() = default;
        BreakSurface(const Plane& cut, float height, float toothSize, BreakStyle breakStyle, const Vec3& grain, std::uint32_t noiseSeed) noexcept;

        // Between -amplitude and +amplitude
        [[nodiscard]] float Height(const Vec3& p) const noexcept;
        [[nodiscard]] float SignedDistance(const Vec3& p) const noexcept
        {
            return plane.SignedDistance(p) - (amplitude > 0.0f ? Height(p) : 0.0f);
        }
    };
}
