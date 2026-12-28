#include "Destruction/ObjectClassifier.h"
#include "Destruction/StructureGroups.h"

#include <algorithm>
#include <cctype>
#include <sstream>

namespace Fluggegecheimen
{
    namespace
    {
        std::string ToLower(std::string_view sv)
        {
            std::string out{ sv };
            for (char& ch : out) {
                ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
            }
            return out;
        }

        // Like find(), but "urn" inside "furniture" is not an urn
        // Short words turn up inside others: "ore" in claymore and forest, "urn" in furniture, "rock" in ravenrock
        bool IsPartOfAnotherWord(std::string_view text, std::string_view token, std::size_t pos)
        {
            if (token == "ore") {
                // Too common for a list: a word of its own (oreiron) or of a vein (mineoreiron). Ingots lie in the folder "ore".
                const auto before = text.substr(0, pos);
                const bool starts = before.empty() || before.back() < 'a' || before.back() > 'z';
                return !(starts || before.ends_with("mine") || before.ends_with("stalhrim")) || text.substr(pos + 3).starts_with("\\");
            }
            struct Trap
            {
                std::string_view token, word;
            };
            static constexpr Trap kTraps[] = {
                { "urn", "furnitur" }, { "urn", "burn" }, { "urn", "turn" }, { "urn", "journ" }, { "urn", "churn" },
                { "pot", "potato" }, { "pot", "potema" }, { "pot", "apoth" }, { "pot", "apotentacle" }, { "pot", "spotlight" },
                { "pine", "spine" }, { "pine", "pinella" }, { "tree", "street" }, { "bush", "ambush" },
                { "briar", "blackbriar" }, { "briar", "briarheart" }, { "rock", "ravenrock" },
                { "table", "stable" }, { "table", "retractable" }, { "crate", "crater" }, { "crate", "desecrated" },
                { "plate", "nordplate" }, { "plate", "chitinplate" },
            };
            for (const auto& trap : kTraps) {
                if (trap.token == token) {
                    const auto shift = trap.word.find(token);
                    if (shift != std::string_view::npos && pos >= shift && text.substr(pos - shift).starts_with(trap.word)) {
                        return true;
                    }
                }
            }
            return false;
        }

        bool ContainsToken(std::string_view haystack, std::string_view token)
        {
            for (auto pos = haystack.find(token); pos != std::string_view::npos; pos = haystack.find(token, pos + 1)) {
                if (!IsPartOfAnotherWord(haystack, token, pos)) {
                    return true;
                }
            }
            return false;
        }

        bool MatchesPipePattern(std::string_view haystack, std::string_view pipePattern)
        {
            std::size_t start = 0;
            while (start < pipePattern.size()) {
                const auto sep = pipePattern.find('|', start);
                const auto token = (sep == std::string_view::npos)
                                       ? pipePattern.substr(start)
                                       : pipePattern.substr(start, sep - start);
                if (!token.empty() && ContainsToken(haystack, token)) {
                    return true;
                }
                if (sep == std::string_view::npos) {
                    break;
                }
                start = sep + 1;
            }
            return false;
        }

        bool ContainsAny(std::string_view s, std::initializer_list<std::string_view> needles)
        {
            for (auto n : needles) {
                if (ContainsToken(s, n)) {
                    return true;
                }
            }
            return false;
        }
    }

    bool ObjectClassifier::CanSupportObjects(Geom::DestructibleKind kind, const std::string& modelPath)
    {
        if (kind == Geom::DestructibleKind::Bush) {
            return false;
        }
        if (kind != Geom::DestructibleKind::Tree) {
            return true;
        }
        // Tree records are also used for animated props (market stalls), and stumps and logs are flat enough
        return ContainsAny(ToLower(modelPath), { "architecture\\", "clutter\\", "furniture\\", "stump", "driftwood", "fallenlog", "treelog" });
    }

