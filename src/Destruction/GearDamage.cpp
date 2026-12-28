#include "Destruction/GearDamage.h"

#include "Config/Config.h"
#include "Destruction/ElementEffects.h"
#include "Destruction/GearVisuals.h"
#include "Geometry/GearDentShape.h"

#include <spdlog/spdlog.h>

#include <random>

namespace Fluggegecheimen
{
    namespace
    {
        using Slot = RE::BGSBipedObjectForm::BipedObjectSlot;
        using Vec3 = Geom::Vec3;

        inline constexpr std::uint32_t kRecordWear = 'GWER';
        inline constexpr std::uint32_t kRecordMarks = 'GMRK';
        inline constexpr std::uint32_t kGearVersion = 1;

        Vec3 ToGeom(const RE::NiPoint3& p) { return { p.x, p.y, p.z }; }

        void Notify(const char* msg)
        {
            using func_t = void(const char*, const char*, bool);
            static REL::Relocation<func_t> func{ RELOCATION_ID(52050, 52933) };
            func(msg, nullptr, true);
        }

        FluggegecheimenAPI::GearSlot ToApiSlot(Slot s)
        {
            using G = FluggegecheimenAPI::GearSlot;
            switch (s) {
            case Slot::kHead: return G::Head;
            case Slot::kHands: return G::Hands;
            case Slot::kFeet: return G::Feet;
            case Slot::kShield: return G::Shield;
            default: return G::Body;
            }
        }

        const char* ApiSlotName(FluggegecheimenAPI::GearSlot g)
        {
            constexpr const char* names[]{ "Body", "Head", "Hands", "Feet", "Shield" };
            const auto i = static_cast<std::uint32_t>(g);
            return i < 5 ? names[i] : "Body";
        }

        const char* SlotName(Slot s, bool ru)
        {
            switch (s) {
            case Slot::kHead: return ru ? "Шлем" : "Helmet";
            case Slot::kHands: return ru ? "Перчатки" : "Gauntlets";
            case Slot::kFeet: return ru ? "Сапоги" : "Boots";
            case Slot::kShield: return ru ? "Щит" : "Shield";
            default: return ru ? "Броня" : "Armour";
            }
        }

        std::uint64_t Key(RE::FormID actor, RE::FormID armo) { return (static_cast<std::uint64_t>(actor) << 32) | armo; }

        std::mt19937& Rng()
        {
            static thread_local std::mt19937 rng{ std::random_device{}() };
            return rng;
        }

        // Many helmets cover the hair and not the head (the iron one: hair and circlet). A circlet alone is no helmet.
        RE::TESObjectARMO* WornPiece(RE::Actor* actor, Slot s)
        {
            auto* piece = actor->GetWornArmor(s);
            if (s == Slot::kHead && (!piece || !piece->GetPlayable())) {
                if (auto* helmet = actor->GetWornArmor(Slot::kHair)) {
                    return helmet;
                }
            }
            return piece;
        }

        // Hands and feet are held towards the attacker and would catch nearly every blow
        float AimWeight(Slot s) { return s == Slot::kHands || s == Slot::kFeet ? 1.8f : s == Slot::kHead ? 1.1f : 1.0f; }

        // Where the blow came from, close to the target. The attacker's weapon is only known by its grip, which is
        // nearest to the target's hands: go from there towards the middle of the target, so the body in between is hit.
        Vec3 ProbeOf(RE::Actor* target, RE::Actor* attacker, bool ranged, bool bash, bool blocked)
        {
            std::uniform_real_distribution<float> jitter(-1.0f, 1.0f);
            const Vec3  tpos = ToGeom(target->GetPosition());
            const float tall = std::clamp(target->GetHeight(), 60.0f, 400.0f);
            const float reach = blocked ? 90.0f : 40.0f;
            float       h = tall * std::uniform_real_distribution<float>(0.42f, 0.95f)(Rng());
            Vec3        from = attacker ? ToGeom(attacker->GetPosition()) - tpos : Vec3{ jitter(Rng()), jitter(Rng()), 0.0f };
            if (attacker && !ranged) {
                if (auto* root = attacker->Get3D()) {
                    if (auto* node = root->GetObjectByName(bash ? "SHIELD" : "WEAPON")) {
                        const Vec3 w = ToGeom(node->world.translate) - tpos;
                        if (w.Length() < 400.0f) {
                            from = w;
                            h = std::clamp(w.z + 18.0f * jitter(Rng()), tall * 0.12f, tall * 0.97f);
                        }
                    }
                }
            }
            from.z = 0.0f;
            const float dist = from.Length();
            from = from.Normalized({ 1.0f, 0.0f, 0.0f });
            const Vec3 side{ -from.y, from.x, 0.0f };
            return tpos + from * std::clamp(dist, 20.0f, reach) + side * (12.0f * jitter(Rng())) + Vec3{ 0.0f, 0.0f, h };
        }
    }

