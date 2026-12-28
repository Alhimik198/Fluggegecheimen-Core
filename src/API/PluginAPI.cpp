// SPDX-License-Identifier: GPL-3.0-or-later
#include "API/PluginAPI.h"

#include "Config/SettingsTable.h"
#include "Engine/MeshExtractor.h"
#include "Physics/ShardManager.h"
#include "Plugin.h"

#include "Destruction/DestructionController.h"
#include "Destruction/PersistenceStore.h"
#include "Destruction/GearDamage.h"

#include <optional>

#include <cmath>
#include <cstring>

namespace Fluggegecheimen::API
{
    namespace
    {
        using R = FluggegecheimenAPI::Result;

        RE::TESObjectREFR* LookupRef(std::uint32_t id)
        {
            return id ? RE::TESForm::LookupByID<RE::TESObjectREFR>(id) : nullptr;
        }

        // Optional 3 floats of a caller: none, or all of them real numbers
        bool ValidOrNull(const float* v) { return !v || (std::isfinite(v[0]) && std::isfinite(v[1]) && std::isfinite(v[2])); }
        bool ValidSeg(const float* a, const float* b) { return a && b && ValidOrNull(a) && ValidOrNull(b); }

        R Queue(std::uint32_t refId, const float* p, const float* d, float force, bool branch)
        {
            if (!ValidOrNull(p) || !ValidOrNull(d) || !std::isfinite(force)) {
                return R::InvalidRef;
            }
            auto* ref = LookupRef(refId);
            std::optional<Geom::Vec3> pt, dir;
            if (p) pt = Geom::Vec3{ p[0], p[1], p[2] };
            if (d) dir = Geom::Vec3{ d[0], d[1], d[2] };
            const R check = DestructionController::GetSingleton().ApiBreak(ref, pt ? &*pt : nullptr, dir ? &*dir : nullptr, force, branch, false);
            if (check != R::Queued) {
                return check;
            }
            auto* tasks = SKSE::GetTaskInterface();
            if (!tasks) {
                return R::Disabled;
            }
            tasks->AddTask([refId, pt, dir, force, branch]() {
                if (auto* r = LookupRef(refId)) {
                    DestructionController::GetSingleton().ApiBreak(r, pt ? &*pt : nullptr, dir ? &*dir : nullptr, force, branch, true);
                }
            });
            return R::Queued;
        }

        // UTF-8 safe: never cuts a character in half
        template <std::size_t N>
        void CopyText(char (&dst)[N], std::string_view src)
        {
            std::size_t n = std::min(src.size(), N - 1);
            if (n < src.size()) {
                while (n > 0 && (static_cast<unsigned char>(src[n]) & 0xC0) == 0x80) {
                    --n;
                }
            }
            std::memcpy(dst, src.data(), n);
            dst[n] = '\0';
        }

        const std::vector<const SettingDef*>& ServedSettings()
        {
            static const std::vector<const SettingDef*> list = []() {
                std::vector<const SettingDef*> v;
                for (const auto& def : SettingsTable()) {
                    if (!def.panelOnly) {
                        v.push_back(&def);
                    }
                }
                return v;
            }();
            return list;
        }


        class Impl final : public FluggegecheimenAPI::IV6
        {
        public:
            std::uint32_t GetVersion() const override { return FluggegecheimenAPI::kInterfaceVersion; }

            R BreakRef(std::uint32_t id, const float* p, const float* d, float force) override { return Queue(id, p, d, force, false); }
            R BreakBranch(std::uint32_t id, const float* p, const float* d, float force) override { return Queue(id, p, d, force, true); }

            bool CanBreak(std::uint32_t id, char* buf, std::uint32_t size) override
            {
                auto* ref = LookupRef(id);
                std::string reason = "InvalidRef";
                bool ok = false;
                if (ref) {
                    const auto cls = DestructionController::GetSingleton().ClassifyReference(ref);
                    ok = cls.destructible;
                    reason = cls.reason;
                }
                if (buf && size > 0) {
                    const std::size_t n = std::min<std::size_t>(reason.size(), size - 1);
                    std::memcpy(buf, reason.data(), n);
                    buf[n] = '\0';
                }
                return ok;
            }