    SignRole ObjectClassifier::ClassifySign(std::string_view editorId, std::string_view modelPath,
                                            float sizeX, float sizeY, float sizeZ)
    {
        constexpr float kMinPostHeight = 80.0f;
        const float     wide = std::max(sizeX, sizeY);
        if (wide <= 0.0f && sizeZ <= 0.0f) {
            return SignRole::None;
        }
        std::string model = ToLower(modelPath);
        std::replace(model.begin(), model.end(), '/', '\\');
        const std::string edid = ToLower(editorId);
        const std::string names = edid + " " + model;
        const bool        isSign = ContainsAny(names, { "roadsign", "signpost", "shopsign", "signage", "sign0", "\\sign" });
        if (!isSign) {
            return (sizeZ >= kMinPostHeight && sizeZ >= wide * 2.0f) ? SignRole::Post : SignRole::None;
        }
        // Posts with arms are nearly as wide as tall
        if (sizeZ >= kMinPostHeight && sizeZ >= wide * 0.8f) {
            return SignRole::Post;
        }
        const auto        slash = model.rfind('\\');
        const std::string file = edid + " " + (slash == std::string::npos ? model : model.substr(slash + 1));
        if (sizeZ >= kMinPostHeight && ContainsAny(file, { "post", "pole", "pillar" })) {
            return SignRole::Post;
        }
        return SignRole::Board;
    }

    LightRole ObjectClassifier::ClassifyLight(std::uint8_t formType, std::string_view editorId, std::string_view modelPath)
    {
        std::string model = ToLower(modelPath);
        std::replace(model.begin(), model.end(), '/', '\\');
        const auto type = static_cast<KnownFormType>(formType);
        const bool isLight = type == KnownFormType::Light;
        if (!isLight && type != KnownFormType::Static && type != KnownFormType::MoveableStatic && type != KnownFormType::Activator) {
            return LightRole::None;
        }
        if (isLight && model.empty()) {
            return LightRole::Flame;  // just the glow
        }
        if (ContainsAny(model, { "effects\\", "\\fx" }) || model.starts_with("fx")) {
            return isLight || ContainsAny(model, { "fire", "flame", "smoke", "ember", "candle", "torch", "glow" }) ? LightRole::Flame : LightRole::None;
        }
        if (isLight) {
            return LightRole::Fixture;
        }
        const std::string names = ToLower(editorId) + " " + model;
        return ContainsAny(names, { "candle", "torch", "sconce", "lantern", "brazier" }) && !ContainsAny(names, { "torchbug" })
                   ? LightRole::Fixture
                   : LightRole::None;
    }

    Attachment ObjectClassifier::ClassifyAttachment(const Geom::Vec3& lo, const Geom::Vec3& hi,
                                                    const Geom::Vec3& supportLo, const Geom::Vec3& supportHi)
    {
        const float cx = (lo.x + hi.x) * 0.5f, cy = (lo.y + hi.y) * 0.5f;
        const bool  over = cx >= supportLo.x - 4.0f && cx <= supportHi.x + 4.0f && cy >= supportLo.y - 4.0f && cy <= supportHi.y + 4.0f;
        if (over && lo.z >= supportLo.z + 2.0f && lo.z <= supportHi.z + 3.0f) {
            return Attachment::Rests;
        }
        constexpr float kGap = 10.0f;
        const bool      touches = lo.x <= supportHi.x + kGap && hi.x >= supportLo.x - kGap && lo.y <= supportHi.y + kGap && hi.y >= supportLo.y - kGap &&
                             lo.z <= supportHi.z + kGap && hi.z >= supportLo.z - kGap;
        // A candelabra next to a table stands on the floor like the table does
        const bool raised = lo.z >= supportLo.z + std::max(12.0f, (supportHi.z - supportLo.z) * 0.15f);
        return touches && raised ? Attachment::Mounted : Attachment::None;
    }

    bool ObjectClassifier::IsInFootprint(const Geom::Vec3& local, const Geom::Vec3& boundMin, const Geom::Vec3& boundMax, float margin)
    {
        return boundMax.x > boundMin.x && boundMax.y > boundMin.y && local.x >= boundMin.x - margin && local.x <= boundMax.x + margin &&
               local.y >= boundMin.y - margin && local.y <= boundMax.y + margin;
    }

    ObjectClassifier::RestHeight ObjectClassifier::ClassifyRestHeight(float bottomZ, float supportLoZ, float supportHiZ)
    {
        if (bottomZ >= supportLoZ + 2.0f && bottomZ <= supportHiZ + 12.0f) {
            return RestHeight::On;
        }
        if (bottomZ >= supportLoZ - 8.0f && bottomZ < supportLoZ + 2.0f) {
            return RestHeight::AtBottom;
        }
        return RestHeight::None;
    }