    GearDamage& GearDamage::GetSingleton()
    {
        static GearDamage& inst = *new GearDamage();  // never destroyed: at exit the game and D3D are gone before our DLL
        return inst;
    }

    void GearDamage::RegisterSinks()
    {
        if (registered_) {
            return;
        }
        registered_ = true;
        otherModPresent_ = REX::W32::GetModuleHandleW(L"ProceduralArmorDestruction.dll") != nullptr;
        if (otherModPresent_) {
            spdlog::info("GearDamage: Procedural Armor Destruction is installed; armour wear is left to it.");
            return;
        }
        if (auto* holder = RE::ScriptEventSourceHolder::GetSingleton()) {
            holder->AddEventSink<RE::TESHitEvent>(this);
        }
    }

    RE::BSEventNotifyControl GearDamage::ProcessEvent(const RE::TESHitEvent* a_event, RE::BSTEventSource<RE::TESHitEvent>*)
    {
        if (!a_event || !a_event->target || !a_event->cause) {
            return RE::BSEventNotifyControl::kContinue;
        }
        auto* target = a_event->target.get();
        if (!target || !target->Is(RE::FormType::ActorCharacter)) {
            return RE::BSEventNotifyControl::kContinue;
        }
        const auto s = Config::GetSingleton().GetSettings();
        if (!s.enabled || !s.gearDamage || !s.gameGearDetection) {
            return RE::BSEventNotifyControl::kContinue;
        }
        if (target->IsPlayerRef() && !s.gearDamagePlayer) {
            return RE::BSEventNotifyControl::kContinue;
        }
        const bool byPlayer = a_event->cause->IsPlayerRef();
        if (s.playerOnly && !byPlayer) {
            return RE::BSEventNotifyControl::kContinue;
        }
        const RE::FormID actorId = target->GetFormID();
        const RE::FormID causeId = a_event->cause->GetFormID();
        const RE::FormID weaponId = a_event->source;
        const bool       ranged = a_event->projectile != 0;
        const auto       flags = a_event->flags;
        const bool       blocked = flags.any(RE::TESHitEvent::Flag::kHitBlocked);
        const bool       power = flags.any(RE::TESHitEvent::Flag::kPowerAttack);
        const bool       bash = flags.any(RE::TESHitEvent::Flag::kBashAttack);
        if (auto* tasks = SKSE::GetTaskInterface()) {
            tasks->AddTask([this, actorId, causeId, weaponId, ranged, blocked, power, bash, byPlayer]() {
                ApplyHit(actorId, causeId, weaponId, ranged, blocked, power, bash, byPlayer);
            });
        }
        return RE::BSEventNotifyControl::kContinue;
    }

