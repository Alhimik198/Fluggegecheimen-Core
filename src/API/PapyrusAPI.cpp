// SPDX-License-Identifier: GPL-3.0-or-later
#include "API/PapyrusAPI.h"

#include "API/PluginAPI.h"
#include "Destruction/DestructionController.h"

namespace Fluggegecheimen::API
{
    namespace
    {
        constexpr std::string_view kScript = "FluggegecheimenCore";

        FluggegecheimenAPI::IV5* Api()
        {
            return static_cast<FluggegecheimenAPI::IV5*>(GetInterface(FluggegecheimenAPI::kInterfaceVersion5));
        }

        FluggegecheimenAPI::Element El(std::int32_t e) { return static_cast<FluggegecheimenAPI::Element>(e >= 0 && e <= 3 ? e : 0); }
        FluggegecheimenAPI::GearSlot Gs(std::int32_t g) { return static_cast<FluggegecheimenAPI::GearSlot>(g); }  // an unknown one is refused

        // Papyrus natives (not callable from tasklets) run on the main thread, so the ray is cast right here.
        float g_lastHit[3]{};

        RE::TESObjectREFR* BreakAlongRay(RE::StaticFunctionTag*, float x1, float y1, float z1, float x2, float y2, float z2,
                                         float force, bool branchOnly)
        {
            if (!Api()) {
                return nullptr;
            }
            return BreakAlongRayNow({ x1, y1, z1 }, { x2, y2, z2 }, force, branchOnly);
        }

        RE::TESObjectREFR* FindBreakableAlongRay(RE::StaticFunctionTag*, float x1, float y1, float z1, float x2, float y2, float z2)
        {
            auto* a = Api();
            if (!a) {
                return nullptr;
            }
            const float s[3]{ x1, y1, z1 };
            const float e[3]{ x2, y2, z2 };
            const std::uint32_t id = a->FindBreakableAlongRay(s, e, g_lastHit);
            return id ? RE::TESForm::LookupByID<RE::TESObjectREFR>(id) : nullptr;
        }

        std::vector<float> GetLastRayHitPoint(RE::StaticFunctionTag*)
        {
            return { g_lastHit[0], g_lastHit[1], g_lastHit[2] };
        }

        std::int32_t RestoreAll(RE::StaticFunctionTag*)
        {
            auto* a = Api();
            return a ? a->RestoreAll() : 0;
        }

        std::int32_t GetBrokenBranchCount(RE::StaticFunctionTag*, RE::TESObjectREFR* ref)
        {
            auto* a = Api();
            return (a && ref) ? a->GetBrokenBranchCount(ref->GetFormID()) : 0;
        }

        std::uint32_t Id(RE::TESObjectREFR* ref) { return ref ? ref->GetFormID() : 0; }

        std::int32_t GetVersion(RE::StaticFunctionTag*) { return static_cast<std::int32_t>(FluggegecheimenAPI::kInterfaceVersion5); }

        bool BreakRef(RE::StaticFunctionTag*, RE::TESObjectREFR* ref, float force)
        {
            auto* a = Api();
            return a && a->BreakRef(Id(ref), nullptr, nullptr, force) == FluggegecheimenAPI::Result::Queued;
        }

        bool BreakRefAt(RE::StaticFunctionTag*, RE::TESObjectREFR* ref, float x, float y, float z, float dx, float dy, float dz, float force)
        {
            const float p[3]{ x, y, z };
            const float d[3]{ dx, dy, dz };
            const bool hasDir = dx != 0.0f || dy != 0.0f || dz != 0.0f;
            auto* a = Api();
            return a && a->BreakRef(Id(ref), p, hasDir ? d : nullptr, force) == FluggegecheimenAPI::Result::Queued;
        }

        bool BreakBranch(RE::StaticFunctionTag*, RE::TESObjectREFR* ref, float force)
        {
            auto* a = Api();
            return a && a->BreakBranch(Id(ref), nullptr, nullptr, force) == FluggegecheimenAPI::Result::Queued;
        }