    bool ObjectClassifier::IsFlameOf(const Geom::Vec3& flame, const Geom::Vec3& lo, const Geom::Vec3& hi, bool isFixture)
    {
        const float side = isFixture ? 15.0f : 4.0f;
        const float above = isFixture ? 30.0f : 15.0f;
        const float below = isFixture ? 5.0f : -8.0f;  // a fire on the floor is not the table's
        return flame.x >= lo.x - side && flame.x <= hi.x + side && flame.y >= lo.y - side && flame.y <= hi.y + side &&
               flame.z >= lo.z - below && flame.z <= hi.z + above;
    }

    bool ObjectClassifier::IsTransientEffect(std::uint8_t formType)
    {
        if (formType >= static_cast<std::uint8_t>(KnownFormType::ProjectileMissile) &&
            formType <= static_cast<std::uint8_t>(KnownFormType::ProjectileBarrier)) {
            return true;
        }
        switch (static_cast<KnownFormType>(formType)) {
        case KnownFormType::Projectile:
        case KnownFormType::Hazard:
        case KnownFormType::EffectShader:
        case KnownFormType::Explosion:
        case KnownFormType::Debris:
        case KnownFormType::ArtObject:
        case KnownFormType::PlacedHazard:
            return true;
        default:
            return false;
        }
    }

    bool ObjectClassifier::IsDecorationBox(const Geom::Vec3& lo, const Geom::Vec3& hi, const Geom::Vec3& supportLo, const Geom::Vec3& supportHi)
    {
        constexpr float kSide = 8.0f;   // cloth hangs a little over the edge
        constexpr float kAbove = 40.0f;  // candle holders, busts
        return lo.x >= supportLo.x - kSide && hi.x <= supportHi.x + kSide && lo.y >= supportLo.y - kSide && hi.y <= supportHi.y + kSide &&
               lo.z >= supportLo.z + 2.0f && hi.z <= supportHi.z + kAbove;
    }

    bool ObjectClassifier::IsLooseItem(std::uint8_t formType)
    {
        switch (static_cast<KnownFormType>(formType)) {
        case KnownFormType::Weapon:
        case KnownFormType::Armor:
        case KnownFormType::Book:
        case KnownFormType::Scroll:
        case KnownFormType::Ingredient:
        case KnownFormType::Misc:
        case KnownFormType::Apparatus:
        case KnownFormType::KeyMaster:
        case KnownFormType::Potion:
        case KnownFormType::Note:
        case KnownFormType::SoulGem:
            return true;
        default:
            return false;
        }
    }

    bool ObjectClassifier::FallsWhole(std::string_view editorId, std::string_view modelPath, const Geom::Vec3& size)
    {
        constexpr float   kMaxLength = 110.0f;
        const std::string names = ToLower(editorId) + " " + ToLower(modelPath);
        return std::max({ size.x, size.y, size.z }) <= kMaxLength &&
               !ContainsAny(names, { "cloth", "runner", "rug0", "rugd", "banner", "tapestry", "curtain", "cobweb", "spiderweb" });
    }

    bool ObjectClassifier::IsScriptPlaced(const ObjectDescriptor& desc)
    {
        const auto type = static_cast<KnownFormType>(desc.formType);
        return desc.isCreatedInGame &&
               (type == KnownFormType::Static || type == KnownFormType::MoveableStatic || type == KnownFormType::Activator);
    }

    bool ObjectClassifier::IsInvisibleMarker(std::string_view modelPath)
    {
        const auto        slash = modelPath.find_last_of("\\/");
        const std::string name = ToLower(std::string(slash == std::string_view::npos ? modelPath : modelPath.substr(slash + 1)));
        return name.find("marker") != std::string::npos || name.find("invisible") != std::string::npos;
    }

    bool ObjectClassifier::IsEffectModel(std::string_view modelPath)
    {
        std::string path = ToLower(std::string(modelPath));
        std::replace(path.begin(), path.end(), '/', '\\');
        if (path.starts_with("meshes\\")) {
            path.erase(0, 7);
        }
        // Cobwebs lie there too, and those can be torn
        return path.starts_with("effects\\") && path.find("web") == std::string::npos;
    }