    void GearDamage::ApplyHit(RE::FormID actorId, RE::FormID causeId, RE::FormID weaponId, bool ranged, bool blocked, bool power, bool bash,
                              bool byPlayer)
    {
        auto* actor = RE::TESForm::LookupByID<RE::Actor>(actorId);
        if (!actor || actor->IsDisabled() || !actor->Get3D()) {
            return;
        }
        auto* attacker = RE::TESForm::LookupByID<RE::Actor>(causeId);

        // How hard the blow was
        float      dmg = 10.0f;
        auto*      src = weaponId ? RE::TESForm::LookupByID(weaponId) : nullptr;
        const auto element = ElementEffects::FromFormID(weaponId);
        if (auto* weap = src ? src->As<RE::TESObjectWEAP>() : nullptr) {
            dmg = std::max<float>(static_cast<float>(weap->attackDamage), 4.0f);
            if (weap->IsTwoHandedAxe() || weap->IsTwoHandedSword()) {
                dmg *= 1.3f;
            }
        } else if (src && src->As<RE::MagicItem>()) {
            dmg = 15.0f;
            ranged = true;
        }
        if (power) dmg *= 1.65f;
        if (bash) dmg *= 0.5f;

        // Which piece takes it and where: a block lands on the shield; otherwise the worn piece nearest to the
        // attacker's weapon (or to the side the shot came from)
        const Vec3 probe = ProbeOf(actor, attacker, ranged, bash, blocked);
        Slot       slot = Slot::kNone;
        Vec3       hit{};
        bool       haveHit = false;
        auto&      vis = GearVisuals::GetSingleton();
        if (blocked) {
            slot = Slot::kShield;
            if (auto* sh = actor->GetWornArmor(slot)) {
                float d = 0.0f;
                haveHit = vis.NearestPoint(actor, sh, probe, hit, d);
            }
        } else {
            float best = std::numeric_limits<float>::max();
            for (Slot s : { Slot::kBody, Slot::kHead, Slot::kHands, Slot::kFeet }) {
                auto* a = WornPiece(actor, s);
                if (!a || !a->GetPlayable()) {
                    continue;
                }
                Vec3  pt{};
                float d = 0.0f;
                if (vis.NearestPoint(actor, a, probe, pt, d) && d * AimWeight(s) < best) {
                    best = d * AimWeight(s);
                    slot = s;
                    hit = pt;
                    haveHit = true;
                }
            }
            if (!haveHit) {
                const int roll = std::uniform_int_distribution<int>(0, 99)(Rng());
                slot = roll < 55 ? Slot::kBody : roll < 75 ? Slot::kHead : roll < 88 ? Slot::kHands : Slot::kFeet;
                if (!WornPiece(actor, slot)) {
                    slot = Slot::kBody;
                }
            }
        }
        if (slot == Slot::kNone) {
            return;
        }
        Vec3 dir = haveHit ? (hit - probe) : (ToGeom(actor->GetPosition()) + Vec3{ 0.0f, 0.0f, 90.0f } - probe);
        dir = dir.Normalized({ 0.0f, 0.0f, -1.0f });
        ApplyWear(actor, static_cast<std::uint32_t>(slot), dmg, element, byPlayer, false, haveHit ? &hit : nullptr, &dir);
    }

    float GearDamage::MaxDurability(RE::TESObjectARMO* armo, std::uint32_t slotBits) const
    {
        const auto s = Config::GetSingleton().GetSettings();
        float      typeMul = 1.0f;
        switch (armo->GetArmorType()) {
        case RE::BGSBipedObjectForm::ArmorType::kHeavyArmor: typeMul = 1.5f; break;
        case RE::BGSBipedObjectForm::ArmorType::kClothing: typeMul = 0.4f; break;
        default: break;
        }
        if (static_cast<Slot>(slotBits) == Slot::kShield) {
            typeMul *= 1.3f;
        }
        return s.gearDurability * typeMul * (1.0f + std::max(0.0f, armo->GetArmorRating()) / 100.0f);
    }