            bool IsBroken(std::uint32_t id) override { return PersistenceStore::GetSingleton().IsDestroyed(id); }

            bool RestoreRef(std::uint32_t id) override
            {
                if (!LookupRef(id)) {
                    return false;
                }
                if (auto* tasks = SKSE::GetTaskInterface()) {
                    tasks->AddTask([id]() { DestructionController::GetSingleton().ApiRestore(LookupRef(id)); });
                    return true;
                }
                return false;
            }

            R BreakAlongRay(const float* start, const float* end, float force, bool branch) override
            {
                if (IsPluginInactive()) {
                    return R::Disabled;
                }
                if (!ValidSeg(start, end)) {
                    return R::InvalidRef;
                }
                auto* tasks = SKSE::GetTaskInterface();
                if (!tasks) {
                    return R::Disabled;
                }
                const Geom::Vec3 a{ start[0], start[1], start[2] };
                const Geom::Vec3 b{ end[0], end[1], end[2] };
                tasks->AddTask([a, b, force, branch]() { BreakAlongRayNow(a, b, force, branch); });
                return R::Queued;
            }

            std::uint32_t FindBreakableAlongRay(const float* start, const float* end, float* outHit) override
            {
                if (IsPluginInactive() || !ValidSeg(start, end)) {
                    return 0;
                }
                Geom::Vec3 hit{};
                auto* ref = DestructionController::GetSingleton().ApiFindAlongRay({ start[0], start[1], start[2] }, { end[0], end[1], end[2] }, &hit);
                if (ref && outHit) {
                    outHit[0] = hit.x;
                    outHit[1] = hit.y;
                    outHit[2] = hit.z;
                }
                return ref ? ref->GetFormID() : 0;
            }

            std::int32_t GetBrokenBranchCount(std::uint32_t id) override
            {
                return DestructionController::GetSingleton().GetBrokenBranchCount(id);
            }

            std::int32_t RestoreAll() override
            {
                auto& ps = PersistenceStore::GetSingleton();
                const auto n = static_cast<std::int32_t>(ps.GetAllRecords().size() + ps.GetAllBranchRecords().size());
                if (auto* tasks = SKSE::GetTaskInterface()) {
                    tasks->AddTask([]() { DestructionController::GetSingleton().RestoreAllBrokenObjects(); });
                }
                return n;
            }

            void AddBrokenListener(FluggegecheimenAPI::BrokenCallback cb, void* ud) override
            {
                DestructionController::GetSingleton().AddBrokenListener(cb, ud);
            }
            void RemoveBrokenListener(FluggegecheimenAPI::BrokenCallback cb, void* ud) override
            {
                DestructionController::GetSingleton().RemoveBrokenListener(cb, ud);
            }

            // ---- IV3 ----
            R DamageRef(std::uint32_t id, float damage, FluggegecheimenAPI::Element el, const float* p, const float* d) override
            {
                if (IsPluginInactive() || !Config::GetSingleton().GetSettings().enabled) {
                    return R::Disabled;
                }
                auto* ref = LookupRef(id);
                if (!ref) {
                    return R::InvalidRef;
                }
                if (PersistenceStore::GetSingleton().IsDestroyed(id)) {
                    return R::AlreadyBroken;
                }
                if (!std::isfinite(damage) || damage <= 0.0f || !ValidOrNull(p) || !ValidOrNull(d)) {
                    return R::InvalidRef;
                }
                // The same refusals as BreakRef: not loaded, not breakable
                if (const R check = DestructionController::GetSingleton().ApiBreak(ref, nullptr, nullptr, 1.0f, false, false); check != R::Queued) {
                    return check;
                }
                std::optional<Geom::Vec3> pt, dir;
                if (p) pt = Geom::Vec3{ p[0], p[1], p[2] };
                if (d) dir = Geom::Vec3{ d[0], d[1], d[2] };
                auto* tasks = SKSE::GetTaskInterface();
                if (!tasks) {
                    return R::Disabled;
                }
                tasks->AddTask([id, damage, el, pt, dir]() {
                    auto* r = LookupRef(id);
                    if (!r || r->IsDisabled() || !r->Get3D()) {
                        return;
                    }
                    ImpactEvent ev{};
                    ev.targetRef = r;
                    const auto& pos = r->GetPosition();
                    ev.hitPointWorld = pt ? *pt : Geom::Vec3{ pos.x, pos.y, pos.z + 20.0f };
                    ev.hitDirWorld = dir ? dir->Normalized({ 0.0f, 0.0f, -1.0f }) : Geom::Vec3{ 0.0f, 0.0f, -1.0f };
                    ev.damage = damage;
                    ev.element = static_cast<Element>(el);
                    ev.viaApi = true;
                    ev.source = "API";
                    DestructionController::GetSingleton().ProcessImpact(ev);
                });
                return R::Queued;
            }

