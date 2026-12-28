// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <algorithm>
#include <cstddef>

namespace Fluggegecheimen::Geom
{
    // How large one dent in worn armour is. Units: 1 = 1.4 cm.
    enum class GearStuff
    {
        Heavy,  // plate and shields
        Light,  // leather, hide, chain
        Cloth
    };

    struct GearDent
    {
        float radius{ 0.0f };
        float depth{ 0.0f };
    };

    constexpr std::size_t kMaxGearMarks = 16;  // more would turn the whole piece into one crumpled surface

    // strength 0..1, scale: the user's setting
    inline GearDent GearDentFor(GearStuff stuff, bool limb, float strength, float scale)
    {
        strength = std::clamp(strength, 0.0f, 1.0f);
        // Leather gives way less visibly than plate, cloth hardly keeps a dent
        const float soft = stuff == GearStuff::Heavy ? 1.0f : stuff == GearStuff::Light ? 0.65f : 0.35f;
        GearDent    d{};
        d.radius = (limb ? 3.0f + 1.5f * strength : 4.5f + 3.5f * strength) * std::clamp(scale, 0.5f, 1.5f);
        d.depth = d.radius * (0.16f + 0.10f * strength) * soft * std::min(scale, 2.0f);
        return d;
    }

    // Overlapping dents never press the surface in deeper than this, however many there are
    inline float GearSinkLimit(GearStuff stuff, bool limb, float scale) { return GearDentFor(stuff, limb, 1.0f, scale).depth * 1.3f; }

    // From the blow alone: with little durability every scratch used to count as the strongest blow
    inline float GearBlowStrength(float damage) { return std::clamp(damage / 60.0f, 0.1f, 1.0f); }
}
