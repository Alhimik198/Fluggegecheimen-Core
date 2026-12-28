#include "Destruction/ElementEffects.h"

#include "Destruction/DestructionController.h"
#include "Destruction/HitDetector.h"

#include <spdlog/spdlog.h>

namespace Fluggegecheimen
{
    namespace ElementEffects
    {
        Element FromMagicItem(const RE::MagicItem* item)
        {
            if (!item) {
                return Element::None;
            }
            for (const auto* eff : item->effects) {
                auto* mgef = eff ? eff->baseEffect : nullptr;
                if (!mgef) {
                    continue;
                }
                switch (mgef->data.resistVariable) {
                case RE::ActorValue::kResistFire: return Element::Fire;
                case RE::ActorValue::kResistFrost: return Element::Frost;
                case RE::ActorValue::kResistShock: return Element::Shock;
                default: break;
                }
                if (mgef->HasKeywordString("MagicDamageFire")) return Element::Fire;
                if (mgef->HasKeywordString("MagicDamageFrost")) return Element::Frost;
                if (mgef->HasKeywordString("MagicDamageShock")) return Element::Shock;
            }
            return Element::None;
        }

        Element FromFormID(RE::FormID id)
        {
            auto* form = id ? RE::TESForm::LookupByID(id) : nullptr;
            if (!form) {
                return Element::None;
            }
            if (auto* mi = form->As<RE::MagicItem>()) {
                return FromMagicItem(mi);
            }
            if (auto* weap = form->As<RE::TESObjectWEAP>()) {
                return FromMagicItem(weap->formEnchanting);
            }
            return Element::None;
        }

        float DamageMultiplier(Element e, Geom::DestructibleKind kind) noexcept
        {
            using K = Geom::DestructibleKind;
            switch (e) {
            case Element::Fire:
                switch (kind) {
                case K::Bush: return 2.0f;
                case K::Tree:
                case K::Furniture:
                case K::Container: return 1.5f;
                case K::Pottery: return 0.8f;
                case K::Rock: return 0.3f;
                default: return 1.0f;
                }
            case Element::Frost:
                switch (kind) {
                case K::Pottery: return 1.5f;
                case K::Rock: return 1.2f;
                case K::Tree:
                case K::Bush: return 0.7f;
                default: return 1.0f;
                }
            case Element::Shock:
                switch (kind) {
                case K::Tree: return 1.75f;  // lightning splits trees
                case K::Rock:
                case K::Pottery: return 1.2f;
                case K::Bush: return 0.8f;
                default: return 1.0f;
                }
            default:
                return 1.0f;
            }
        }

        bool Ignites(Geom::DestructibleKind kind) noexcept
        {
            using K = Geom::DestructibleKind;
            return kind == K::Tree || kind == K::Bush || kind == K::Furniture || kind == K::Container;
        }

        const char* Name(Element e) noexcept
        {
            switch (e) {
            case Element::Fire: return "fire";
            case Element::Frost: return "frost";
            case Element::Shock: return "shock";
            default: return "none";
            }
        }
    }

    ElementTracker& ElementTracker::GetSingleton()
    {
        static ElementTracker& inst = *new ElementTracker();  // never destroyed: at exit the game and D3D are gone before our DLL
        return inst;
    }

    void ElementTracker::OnElementHit(RE::TESObjectREFR* ref, Geom::DestructibleKind kind, Element e, bool byPlayer, const Settings& s)
    {
        if (!ref || e == Element::None) {
            return;
        }
        const RE::FormID id = ref->GetFormID();
        std::scoped_lock lock(mutex_);
        if (e == Element::Fire && ElementEffects::Ignites(kind) && s.burnSeconds > 0.0f && s.burnDps > 0.0f) {
            auto& b = burning_[id];
            b.timeLeft = std::max(b.timeLeft, s.burnSeconds);
            b.byPlayer = b.byPlayer || byPlayer;
            brittle_.erase(id);  // fire thaws
        } else if (e == Element::Frost && s.frostBrittleSeconds > 0.0f) {
            brittle_[id] = s.frostBrittleSeconds;
            burning_.erase(id);  // frost puts the fire out
        }
    }

    float ElementTracker::BrittleFactor(RE::FormID refId, const Settings& s)
    {
        std::scoped_lock lock(mutex_);
        return brittle_.contains(refId) ? s.frostBrittleMult : 1.0f;
    }

    void ElementTracker::Tick(float dt)
    {
        struct Due
        {
            RE::FormID id;
            bool       byPlayer;
        };
        std::vector<Due> due;
        {
            std::scoped_lock lock(mutex_);
            for (auto it = brittle_.begin(); it != brittle_.end();) {
                it->second -= dt;
                it = it->second <= 0.0f ? brittle_.erase(it) : std::next(it);
            }
            for (auto it = burning_.begin(); it != burning_.end();) {
                auto& b = it->second;
                b.timeLeft -= dt;
                b.tickAcc += dt;
                if (b.tickAcc >= 0.5f) {
                    b.tickAcc = 0.0f;
                    due.push_back({ it->first, b.byPlayer });
                }
                it = b.timeLeft <= 0.0f ? burning_.erase(it) : std::next(it);
            }
        }
        if (due.empty()) {
            return;
        }
        const auto s = Config::GetSingleton().GetSettings();
        for (const auto& d : due) {
            auto* ref = RE::TESForm::LookupByID<RE::TESObjectREFR>(d.id);
            if (!ref || ref->IsDisabled() || ref->IsMarkedForDeletion() || !ref->Get3D()) {
                Forget(d.id);
                continue;
            }
            ImpactEvent ev{};
            ev.targetRef = ref;
            const auto& p = ref->GetPosition();
            ev.hitPointWorld = Geom::Vec3{ p.x, p.y, p.z + 20.0f };
            ev.hitDirWorld = Geom::Vec3{ 0.0f, 0.0f, -1.0f };
            ev.damage = s.burnDps * 0.5f;
            ev.isPlayerCause = d.byPlayer;
            ev.quiet = true;
            ev.viaApi = true;  // the burn follows a hit that was already accepted
            ev.source = "burn";
            DestructionController::GetSingleton().ProcessImpact(ev);
        }
    }

    void ElementTracker::Forget(RE::FormID refId)
    {
        std::scoped_lock lock(mutex_);
        burning_.erase(refId);
        brittle_.erase(refId);
    }

    void ElementTracker::Clear()
    {
        std::scoped_lock lock(mutex_);
        burning_.clear();
        brittle_.clear();
    }
}