        bool BreakBranchAt(RE::StaticFunctionTag*, RE::TESObjectREFR* ref, float x, float y, float z, float force)
        {
            const float p[3]{ x, y, z };
            auto* a = Api();
            return a && a->BreakBranch(Id(ref), p, nullptr, force) == FluggegecheimenAPI::Result::Queued;
        }

        bool CanBreak(RE::StaticFunctionTag*, RE::TESObjectREFR* ref)
        {
            auto* a = Api();
            return a && a->CanBreak(Id(ref), nullptr, 0);
        }

        RE::BSFixedString GetBreakReason(RE::StaticFunctionTag*, RE::TESObjectREFR* ref)
        {
            char buf[64]{ "Unavailable" };
            if (auto* a = Api()) {
                a->CanBreak(Id(ref), buf, sizeof(buf));
            }
            return buf;
        }

        bool IsBroken(RE::StaticFunctionTag*, RE::TESObjectREFR* ref) { auto* a = Api(); return a && a->IsBroken(Id(ref)); }

        bool RestoreRef(RE::StaticFunctionTag*, RE::TESObjectREFR* ref) { auto* a = Api(); return a && a->RestoreRef(Id(ref)); }

        // ---- version 4 ----
        bool DentRef(RE::StaticFunctionTag*, RE::TESObjectREFR* ref, float radius, bool chips)
        {
            auto* a = Api();
            return a && a->DentRef(Id(ref), nullptr, nullptr, radius, chips) == FluggegecheimenAPI::Result::Queued;
        }

        bool DentRefAt(RE::StaticFunctionTag*, RE::TESObjectREFR* ref, float x, float y, float z, float dx, float dy, float dz, float radius, bool chips)
        {
            const float p[3]{ x, y, z };
            const float d[3]{ dx, dy, dz };
            const bool  hasDir = dx != 0.0f || dy != 0.0f || dz != 0.0f;
            auto*       a = Api();
            return a && a->DentRef(Id(ref), p, hasDir ? d : nullptr, radius, chips) == FluggegecheimenAPI::Result::Queued;
        }

        std::int32_t GetDentCount(RE::StaticFunctionTag*, RE::TESObjectREFR* ref) { auto* a = Api(); return a ? a->GetDentCount(Id(ref)) : 0; }

        bool ClearDents(RE::StaticFunctionTag*, RE::TESObjectREFR* ref) { auto* a = Api(); return a && a->ClearDents(Id(ref)); }

        // ---- version 3 ----
        bool DamageRef(RE::StaticFunctionTag*, RE::TESObjectREFR* ref, float damage, std::int32_t element)
        {
            auto* a = Api();
            return a && a->DamageRef(Id(ref), damage, El(element), nullptr, nullptr) == FluggegecheimenAPI::Result::Queued;
        }

        bool DamageRefAt(RE::StaticFunctionTag*, RE::TESObjectREFR* ref, float damage, std::int32_t element, float x, float y, float z)
        {
            const float p[3]{ x, y, z };
            auto* a = Api();
            return a && a->DamageRef(Id(ref), damage, El(element), p, nullptr) == FluggegecheimenAPI::Result::Queued;
        }

        float GetRefHealth(RE::StaticFunctionTag*, RE::TESObjectREFR* ref) { auto* a = Api(); return a ? a->GetRefHealth(Id(ref), nullptr) : -1.0f; }

        float GetRefMaxHealth(RE::StaticFunctionTag*, RE::TESObjectREFR* ref)
        {
            float m = -1.0f;
            if (auto* a = Api(); a && a->GetRefHealth(Id(ref), &m) < 0.0f) {
                m = -1.0f;
            }
            return m;
        }

        std::uint32_t ActorId(RE::Actor* actor) { return actor ? actor->GetFormID() : 0; }

        bool DamageGear(RE::StaticFunctionTag*, RE::Actor* actor, std::int32_t slot, float damage, std::int32_t element)
        {
            auto* a = Api();
            return a && a->DamageGear(ActorId(actor), Gs(slot), damage, El(element));
        }