    float ObjectClassifier::SizeHealthFactor(Geom::DestructibleKind kind, float diagonal)
    {
        // An ordinary one of its kind: chair to table, barrel to chest, urn...
        float usual = 0.0f;
        switch (kind) {
        case Geom::DestructibleKind::Furniture: usual = 140.0f; break;
        case Geom::DestructibleKind::Container: usual = 100.0f; break;
        case Geom::DestructibleKind::Pottery: usual = 45.0f; break;
        case Geom::DestructibleKind::GenericProp: usual = 100.0f; break;
        case Geom::DestructibleKind::Tree: usual = 900.0f; break;
        default: return 1.0f;  // plants go at a blow; a rock's health is that of one chip
        }
        if (!(diagonal > 0.0f)) {
            return 1.0f;
        }
        // Within half and one and a half of the usual size the number in the settings holds as it is
        const float ratio = diagonal / usual;
        if (ratio > 1.5f) {
            return std::min(ratio / 1.5f, 5.0f);
        }
        return ratio < 0.5f ? std::max(ratio / 0.5f, 0.5f) : 1.0f;
    }

    bool ObjectClassifier::IsDeadWood(std::string_view names)
    {
        return ContainsAny(ToLower(std::string(names)), { "stump", "fallenlog", "treelog", "log0", "cutlog", "driftwood" });
    }

    bool ObjectClassifier::IsEditorMarker(std::string_view modelPath)
    {
        std::string path = "\\" + ToLower(std::string(modelPath));
        std::replace(path.begin(), path.end(), '/', '\\');
        const auto name = path.substr(path.rfind('\\') + 1);
        return name.starts_with("marker") || path.find("\\markers\\") != std::string::npos ||
               (path.find("\\critters\\") != std::string::npos && name.find("marker") != std::string::npos);
    }

