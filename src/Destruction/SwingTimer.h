// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "Geometry/Math3D.h"

#include <algorithm>
#include <optional>

namespace Fluggegecheimen
{
    // Shortest distance from a point to a blade (segment from the grip to the tip)
    [[nodiscard]] inline float DistanceToBlade(const Geom::Vec3& p, const Geom::Vec3& grip, const Geom::Vec3& tip)
    {
        const Geom::Vec3 along = tip - grip;
        const float      len2 = along.LengthSq();
        const float      t = len2 > 1e-6f ? std::clamp((p - grip).Dot(along) / len2, 0.0f, 1.0f) : 0.0f;
        return (p - (grip + along * t)).Length();
    }

    // When a swing lands. "weaponSwing" only says that the weapon starts to move: the blow counts when the blade gets
    // to the target, is as close as it will get, or the game itself deals its hit (HitFrame), whichever is first.
    class SwingTimer
    {
    public:
        enum class Strike { No, Touch, Closest, HitFrame, Timeout };

        static constexpr float kTouch = 12.0f;     // blade and target count as touching
        static constexpr float kApproach = 15.0f;  // the blade has really come nearer, not just wobbled
        static constexpr float kPassed = 5.0f;     // ...and is moving away again
        static constexpr float kSettle = 0.2f;     // a second event of the same swing (both graphs of the player send them)

        void Start(float timeout)
        {
            if (active_ || sinceStrike_ < kSettle) {
                return;  // the same swing again
            }
            active_ = true;
            age_ = 0.0f;
            timeout_ = timeout;
            Retarget();
        }

        void Cancel() { active_ = false; }
        // Another target: what was measured to the old one says nothing
        void Retarget() { farthest_ = nearest_ = -1.0f; }

        [[nodiscard]] bool  Active() const { return active_; }
        [[nodiscard]] float Age() const { return age_; }

        // Each frame; distance: blade to target, if both are known
        [[nodiscard]] Strike Step(float dt, std::optional<float> distance, bool hitFrame)
        {
            sinceStrike_ = std::min(sinceStrike_ + dt, 100.0f);
            if (!active_) {
                return Strike::No;
            }
            Strike result = Strike::No;
            if (hitFrame) {
                result = Strike::HitFrame;
            } else if (distance) {
                const float d = *distance;
                if (farthest_ < 0.0f) {
                    farthest_ = nearest_ = d;
                } else if (d > farthest_ && nearest_ > farthest_ - kApproach) {
                    farthest_ = nearest_ = d;  // still swinging back
                }
                nearest_ = std::min(nearest_, d);
                if (d <= kTouch) {
                    result = Strike::Touch;
                } else if (nearest_ <= farthest_ - kApproach && d >= nearest_ + kPassed) {
                    result = Strike::Closest;
                }
            }
            if (result == Strike::No && age_ >= timeout_) {
                result = Strike::Timeout;
            }
            age_ += dt;
            if (result != Strike::No) {
                active_ = false;
                sinceStrike_ = 0.0f;
            }
            return result;
        }

    private:
        bool  active_{ false };
        float age_{ 0.0f };
        float timeout_{ 0.5f };
        float farthest_{ -1.0f };
        float nearest_{ -1.0f };
        float sinceStrike_{ 100.0f };
    };
}
