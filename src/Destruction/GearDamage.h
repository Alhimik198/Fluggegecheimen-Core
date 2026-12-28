#pragma once

#include "Destruction/ElementEffects.h"
#include "Geometry/Math3D.h"

#define FLUGGEGECHEIMEN_API_IMPL
#include "FluggegecheimenAPI.h"

#include <cstdint>
#include <mutex>
#include <unordered_map>
#include <vector>

namespace Fluggegecheimen
{
    // Worn armour and shields wear out from hits: every blow presses a dent where it landed (GearVisuals) and
    // sometimes knocks a small piece out. The item is never taken off; a piece worn through (durability 0)
    // keeps its look and takes no more marks. Off when Procedural Armor Destruction is installed.
    class GearDamage : public RE::BSTEventSink<RE::TESHitEvent>
    {
    public:
        static GearDamage& GetSingleton();

        void RegisterSinks();
        void Tick(float deltaSeconds);  // main thread
        void Clear();

        // API (main thread): wear on the piece worn in slot (BGSBipedObjectForm::BipedObjectSlot bits).
        // force = worn through at once. hitWorld/dirWorld: where and which way the blow went (null = anywhere on it).
        bool  ApplyWear(RE::Actor* actor, std::uint32_t slotBits, float damage, Element element, bool byPlayer, bool force,
                        const Geom::Vec3* hitWorld = nullptr, const Geom::Vec3* dirWorld = nullptr);
        // Something is worn in that slot and may take damage (settings, other mods)
        [[nodiscard]] bool CanWear(RE::Actor* actor, std::uint32_t slotBits) const;
        float GetDurability(RE::Actor* actor, std::uint32_t slotBits, float* outMax);
        bool  Repair(RE::Actor* actor, std::uint32_t slotBits);  // main thread: full durability, no dents
        void  AddListener(FluggegecheimenAPI::GearBrokenCallback cb, void* ud);
        void  RemoveListener(FluggegecheimenAPI::GearBrokenCallback cb, void* ud);

        // Co-save (PersistenceStore)
        void Save(SKSE::SerializationInterface* a_intfc);
        bool Load(SKSE::SerializationInterface* a_intfc, std::uint32_t type, std::uint32_t version);

        RE::BSEventNotifyControl ProcessEvent(const RE::TESHitEvent* a_event, RE::BSTEventSource<RE::TESHitEvent>*) override;

    private:
        struct Wear
        {
            float hp{ 0.0f };
            float maxHp{ 0.0f };
        };

        void  ApplyHit(RE::FormID actorId, RE::FormID causeId, RE::FormID weaponId, bool ranged, bool blocked, bool power, bool bash,
                       bool byPlayer);
        void  WornThrough(RE::Actor* actor, RE::TESObjectARMO* armo, std::uint32_t slotBits);
        float MaxDurability(RE::TESObjectARMO* armo, std::uint32_t slotBits) const;

        std::mutex                                                             listenersMutex_;
        std::vector<std::pair<FluggegecheimenAPI::GearBrokenCallback, void*>> listeners_;
        std::mutex                                                             mutex_;
        std::unordered_map<std::uint64_t, Wear>                                wear_;  // (actor << 32) | armour
        bool                                                                   registered_{ false };
        bool                                                                   otherModPresent_{ false };
    };
}