            float GetRefHealth(std::uint32_t id, float* outMax) override
            {
                auto* ref = LookupRef(id);
                if (!ref) {
                    return -1.0f;
                }
                const auto info = DestructionController::GetSingleton().InspectRef(ref);
                if (!info.destructible) {
                    return -1.0f;
                }
                if (outMax) {
                    *outMax = info.maxHp;
                }
                return info.currentHp;
            }

            // 0: no such slot (a caller's mistake must not wear out something else)
            static std::uint32_t SlotBits(FluggegecheimenAPI::GearSlot g)
            {
                using S = RE::BGSBipedObjectForm::BipedObjectSlot;
                switch (g) {
                case FluggegecheimenAPI::GearSlot::Head: return static_cast<std::uint32_t>(S::kHead);
                case FluggegecheimenAPI::GearSlot::Hands: return static_cast<std::uint32_t>(S::kHands);
                case FluggegecheimenAPI::GearSlot::Feet: return static_cast<std::uint32_t>(S::kFeet);
                case FluggegecheimenAPI::GearSlot::Shield: return static_cast<std::uint32_t>(S::kShield);
                case FluggegecheimenAPI::GearSlot::Body: return static_cast<std::uint32_t>(S::kBody);
                default: return 0;
                }
            }

            bool QueueGear(std::uint32_t actorId, FluggegecheimenAPI::GearSlot slot, float damage, FluggegecheimenAPI::Element el, bool force)
            {
                const auto s = Config::GetSingleton().GetSettings();
                const std::uint32_t bits = SlotBits(slot);
                if (IsPluginInactive() || !s.enabled || !s.gearDamage || !bits) {
                    return false;
                }
                auto* actor = actorId ? RE::TESForm::LookupByID<RE::Actor>(actorId) : nullptr;
                if (!GearDamage::GetSingleton().CanWear(actor, bits) || (!force && (!std::isfinite(damage) || damage <= 0.0f))) {
                    return false;
                }
                auto* tasks = SKSE::GetTaskInterface();
                if (!tasks) {
                    return false;
                }
                tasks->AddTask([actorId, bits, damage, el, force]() {
                    if (auto* a = RE::TESForm::LookupByID<RE::Actor>(actorId)) {
                        GearDamage::GetSingleton().ApplyWear(a, bits, damage, static_cast<Element>(el), false, force);
                    }
                });
                return true;
            }

            bool DamageGear(std::uint32_t actorId, FluggegecheimenAPI::GearSlot slot, float damage, FluggegecheimenAPI::Element el) override
            {
                return QueueGear(actorId, slot, damage, el, false);
            }

            bool BreakGear(std::uint32_t actorId, FluggegecheimenAPI::GearSlot slot) override
            {
                return QueueGear(actorId, slot, 0.0f, FluggegecheimenAPI::Element::None, true);
            }

            float GetGearDurability(std::uint32_t actorId, FluggegecheimenAPI::GearSlot slot, float* outMax) override
            {
                auto* actor = actorId ? RE::TESForm::LookupByID<RE::Actor>(actorId) : nullptr;
                const std::uint32_t bits = SlotBits(slot);
                return bits ? GearDamage::GetSingleton().GetDurability(actor, bits, outMax) : -1.0f;
            }

            void AddGearBrokenListener(FluggegecheimenAPI::GearBrokenCallback cb, void* ud) override { GearDamage::GetSingleton().AddListener(cb, ud); }
            void RemoveGearBrokenListener(FluggegecheimenAPI::GearBrokenCallback cb, void* ud) override { GearDamage::GetSingleton().RemoveListener(cb, ud); }