    bool GearDamage::ApplyWear(RE::Actor* actor, std::uint32_t slotBits, float dmg, Element element, bool byPlayer, bool force,
                               const Vec3* hitWorld, const Vec3* dirWorld)
    {
        if (!CanWear(actor, slotBits)) {
            return false;
        }
        const auto s = Config::GetSingleton().GetSettings();
        auto*      armo = WornPiece(actor, static_cast<Slot>(slotBits));
        if (element == Element::Fire && armo->GetArmorType() != RE::BGSBipedObjectForm::ArmorType::kHeavyArmor) {
            dmg *= 1.5f;  // leather and cloth burn
        } else if (element == Element::Frost && armo->GetArmorType() == RE::BGSBipedObjectForm::ArmorType::kHeavyArmor) {
            dmg *= 1.2f;  // cold metal gets brittle
        }
        const float maxHp = MaxDurability(armo, slotBits);
        const auto  key = Key(actor->GetFormID(), armo->GetFormID());

        bool  wasWorn = false;
        bool  nowWorn = false;
        float before = 0.0f;
        {
            std::scoped_lock lock(mutex_);
            auto& w = wear_[key];
            if (w.maxHp <= 0.0f) {
                w.maxHp = maxHp;
                w.hp = maxHp;
            } else if (std::abs(w.maxHp - maxHp) > 0.01f) {
                w.hp = w.hp / w.maxHp * maxHp;
                w.maxHp = maxHp;
            }
            before = w.hp;
            wasWorn = w.hp <= 0.0f;
            if (!wasWorn) {
                w.hp = force ? 0.0f : std::max(0.0f, w.hp - std::max(dmg, 0.0f));
                nowWorn = w.hp <= 0.0f;
            }
        }
        if (wasWorn && force) {
            return true;  // broken through the API before
        }
        spdlog::debug("GearDamage: actor=0x{:08X} armo=0x{:08X} slot={} dmg={:.1f} {:.1f}->{} / {:.1f} player={}", actor->GetFormID(),
                      armo->GetFormID(), slotBits, dmg, before, wasWorn || nowWorn ? "0" : "more", maxHp, byPlayer);

        // The look: a dent where it landed, now and then a small piece knocked out
        auto& vis = GearVisuals::GetSingleton();
        const int strikes = force ? 3 : nowWorn ? 2 : 1;  // the blow that wears it through leaves one more dent
        for (int i = 0; i < strikes; ++i) {
            Vec3 pt{};
            bool have = (hitWorld && i == 0);
            if (have) {
                pt = *hitWorld;
            } else {
                have = vis.RandomPoint(actor, armo, pt);
            }
            if (!have) {
                break;
            }
            Vec3 dir = (dirWorld && i == 0) ? *dirWorld : (ToGeom(actor->GetPosition()) + Vec3{ 0.0f, 0.0f, 90.0f } - pt);
            const float strength = force ? 1.0f : Geom::GearBlowStrength(dmg);
            const bool  chips = s.gearShatter &&
                               (force || nowWorn || std::uniform_real_distribution<float>(0.0f, 1.0f)(Rng()) < 0.25f + 0.5f * strength);
            vis.Strike(actor, armo, pt, dir.Normalized({ 0.0f, 0.0f, -1.0f }), strength, chips);
        }
        if (nowWorn) {
            WornThrough(actor, armo, slotBits);
        }
        return true;
    }

    void GearDamage::WornThrough(RE::Actor* actor, RE::TESObjectARMO* armo, std::uint32_t slotBits)
    {
        const auto s = Config::GetSingleton().GetSettings();
        const auto slot = static_cast<Slot>(slotBits);
        spdlog::info("GearDamage: '{}' (0x{:08X}) of actor 0x{:08X} is worn through.", armo->GetName() ? armo->GetName() : "", armo->GetFormID(),
                     actor->GetFormID());
        if (actor->IsPlayerRef()) {
            const bool        ru = s.language == 1;
            const std::string msg = std::string(SlotName(slot, ru)) + (ru ? " изношен: " : " worn through: ") + (armo->GetName() ? armo->GetName() : "");
            Notify(msg.c_str());
        }
        std::vector<std::pair<FluggegecheimenAPI::GearBrokenCallback, void*>> ls;
        {
            std::scoped_lock lock(listenersMutex_);
            ls = listeners_;
        }
        const auto gs = ToApiSlot(slot);
        for (const auto& [cb, ud] : ls) {
            cb(actor->GetFormID(), armo->GetFormID(), gs, ud);
        }
        // Papyrus: RegisterForModEvent("FluggegecheimenCore_OnGearBroken", ...) -> (eventName, slot name, armour FormID, the actor)
        if (auto* src = SKSE::GetModCallbackEventSource()) {
            SKSE::ModCallbackEvent ev{ "FluggegecheimenCore_OnGearBroken", ApiSlotName(gs), static_cast<float>(armo->GetFormID()), actor };
            src->SendEvent(&ev);
        }
    }