        bool BreakGear(RE::StaticFunctionTag*, RE::Actor* actor, std::int32_t slot) { auto* a = Api(); return a && a->BreakGear(ActorId(actor), Gs(slot)); }

        bool RepairGear(RE::StaticFunctionTag*, RE::Actor* actor, std::int32_t slot) { auto* a = Api(); return a && a->RepairGear(ActorId(actor), Gs(slot)); }

        float GetGearDurability(RE::StaticFunctionTag*, RE::Actor* actor, std::int32_t slot)
        {
            auto* a = Api();
            return a ? a->GetGearDurability(ActorId(actor), Gs(slot), nullptr) : -1.0f;
        }

        float GetGearMaxDurability(RE::StaticFunctionTag*, RE::Actor* actor, std::int32_t slot)
        {
            float m = -1.0f;
            if (auto* a = Api(); a && a->GetGearDurability(ActorId(actor), Gs(slot), &m) < 0.0f) {
                m = -1.0f;
            }
            return m;
        }

        bool GetToggle(RE::StaticFunctionTag*, std::int32_t t)
        {
            auto* a = Api();
            return a && t >= 0 && t <= 6 && a->GetToggle(static_cast<FluggegecheimenAPI::Toggle>(t));
        }

        void SetToggle(RE::StaticFunctionTag*, std::int32_t t, bool on)
        {
            if (auto* a = Api(); a && t >= 0 && t <= 6) {
                a->SetToggle(static_cast<FluggegecheimenAPI::Toggle>(t), on);
            }
        }
    }

    bool RegisterPapyrus(RE::BSScript::IVirtualMachine* vm)
    {
        if (!vm) {
            return false;
        }
        vm->RegisterFunction("GetVersion", kScript, GetVersion);
        vm->RegisterFunction("BreakRef", kScript, BreakRef);
        vm->RegisterFunction("BreakRefAt", kScript, BreakRefAt);
        vm->RegisterFunction("BreakBranch", kScript, BreakBranch);
        vm->RegisterFunction("BreakBranchAt", kScript, BreakBranchAt);
        vm->RegisterFunction("CanBreak", kScript, CanBreak);
        vm->RegisterFunction("GetBreakReason", kScript, GetBreakReason);
        vm->RegisterFunction("IsBroken", kScript, IsBroken);
        vm->RegisterFunction("RestoreRef", kScript, RestoreRef);
        vm->RegisterFunction("BreakAlongRay", kScript, BreakAlongRay);
        vm->RegisterFunction("FindBreakableAlongRay", kScript, FindBreakableAlongRay);
        vm->RegisterFunction("GetLastRayHitPoint", kScript, GetLastRayHitPoint);
        vm->RegisterFunction("GetBrokenBranchCount", kScript, GetBrokenBranchCount);
        vm->RegisterFunction("RestoreAll", kScript, RestoreAll);
        vm->RegisterFunction("DamageRef", kScript, DamageRef);
        vm->RegisterFunction("DamageRefAt", kScript, DamageRefAt);
        vm->RegisterFunction("GetRefHealth", kScript, GetRefHealth);
        vm->RegisterFunction("GetRefMaxHealth", kScript, GetRefMaxHealth);
        vm->RegisterFunction("DamageGear", kScript, DamageGear);
        vm->RegisterFunction("BreakGear", kScript, BreakGear);
        vm->RegisterFunction("GetGearDurability", kScript, GetGearDurability);
        vm->RegisterFunction("GetGearMaxDurability", kScript, GetGearMaxDurability);
        vm->RegisterFunction("GetToggle", kScript, GetToggle);
        vm->RegisterFunction("SetToggle", kScript, SetToggle);
        vm->RegisterFunction("DentRef", kScript, DentRef);
        vm->RegisterFunction("DentRefAt", kScript, DentRefAt);
        vm->RegisterFunction("GetDentCount", kScript, GetDentCount);
        vm->RegisterFunction("ClearDents", kScript, ClearDents);
        vm->RegisterFunction("RepairGear", kScript, RepairGear);
        spdlog::info("API: Papyrus natives registered (script '{}').", kScript);
        return true;
    }
}