            static bool* Field(Settings& s, FluggegecheimenAPI::Toggle t)
            {
                using T = FluggegecheimenAPI::Toggle;
                switch (t) {
                case T::GameHitDetection: return &s.gameHitDetection;
                case T::ElementEffects: return &s.elementEffects;
                case T::GearDamage: return &s.gearDamage;
                case T::GameGearDetection: return &s.gameGearDetection;
                case T::GearDamagePlayer: return &s.gearDamagePlayer;
                case T::GearShatter: return &s.gearShatter;
                case T::PropDents: return &s.propDents;
                default: return nullptr;
                }
            }

            // ---- IV4 ----
            R DentRef(std::uint32_t id, const float* p, const float* d, float radius, bool chips) override
            {
                if (IsPluginInactive() || !Config::GetSingleton().GetSettings().enabled) {
                    return R::Disabled;
                }
                auto* ref = LookupRef(id);
                if (!ref || !ValidOrNull(p) || !ValidOrNull(d) || !std::isfinite(radius)) {
                    return R::InvalidRef;
                }
                if (const R check = DestructionController::GetSingleton().ApiDent(ref, nullptr, nullptr, radius, chips, false); check != R::Queued) {
                    return check;
                }
                std::optional<Geom::Vec3> pt, dir;
                if (p) pt = Geom::Vec3{ p[0], p[1], p[2] };
                if (d) dir = Geom::Vec3{ d[0], d[1], d[2] };
                auto* tasks = SKSE::GetTaskInterface();
                if (!tasks) {
                    return R::Disabled;
                }
                tasks->AddTask([id, pt, dir, radius, chips]() {
                    if (auto* r = LookupRef(id)) {
                        const auto res = DestructionController::GetSingleton().ApiDent(r, pt ? &*pt : nullptr, dir ? &*dir : nullptr, radius, chips, true);
                        if (res != R::Queued) {
                            spdlog::info("API: DentRef ref=0x{:08X} refused ({}).", id, static_cast<int>(res));
                        }
                    }
                });
                return R::Queued;
            }

            std::int32_t GetDentCount(std::uint32_t id) override { return DestructionController::GetSingleton().GetDentCount(id); }

            bool ClearDents(std::uint32_t id) override
            {
                if (!LookupRef(id)) {
                    return false;
                }
                if (auto* tasks = SKSE::GetTaskInterface()) {
                    tasks->AddTask([id]() { DestructionController::GetSingleton().ClearDents(LookupRef(id)); });
                    return true;
                }
                return false;
            }

            // ---- IV5 ----
            bool RepairGear(std::uint32_t actorId, FluggegecheimenAPI::GearSlot slot) override
            {
                const std::uint32_t bits = SlotBits(slot);
                auto* actor = actorId ? RE::TESForm::LookupByID<RE::Actor>(actorId) : nullptr;
                auto* tasks = SKSE::GetTaskInterface();
                if (!bits || IsPluginInactive() || !tasks || GearDamage::GetSingleton().GetDurability(actor, bits, nullptr) < 0.0f) {
                    return false;
                }
                tasks->AddTask([actorId, bits]() {
                    if (auto* a = RE::TESForm::LookupByID<RE::Actor>(actorId)) {
                        GearDamage::GetSingleton().Repair(a, bits);
                    }
                });
                return true;
            }

            // ---- IV6 ----
            std::uint32_t GetSettingCount() override { return static_cast<std::uint32_t>(ServedSettings().size()); }

            bool GetSettingInfo(std::uint32_t index, FluggegecheimenAPI::SettingInfo* out) override
            {
                if (!out || index >= ServedSettings().size()) {
                    return false;
                }
                static const Settings defaults{};
                const auto&           def = *ServedSettings()[index];
                out->name = def.name;
                out->section = def.section;
                out->type = static_cast<FluggegecheimenAPI::SettingType>(def.member.index());
                out->minValue = def.minValue;
                out->maxValue = def.maxValue;
                out->defaultValue = def.Get(defaults);
                return true;
            }

            bool GetSetting(const char* name, float* outValue) override
            {
                const auto* def = name ? FindSetting(name) : nullptr;
                if (!def || def->panelOnly || !outValue) {
                    return false;
                }
                *outValue = def->Get(Config::GetSingleton().GetSettings());
                return true;
            }

