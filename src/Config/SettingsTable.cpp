#include "Config/SettingsTable.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <format>

namespace Fluggegecheimen
{
    namespace
    {
        using S = Settings;
        constexpr float kHp = 100000.0f;

        const SettingDef kTable[] = {
            { "General", "bEnabled", &S::enabled },
            { "General", "bEnableInInteriors", &S::enableInInteriors },
            { "General", "bEnableInExteriors", &S::enableInExteriors },
            { "General", "bPlayerOnly", &S::playerOnly },
            { "General", "bRecursiveShardBreaking", &S::recursiveShardBreaking },
            { "General", "iMaxRecursionDepth", &S::maxRecursionDepth, 0, 4 },
            { "General", "bOneHitBreak", &S::oneHitBreak },
            { "General", "bGameHitDetection", &S::gameHitDetection },
            { "General", "bSingleBranchOnHit", &S::singleBranchOnHit },

            { "Categories", "bDestroyTrees", &S::destroyTrees },
            { "Categories", "bDestroyBushes", &S::destroyBushes },
            { "Categories", "bDestroyRocks", &S::destroyRocks },
            { "Categories", "bDestroyFurniture", &S::destroyFurniture },
            { "Categories", "bDestroyContainers", &S::destroyContainers },
            { "Categories", "bDestroyClutter", &S::destroyClutter },
            { "Categories", "bDestroyGenericStatics", &S::destroyGenericStatics },
            { "Categories", "bDestroyFences", &S::destroyFences },
            { "Categories", "bDestroyCarts", &S::destroyCarts },
            { "Categories", "bDestroyHouseholdProps", &S::destroyHouseholdProps },
            { "Categories", "bDestroyLightsAndSigns", &S::destroyLightsAndSigns },
            { "Categories", "bDestroyNatureDebris", &S::destroyNatureDebris },
            { "Categories", "bDestroyDungeonProps", &S::destroyDungeonProps },
            { "Categories", "bDestroyStreetProps", &S::destroyStreetProps },
            { "Categories", "bDestroyWoodenParts", &S::destroyWoodenParts },
            { "Categories", "bDestroyWalkwaysAndWalls", &S::destroyWalkwaysAndWalls },
            { "Categories", "fHealthMultiplier", &S::healthMultiplier, 0.1f, 20 },
            { "Categories", "fTreeHP", &S::treeHP, 1, kHp },
            { "Categories", "fBushHP", &S::bushHP, 1, kHp },
            { "Categories", "fRockChipHP", &S::rockChipHP, 1, kHp },
            { "Categories", "fFurnitureHP", &S::furnitureHP, 1, kHp },
            { "Categories", "fContainerHP", &S::containerHP, 1, kHp },
            { "Categories", "fPotteryHP", &S::potteryHP, 1, kHp },
            { "Categories", "fGenericHP", &S::genericHP, 1, kHp },
            { "Categories", "fRockHealthMultiplier", &S::rockHealthMultiplier, 0.1f, 20 },
            { "Categories", "bHealthBySize", &S::healthBySize },
            { "Categories", "bBranchBreak", &S::branchBreak },
            { "Categories", "bTreeBranchesSink", &S::treeBranchesSink },
            { "Categories", "bDropSupportedItems", &S::dropSupportedItems },
            { "Categories", "bBreakSupportedStatics", &S::breakSupportedStatics },
            { "Categories", "bLightsBreakWithSupport", &S::lightsBreakWithSupport },
            { "Categories", "bSupportedObjectsFall", &S::supportedObjectsFall },
            { "Categories", "iMaxFallenObjects", &S::maxFallenObjects, 8, 256 },
            { "Categories", "fFallenObjectLifetimeSec", &S::fallenObjectLifetimeSec, 0, 86400 },
            { "Categories", "fPlantMinHeight", &S::plantMinHeight, 0, 1000 },
            { "Categories", "iMaxBranchPieces", &S::maxBranchPieces, 1, 48 },
            { "Categories", "fTreeBranchShare", &S::treeBranchShare, 0, 1 },

            { "Fracture", "iMinShards", &S::minShards, 2, 32 },
            { "Fracture", "iMaxShards", &S::maxShards, 2, 32 },
            { "Fracture", "iSubBreakShards", &S::subBreakShards, 2, 6 },
            { "Fracture", "iMaxShardTriangles", &S::maxShardTriangles, 250, 20000 },
            { "Fracture", "fCutJitter", &S::cutJitter, 0, 0.35f },
            { "Fracture", "fBreakRoughness", &S::breakRoughness, 0, 2 },
            { "Fracture", "fCapUVScale", &S::capUVScale, 0.001f, 0.5f },
            { "Fracture", "bEnableRockChipping", &S::enableRockChipping },
            { "Fracture", "iRockChipsPerHit", &S::rockChipsPerHit, 1, 8 },
            { "Fracture", "fRockChipSizeRatio", &S::rockChipSizeRatio, 0.10f, 0.45f },
            { "Fracture", "fRockFullShatterSize", &S::rockFullShatterSize, 20, 300 },
            { "Fracture", "bRockFlakes", &S::rockFlakes },
            { "Fracture", "bRockDents", &S::rockDents },
            { "Fracture", "bGroundDents", &S::groundDents },
            { "Fracture", "bPavingDents", &S::pavingDents },
            { "Fracture", "fGroundDentRadius", &S::groundDentRadius, 4, 80 },
            { "Fracture", "iGroundDentMax", &S::groundDentMax, 1, 500 },
            { "Fracture", "fRockFlakeSize", &S::rockFlakeSize, 4, 60 },

            { "Trees", "bLeaveTreeStump", &S::leaveTreeStump },
            { "Trees", "fTrunkToppleForce", &S::trunkToppleForce, 20, 1000 },
            { "Trees", "bChopFallenTrunkIntoLogs", &S::chopFallenTrunkIntoLogs },
            { "Trees", "bDropWoodLoot", &S::dropWoodLoot },
            { "Trees", "iWoodPerTrunk", &S::woodPerTrunk, 0, 20 },
            { "Trees", "iWoodPerLog", &S::woodPerLog, 0, 10 },

            { "Physics", "iMaxActiveShards", &S::maxActiveShards, 8, 512 },
            { "Physics", "iMaxShardsPerBreak", &S::maxShardsPerBreak, 2, 32 },
            { "Physics", "iMaxBreaksPerFrame", &S::maxBreaksPerFrame, 0, 64 },
            { "Physics", "fShardLifetimeSec", &S::shardLifetimeSec, 0, 600 },
            { "Physics", "fShardMassScale", &S::shardMassScale, 0.1f, 10 },
            { "Physics", "fImpulseMultiplier", &S::impulseMultiplier, 0.1f, 5 },
            { "Physics", "fExplosionImpulseMultiplier", &S::explosionImpulseMultiplier, 0.1f, 8 },
            { "Physics", "fShardRestitution", &S::shardRestitution, 0, 0.95f },
            { "Physics", "fShardFriction", &S::shardFriction, 0.05f, 1.5f },
            { "Physics", "bHitWobbleFeedback", &S::hitWobbleFeedback },
            { "Physics", "fShardSelfCollideDelay", &S::shardSelfCollideDelay, -1, 10 },
            { "Physics", "bDebrisPassThroughPlayer", &S::debrisPassThroughPlayer },

            { "Gameplay", "bDropRockLoot", &S::dropRockLoot },
            { "Gameplay", "bSpillContainerContents", &S::spillContainerContents },
            { "Gameplay", "bPlayEffectsAndSounds", &S::playEffectsAndSounds },
            { "Gameplay", "bPersistDestroyedAcrossSaves", &S::persistDestroyedAcrossSaves },
            { "Gameplay", "fRespawnDays", &S::respawnDays, 0, 365 },

            { "Filtering", "bProtectQuestRefs", &S::protectQuestRefs },
            { "Filtering", "bProtectNamedUniqueRefs", &S::protectNamedUniqueRefs },
            { "Filtering", "bProtectLoadDoors", &S::protectLoadDoors },
            { "Filtering", "bProtectPersistentRefs", &S::protectPersistentRefs },
            { "Filtering", "bProtectDisabledOrOwnedBed", &S::protectDisabledOrOwnedBed },
            { "Filtering", "fMaxObjectExtent", &S::maxObjectExtent, 100, 6000 },
            { "Filtering", "fMinObjectExtent", &S::minObjectExtent, 1, 200 },

            { "Elements", "bElementEffects", &S::elementEffects },
            { "Elements", "fBurnSeconds", &S::burnSeconds, 0, 60 },
            { "Elements", "fBurnDps", &S::burnDps, 0, 1000 },
            { "Elements", "fFrostBrittleSeconds", &S::frostBrittleSeconds, 0, 120 },
            { "Elements", "fFrostBrittleMult", &S::frostBrittleMult, 1, 10 },
            { "Elements", "bPropDents", &S::propDents },
            { "Elements", "fPropDentSize", &S::propDentSize, 1, 60 },
            { "Elements", "iPropDentMax", &S::propDentMax, 1, 64 },
            { "Elements", "bPropDentChips", &S::propDentChips },

            { "Gear", "bGearDamage", &S::gearDamage },
            { "Gear", "bGameGearDetection", &S::gameGearDetection },
            { "Gear", "bGearDamagePlayer", &S::gearDamagePlayer },
            { "Gear", "fGearDurability", &S::gearDurability, 1, kHp },
            { "Gear", "fGearDentSize", &S::gearDentSize, 0.25f, 3 },
            { "Gear", "bGearShatter", &S::gearShatter },

            { "Debug", "bDebugLog", &S::debugLog },

            { "UI", "iLanguage", &S::language, 0, 1 },
            { "UI", "iMenuVK", &S::menuVK, 0, 255, true },
            { "UI", "iBlacklistVK", &S::blacklistVK, 0, 255, true },
            { "UI", "bMenuRequireShift", &S::menuRequireShift, 0, 1, true },
            { "UI", "bMenuRequireCtrl", &S::menuRequireCtrl, 0, 1, true },
            { "UI", "bMenuRequireAlt", &S::menuRequireAlt, 0, 1, true },
        };
    }