    bool GearDamage::CanWear(RE::Actor* actor, std::uint32_t slotBits) const
    {
        const auto s = Config::GetSingleton().GetSettings();
        if (!actor || !slotBits || otherModPresent_ || !s.enabled || !s.gearDamage || (actor->IsPlayerRef() && !s.gearDamagePlayer)) {
            return false;
        }
        const auto* armo = WornPiece(actor, static_cast<Slot>(slotBits));
        return armo && armo->GetPlayable();
    }

    float GearDamage::GetDurability(RE::Actor* actor, std::uint32_t slotBits, float* outMax)
    {
        auto* armo = actor ? WornPiece(actor, static_cast<Slot>(slotBits)) : nullptr;
        if (!armo) {
            return -1.0f;
        }
        const float maxHp = MaxDurability(armo, slotBits);
        if (outMax) {
            *outMax = maxHp;
        }
        std::scoped_lock lock(mutex_);
        const auto it = wear_.find(Key(actor->GetFormID(), armo->GetFormID()));
        if (it == wear_.end() || it->second.maxHp <= 0.0f) {
            return maxHp;
        }
        return std::max(0.0f, it->second.hp / it->second.maxHp * maxHp);
    }

    bool GearDamage::Repair(RE::Actor* actor, std::uint32_t slotBits)
    {
        auto* armo = actor ? WornPiece(actor, static_cast<Slot>(slotBits)) : nullptr;
        if (!armo) {
            return false;
        }
        bool did = false;
        {
            std::scoped_lock lock(mutex_);
            did = wear_.erase(Key(actor->GetFormID(), armo->GetFormID())) > 0;
        }
        did = GearVisuals::GetSingleton().Repair(actor->GetFormID(), armo->GetFormID()) || did;
        spdlog::info("GearDamage: repaired armo=0x{:08X} of actor 0x{:08X} (was worn={}).", armo->GetFormID(), actor->GetFormID(), did);
        return did;
    }

    void GearDamage::AddListener(FluggegecheimenAPI::GearBrokenCallback cb, void* ud)
    {
        if (cb) {
            std::scoped_lock lock(listenersMutex_);
            listeners_.emplace_back(cb, ud);
        }
    }

    void GearDamage::RemoveListener(FluggegecheimenAPI::GearBrokenCallback cb, void* ud)
    {
        std::scoped_lock lock(listenersMutex_);
        std::erase(listeners_, std::make_pair(cb, ud));
    }

    void GearDamage::Tick(float dt)
    {
        GearVisuals::GetSingleton().Tick(dt);
    }

    void GearDamage::Clear()
    {
        {
            std::scoped_lock lock(mutex_);
            wear_.clear();
        }
        GearVisuals::GetSingleton().Clear();
    }

    // ---- co-save ------------------------------------------------------------------------------------------

    void GearDamage::Save(SKSE::SerializationInterface* a_intfc)
    {
        std::vector<std::pair<std::uint64_t, Wear>> wear;
        {
            std::scoped_lock lock(mutex_);
            wear.assign(wear_.begin(), wear_.end());
        }
        if (a_intfc->OpenRecord(kRecordWear, kGearVersion)) {
            const auto n = static_cast<std::uint32_t>(wear.size());
            a_intfc->WriteRecordData(&n, sizeof(n));
            for (const auto& [key, w] : wear) {
                const RE::FormID actor = static_cast<RE::FormID>(key >> 32), armo = static_cast<RE::FormID>(key & 0xFFFFFFFFu);
                a_intfc->WriteRecordData(&actor, sizeof(actor));
                a_intfc->WriteRecordData(&armo, sizeof(armo));
                a_intfc->WriteRecordData(&w.hp, sizeof(w.hp));
                a_intfc->WriteRecordData(&w.maxHp, sizeof(w.maxHp));
            }
        }
        const auto pieces = GearVisuals::GetSingleton().Snapshot();
        if (a_intfc->OpenRecord(kRecordMarks, kGearVersion)) {
            const auto n = static_cast<std::uint32_t>(pieces.size());
            a_intfc->WriteRecordData(&n, sizeof(n));
            for (const auto& p : pieces) {
                a_intfc->WriteRecordData(&p.actor, sizeof(p.actor));
                a_intfc->WriteRecordData(&p.armo, sizeof(p.armo));
                const auto m = static_cast<std::uint16_t>(p.marks.size());
                a_intfc->WriteRecordData(&m, sizeof(m));
                for (const auto& mk : p.marks) {
                    const float f[9]{ mk.center.x, mk.center.y, mk.center.z, mk.dir.x, mk.dir.y, mk.dir.z, mk.radius, mk.depth, mk.hole };
                    a_intfc->WriteRecordData(f, sizeof(f));
                    const std::uint8_t rigid = mk.rigid ? 1 : 0;
                    a_intfc->WriteRecordData(&rigid, sizeof(rigid));
                    const auto len = static_cast<std::uint16_t>(std::min<std::size_t>(mk.shape.size(), 255));
                    a_intfc->WriteRecordData(&len, sizeof(len));
                    if (len) {
                        a_intfc->WriteRecordData(mk.shape.data(), len);
                    }
                }
            }
        }
        spdlog::debug("GearDamage: saved wear of {} pieces, marks of {}.", wear.size(), pieces.size());
    }