            bool SetSetting(const char* name, float value) override
            {
                if (!name || !Config::GetSingleton().SetValue(name, value)) {
                    return false;
                }
                ApplyLogLevel();
                return true;
            }

            bool SaveSettings() override
            {
                const bool ok = Config::GetSingleton().SaveChanged();
                if (!ok) {
                    spdlog::error("API: the ini could not be saved ({}).", Config::GetSingleton().GetIniPath().string());
                }
                return ok;
            }

            bool ReloadSettings() override
            {
                const bool ok = Config::GetSingleton().LoadFromDisk();
                ApplyLogLevel();
                return ok;
            }

            void ResetSettings() override
            {
                Config::GetSingleton().ResetValues();
                ApplyLogLevel();
                spdlog::info("API: settings reset to defaults.");
            }

            std::uint32_t GetCrosshairRef() override
            {
                return IsPluginInactive() ? 0 : DestructionController::GetSingleton().InspectCrosshairTarget().refFormID;
            }

            bool GetRefInfo(std::uint32_t id, FluggegecheimenAPI::RefInfo* out) override
            {
                auto* ref = LookupRef(id);
                if (!ref || !out || out->structSize < sizeof(FluggegecheimenAPI::RefInfo)) {
                    return false;
                }
                auto&      dc = DestructionController::GetSingleton();
                const auto info = dc.InspectRef(ref);
                *out = {};
                out->structSize = sizeof(FluggegecheimenAPI::RefInfo);
                out->refFormID = id;
                out->formType = info.formType;
                out->kind = static_cast<FluggegecheimenAPI::Kind>(info.kind);
                out->breakable = info.destructible;
                out->chipsOnly = info.chipsOnly;
                out->broken = PersistenceStore::GetSingleton().IsDestroyed(id);
                out->health = info.currentHp;
                out->maxHealth = info.maxHp;
                out->size = ref->Get3D() ? info.diagonalExtent : 0.0f;
                out->dents = dc.GetDentCount(id);
                out->lostBoughs = dc.GetBrokenBranchCount(id);
                CopyText(out->reason, info.reason);
                CopyText(out->editorID, info.editorId);
                CopyText(out->model, info.modelPath);
                if (const char* n = ref->GetDisplayFullName()) {
                    CopyText(out->name, n);
                }
                if (const auto* base = ref->GetBaseObject()) {
                    out->baseFormID = base->GetFormID();
                    if (const auto* file = base->GetFile(0)) {
                        CopyText(out->plugin, file->GetFilename());
                    }
                }
                return true;
            }

            void SetHighlight(std::uint32_t flags, float range) override
            {
                DestructionController::GetSingleton().SetHighlightEnabled(flags != 0 && !IsPluginInactive(),
                                                                          (flags & FluggegecheimenAPI::kHighlightProtected) != 0, range);
            }

            void SetSelectedRef(std::uint32_t id) override { DestructionController::GetSingleton().SetSelectedRef(id); }

            std::uint32_t GetHighlightMarks(FluggegecheimenAPI::HighlightMark* out, std::uint32_t capacity) override
            {
                if (!out) {
                    return 0;
                }
                const auto marks = DestructionController::GetSingleton().GetHighlightMarks();
                const auto n = std::min<std::size_t>(marks.size(), capacity);
                for (std::size_t i = 0; i < n; ++i) {
                    const auto& m = marks[i];
                    out[i] = { m.refFormID, { m.pos.x, m.pos.y, m.pos.z }, m.radius, m.breakable ? 1u : 0u };
                }
                return static_cast<std::uint32_t>(n);
            }

            bool AddExclusion(const char* model) override
            {
                const bool added = model && Config::GetSingleton().AddToBlacklist(model);
                spdlog::info("API: exclusion '{}' {}.", model ? model : "", added ? "added" : "not added (already there or empty)");
                return added;
            }

            bool RemoveExclusion(const char* model) override
            {
                const bool removed = model && Config::GetSingleton().RemoveFromBlacklist(model);
                spdlog::info("API: exclusion '{}' {}.", model ? model : "", removed ? "removed" : "not found");
                return removed;
            }