    ClassificationResult ObjectClassifier::Classify(
        const ObjectDescriptor& desc,
        const Settings&         settings,
        const OverrideDatabase& overrides)
    {
        if (!settings.enabled) {
            return { false, Geom::DestructibleKind::None, 0.0f, "ModDisabled" };
        }
        if (desc.isInteriorCell && !settings.enableInInteriors) {
            return { false, Geom::DestructibleKind::None, 0.0f, "InteriorDisabled" };
        }
        if (!desc.isInteriorCell && !settings.enableInExteriors) {
            return { false, Geom::DestructibleKind::None, 0.0f, "ExteriorDisabled" };
        }
        if (!desc.hasMesh3D) {
            return { false, Geom::DestructibleKind::None, 0.0f, "No3D" };
        }
        if (desc.isActor || desc.formType == static_cast<std::uint8_t>(KnownFormType::ActorCharacter)) {
            return { false, Geom::DestructibleKind::None, 0.0f, "ActorProtected" };
        }
        if (desc.isProjectile || IsTransientEffect(desc.refFormType) || IsTransientEffect(desc.formType)) {
            return { false, Geom::DestructibleKind::None, 0.0f, "Projectile" };
        }
        if (desc.formType == static_cast<std::uint8_t>(KnownFormType::Light) && !desc.isLightOnBroken) {
            return { false, Geom::DestructibleKind::None, 0.0f, "LightProtected" };
        }
        if (settings.protectQuestRefs && desc.isQuestObject) {
            return { false, Geom::DestructibleKind::None, 0.0f, "QuestObject" };
        }
        // A script, quest alias or enable parent hangs on this ref (puzzle levers, quest props, enable chains)
        if (settings.protectQuestRefs && desc.isTiedToGame) {
            return { false, Geom::DestructibleKind::None, 0.0f, "ScriptedOrLinked" };
        }
        if (settings.protectLoadDoors && desc.isLoadDoor) {
            return { false, Geom::DestructibleKind::None, 0.0f, "LoadDoor" };
        }
        // Mods often place plain barrels or trees as persistent. Only persistent refs that something in the
        // game is tied to (script, links, aliases, enable parent) are protected.
        if (settings.protectPersistentRefs && desc.isPersistentRef && desc.isScriptedOrLinked) {
            return { false, Geom::DestructibleKind::None, 0.0f, "PersistentScripted" };
        }
        if (settings.protectDisabledOrOwnedBed && (desc.isDisabled || desc.isOwnedBedOrStation)) {
            return { false, Geom::DestructibleKind::None, 0.0f, "DisabledOrWorkstation" };
        }
        if (desc.formType == static_cast<std::uint8_t>(KnownFormType::IdleMarker)) {
            return { false, Geom::DestructibleKind::None, 0.0f, "DisabledOrWorkstation" };
        }
        // Flames of a broken torch lie there too: they go with it
        if (!desc.isLightOnBroken && IsEffectModel(desc.modelPath)) {
            return { false, Geom::DestructibleKind::None, 0.0f, "Projectile" };
        }
        // A place where somebody sits, leans or works, without anything to see: nobody can aim at it
        const auto isForm = [&](KnownFormType t) { return desc.formType == static_cast<std::uint8_t>(t); };
        const bool isStatic = isForm(KnownFormType::Static) || isForm(KnownFormType::MoveableStatic) || isForm(KnownFormType::Activator);
        if ((isForm(KnownFormType::Furniture) && IsInvisibleMarker(desc.modelPath)) || (isStatic && (desc.isMarkerForm || IsEditorMarker(desc.modelPath)))) {
            return { false, Geom::DestructibleKind::None, 0.0f, "DisabledOrWorkstation" };
        }
        if (settings.protectNamedUniqueRefs && desc.isImportantUnique) {
            return { false, Geom::DestructibleKind::None, 0.0f, "UniqueRef" };
        }

        const std::string lowEdid = ToLower(desc.editorId);
        const std::string lowModel = ToLower(desc.modelPath);
        const std::string combined = lowEdid + " " + lowModel + " " + ToLower(desc.displayName);

        if (!overrides.blacklistedModels.empty()) {
            std::string normModel = lowModel;
            for (auto& c : normModel) {
                if (c == '/') c = '\\';
            }
            if (normModel.rfind("meshes\\", 0) == 0) {
                normModel.erase(0, 7);
            }
            for (const auto& bl : overrides.blacklistedModels) {
                if (!bl.empty() && normModel == bl) {
                    return { false, Geom::DestructibleKind::None, 0.0f, "Blacklisted" };
                }
            }
        }

        // Quest, scripted, unique and blacklisted ones were sorted out above. Categories, size and "never breaks" rules
        // are about hitting it; this one would otherwise hang in the air.
        if (desc.isLightOnBroken || desc.isFalling) {
            return { true, Geom::DestructibleKind::GenericProp, 1.0f, "OK" };
        }

        // Extra prop groups (fences, carts, household props, lights/signs, nature debris, dungeon props).
        // They often sit under architecture\ or dungeons\ and carry names like "...Wall", so they skip the
        // architecture protection; quest/persistent/unique protection above still applies. Each group has
        // its own toggle so it can be switched off while debugging.
        struct ExtraGroup
        {
            bool                                    Settings::*flag;
            std::initializer_list<std::string_view> words;
            Geom::DestructibleKind                  kind;
        };
        using DK = Geom::DestructibleKind;
        static const ExtraGroup kExtraGroups[] = {
            { &Settings::destroyFences, { "fence", "railing" }, DK::Furniture },
            { &Settings::destroyCarts, { "farmcart", "cart01", "cart02", "cart\\", "\\cart", "wagon", "wheelbarrow", "handcart",
                                         "carriagecart", "carriage01", "carriagebroken", "brokencart", "rowboat", "boat0", "boat\\", "canoe", "sled" }, DK::Furniture },
            { &Settings::destroyHouseholdProps, { "sack", "basket", "weaponrack", "shieldrack", "rack0", "bucket", "shelf", "drawer", "endtable", "nightstand", "stool",
                                                   "dresser", "wardrobe", "cupboard", "loom", "spinningwheel", "haybale", "hay0", "firewood",
                                                   "woodpile", "logpile", "plank", "keg", "tub0", "vase", "jug", "lute", "drum0", "birdcage",
                                                   "trainingdummy", "practicedummy", "dummy0", "archerytarget", "target0", "fishingnet", "netting", "scaffold" }, DK::Furniture },
            { &Settings::destroyLightsAndSigns, { "lantern", "torchstand", "sconce", "brazier", "signpost", "shopsign", "roadsign", "sign0", "\\sign", "banner", "flagpole", "standingtorch", "candlestand" }, DK::Furniture },
            { &Settings::destroyNatureDebris, { "fallenlog", "treelog", "log0", "cutlog", "stump", "driftwood", "deadbranch", "branch0" }, DK::Furniture },
            { &Settings::destroyNatureDebris, { "mushroom", "shroom", "cobweb", "spiderweb", "web0" }, DK::Bush },
            { &Settings::destroyNatureDebris, { "bone", "skull", "ribcage", "antler", "beehive", "nest0", "birdnest" }, DK::Pottery },
            { &Settings::destroyNatureDebris, { "icicle", "icechunk", "iceshard", "stalagmite", "stalactite", "crystal", "geode", "gravestone", "tombstone", "rubble" }, DK::Rock },
            { &Settings::destroyDungeonProps, { "dwepipe", "dwemerpipe", "pipe0", "grate", "coffin", "sarcophaguslid", "woodenbarricade", "barricade", "debrispile" }, DK::GenericProp },
        };
        const std::string edidAndModel = lowEdid + " " + lowModel;
        const ExtraGroup* extraGroup = nullptr;
        static const ExtraGroup kStreet{ &Settings::destroyStreetProps, {}, DK::Furniture };
        static const ExtraGroup kStreetSmall{ &Settings::destroyStreetProps, {}, DK::GenericProp };
        static const ExtraGroup kWooden{ &Settings::destroyWoodenParts, {}, DK::Furniture };
        static const ExtraGroup kWalkway{ &Settings::destroyWalkwaysAndWalls, {}, DK::Furniture };
        static const ExtraGroup kStoneFence{ &Settings::destroyWalkwaysAndWalls, {}, DK::Rock };
        switch (ClassifyStructure(lowModel)) {
        case StructureGroup::Street:
            extraGroup = ContainsAny(lowModel, { "chain", "nest", "garlic", "elvesear", "planter", "hitchpost" }) ? &kStreetSmall : &kStreet;
            break;
        case StructureGroup::WoodenPart: extraGroup = &kWooden; break;
        case StructureGroup::Walkway: extraGroup = &kWalkway; break;
        case StructureGroup::StoneFence: extraGroup = &kStoneFence; break;
        default: break;
        }
        const bool isStructure = extraGroup != nullptr;
        for (const auto& g : kExtraGroups) {
            if (extraGroup) {
                break;
            }
            if (ContainsAny(edidAndModel, g.words)) {
                extraGroup = &g;
                break;
            }
        }
        // Quest clutter stays protected even if its name matches an extra group (skulls, signs, sacks...)
        if (extraGroup && lowModel.find("clutter\\quest") != std::string::npos) {
            return { false, Geom::DestructibleKind::None, 0.0f, "QuestClutter" };
        }
        if (extraGroup && !(settings.*(extraGroup->flag))) {
            return { false, extraGroup->kind, 0.0f, "CategoryDisabled" };
        }
        const bool isFenceOrCart = (extraGroup != nullptr);
        // Locked doors keep their lock, whatever group or rule they fall under
        if (desc.isLocked && desc.formType == static_cast<std::uint8_t>(KnownFormType::Door)) {
            return { false, Geom::DestructibleKind::None, 0.0f, "LockedDoor" };
        }

        // Plants are never architecture ("Mountain" in the protected words caught MountainFlower)
        const bool isPlantAsset = ContainsAny(lowModel, { "landscape\\trees\\", "landscape\\plants\\", "\\plants\\", "\\trees\\" }) ||
                                  desc.formType == static_cast<std::uint8_t>(KnownFormType::Tree) ||
                                  desc.formType == static_cast<std::uint8_t>(KnownFormType::Flora);
        // Protected by its name or folder only (a table runner lies in architecture\whiterun), but what it lay on is gone
        bool isOrphan = false;
        for (const auto& prot : overrides.protectedEditorIds) {
            if (isFenceOrCart || isPlantAsset) {
                break;
            }
            if (!prot.empty() && (lowEdid.find(prot) != std::string::npos || lowModel.find(prot) != std::string::npos)) {
                if (desc.isDecorationOnBroken) {
                    isOrphan = true;
                    break;
                }
                return { false, Geom::DestructibleKind::None, 0.0f, "ProtectedArchitecture" };
            }
        }

        if (ContainsAny(lowModel, { "architecture\\", "landscape\\", "dungeons\\", "clutter\\quest" })) {
            const bool isNaturalVegetation = ContainsAny(lowModel, { "landscape\\trees\\", "landscape\\plants\\" }) ||
                desc.formType == static_cast<std::uint8_t>(KnownFormType::Tree) ||
                desc.formType == static_cast<std::uint8_t>(KnownFormType::Flora);
            const bool isDestructibleAsset = ContainsAny(lowModel, {
                "barrel", "crate", "table", "chair", "bench", "pot", "urn",
                "rock", "boulder", "cliff", "shrub", "bush", "fern", "thicket",
                "bramble", "heather", "juniper", "briar", "clover", "gorse",
                "pine", "aspen", "birch", "deadwood"
            });
            if (!isNaturalVegetation && !isDestructibleAsset && !isFenceOrCart) {
                if (!desc.isDecorationOnBroken) {
                    return { false, Geom::DestructibleKind::None, 0.0f, "ArchitectureMesh" };
                }
                isOrphan = true;
            }
        }

        if (desc.diagonalExtent < settings.minObjectExtent) {
            return { false, Geom::DestructibleKind::None, 0.0f, "TooSmall" };
        }
        if (desc.diagonalExtent > settings.maxObjectExtent &&
            desc.formType != static_cast<std::uint8_t>(KnownFormType::Tree)) {
            return { false, Geom::DestructibleKind::None, 0.0f, "TooLarge" };
        }

        // Category detection
        Geom::DestructibleKind kind = Geom::DestructibleKind::GenericProp;
        float overrideHealthScale = 1.0f;
        bool matchedOverride = false;

        for (const auto& rule : overrides.rules) {
            if (MatchesPipePattern(combined, rule.pattern)) {
                kind = rule.kind;
                overrideHealthScale = rule.healthScale;
                matchedOverride = true;
                break;
            }
        }

        const bool looksLikeBush = ContainsAny(combined, {
            "shrub", "bush", "fern", "thicket", "bramble", "heather", "juniper",
            "flora", "briar", "clover", "gorse", "snowberry", "nightshade",
            "deathbell", "thistle", "lavender", "tundracotton", "mountainflower",
            "canis", "jazbay", "plants\\"
        });

        // The general rules go by folder names too ("plants", "ravenrock"): here the exact list knows better
        // A stump is no tree: "felled", its upper half stood on the lower one
        const bool deadWood = kind == Geom::DestructibleKind::Tree && extraGroup && extraGroup->kind == Geom::DestructibleKind::Furniture && IsDeadWood(edidAndModel);
        if (extraGroup && (!matchedOverride || deadWood || kind == Geom::DestructibleKind::GenericProp || (isStructure && kind != Geom::DestructibleKind::None))) {
            kind = extraGroup->kind;
            matchedOverride = true;
        }

        if (!matchedOverride) {
            switch (static_cast<KnownFormType>(desc.formType)) {
            case KnownFormType::Flora:
                kind = Geom::DestructibleKind::Bush;
                break;
            case KnownFormType::Tree:
                kind = looksLikeBush ? Geom::DestructibleKind::Bush : Geom::DestructibleKind::Tree;
                break;
            case KnownFormType::Container:
                kind = Geom::DestructibleKind::Container;
                break;
            case KnownFormType::Furniture:
                kind = Geom::DestructibleKind::Furniture;
                break;
            case KnownFormType::Static:
            case KnownFormType::MoveableStatic:
            case KnownFormType::Activator:
                if (looksLikeBush) {
                    kind = Geom::DestructibleKind::Bush;
                } else if (ContainsAny(combined, { "tree", "pine", "aspen", "birch", "cypress", "deadwood", "trees\\" })) {
                    kind = Geom::DestructibleKind::Tree;
                } else if (ContainsAny(combined, { "rock", "boulder", "stone", "ore", "stalagmite", "cliff" })) {
                    kind = Geom::DestructibleKind::Rock;
                } else if (ContainsAny(combined, { "barrel", "crate", "keg", "cask", "chest" })) {
                    kind = Geom::DestructibleKind::Container;
                } else if (ContainsToken(combined, "urn") || ContainsAny(combined, { "pot", "vase", "jug", "bottle", "goblet", "bowl" })) {
                    kind = Geom::DestructibleKind::Pottery;
                } else if (ContainsAny(combined, { "table", "chair", "bench", "stool", "shelf", "cabinet", "wardrobe", "furniture\\" })) {
                    kind = Geom::DestructibleKind::Furniture;
                } else {
                    kind = Geom::DestructibleKind::GenericProp;
                }
                break;
            case KnownFormType::Misc:
            case KnownFormType::Potion:
            case KnownFormType::Book:
            case KnownFormType::Ingredient:
            case KnownFormType::Weapon:
            case KnownFormType::Armor:
                if (ContainsToken(combined, "urn") || ContainsAny(combined, { "pot", "vase", "jug", "bottle", "goblet", "bowl", "plate" })) {
                    kind = Geom::DestructibleKind::Pottery;
                } else {
                    kind = Geom::DestructibleKind::GenericProp;
                }
                break;
            case KnownFormType::Door:
                kind = Geom::DestructibleKind::Furniture;
                break;
            default:
                kind = Geom::DestructibleKind::GenericProp;
                break;
            }
        }

        if (isOrphan && !matchedOverride) {
            kind = Geom::DestructibleKind::GenericProp;  // its name says where it belongs, not what it is
        }

        // Check category toggles (promote bush-named Tree overrides so shrubs don't spawn huge tree stumps)
        if (kind == Geom::DestructibleKind::Tree && looksLikeBush) {
            kind = Geom::DestructibleKind::Bush;
        }
        switch (kind) {
        case Geom::DestructibleKind::None:
            return { false, Geom::DestructibleKind::None, 0.0f, "OverrideDisabled" };
        case Geom::DestructibleKind::Tree:
            if (!settings.destroyTrees) return { false, kind, 0.0f, "CategoryDisabled" };
            break;
        case Geom::DestructibleKind::Bush:
            if (!settings.destroyBushes) return { false, kind, 0.0f, "CategoryDisabled" };
            // Low plants (grass tufts, small flowers) stay: optional height threshold
            if (settings.plantMinHeight > 0.0f && desc.height >= 0.0f && desc.height < settings.plantMinHeight) {
                return { false, kind, 0.0f, "PlantTooLow" };
            }
            break;
        case Geom::DestructibleKind::Rock:
            if (!settings.destroyRocks) return { false, kind, 0.0f, "CategoryDisabled" };
            break;
        case Geom::DestructibleKind::Furniture:
            if (!settings.destroyFurniture) return { false, kind, 0.0f, "CategoryDisabled" };
            break;
        case Geom::DestructibleKind::Container:
            if (!settings.destroyContainers) return { false, kind, 0.0f, "CategoryDisabled" };
            break;
        case Geom::DestructibleKind::Pottery:
            if (!settings.destroyClutter) return { false, kind, 0.0f, "CategoryDisabled" };
            break;
        case Geom::DestructibleKind::GenericProp:
            if (static_cast<KnownFormType>(desc.formType) == KnownFormType::Misc) {
                if (!settings.destroyClutter) return { false, kind, 0.0f, "CategoryDisabled" };
            } else {
                if (!settings.destroyGenericStatics) return { false, kind, 0.0f, "CategoryDisabled" };
            }
            break;
        }

        // Health per category (absolute, set in the menu)
        float baseHp = settings.genericHP;
        switch (kind) {
        case Geom::DestructibleKind::Tree: baseHp = settings.treeHP; break;
        case Geom::DestructibleKind::Bush: baseHp = settings.bushHP; break;
        case Geom::DestructibleKind::Rock: baseHp = settings.rockChipHP; break;
        case Geom::DestructibleKind::Furniture: baseHp = settings.furnitureHP; break;
        case Geom::DestructibleKind::Container: baseHp = settings.containerHP; break;
        case Geom::DestructibleKind::Pottery: baseHp = settings.potteryHP; break;
        default: break;
        }

        const float sizeFactor = settings.healthBySize ? SizeHealthFactor(kind, desc.diagonalExtent) : 1.0f;
        const float finalHp = std::max(1.0f, baseHp * settings.healthMultiplier * overrideHealthScale * sizeFactor);
        return { true, kind, finalHp, "OK" };
    }
}