    bool GearDamage::Load(SKSE::SerializationInterface* a_intfc, std::uint32_t type, std::uint32_t version)
    {
        if (version != kGearVersion || (type != kRecordWear && type != kRecordMarks)) {
            return false;
        }
        std::uint32_t n = 0;
        if (!a_intfc->ReadRecordData(&n, sizeof(n))) {
            return true;
        }
        if (type == kRecordWear) {
            std::scoped_lock lock(mutex_);
            for (std::uint32_t i = 0; i < n; ++i) {
                RE::FormID actor = 0, armo = 0;
                Wear       w{};
                if (!a_intfc->ReadRecordData(&actor, sizeof(actor)) || !a_intfc->ReadRecordData(&armo, sizeof(armo)) ||
                    !a_intfc->ReadRecordData(&w.hp, sizeof(w.hp)) || !a_intfc->ReadRecordData(&w.maxHp, sizeof(w.maxHp))) {
                    break;
                }
                RE::FormID na = 0, nb = 0;
                if (a_intfc->ResolveFormID(actor, na) && a_intfc->ResolveFormID(armo, nb) && na && nb) {
                    wear_[Key(na, nb)] = w;
                }
            }
            return true;
        }
        std::vector<GearVisuals::SavedPiece> pieces;
        for (std::uint32_t i = 0; i < n; ++i) {
            GearVisuals::SavedPiece p{};
            std::uint16_t           m = 0;
            if (!a_intfc->ReadRecordData(&p.actor, sizeof(p.actor)) || !a_intfc->ReadRecordData(&p.armo, sizeof(p.armo)) ||
                !a_intfc->ReadRecordData(&m, sizeof(m))) {
                break;
            }
            bool ok = true;
            for (std::uint16_t k = 0; k < m && ok; ++k) {
                float         f[9];
                std::uint8_t  rigid = 0;
                std::uint16_t len = 0;
                ok = a_intfc->ReadRecordData(f, sizeof(f)) && a_intfc->ReadRecordData(&rigid, sizeof(rigid)) && a_intfc->ReadRecordData(&len, sizeof(len));
                GearVisuals::Mark mk{};
                if (ok && len) {
                    mk.shape.resize(len);
                    ok = a_intfc->ReadRecordData(mk.shape.data(), len);
                }
                if (ok) {
                    mk.center = { f[0], f[1], f[2] };
                    mk.dir = { f[3], f[4], f[5] };
                    mk.radius = f[6];
                    mk.depth = f[7];
                    mk.hole = f[8];
                    mk.rigid = rigid != 0;
                    p.marks.push_back(std::move(mk));
                }
            }
            if (!ok) {
                break;
            }
            RE::FormID na = 0, nb = 0;
            if (a_intfc->ResolveFormID(p.actor, na) && a_intfc->ResolveFormID(p.armo, nb) && na && nb) {
                p.actor = na;
                p.armo = nb;
                pieces.push_back(std::move(p));
            }
        }
        GearVisuals::GetSingleton().Restore(std::move(pieces));
        return true;
    }
}
