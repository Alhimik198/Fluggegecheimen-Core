#pragma once

#include <cstdint>
#include <optional>

namespace Fluggegecheimen
{
    // One swing, one target (no engine types: unit-tested). The game reports a hit for everything a weapon passes
    // through, before or after our own blow lands: the shelf that was aimed at, but also the roof above it and the wall
    // beside it. What the blow itself met counts; the game's reports only help when it met nothing, and then only the
    // one nearest to the aim.
    class BlowFilter
    {
    public:
        // Our blow of a swing has landed; struck = on something that can break
        void OnLanded(bool struck)
        {
            sinceBlow_ = 0.0f;
            struck_ = struck;
            if (struck) {
                Clear();
            }
        }

        // The game reports a hit. offAim = angle from the aim. False: it belongs to a blow that has already had its target.
        bool Add(std::uint32_t refID, float offAim)
        {
            if (struck_ && sinceBlow_ < kSameSwing) {
                return false;
            }
            if (best_ == 0) {
                waited_ = 0.0f;
            }
            if (best_ == 0 || offAim < offAim_) {
                best_ = refID;
                offAim_ = offAim;
            }
            return true;
        }

        // Every frame, after the swings. Returns the reported object to strike, if it comes to that.
        std::optional<std::uint32_t> Step(float dt, bool swinging)
        {
            sinceBlow_ += dt;
            if (best_ == 0) {
                return std::nullopt;
            }
            waited_ += dt;
            const bool landed = sinceBlow_ < kSameSwing;  // and met nothing, or the report would be gone
            if (waited_ < (swinging && !landed ? kLongestSwing : kGather)) {
                return std::nullopt;
            }
            const auto id = best_;
            OnLanded(true);  // this was the target of the swing
            return id;
        }

        void Clear() { best_ = 0; }

    private:
        static constexpr float kSameSwing = 0.35f;     // reports came up to 0.16 s after the blow
        static constexpr float kLongestSwing = 0.7f;   // a swing always lands sooner
        static constexpr float kGather = 0.06f;        // the reports of one swing come over a few frames

        std::uint32_t best_{ 0 };
        float         offAim_{ 0.0f };
        float         waited_{ 0.0f };
        float         sinceBlow_{ 1e6f };
        bool          struck_{ false };
    };
}