            std::uint32_t GetExclusionCount() override { return static_cast<std::uint32_t>(Config::GetSingleton().GetBlacklist().size()); }

            bool GetExclusion(std::uint32_t index, char* buf, std::uint32_t bufSize) override
            {
                const auto list = Config::GetSingleton().GetBlacklist();
                if (index >= list.size() || !buf || bufSize <= list[index].size()) {
                    return false;
                }
                std::memcpy(buf, list[index].c_str(), list[index].size() + 1);
                return true;
            }

            void GetStats(FluggegecheimenAPI::Stats* out) override
            {
                if (!out || out->structSize < sizeof(FluggegecheimenAPI::Stats)) {
                    return;
                }
                out->activePieces = static_cast<std::uint32_t>(Physics::ShardManager::GetSingleton().ActiveCount());
                out->stumps = static_cast<std::uint32_t>(Physics::ShardManager::GetSingleton().StumpCount());
                out->brokenObjects = static_cast<std::uint32_t>(PersistenceStore::GetSingleton().Count());
                out->cachedMeshes = static_cast<std::uint32_t>(Engine::MeshExtractor::GetSingleton().GetCachedCount());
            }

            void ClearPieces() override
            {
                if (auto* tasks = SKSE::GetTaskInterface()) {
                    tasks->AddTask([]() { DestructionController::GetSingleton().ClearAllActiveShards(); });
                }
            }

            bool GetToggle(FluggegecheimenAPI::Toggle t) override
            {
                auto s = Config::GetSingleton().GetSettings();
                const bool* f = Field(s, t);
                return f && *f;
            }

            void SetToggle(FluggegecheimenAPI::Toggle t, bool on) override
            {
                auto s = Config::GetSingleton().GetSettings();
                if (bool* f = Field(s, t)) {
                    *f = on;
                    Config::GetSingleton().SetSettings(s);
                    spdlog::info("API: switch {} set to {}.", static_cast<std::uint32_t>(t), on);
                }
            }
        };

        Impl g_impl;
    }

    RE::TESObjectREFR* BreakAlongRayNow(const Geom::Vec3& a, const Geom::Vec3& b, float force, bool branch)
    {
        auto&      dc = DestructionController::GetSingleton();
        Geom::Vec3 hit{};
        auto*      ref = dc.ApiFindAlongRay(a, b, &hit);
        if (!ref) {
            spdlog::info("API: BreakAlongRay found nothing breakable.");
            return nullptr;
        }
        const Geom::Vec3 dir = (b - a).Normalized({ 0.0f, 0.0f, -1.0f });
        auto r = dc.ApiBreak(ref, &hit, &dir, force, branch, false);
        if (r == FluggegecheimenAPI::Result::NotATree) {  // a bough asked for, the ray met something else: break it whole
            branch = false;
            r = dc.ApiBreak(ref, &hit, &dir, force, false, false);
        }
        if (r != FluggegecheimenAPI::Result::Queued) {
            spdlog::info("API: BreakAlongRay ref=0x{:08X} refused ({}).", ref->GetFormID(), static_cast<int>(r));
            return nullptr;
        }
        dc.ApiBreak(ref, &hit, &dir, force, branch, true);
        return ref;
    }

    void* GetInterface(std::uint32_t version)
    {
        if (IsPluginInactive()) {
            return nullptr;
        }
        if (version == 1) {
            return static_cast<FluggegecheimenAPI::IV1*>(&g_impl);
        }
        if (version == 2) {
            return static_cast<FluggegecheimenAPI::IV2*>(&g_impl);
        }
        if (version == 3) {
            return static_cast<FluggegecheimenAPI::IV3*>(&g_impl);
        }
        if (version == 4) {
            return static_cast<FluggegecheimenAPI::IV4*>(&g_impl);
        }
        if (version == 5) {
            return static_cast<FluggegecheimenAPI::IV5*>(&g_impl);
        }
        if (version == 6) {
            return static_cast<FluggegecheimenAPI::IV6*>(&g_impl);
        }
        spdlog::warn("API: unknown interface version {} requested.", version);
        return nullptr;
    }
}

extern "C" __declspec(dllexport) void* RequestPluginAPI(std::uint32_t version)
{
    return Fluggegecheimen::API::GetInterface(version);
}
