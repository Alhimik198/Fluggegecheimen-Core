#pragma once

#include "Config/Config.h"
#include "Geometry/FracturePlanner.h"

#include <cstdint>
#include <mutex>
#include <unordered_map>

namespace Fluggegecheimen
{
    // Damage element of a hit: fire burns wood and plants, frost makes things brittle, lightning splits trees
    enum class Element : std::uint8_t
    {
        None = 0,
        Fire,
        Frost,
        Shock
    };

    namespace ElementEffects
    {
        // Element of a spell, scroll, enchantment, or a weapon's enchantment (None if it has no elemental effect)
        [[nodiscard]] Element FromMagicItem(const RE::MagicItem* item);
        [[nodiscard]] Element FromFormID(RE::FormID id);
        [[nodiscard]] float   DamageMultiplier(Element e, Geom::DestructibleKind kind) noexcept;
        [[nodiscard]] bool    Ignites(Geom::DestructibleKind kind) noexcept;
        [[nodiscard]] const char* Name(Element e) noexcept;
    }

    // Burning objects (fire keeps damaging them for a few seconds) and frost-brittle objects (extra damage)
    class ElementTracker
    {
    public:
        static ElementTracker& GetSingleton();

        void  OnElementHit(RE::TESObjectREFR* ref, Geom::DestructibleKind kind, Element e, bool byPlayer, const Settings& s);
        [[nodiscard]] float BrittleFactor(RE::FormID refId, const Settings& s);
        void  Tick(float deltaSeconds);  // main thread
        void  Forget(RE::FormID refId);
        void  Clear();

    private:
        struct Burn
        {
            float timeLeft{ 0.0f };
            float tickAcc{ 0.0f };
            bool  byPlayer{ false };
        };
        std::mutex                                   mutex_;
        std::unordered_map<RE::FormID, Burn>         burning_;
        std::unordered_map<RE::FormID, float>        brittle_;  // seconds left
    };
}