    float SettingDef::Get(const Settings& s) const
    {
        return std::visit([&](auto m) { return static_cast<float>(s.*m); }, member);
    }

    void SettingDef::Set(Settings& s, float value) const
    {
        if (!std::isfinite(value)) {
            return;
        }
        if (const auto* b = std::get_if<bool Settings::*>(&member)) {
            s.*(*b) = value != 0.0f;
        } else if (const auto* i = std::get_if<int Settings::*>(&member)) {
            s.*(*i) = static_cast<int>(std::lround(std::clamp(value, minValue, maxValue)));
        } else if (const auto* f = std::get_if<float Settings::*>(&member)) {
            s.*(*f) = std::clamp(value, minValue, maxValue);
        }
    }

    std::string SettingDef::ToText(const Settings& s) const
    {
        if (const auto* b = std::get_if<bool Settings::*>(&member)) {
            return s.*(*b) ? "true" : "false";
        }
        if (const auto* i = std::get_if<int Settings::*>(&member)) {
            return std::to_string(s.*(*i));
        }
        return std::format("{}", s.*std::get<float Settings::*>(member));
    }

    std::span<const SettingDef> SettingsTable()
    {
        return kTable;
    }

    const SettingDef* FindSetting(std::string_view name)
    {
        const auto same = [&](const SettingDef& d) {
            const std::string_view n = d.name;
            return n.size() == name.size() && std::equal(n.begin(), n.end(), name.begin(), [](unsigned char a, unsigned char b) {
                       return std::tolower(a) == std::tolower(b);
                   });
        };
        const auto it = std::find_if(std::begin(kTable), std::end(kTable), same);
        return it == std::end(kTable) ? nullptr : it;
    }
}
