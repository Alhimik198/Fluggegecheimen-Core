#include <array>
#include <chrono>
#include <map>
#include "Destruction/BlowFilter.h"
#include "Destruction/SwingTimer.h"
#include "Destruction/StructureGroups.h"
#include "Config/Config.h"
#include "Config/SettingsTable.h"
#include "Destruction/BreakQueue.h"
#include "Destruction/ObjectClassifier.h"
#include "Engine/LandDecalCode.h"
#include "Geometry/BranchSplitter.h"
#include "Geometry/FracturePlanner.h"
#include "Geometry/PieceSplitter.h"
#include "Geometry/FloorGuard.h"
#include "Geometry/GearDentShape.h"
#include "Geometry/LandMesh.h"
#include "Geometry/MeshDent.h"
#include "Geometry/ConvexHull.h"
#include "Geometry/PlaneSlicer.h"

#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>
#undef near

using namespace Fluggegecheimen;
using namespace Fluggegecheimen::Geom;

namespace
{
    int g_failures = 0;

    void Check(bool cond, const char* msg)
    {
        if (!cond) {
            std::cerr << "[FAIL] " << msg << "\n";
            ++g_failures;
        }
    }

    RawMesh MakeBoxMesh(float hx, float hy, float hz, bool isFoliage = false)
    {
        RawMesh mesh;
        SubMesh sm{};
        sm.hasNormals = true;
        sm.hasUVs = true;
        sm.isFoliage = isFoliage;

        const Vec3 p[8]{
            { -hx, -hy, -hz }, { hx, -hy, -hz }, { hx, hy, -hz }, { -hx, hy, -hz },
            { -hx, -hy,  hz }, { hx, -hy,  hz }, { hx, hy,  hz }, { -hx, hy,  hz }
        };
        const int faces[12][3]{
            { 0, 2, 1 }, { 0, 3, 2 },  // bottom (-Z)
            { 4, 5, 6 }, { 4, 6, 7 },  // top (+Z)
            { 0, 1, 5 }, { 0, 5, 4 },  // front (-Y)
            { 1, 2, 6 }, { 1, 6, 5 },  // right (+X)
            { 2, 3, 7 }, { 2, 7, 6 },  // back (+Y)
            { 3, 0, 4 }, { 3, 4, 7 }   // left (-X)
        };
        const Vec3 normals[6]{
            { 0, 0, -1 }, { 0, 0, 1 }, { 0, -1, 0 }, { 1, 0, 0 }, { 0, 1, 0 }, { -1, 0, 0 }
        };

        for (int f = 0; f < 12; ++f) {
            const Vec3 n = normals[f / 2];
            for (int k = 0; k < 3; ++k) {
                RawVertex rv{};
                rv.pos = p[faces[f][k]];
                rv.normal = n;
                rv.uv = { static_cast<float>(k & 1), static_cast<float>((k >> 1) & 1) };
                sm.indices.push_back(static_cast<std::uint32_t>(sm.vertices.size()));
                sm.vertices.push_back(rv);
            }
        }
        sm.RecomputeBounds();
        mesh.submeshes.push_back(std::move(sm));
        mesh.RecomputeBounds();
        return mesh;
    }

    RawMesh MakeTreeMesh(float trunkRadius, float height)
    {
        RawMesh mesh = MakeBoxMesh(trunkRadius, trunkRadius, height * 0.5f, false);
        for (auto& v : mesh.submeshes[0].vertices) {
            v.pos.z += height * 0.5f;  // base sits at Z=0, crown at Z=height
        }
        // Canopy foliage submesh at upper 40%
        RawMesh canopy = MakeBoxMesh(trunkRadius * 4.0f, trunkRadius * 4.0f, height * 0.25f, true);
        canopy.submeshes[0].alphaTest = true;
        for (auto& v : canopy.submeshes[0].vertices) {
            v.pos.z += height * 0.78f;
        }
        mesh.submeshes.push_back(std::move(canopy.submeshes[0]));
        mesh.RecomputeBounds();
        return mesh;
    }

    void TestWatertightBoxSliceAndCaps()
    {
        const RawMesh box = MakeBoxMesh(20.0f, 30.0f, 40.0f);
        const Plane slicePlane = Plane::FromPointNormal({ 0, 0, 5.0f }, { 0, 0, 1.0f });

        SliceOptions opts{};
        opts.generateCaps = true;
        opts.capUVScale = 0.05f;
        const SliceResult res = PlaneSlicer::SliceMesh(box, slicePlane, opts);

        Check(res.didSplit, "Box should split into front and back halves");
        Check(res.capTriangles >= 4, "Watertight cut should emit >= 2 cap triangles per half");
        Check(res.front.bounds.min.z >= 4.9f && res.front.bounds.max.z <= 40.1f, "Front bounds match upper half");
        Check(res.back.bounds.max.z <= 5.1f && res.back.bounds.min.z >= -40.1f, "Back bounds match lower half");
    }

    void TestConcaveLShapedEarClipping()
    {
        std::vector<Vec2> lShape{
            { 0, 0 }, { 10, 0 }, { 10, 3 }, { 3, 3 }, { 3, 10 }, { 0, 10 }
        };
        const auto tris = PlaneSlicer::TriangulatePolygon2D(lShape);
        Check(tris.size() == (lShape.size() - 2) * 3, "L-shape 6-gon ear-clips into exactly 4 triangles");

        double areaSum = 0.0;
        for (std::size_t i = 0; i + 2 < tris.size(); i += 3) {
            const Vec2 a = lShape[tris[i]];
            const Vec2 b = lShape[tris[i + 1]];
            const Vec2 c = lShape[tris[i + 2]];
            const double triArea = 0.5 * std::abs((b.x - a.x) * (c.y - a.y) - (c.x - a.x) * (b.y - a.y));
            areaSum += triArea;
        }
        // Expected area = 10*10 - 7*7 = 51
        Check(std::abs(areaSum - 51.0) < 0.05, "Concave L-shape triangulated area equals exact 51.0");
    }

    void TestTreeFellingAndRecursiveLogChopping()
    {
        const RawMesh tree = MakeTreeMesh(18.0f, 380.0f);
        FractureParams fp{};
        fp.kind = DestructibleKind::Tree;
        fp.hitPointLocal = { 0.0f, 0.0f, 55.0f };
        fp.hitDirLocal = { 1.0f, 0.0f, 0.0f };
        fp.leaveTreeStump = true;
        fp.trunkToppleForce = 200.0f;
        fp.seed = 42;

        const auto shards = FracturePlanner::PlanFracture(tree, fp);
        Check(shards.size() == 2, "Tree felling should produce exactly 2 parts (Stump + Trunk)");
        bool sawStump = false;
        bool sawTrunk = false;
        PlannedShard fallenTrunk{};
        for (const auto& s : shards) {
            if (s.role == ShardRole::Stump) {
                sawStump = true;
                Check(s.linearVelocityLocal.LengthSq() < 1e-6f, "Stump remains static with zero velocity");
            }
            if (s.role == ShardRole::Trunk) {
                sawTrunk = true;
                Check(s.angularVelocityLocal.LengthSq() > 0.1f, "Felled trunk gets toppling angular velocity");
                fallenTrunk = s;
            }
        }
        Check(sawStump && sawTrunk, "Both tree stump and falling trunk emitted");

        // Chop felled trunk into logs recursively
        FractureParams logParams{};
        logParams.kind = DestructibleKind::Tree;
        logParams.isFallenTrunk = true;
        logParams.recursionDepth = 1;
        logParams.subBreakShards = 2;
        logParams.hitPointLocal = { 0.0f, 0.0f, 10.0f };
        const auto logs = FracturePlanner::PlanFracture(fallenTrunk.mesh, logParams);
        Check(logs.size() >= 2, "Chopping felled trunk produces >= 2 dynamic logs");
        for (const auto& l : logs) {
            Check(l.role == ShardRole::Log, "Recursive trunk chunks are tagged ShardRole::Log");
            Check(!l.mesh.IsEmpty(), "Log mesh is non-empty");
        }
    }

    void TestRockAndTableShatterAndExtentSafety()
    {
        const RawMesh rock = MakeBoxMesh(45.0f, 40.0f, 35.0f);
        FractureParams rp{};
        rp.kind = DestructibleKind::Rock;
        rp.hitPointLocal = { 10.0f, 0.0f, 5.0f };
        rp.shardCount = 6;
        rp.maxShardsPerBreak = 8;
        rp.cutJitter = 0.06f;
        rp.rockChippingMode = false;

        const auto rockShards = FracturePlanner::PlanFracture(rock, rp);
        Check(rockShards.size() >= 4 && rockShards.size() <= 8, "Rock shatter produces 4-8 chunks");
        for (const auto& s : rockShards) {
            Check(!s.mesh.IsEmpty(), "Each rock shard has triangles");
            Check(s.boxHalfExtents.x >= 3.0f && s.boxHalfExtents.y >= 3.0f && s.boxHalfExtents.z >= 3.0f,
                  "Shard Havok half extents are safely clamped >= 3.0 units");
            Check(s.massKg >= 1.5f, "Shard mass is realistic >= 1.5 kg");
        }
    }

    void TestClassifierProtectionsAndOverrides()
    {
        Config::GetSingleton().ResetToDefaults();
        const std::string json = R"({
            "protectedEditorIds": ["Whiterun", "Cliff"],
            "overrides": [{ "pattern": "mycustomboulder", "category": "Rock", "healthScale": 2.0 }]
        })";
        Config::GetSingleton().LoadOverridesFromJsonString(json);
        const auto settings = Config::GetSingleton().GetSettings();
        const auto ovr = Config::GetSingleton().GetOverrides();

        ObjectDescriptor questDesc{};
        questDesc.formType = static_cast<std::uint8_t>(KnownFormType::Container);
        questDesc.editorId = "Barrel01";
        questDesc.isQuestObject = true;
        Check(!ObjectClassifier::Classify(questDesc, settings, ovr).destructible, "Quest object must be protected");

        ObjectDescriptor arrowDesc{};
        arrowDesc.modelPath = "Weapons\\Steel\\SteelArrowFlight.nif";
        arrowDesc.diagonalExtent = 60.0f;
        Check(ObjectClassifier::Classify(arrowDesc, settings, ovr).destructible, "Plain prop with the same model breaks");
        arrowDesc.isProjectile = true;
        Check(!ObjectClassifier::Classify(arrowDesc, settings, ovr).destructible, "Arrows in flight or stuck never break");

        ObjectDescriptor doorDesc{};
        doorDesc.formType = static_cast<std::uint8_t>(KnownFormType::Door);
        doorDesc.isLoadDoor = true;
        Check(!ObjectClassifier::Classify(doorDesc, settings, ovr).destructible, "Load door must be protected");

        ObjectDescriptor cityWall{};
        cityWall.formType = static_cast<std::uint8_t>(KnownFormType::Static);
        cityWall.editorId = "WhiterunWall01";
        Check(!ObjectClassifier::Classify(cityWall, settings, ovr).destructible, "Override protectedEditorIds blocks architecture");

        ObjectDescriptor customRock{};
        customRock.formType = static_cast<std::uint8_t>(KnownFormType::Static);
        customRock.editorId = "MyCustomBoulder_01";
        customRock.diagonalExtent = 120.0f;
        const auto res = ObjectClassifier::Classify(customRock, settings, ovr);
        Check(res.destructible && res.kind == DestructibleKind::Rock && res.maxHealth > settings.rockChipHP * 1.5f,
              "JSON category override applies Rock type and 2x healthScale");

        ObjectDescriptor fence{};
        fence.formType = static_cast<std::uint8_t>(KnownFormType::Static);
        fence.editorId = "WhiterunFarmFence01";
        fence.modelPath = "Architecture\\Farmhouse\\FarmFence01.nif";
        fence.diagonalExtent = 260.0f;
        const auto fenceRes = ObjectClassifier::Classify(fence, settings, ovr);
        Check(fenceRes.destructible && fenceRes.kind == DestructibleKind::Furniture,
              "Fence under architecture breaks as wood despite a protected name");

        ObjectDescriptor cart{};
        cart.formType = static_cast<std::uint8_t>(KnownFormType::Static);
        cart.editorId = "FarmCart01";
        cart.modelPath = "Clutter\\Cart\\FarmCart01.nif";
        cart.diagonalExtent = 300.0f;
        const auto cartRes = ObjectClassifier::Classify(cart, settings, ovr);
        Check(cartRes.destructible && cartRes.kind == DestructibleKind::Furniture, "Cart breaks as wood");

        auto noCarts = settings;
        noCarts.destroyCarts = false;
        Check(!ObjectClassifier::Classify(cart, noCarts, ovr).destructible, "Cart group toggle switches carts off");

        ObjectDescriptor icicle{};
        icicle.formType = static_cast<std::uint8_t>(KnownFormType::Static);
        icicle.editorId = "IceIcicle01";
        icicle.modelPath = "Landscape\\Ice\\Icicle01.nif";
        icicle.diagonalExtent = 90.0f;
        const auto icRes = ObjectClassifier::Classify(icicle, settings, ovr);
        Check(icRes.destructible && icRes.kind == DestructibleKind::Rock, "Icicle breaks like rock");

        auto blOvr = ovr;
        blOvr.blacklistedModels = { "clutter\\cart\\farmcart01.nif" };
        Check(!ObjectClassifier::Classify(cart, settings, blOvr).destructible, "Blacklisted model never breaks");
    }

    void TestIniParsingRoundTrip()
    {
        auto& cfg = Config::GetSingleton();
        cfg.ResetToDefaults();
        const bool ok = cfg.LoadFromIniString("bEnabled=false\niMinShards=3\niMaxShards=9\niLanguage=1\n");
        Check(ok, "Config::LoadFromIniString succeeds");
        const auto s = cfg.GetSettings();
        Check(!s.enabled && s.minShards == 3 && s.maxShards == 9 && s.language == 1,
              "INI settings parsed and clamped accurately");
        cfg.ResetToDefaults();
    }

    void TestSettingsTableAndIniUpdate()
    {
        const Settings defaults{};
        for (const auto& def : SettingsTable()) {
            const float d = def.Get(defaults);
            Check(def.minValue < def.maxValue && d >= def.minValue && d <= def.maxValue, def.name);
            Check(FindSetting(def.name) == &def, "Every ini key is unique");
            Check(std::string(def.name)[0] == "bif"[def.member.index()], "The key's prefix names its type");
            Settings s{};
            def.Set(s, def.maxValue);
            Check(def.Get(s) == def.maxValue, "Value can be set to its maximum");
        }
        Settings s{};
        FindSetting("fTreeHP")->Set(s, 1e9f);
        Check(s.treeHP == 100000.0f, "Values are clamped");
        FindSetting("FTREEHP")->Set(s, std::nanf(""));
        Check(s.treeHP == 100000.0f, "NaN is ignored");

        s = Settings{};
        s.treeHP = 200.5f;
        s.gearDamage = false;
        s.debugLog = true;
        const std::string ini = "; my notes\r\n[Categories]\r\nfTreeHP = 120 ; oak\r\nfBushHP=15\r\n\r\n[Gear]\r\n; gear\r\nfGearDurability=99\r\n";
        const std::string out = Config::UpdateIniText(ini, s, { "fTreeHP", "bGearDamage", "bDebugLog" });
        Check(out == "; my notes\r\n[Categories]\r\nfTreeHP =200.5  ; oak\r\nfBushHP=15\r\n\r\n[Gear]\r\n; gear\r\nfGearDurability=99\r\n"
                     "bGearDamage=false\r\n\r\n[Debug]\r\nbDebugLog=true\r\n",
              "Saving keeps comments, order and other values");
        Check(Config::UpdateIniText(out, s, { "fTreeHP", "bGearDamage", "bDebugLog" }) == out, "Saving twice changes nothing");

        auto& cfg = Config::GetSingleton();
        const auto dir = std::filesystem::temp_directory_path() / "fg_cfg_test";
        std::filesystem::create_directories(dir);
        cfg.InitializePaths(dir, "T");
        std::ofstream(dir / "T.ini", std::ios::binary | std::ios::trunc) << "[Categories]\nfBushHP=33\n";
        Check(cfg.LoadFromDisk() && cfg.GetSettings().bushHP == 33.0f, "ini read from disk");
        auto rt = cfg.GetSettings();
        rt.propDents = false;  // another mod's runtime switch
        cfg.SetSettings(rt);
        Check(cfg.SetValue("iMinShards", 30) && cfg.GetSettings().maxShards == 30, "The maximum follows the minimum");
        Check(cfg.SetValue("iMaxShards", 5) && cfg.GetSettings().minShards == 5, "The minimum follows the maximum");
        Check(!cfg.SetValue("iMenuVK", 1) && !cfg.SetValue("nope", 1), "Unknown and panel-only keys are refused");
        Check(cfg.SaveChanged() && cfg.LoadFromDisk(), "Changed keys saved");
        const auto back = cfg.GetSettings();
        Check(back.minShards == 5 && back.maxShards == 5 && back.bushHP == 33.0f && back.propDents, "Only the changed keys were written");
        cfg.ResetValues();
        Check(cfg.SaveChanged() && cfg.LoadFromDisk() && cfg.GetSettings().bushHP == Settings{}.bushHP, "Defaults reach the ini");
        std::filesystem::remove(dir / "T.ini");
        std::filesystem::remove(dir);
        cfg.ResetToDefaults();
    }

    void TestRockChippingPreservesCoreAndSpawnsChips()
    {
        const RawMesh boulder = MakeBoxMesh(120.0f, 110.0f, 95.0f);
        {
            FractureParams fp{};
            fp.kind = DestructibleKind::Rock;
            fp.hitPointLocal = { 0.0f, 0.0f, 0.0f };  // hit events report the origin: must still find a face
            fp.hitDirLocal = { -1.0f, 0.0f, 0.0f };
            fp.rockChipsPerHit = 3;
            fp.rockFlakeSize = 14.0f;
            fp.seed = 77;
            RawMesh remaining;
            const auto flakes = FracturePlanner::PlanRockFlakes(boulder, fp, &remaining);
            Check(!remaining.IsEmpty() && remaining.TotalTriangles() > boulder.TotalTriangles(),
                  "Carved rock keeps its body and gains the crater faces");
            bool allSmall = !flakes.empty();
            for (const auto& f : flakes) {
                const auto he = f.boxHalfExtents;
                allSmall = allSmall && f.role == ShardRole::Debris && std::max({ he.x, he.y, he.z }) < 25.0f;
            }
            std::printf("  rock flakes: %zu pieces\n", flakes.size());
            Check(allSmall, "Rock flakes are small debris pieces off the surface");
        }
        {
            // Sphere carve: a round crater pressed into the -X face of the boulder
            RawMesh dented = boulder;
            dented.RecomputeBounds();
            Vec3 c{}, surf{}, n{};
            const float r = 20.0f;
            const bool picked = PickDentSphere(dented, { 0.0f, 0.0f, 0.0f }, { 1.0f, 0.0f, 0.0f }, r, c, surf, n);
            const auto dr = CarveSphere(dented, c, r);
            float deepest = -1e9f;
            for (const auto& sm : dented.submeshes) {
                for (const auto& v : sm.vertices) {
                    if ((v.pos - surf).Length() < r * 1.5f) {
                        deepest = std::max(deepest, -(v.pos - surf).Dot(n));
                    }
                }
            }
            std::printf("  rock dent: moved=%d added=%d depth=%.1f\n", dr.movedVertices, dr.addedTriangles, deepest);
            Check(picked && dr.movedVertices > 10 && dr.addedTriangles > 0, "Dent refines the face and moves vertices");
            Check(deepest > r * 0.35f && deepest < r * 0.75f, "Dent is a shallow bowl about half a radius deep");
            // Thin leftover (a slab 8 units thick): the dent must never bulge out of the original box
            {
                RawMesh slab = MakeBoxMesh(60.0f, 60.0f, 8.0f);
                slab.RecomputeBounds();
                const AABB before = slab.bounds;
                Vec3 c2{}, s2{}, n2{};
                PickDentSphere(slab, { 0.0f, 0.0f, 0.0f }, { 0.0f, 0.0f, -1.0f }, 20.0f, c2, s2, n2);
                CarveSphere(slab, c2, 20.0f, 0.3f, 5, 60000, 0.85f, &n2);
                const bool inside = slab.bounds.min.x >= before.min.x - 0.01f && slab.bounds.max.x <= before.max.x + 0.01f &&
                                    slab.bounds.min.y >= before.min.y - 0.01f && slab.bounds.max.y <= before.max.y + 0.01f &&
                                    slab.bounds.min.z >= before.min.z - 0.01f && slab.bounds.max.z <= before.max.z + 0.01f;
                Check(inside, "Dent on a thin piece only pushes inward, never bulges out");
            }
            // Second shot at the same spot: flakes must stay small, not tear off the whole face
            FractureParams fp2{};
            fp2.kind = DestructibleKind::Rock;
            fp2.hitPointLocal = { 0.0f, 0.0f, 0.0f };
            fp2.hitDirLocal = { 1.0f, 0.0f, 0.0f };
            fp2.rockChipsPerHit = 3;
            fp2.rockFlakeSize = 14.0f;
            fp2.seed = 78;
            const auto flakes2 = FracturePlanner::PlanRockFlakes(dented, fp2, nullptr);
            float biggest = 0.0f;
            for (const auto& f : flakes2) {
                biggest = std::max({ biggest, f.boxHalfExtents.x, f.boxHalfExtents.y, f.boxHalfExtents.z });
            }
            std::printf("  second-shot flakes: %zu, biggest half-extent %.1f\n", flakes2.size(), biggest);
            Check(!flakes2.empty() && biggest < 25.0f, "Second shot into a crater still knocks off small flakes");
        }
        {
            // A long stick lying diagonally: its collision box must follow the stick, not the world axes
            RawMesh stick = MakeBoxMesh(200.0f, 6.0f, 6.0f);
            const float c = 0.7071f;
            for (auto& sm : stick.submeshes) {
                for (auto& v : sm.vertices) {
                    const Vec3 p = v.pos;
                    v.pos = { p.x * c - p.y * c, p.x * c + p.y * c, p.z };
                }
            }
            stick.RecomputeBounds();
            FractureParams sp{};
            FastRng rng(5);
            const auto shard = FracturePlanner::FinalizeShard(RawMesh(stick), ShardRole::Debris, sp, {}, rng);
            const auto he = shard.boxHalfExtents;
            const float vol = he.x * he.y * he.z;
            std::printf("  diagonal stick box: %.1f x %.1f x %.1f\n", he.x, he.y, he.z);
            Check(vol < 200.0f * 6.0f * 6.0f * 1.5f, "Debris box is aligned to the piece, not the world axes");
        }
        FractureParams cp{};
        cp.kind = DestructibleKind::Rock;
        cp.hitPointLocal = { 55.0f, 10.0f, 10.0f };
        cp.hitDirLocal = { -1.0f, 0.0f, 0.0f };
        cp.shardCount = 6;
        cp.maxShardsPerBreak = 8;
        cp.cutJitter = 0.05f;
        cp.rockChippingMode = true;
        cp.rockChipsPerHit = 3;
        cp.rockChipSizeRatio = 0.24f;
        cp.rockFullShatterSize = 65.0f;

        const auto shards = FracturePlanner::PlanFracture(boulder, cp);
        Check(shards.size() >= 2 && shards.size() <= 4, "Large boulder strike produces 1 core + 1..3 chips");

        bool hasCore = false;
        int debrisCount = 0;
        PlannedShard coreShard{};
        for (const auto& s : shards) {
            Check(!s.mesh.IsEmpty(), "Each rock core/chip piece has triangles");
            if (s.role == ShardRole::CoreChunk) {
                hasCore = true;
                Check(s.linearVelocityLocal.LengthSq() < 1e-6f, "CoreChunk remains anchored statically");
                coreShard = s;
            } else if (s.role == ShardRole::Debris) {
                ++debrisCount;
                Check(s.linearVelocityLocal.LengthSq() > 1.0f, "Chipped debris flies away from rock face");
            }
        }
        Check(hasCore && debrisCount >= 1, "Boulder chipping emits both CoreChunk and flying chips");

        // Second strike on CoreChunk also chips cleanly until reduced below rockFullShatterSize
        cp.seed += 19;
        cp.hitPointLocal = { coreShard.boxHalfExtents.x * 0.8f, 0.0f, 0.0f };
        const auto secondPass = FracturePlanner::PlanFracture(coreShard.mesh, cp);
        Check(secondPass.size() >= 2, "Second strike on CoreChunk splits further");
    }

    void TestBushClassificationAndZeroCollisionRules()
    {
        Config::GetSingleton().ResetToDefaults();
        const std::string json = R"({
            "protectedEditorIds": ["Whiterun", "Mountain"],
            "overrides": [
                { "pattern": "bush|shrub|fern|thicket|juniper|plants\\", "category": "Bush", "healthScale": 0.35 },
                { "pattern": "tree|pine|aspen|trees\\", "category": "Tree", "healthScale": 1.25 },
                { "pattern": "rock|boulder|cliff", "category": "Rock", "healthScale": 1.4 }
            ]
        })";
        Config::GetSingleton().LoadOverridesFromJsonString(json);
        const auto settings = Config::GetSingleton().GetSettings();
        const auto ovr = Config::GetSingleton().GetOverrides();

        ObjectDescriptor flora{};
        flora.formType = static_cast<std::uint8_t>(KnownFormType::Flora);
        flora.editorId = "TreeFloraJuniper01";
        flora.modelPath = "landscape\\plants\\florajuniperberries01.nif";
        flora.diagonalExtent = 48.0f;
        const auto floraRes = ObjectClassifier::Classify(flora, settings, ovr);
        Check(floraRes.destructible && floraRes.kind == DestructibleKind::Bush,
              "Flora shrub in landscape\\plants\\ classifies as Bush");

        ObjectDescriptor thicket{};
        thicket.formType = static_cast<std::uint8_t>(KnownFormType::Tree);
        thicket.editorId = "TreeThicket01";
        thicket.modelPath = "landscape\\trees\\treethicket01.nif";
        thicket.diagonalExtent = 120.0f;
        const auto thicketRes = ObjectClassifier::Classify(thicket, settings, ovr);
        Check(thicketRes.destructible && thicketRes.kind == DestructibleKind::Bush,
              "Shrub in landscape\\trees\\ classifies as Bush (not Tree)");

        ObjectDescriptor fern{};
        fern.formType = static_cast<std::uint8_t>(KnownFormType::Static);
        fern.editorId = "SwordFern01";
        fern.modelPath = "landscape\\plants\\fern01.nif";
        fern.diagonalExtent = 15.0f;
        const auto fernRes = ObjectClassifier::Classify(fern, settings, ovr);
        Check(fernRes.destructible && fernRes.kind == DestructibleKind::Bush,
              "Small fern in landscape\\plants\\ passes minObjectExtent and classifies as Bush");

        ObjectDescriptor rockCliff{};
        rockCliff.formType = static_cast<std::uint8_t>(KnownFormType::Static);
        rockCliff.editorId = "RockCliff01";
        rockCliff.modelPath = "landscape\\rocks\\rockcliff01.nif";
        rockCliff.diagonalExtent = 340.0f;
        const auto cliffRes = ObjectClassifier::Classify(rockCliff, settings, ovr);
        Check(cliffRes.destructible && cliffRes.kind == DestructibleKind::Rock,
              "RockCliff01 classifies as Rock when Cliff is unblocked");

        Settings disabledBushes = settings;
        disabledBushes.destroyBushes = false;
        Check(!ObjectClassifier::Classify(flora, disabledBushes, ovr).destructible,
              "Disabling destroyBushes blocks Bush classification while keeping Trees");
    }

    // A fern-like bush: fronds of alpha-tested cards fanning out from one base, the wind weight (vertex colour alpha)
    // rising from 0 at the base to 1 at the tip.
    RawMesh MakeFernBush(int fronds)
    {
        RawMesh mesh;
        SubMesh sm{};
        sm.alphaTest = true;
        sm.twoSided = true;
        sm.isFoliage = true;
        constexpr int kSegs = 4;
        constexpr float kLen = 70.0f;
        constexpr float kHalfW = 7.0f;
        for (int f = 0; f < fronds; ++f) {
            const float a = 6.2831853f * static_cast<float>(f) / static_cast<float>(fronds);
            const Vec3 dir = Vec3{ std::cos(a), std::sin(a), 0.9f }.Normalized();
            const Vec3 side{ -std::sin(a), std::cos(a), 0.0f };
            const auto first = static_cast<std::uint32_t>(sm.vertices.size());
            for (int i = 0; i <= kSegs; ++i) {
                const float t = static_cast<float>(i) / kSegs;
                for (int k = 0; k < 2; ++k) {
                    RawVertex v{};
                    v.pos = dir * (6.0f + kLen * t) + side * (k ? kHalfW : -kHalfW);
                    v.normal = side.Cross(dir).Normalized();
                    v.uv = { static_cast<float>(k), t };
                    v.color = { 255, 255, 255, static_cast<std::uint8_t>(std::lround(255.0f * t)) };
                    sm.vertices.push_back(v);
                }
            }
            for (int i = 0; i < kSegs; ++i) {
                const std::uint32_t b = first + static_cast<std::uint32_t>(i * 2);
                sm.indices.insert(sm.indices.end(), { b, b + 1, b + 3, b, b + 3, b + 2 });
            }
        }
        sm.RecomputeBounds();
        mesh.submeshes.push_back(std::move(sm));
        mesh.RecomputeBounds();
        return mesh;
    }

    void TestBranchSplitBreaksBushIntoFronds()
    {
        const RawMesh bush = MakeFernBush(6);
        const auto split = BranchSplitter::Split(bush, 10, false);
        std::size_t tris = split.core.TotalTriangles();
        for (const auto& p : split.pieces) {
            tris += p.mesh.TotalTriangles();
        }
        std::cout << "  branch split: " << split.pieces.size() << " pieces, core " << split.core.TotalTriangles()
                  << " tris, " << split.millis << " ms\n";
        Check(split.pieces.size() >= 3, "Fern bush splits into at least three frond pieces");
        Check(tris == bush.TotalTriangles(), "Branch split keeps every triangle exactly once");

        const auto capped = BranchSplitter::Split(bush, 2, false);
        Check(capped.pieces.size() <= 2, "Branch split honours the piece limit");

        FractureParams params{};
        params.kind = DestructibleKind::Bush;
        params.hitPointLocal = { 20.0f, 0.0f, 20.0f };
        params.maxShardsPerBreak = 12;
        params.seed = 7;
        const auto shards = FracturePlanner::PlanFracture(bush, params);
        Check(shards.size() >= split.pieces.size(), "Bush plan spawns a shard per frond");

        params.branchBreak = false;
        Check(!FracturePlanner::PlanFracture(bush, params).empty(), "Bush plan still works with branch break off");
    }

    void TestFurnitureUrnsAndSupports()
    {
        using Fluggegecheimen::ObjectClassifier;
        using Kind = Geom::DestructibleKind;
        const Settings settings{};
        // "furniture" contains "urn": furniture must not become pottery, through the rules or without them
        OverrideDatabase potteryOvr{};
        potteryOvr.rules.push_back({ "urn|pot|vase", DestructibleKind::Pottery, 0.4f });
        ObjectDescriptor noble{};
        noble.formType = static_cast<std::uint8_t>(KnownFormType::Static);
        noble.diagonalExtent = 120.0f;
        for (const char* model : { "Furniture\\Noble\\NobleChair02.nif", "Hylios\\furniture\\Noble\\NobleConsole02.nif" }) {
            noble.modelPath = model;
            Check(ObjectClassifier::Classify(noble, settings, potteryOvr).kind == DestructibleKind::Furniture, "Furniture is not pottery (rules)");
            Check(ObjectClassifier::Classify(noble, settings, OverrideDatabase{}).kind == DestructibleKind::Furniture, "Furniture is not pottery (built-in)");
        }
        noble.modelPath = "DLC02\\Clutter\\DLC2DarkElfUrn01.nif";
        Check(ObjectClassifier::Classify(noble, settings, potteryOvr).kind == DestructibleKind::Pottery, "An urn is still pottery");
        noble.modelPath = "Furniture\\Urn01.nif";
        Check(ObjectClassifier::Classify(noble, settings, potteryOvr).kind == DestructibleKind::Pottery, "An urn in the furniture folder is pottery");

        Check(!ObjectClassifier::CanSupportObjects(Kind::Tree, "Landscape\\Trees\\TreePineForest02.nif"), "Things under a tree do not stand on it");
        Check(!ObjectClassifier::CanSupportObjects(Kind::Bush, "Landscape\\Plants\\PineShrub02.nif"), "Things under a bush do not stand on it");
        Check(ObjectClassifier::CanSupportObjects(Kind::Tree, "architecture\\whiterun\\wrbuildings\\wrmarketstand02anim.nif"), "A market stall carries its goods");
        Check(ObjectClassifier::CanSupportObjects(Kind::Tree, "Landscape\\Trees\\TreePineForestCutStump01.nif"), "A stump can carry things");
        Check(ObjectClassifier::CanSupportObjects(Kind::Furniture, "Furniture\\Farm\\FarmTable01.nif"), "A table carries things");
        ObjectDescriptor placed{};
        placed.isCreatedInGame = true;
        placed.formType = static_cast<std::uint8_t>(KnownFormType::Static);
        Check(ObjectClassifier::IsScriptPlaced(placed), "A static placed by a script is left to the mod that made it");
        placed.formType = static_cast<std::uint8_t>(KnownFormType::Container);
        Check(!ObjectClassifier::IsScriptPlaced(placed), "A container made while playing still breaks");
        placed.formType = static_cast<std::uint8_t>(KnownFormType::Misc);
        Check(!ObjectClassifier::IsScriptPlaced(placed), "Dropped things still break");
    }

    void TestSignRoles()
    {
        using Fluggegecheimen::SignRole;
        const auto role = [](const char* model, float x, float y, float z) {
            return Fluggegecheimen::ObjectClassifier::ClassifySign("", model, x, y, z);
        };
        Check(role("Clutter\\Signage\\RoadSigns\\RoadSignPost01.nif", 24, 24, 220) == SignRole::Post, "Sign post by shape");
        Check(role("Clutter\\Signage\\RoadSigns\\Base.nif", 190, 20, 200) == SignRole::Post, "Sign post with an arm");
        Check(role("Clutter/Signage/RoadSigns/Whiterun01.nif", 100, 8, 24) == SignRole::Board, "Board in the same folder");
        Check(role("Clutter\\RoadSignPostWhiterun.nif", 100, 8, 24) == SignRole::Board, "A flat board stays a board despite its name");
        Check(role("Clutter\\WoodPole.nif", 12, 12, 200) == SignRole::Post, "Plain pole can hold signs");
        Check(role("Clutter\\Barrel01.nif", 60, 60, 90) == SignRole::None, "Barrel is no post");
        Check(role("Clutter\\Signage\\Broken.nif", 0, 0, 0) == SignRole::None, "No bounds, no role");

        auto& cfg = Fluggegecheimen::Config::GetSingleton();
        cfg.ResetToDefaults();
        cfg.LoadFromIniString("bSignsHangOnPost=false\n");
        cfg.ResetToDefaults();
    }

    void TestProjectilesAndEffectsNeverBreak()
    {
        using Fluggegecheimen::ObjectClassifier;
        auto& cfg = Fluggegecheimen::Config::GetSingleton();
        cfg.ResetToDefaults();
        const auto classify = [&](int refType, int baseType, const char* model) {
            Fluggegecheimen::ObjectDescriptor d{};
            d.refFormType = static_cast<std::uint8_t>(refType);
            d.formType = static_cast<std::uint8_t>(baseType);
            d.modelPath = model;
            return ObjectClassifier::Classify(d, cfg.GetSettings(), cfg.GetOverrides());
        };
        // The same model as a plain placed object breaks, so only the form type can be what stops it
        Check(classify(0x3D, 34, "Clutter\\Barrel01.nif").destructible, "A placed barrel breaks");
        for (int t = 0x3F; t <= 0x46; ++t) {
            Check(!classify(t, 34, "Clutter\\Barrel01.nif").destructible, "Projectile and hazard references never break");
        }
        for (const int t : { 0x32, 0x33, 0x55, 0x57, 0x58, 0x7D }) {
            Check(!classify(0x3D, t, "Clutter\\Barrel01.nif").destructible, "Projectile and effect base objects never break");
        }
        Check(!classify(0x57, 0x57, "Magic\\FireStormAreaEffect.nif").destructible, "A live explosion never breaks");
        for (const int t : { 24, 28, 32, 34, 36, 38, 39, 40, 0x3D }) {
            Check(!ObjectClassifier::IsTransientEffect(static_cast<std::uint8_t>(t)), "Ordinary objects are not effects");
        }
    }

    void TestBreakQueueSpreadsBursts()
    {
        {
            // A job called off (its object was restored) does not come
            Fluggegecheimen::BreakQueue<int> off;
            off.BeginFrame(0);
            off.Push(1);
            off.Push(2);
            off.Push(3);
            off.EraseIf([](int job) { return job == 2; });
            const auto first = off.TakeNext();
            const auto second = off.TakeNext();
            Check(first && *first == 1 && second && *second == 3 && !off.TakeNext(), "A job called off is not started");
        }
        Fluggegecheimen::BreakQueue<int> q;
        for (int i = 0; i < 5; ++i) {
            q.Push(i);
        }
        std::vector<int> order;
        const auto frame = [&](int limit) {
            q.BeginFrame(limit);
            int n = 0;
            while (auto job = q.TakeNext()) {
                Check(q.TryBreak(), "A job that may start may also break");
                order.push_back(*job);
                ++n;
            }
            return n;
        };
        Check(frame(2) == 2, "Two per frame");
        q.PushFront(99);
        Check(frame(2) == 2, "Still two per frame");
        Check(frame(2) == 2 && frame(2) == 0, "The rest follow, then nothing is left");
        Check(order == std::vector<int>({ 0, 1, 99, 2, 3, 4 }), "In order, with what must go next first");

        // Meshes that arrive late count too
        q.BeginFrame(2);
        q.Push(7);
        Check(q.TryBreak() && q.TryBreak() && !q.TryBreak(), "Late meshes share the same limit");
        Check(!q.TakeNext() && q.Size() == 1, "A full frame starts nothing more and loses nothing");
        Check(frame(0) == 1, "The waiting one breaks later");

        for (int i = 0; i < 50; ++i) {
            q.Push(i);
        }
        Check(frame(0) == 50, "0 means no limit");

        auto& cfg = Fluggegecheimen::Config::GetSingleton();
        cfg.ResetToDefaults();
        Check(cfg.GetSettings().maxBreaksPerFrame == 2, "Two breaks per frame by default");
        cfg.LoadFromIniString("[Physics]\niMaxBreaksPerFrame=5\n");
        Check(cfg.GetSettings().maxBreaksPerFrame == 5, "iMaxBreaksPerFrame is read");
        cfg.LoadFromIniString("[Physics]\niMaxBreaksPerFrame=-3\n");
        Check(cfg.GetSettings().maxBreaksPerFrame == 0, "iMaxBreaksPerFrame is clamped");
        cfg.ResetToDefaults();
    }

    void TestFloorGuard()
    {
        Check(std::abs(Geom::BoxReachDown({ 0, 0, 1 }, { 10, 20, 3 }) - 3.0f) < 1e-4f, "Flat box reach");
        Check(std::abs(Geom::BoxReachDown({ 0, -1, 0 }, { 10, 20, 3 }) - 20.0f) < 1e-4f, "Box on its side reach");
        Check(Geom::FloorLift(50.0f, 5.0f, 0.0f) == 0.0f, "A piece above the floor stays where it is");
        const float lift = Geom::FloorLift(1.0f, 5.0f, 0.0f);
        Check(1.0f + lift - 5.0f > 0.0f && lift < 6.0f, "A piece in the floor is raised just onto it");
        Check(-30.0f + Geom::FloorLift(-30.0f, 5.0f, 0.0f) - 5.0f > 0.0f, "A piece below the floor is raised onto it");
        // Floors can report either side's normal
        for (const float nz : { 1.0f, -1.0f }) {
            const Vec3 p = Geom::BackThroughSurface({ 0, 0, 10 }, { 0, 0, 0 }, { 0, 0, nz }, 4.0f);
            Check(std::abs(p.z - 4.0f) < 1e-4f, "A fallen piece goes back above the floor");
        }
        {
            // A plank (2 x 10 x 60) standing upright, one of its long axes up: it reaches 60 down, not 2
            const Vec3  rx{ 1, 0, 0 }, ry{ 0, 0, -1 }, rz{ 0, 1, 0 };
            const Vec3  half{ 2, 60, 10 };
            const float reach = Geom::BoxReachAlong(rx, ry, rz, half, { 0, 0, 1 });
            Check(std::abs(reach - 60.0f) < 1e-4f, "An upright plank reaches down by its length");
            Check(std::abs(Geom::BoxReachAlong(rx, ry, rz, half, { 1, 0, 0 }) - 2.0f) < 1e-4f, "and sideways by its thickness");
            const Vec3 p = Geom::BackThroughSurface({ 0, 0, 10 }, { 0, 0, 0 }, { 0, 0, 1 }, reach + 1.0f);
            Check(p.z - reach > 0.0f, "Put back, no part of it is in the floor");
        }
        Check(!Geom::LeavesSolid(false, {}, { 0, 0, 1 }, false), "A piece that falls through a floor is put back");
        Check(Geom::LeavesSolid(true, { 0, 0, 1 }, { 0, 0, 1 }, false), "through the same floor again: it comes out of something, let it go");
        Check(!Geom::LeavesSolid(true, { 1, 0, 0 }, { 0, 0, 1 }, false), "First the wall, then the floor of a house: put back");
        Check(Geom::LeavesSolid(false, {}, { 0, 0, 1 }, true), "Between the two sides of a deck: let it go");
        Check(Geom::BackThroughSurface({ -5, 0, 10 }, { 0, 0, 10 }, { 1, 0, 0 }, 4.0f).x < 0.0f, "A piece goes back to its side of a wall");

        // A shelf standing at 0: the bottle on its top board (70) must not count as the floor, a floor at 5 must
        Check(Geom::FloorSearchTop(0.0f) < 70.0f && Geom::FloorSearchTop(0.0f) > 5.0f, "The floor is searched near the object's foot");

        const std::uint64_t debris = 0x01013049023A6637ull;  // small debris in the game's own table
        for (const std::uint32_t layer : { 1u, 13u, 17u }) {
            Check(Geom::LayerStops(debris, layer), "Statics, terrain and ground stop pieces");
        }
        for (const std::uint32_t layer : { 15u, 27u, 31u, 64u }) {
            Check(!Geom::LayerStops(debris, layer), "Non-collidable, invisible walls and stair helpers do not stop pieces");
        }
    }

    void TestDecorationsBreakWithTheirFurniture()
    {
        using Fluggegecheimen::ObjectClassifier;
        // Dragonsreach: NobleTableLong03 and its runner, bounds from Skyrim.esm
        const Vec3 tableLo{ -302, -60, 0 }, tableHi{ 302, 60, 64 };
        Check(ObjectClassifier::IsDecorationBox({ -302, -37, 24 }, { 302, 37, 63 }, tableLo, tableHi), "A runner lies on its table");
        Check(!ObjectClassifier::IsDecorationBox({ -128, -128, 0 }, { 128, 128, 0 }, tableLo, tableHi), "A floor tile is no decoration");
        Check(!ObjectClassifier::IsDecorationBox({ -35, -36, -31 }, { 34, 36, 514 }, tableLo, tableHi), "A pillar is no decoration");
        Check(!ObjectClassifier::IsDecorationBox({ -302, 50, 10 }, { 302, 90, 63 }, tableLo, tableHi), "A wall panel behind it is no decoration");

        auto& cfg = Fluggegecheimen::Config::GetSingleton();
        cfg.ResetToDefaults();
        auto overrides = cfg.GetOverrides();
        overrides.protectedEditorIds = { "whiterun", "arch" };
        Fluggegecheimen::ObjectDescriptor d{};
        d.refFormType = 0x3D;
        d.formType = 34;
        d.editorId = "NobleTableLong03ClothWR01";
        d.modelPath = "Architecture\\WhiteRun\\WRClutter\\NobleTableLong03ClothWR01.nif";
        d.diagonalExtent = 610.0f;
        Check(!ObjectClassifier::Classify(d, cfg.GetSettings(), overrides).destructible, "The runner cannot be broken by itself");
        d.isDecorationOnBroken = true;
        const auto cls = ObjectClassifier::Classify(d, cfg.GetSettings(), overrides);
        Check(cls.destructible && cls.kind == DestructibleKind::GenericProp, "The runner breaks with its table");
        d.isQuestObject = true;
        Check(!ObjectClassifier::Classify(d, cfg.GetSettings(), overrides).destructible, "Quest objects stay protected");

        // Cloth is a sheet without thickness: it must still give pieces
        auto sheet = MakeBoxMesh(302, 37, 0);
        sheet.submeshes[0].vertices.resize(12);
        sheet.submeshes[0].indices.resize(12);
        sheet.RecomputeBounds();
        FractureParams fp{};
        fp.kind = DestructibleKind::GenericProp;
        Check(FracturePlanner::PlanFracture(sheet, fp).size() > 1, "A flat cloth is cut into pieces");
    }

    void TestSupportedObjectsFallWhole()
    {
        using namespace Fluggegecheimen;
        using OC = ObjectClassifier;
        Check(OC::FallsWhole("", "Hylios\\clutter\\Books\\BookPileLarge01.nif", { 30, 45, 20 }), "A pile of books");
        Check(OC::FallsWhole("", "Clutter\\Common\\InkWell01.nif", { 4, 4, 5 }), "An ink well");
        Check(!OC::FallsWhole("", "Architecture\\Whiterun\\NobleTableLong03ClothWR01.nif", { 100, 60, 10 }), "A table runner breaks");
        Check(!OC::FallsWhole("", "Furniture\\Noble\\NobleShelf02.nif", { 82, 28, 201 }), "A shelf breaks");

        Settings         settings{};
        OverrideDatabase none{};
        ObjectDescriptor d{};
        d.formType = static_cast<std::uint8_t>(KnownFormType::Static);
        d.modelPath = "Clutter\\Common\\InkWell01.nif";
        d.diagonalExtent = 6.0f;
        Check(!OC::Classify(d, settings, none).destructible, "Too small to be broken");
        d.isFalling = true;
        Check(OC::Classify(d, settings, none).destructible, "But it falls");
        d.isQuestObject = true;
        Check(!OC::Classify(d, settings, none).destructible, "Quest objects stay");

        // What a script placed while playing is left alone; what was dropped can still break
        ObjectDescriptor placed{};
        placed.formType = static_cast<std::uint8_t>(KnownFormType::Ammo);  // Durability VR's bursting shield is one
        placed.modelPath = "durability\\ExplodingShield.nif";
        placed.diagonalExtent = 60.0f;
        placed.isCreatedInGame = true;
        placed.formType = static_cast<std::uint8_t>(KnownFormType::Static);
        Check(OC::IsScriptPlaced(placed), "A static placed by a script");
        ObjectDescriptor dropped{};
        dropped.formType = static_cast<std::uint8_t>(KnownFormType::Potion);
        dropped.modelPath = "Clutter\\Potions\\PotionStaminaLesser.nif";
        dropped.diagonalExtent = 30.0f;
        dropped.isCreatedInGame = true;
        Check(OC::Classify(dropped, settings, none).destructible, "A dropped potion still breaks");

        // A flat box, well away from its own origin
        RawMesh box;
        SubMesh sm;
        for (int i = 0; i < 8; ++i) {
            RawVertex v{};
            v.pos = { (i & 1) ? 120.0f : 100.0f, (i & 2) ? 30.0f : 0.0f, (i & 4) ? 6.0f : 0.0f };
            sm.vertices.push_back(v);
        }
        sm.indices = { 0, 2, 1, 1, 2, 3, 4, 5, 6, 5, 7, 6, 0, 1, 4, 1, 5, 4, 2, 6, 3, 3, 6, 7, 0, 4, 2, 2, 4, 6, 1, 3, 5, 3, 7, 5 };
        box.submeshes.push_back(sm);
        box.RecomputeBounds();
        FractureParams params{};
        const auto     whole = FracturePlanner::PlanWhole(box, params);
        Check(whole.role == ShardRole::Whole && whole.mesh.TotalTriangles() == 12, "It stays in one piece");
        Check(whole.linearVelocityLocal.LengthSq() == 0.0f, "It only falls");
        Check((whole.localOffset - Vec3{ 110.0f, 15.0f, 3.0f }).Length() < 0.5f, "It starts where it stood");
        const auto h = whole.boxHalfExtents;
        Check(std::abs(h.x * h.y * h.z - 10.0f * 15.0f * 3.0f) < 100.0f, "Its collision has its size");

        // Falling objects do not use up the breaks of a frame, up to a limit
        BreakQueue<int> q;
        for (int i = 0; i < 20; ++i) {
            q.Push(i);
        }
        q.BeginFrame(2);
        int started = 0;
        while (q.TakeNext()) {
            q.StartedCheap();
            Check(q.TryBreak(true), "A falling object that may start may also fall");
            ++started;
        }
        Check(started == 6, "Four falling ones for free, then two more");

        auto& cfg = Config::GetSingleton();
        cfg.ResetToDefaults();
        Check(cfg.GetSettings().supportedObjectsFall && cfg.GetSettings().maxFallenObjects == 64, "On by default");
        cfg.LoadFromIniString("[Categories]\nbSupportedObjectsFall=false\niMaxFallenObjects=2\nfFallenObjectLifetimeSec=30\n");
        Check(!cfg.GetSettings().supportedObjectsFall && cfg.GetSettings().maxFallenObjects == 8 && cfg.GetSettings().fallenObjectLifetimeSec == 30.0f,
              "The settings are read and kept in range");
        cfg.ResetToDefaults();
    }

    void TestLightsAndTheirSupports()
    {
        using namespace Fluggegecheimen;
        using OC = ObjectClassifier;
        const auto role = [](KnownFormType t, const char* model) { return OC::ClassifyLight(static_cast<std::uint8_t>(t), "", model); };
        Check(role(KnownFormType::Light, "Clutter\\Candles\\CandleHornTable01.nif") == LightRole::Fixture, "Lit candle");
        Check(role(KnownFormType::Light, "") == LightRole::Flame, "Bare light source");
        Check(role(KnownFormType::Static, "Clutter/TorchSconce01.nif") == LightRole::Fixture, "Static torch");
        Check(role(KnownFormType::MoveableStatic, "Effects\\FXFireWithEmbers01.nif") == LightRole::Flame, "Fire effect");
        Check(role(KnownFormType::Static, "Effects\\FXWaterfallBody.nif") == LightRole::None, "Waterfall");
        Check(role(KnownFormType::Static, "Clutter\\Barrel01.nif") == LightRole::None, "Barrel");
        Check(role(KnownFormType::Misc, "Clutter\\Candle.nif") == LightRole::None, "Loose items fall on their own");

        const Vec3 tableLo{ -60, -30, 0 }, tableHi{ 60, 30, 50 }, postLo{ -8, -8, 0 }, postHi{ 8, 8, 160 };
        Check(OC::ClassifyAttachment({ 10, 0, 50 }, { 16, 6, 62 }, tableLo, tableHi) == Attachment::Rests, "Candle on a table");
        Check(OC::ClassifyAttachment({ 10, 0, 25 }, { 16, 6, 37 }, tableLo, tableHi) == Attachment::Rests, "Candle on a shelf board");
        Check(OC::ClassifyAttachment({ 64, 0, 0 }, { 84, 20, 90 }, tableLo, tableHi) == Attachment::None, "Candelabra on the floor beside it");
        Check(OC::ClassifyAttachment({ 8, -5, 110 }, { 30, 5, 150 }, postLo, postHi) == Attachment::Mounted, "Torch on the side of a post");
        Check(OC::ClassifyAttachment({ -5, -5, 158 }, { 5, 5, 190 }, postLo, postHi) == Attachment::Rests, "Torch on top of a post");
        Check(OC::ClassifyAttachment({ 80, -5, 110 }, { 100, 5, 150 }, postLo, postHi) == Attachment::None, "Torch on another post");
        Check(OC::ClassifyAttachment({ -5, -5, 200 }, { 5, 5, 220 }, tableLo, tableHi) == Attachment::None, "Lamp under the ceiling");
        Check(OC::IsFlameOf({ 13, 3, 66 }, { 10, 0, 50 }, { 16, 6, 62 }, true), "Candle flame");
        Check(!OC::IsFlameOf({ 0, 0, 2 }, tableLo, tableHi, false), "A fire on the floor is not the table's");
        // A shelf turned 45 degrees: its world box reaches 57 units each way, the shelf itself is 20 deep
        const Vec3 shelfLo{ -70, -10, 0 }, shelfHi{ 70, 10, 120 };
        Check(OC::IsInFootprint({ 60, 8, 60 }, shelfLo, shelfHi, 4.0f), "On the shelf");
        Check(!OC::IsInFootprint({ 0, 40, 60 }, shelfLo, shelfHi, 4.0f), "On the wall beside the shelf");
        Check(!OC::IsInFootprint({ 0, 0, 0 }, {}, {}, 4.0f), "No bounds");
        // RuinShelfSmallFull01 at z -87.5: its record starts 25 up, the urns on its lowest board stand 21.5 up
        using RH = OC::RestHeight;
        Check(OC::ClassifyRestHeight(-66.0f, -62.5f, 131.5f) == RH::AtBottom, "Urn on the lowest board, below the record's size");
        Check(OC::ClassifyRestHeight(-87.5f, -87.5f, -10.0f) == RH::AtBottom, "Basket on the floor under a table: the floor decides");
        Check(OC::ClassifyRestHeight(-21.0f, -62.5f, 131.5f) == RH::On, "Pot on a middle board");
        Check(OC::ClassifyRestHeight(140.0f, -62.5f, 131.5f) == RH::On, "Jar on top");
        Check(OC::ClassifyRestHeight(160.0f, -62.5f, 131.5f) == RH::None, "Lamp hanging above");
        Check(OC::ClassifyRestHeight(-75.0f, -62.5f, 131.5f) == RH::None, "Well below it");

        Settings         settings{};
        OverrideDatabase never{};
        never.rules.push_back({ "brazier|lantern", DestructibleKind::None, 1.0f });
        ObjectDescriptor d{};
        d.formType = static_cast<std::uint8_t>(KnownFormType::Light);
        d.modelPath = "Clutter\\Lantern01.nif";
        d.diagonalExtent = 4.0f;
        Check(!OC::Classify(d, settings, never).destructible, "A light cannot be broken by hitting it");
        d.isLightOnBroken = true;
        Check(OC::Classify(d, settings, never).destructible, "It goes when its support goes");
        d.isPersistentRef = d.isScriptedOrLinked = true;
        Check(!OC::Classify(d, settings, never).destructible, "Scripted lights are left alone");

        auto& cfg = Config::GetSingleton();
        cfg.ResetToDefaults();
        Check(cfg.GetSettings().lightsBreakWithSupport, "On by default");
        cfg.LoadFromIniString("bLightsBreakWithSupport=false\n");
        Check(!cfg.GetSettings().lightsBreakWithSupport, "bLightsBreakWithSupport is read");
        cfg.ResetToDefaults();
    }
    // A quadrant the way the game keeps it: 40-byte vertices, full float positions without the "full precision" flag
    std::vector<std::uint8_t> MakeLandBlob(float originX, float originY)
    {
        std::vector<std::uint8_t> blob(kLandVerts * 40);
        for (int y = 0; y < kLandGrid; ++y) {
            for (int x = 0; x < kLandGrid; ++x) {
                std::uint8_t* v = blob.data() + static_cast<std::size_t>(y * kLandGrid + x) * 40;
                const float   p[4]{ originX + static_cast<float>(x) * 128.0f, originY + static_cast<float>(y) * 128.0f, 50.0f, 0.0f };
                std::memcpy(v, p, 16);
                v[20] = 128;
                v[21] = 128;
                v[22] = 255;  // normal: up
                v[28] = v[29] = v[30] = v[31] = 200;
                v[32] = static_cast<std::uint8_t>(x * 15);  // texture weight rising along X
            }
        }
        return blob;
    }

    void TestLandCraters()
    {
        constexpr std::uint64_t kDesc = 0x000BB0080765040Aull;  // from a player's log ("not supported" up to 1.9.0)
        LandLayout              l{};
        Check(ParseLandLayout(kDesc, l), "The game's own landscape vertex format is read");
        Check(l.stride == 40 && l.offUV == 16 && l.offNormal == 20 && l.offColor == 28 && l.tail == 20, "Landscape attribute offsets");
        Check(!ParseLandLayout(0x0003B00000000204ull, l), "Half float positions are refused, not misread");
        Check(ParseLandLayout(kDesc, l), "Read again");

        Vec3 at{};
        Check(!GroundBlowOffset({ 0.0f, 0.95f, -0.312f }, 108.0f, 145.0f, at), "A level blow leaves the ground alone");
        Check(GroundBlowOffset({ 0.0f, 0.8f, -0.6f }, 108.0f, 145.0f, at) && at.y > 100.0f && at.y <= 131.0f, "A blow aimed down lands within reach");
        Check(GroundBlowOffset({ 0.0f, 0.0f, -1.0f }, 108.0f, 145.0f, at) && at.y == 0.0f, "Straight down: at the feet");
        Check(!UsableSystemGroup(0) && !UsableSystemGroup(1) && UsableSystemGroup(kSpareSystemGroup), "Rays never use the groups 0 and 1");

        std::vector<std::uint16_t> idx;
        for (int y = 0; y < 16; ++y) {
            for (int x = 0; x < 16; ++x) {
                const auto a = static_cast<std::uint16_t>(y * 17 + x);
                for (int k : { 0, 1, 18, 0, 18, 17 }) {
                    idx.push_back(static_cast<std::uint16_t>(a + k));
                }
            }
        }
        // All four quadrant nodes stand in the middle of the cell; each point of the cell must find its quadrant
        const float ox[4]{ -2048, 0, -2048, 0 }, oy[4]{ -2048, -2048, 0, 0 };
        for (int q = 0; q < 4; ++q) {
            const auto  blob = MakeLandBlob(ox[q], oy[q]);
            const float px = ox[q] + 700.0f, py = oy[q] + 1333.0f;
            for (int o = 0; o < 4; ++o) {
                Check(LandCovers(MakeLandBlob(ox[o], oy[o]).data(), 40, px, py) == (o == q), "A point belongs to exactly one quadrant");
            }
            RawMesh mesh;
            mesh.submeshes.emplace_back();
            Check(DecodeLand(blob, l, idx.data(), idx.size(), mesh.submeshes[0]), "Landscape quadrant is read");
            const auto same = EncodeLand(mesh.submeshes[0], blob, l);
            Check(same.size() == blob.size(), "Untouched quadrant keeps its size");
            const auto res = CarveSphere(mesh, { px, py, 50.0f + 9.0f }, 18.0f, 0.3f, 6, 30000, 0.72f);
            Check(res.movedVertices > 20, "A crater moves vertices of the refined ground");
            float lowest = 1e9f;
            for (const auto& v : mesh.submeshes[0].vertices) {
                lowest = std::min(lowest, v.pos.z);
            }
            Check(lowest < 43.0f && lowest > 40.0f, "The crater is about half its radius deep");
            const auto out = EncodeLand(mesh.submeshes[0], blob, l);
            Check(out.size() == mesh.submeshes[0].vertices.size() * 40, "Refined quadrant is written back");
            bool weightsOk = true, inside = true;
            for (std::size_t i = kLandVerts; i < mesh.submeshes[0].vertices.size(); ++i) {
                float p[3];
                std::memcpy(p, out.data() + i * 40, 12);
                const float want = (p[0] - ox[q]) / 128.0f * 15.0f;
                weightsOk = weightsOk && std::fabs(static_cast<float>(out[i * 40 + 32]) - want) < 1.1f;
                inside = inside && p[0] >= ox[q] - 1 && p[0] <= ox[q] + 2049 && p[1] >= oy[q] - 1 && p[1] <= oy[q] + 2049;
            }
            Check(weightsOk, "Texture weights of new points are blended from the right neighbours");
            Check(inside, "New points stay inside the quadrant");
        }
    }

    // Runs the code that the game will run in place of its call
    void TestLandDecalCode()
    {
        static const std::uint16_t shared[3]{};
        static const std::uint16_t own[3]{};
        const auto                 gameFunction = +[]() -> const std::uint16_t* { return shared; };
        for (const bool r13 : { false, true }) {
            const auto stub = Engine::OwnIndicesFirst(r13, reinterpret_cast<std::uintptr_t>(gameFunction));
            // push r; sub rsp, 0x20; mov r, rcx; call stub; add rsp, 0x20; pop r; ret
            std::vector<std::uint8_t> code = r13 ? std::vector<std::uint8_t>{ 0x41, 0x55, 0x48, 0x83, 0xEC, 0x20, 0x49, 0x89, 0xCD, 0xE8, 7, 0, 0, 0, 0x48, 0x83, 0xC4, 0x20, 0x41, 0x5D, 0xC3 }
                                                 : std::vector<std::uint8_t>{ 0x41, 0x54, 0x48, 0x83, 0xEC, 0x20, 0x49, 0x89, 0xCC, 0xE8, 7, 0, 0, 0, 0x48, 0x83, 0xC4, 0x20, 0x41, 0x5C, 0xC3 };
            code.insert(code.end(), stub.begin(), stub.end());
            auto* memory = ::VirtualAlloc(nullptr, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
            std::memcpy(memory, code.data(), code.size());
            const auto  run = reinterpret_cast<const std::uint16_t* (*)(const void*)>(memory);
            const void* withOwn[2]{ nullptr, own };
            const void* without[2]{ nullptr, nullptr };
            Check(run(withOwn) == own, "A shape with indices of its own gives those");
            Check(run(without) == shared, "The game's own ground still uses the shared list");
            ::VirtualFree(memory, 0, MEM_RELEASE);
        }
    }

    void TestPavingCraters()
    {
        using Fluggegecheimen::IsPaving;
        for (const char* m : { "Architecture\\WhiteRun\\WRTerrain\\WRMainRoadMarket.nif", "architecture/whiterun/wrterrain/WRBanneredMareBase01.nif",
                               "Architecture\\Solitude\\SolitudeBaseMarket.nif", "Architecture\\Windhelm\\WHValunstrad12.nif", "Landscape\\Roads\\RoadStraight01.nif",
                               "Architecture\\Riften\\RTPlaza02.nif", "SomeMod\\Town\\CobbleStreet03.nif" }) {
            Check(IsPaving(m), "Streets and roads take craters");
        }
        for (const char* m : { "Architecture\\WhiteRun\\WRBuildings\\WRHouseStores02.nif", "Clutter\\Signage\\RoadSigns\\RoadSignRiften01.nif", "MarkerRoad01.nif",
                               "Architecture\\WhiteRun\\WRTerrain\\WRWaterPool01.nif", "Architecture\\Whiterun\\WRTerrain\\WRSkyforge01LOD.nif", "" }) {
            Check(!IsPaving(m), "Houses, signs, water and distant versions do not");
        }

        // The usual static vertex: half float positions (28 bytes) or full ones (32 bytes)
        constexpr std::uint64_t flags = 0x3Bull << 44;  // vertex, UV, normal, tangent, colour
        const auto              desc = [&](std::uint64_t dwords, std::uint64_t uv) {
            return flags | dwords | (uv << 8) | ((uv + 1) << 16) | ((uv + 2) << 20) | ((uv + 3) << 24);
        };
        for (const bool full : { false, true }) {
            ShapeLayout l{};
            Check(ParseShapeLayout(full ? desc(8, 4) : desc(6, 2), l) && l.fullPos == full && l.stride == (full ? 32u : 24u), "Vertex format of a static is read");
            SubMesh flat{};
            flat.vertices.resize(4);
            const Vec3 corner[4]{ { -400, -400, 8 }, { 400, -400, 8 }, { 400, 400, 8 }, { -400, 400, 8 } };
            for (int i = 0; i < 4; ++i) {
                flat.vertices[i].pos = corner[i];
                flat.vertices[i].uv = { corner[i].x / 128.0f, corner[i].y / 128.0f };
                flat.vertices[i].color = { 200, 180, 160, static_cast<std::uint8_t>(i * 60) };
            }
            flat.indices = { 0, 1, 2, 0, 2, 3 };
            const auto                       blob = EncodeShape(flat, l);
            const std::vector<std::uint16_t> idx{ 0, 1, 2, 0, 2, 3 };
            RawMesh                          mesh;
            mesh.submeshes.emplace_back();
            Check(blob.size() == 4 * l.stride && DecodeShape(blob.data(), 4, l, idx.data(), 6, mesh.submeshes[0]), "Written and read back");
            Check((mesh.submeshes[0].vertices[2].pos - corner[2]).Length() < 0.01f && mesh.submeshes[0].vertices[2].color[3] == 120, "Nothing is lost");
            Check(EncodeShape(mesh.submeshes[0], l) == blob, "A second round gives the same bytes");
            float shift = 0.0f;
            Check(SurfaceAlong(mesh.submeshes[0], { 90, 35, 0 }, { 0, 0, 1 }, 30.0f, shift) && std::fabs(shift - 8.0f) < 0.05f, "The surface above the hit is found");
            Check(!SurfaceAlong(mesh.submeshes[0], { 900, 35, 0 }, { 0, 0, 1 }, 30.0f, shift), "Beside the shape there is none");
            const Vec3 up{ 0, 0, 1 };
            const auto res = CarveSphere(mesh, { 90, 35, 8 + 9 }, 18.0f, 0.3f, 10, 20000, 0.75f, &up);
            float      lowest = 99.0f;
            for (const auto& v : mesh.submeshes[0].vertices) {
                lowest = std::min(lowest, v.pos.z);
            }
            Check(res.movedVertices > 20 && lowest < 0.5f && lowest > -2.0f, "A crater in the middle of a large slab");
            Check(!ParseShapeLayout(desc(8, 4) | (0x40ull << 44), l), "Skinned shapes are left alone");
        }
    }

    void TestSwingTiming()
    {
        using Fluggegecheimen::DistanceToBlade;
        using Fluggegecheimen::SwingTimer;
        using Strike = SwingTimer::Strike;
        Check(std::fabs(DistanceToBlade({ 30, 5, 0 }, { 0, 0, 0 }, { 70, 0, 0 }) - 5.0f) < 1e-3f, "Beside the blade");
        Check(std::fabs(DistanceToBlade({ 100, 0, 0 }, { 0, 0, 0 }, { 70, 0, 0 }) - 30.0f) < 1e-3f, "Beyond the tip");

        // Follows distances frame by frame; returns the frame of the blow
        const auto run = [](SwingTimer& t, std::initializer_list<float> distances, Strike& why) {
            int frame = 0;
            for (const float d : distances) {
                why = t.Step(0.016f, d, false);
                if (why != Strike::No) {
                    return frame;
                }
                ++frame;
            }
            return -1;
        };
        Strike why{};
        SwingTimer a;
        a.Start(0.5f);
        Check(run(a, { 90, 80, 60, 35, 10, 30 }, why) == 4 && why == Strike::Touch, "Lands on touch, not when the swing begins");
        a.Start(0.5f);
        Check(!a.Active(), "The other graph's event right after the blow is the same swing");
        (void)a.Step(0.3f, std::nullopt, false);
        a.Start(0.5f);
        Check(run(a, { 90, 100, 115, 110, 80, 45, 41, 43, 55 }, why) == 8 && why == Strike::Closest, "Out of reach: when the blade has passed, not while it swings back");
        SwingTimer b;
        b.Start(0.5f);
        Check(b.Step(0.016f, std::nullopt, false) == Strike::No && b.Step(0.016f, 80.0f, true) == Strike::HitFrame, "The game's own hit counts");
        SwingTimer c;
        c.Start(0.5f);
        int frames = 0;
        while (c.Step(0.016f, std::nullopt, false) == Strike::No && frames < 100) {
            ++frames;
        }
        Check(frames >= 30 && frames <= 33 && !c.Active(), "Nothing known: half a second");
        SwingTimer d;
        d.Start(0.5f);
        d.Cancel();
        Check(d.Step(0.016f, 5.0f, true) == Strike::No, "An interrupted attack does not land");
        d.Start(0.5f);
        (void)d.Step(0.1f, std::nullopt, false);
        d.Start(0.5f);
        Check(d.Active() && d.Age() > 0.05f, "A repeated event does not restart the swing");
    }

    void TestOneSwingOneTarget()
    {
        using Fluggegecheimen::BlowFilter;
        const auto run = [](BlowFilter& f, float seconds, bool swinging) {
            std::uint32_t got = 0;
            for (float t = 0.0f; t < seconds; t += 0.016f) {
                if (const auto id = f.Step(0.016f, swinging)) {
                    got = got ? 0xFFFFFFFFu : *id;
                }
            }
            return got;
        };
        BlowFilter a;  // the log of 1.12.1: barrel aimed at, roof 34 ms later, partition 160 ms later
        a.OnLanded(true);
        (void)run(a, 0.034f, false);
        Check(!a.Add(0xE8, 0.6f), "The roof above the barrel stays");
        (void)run(a, 0.126f, false);
        Check(!a.Add(0xF4, 0.4f) && run(a, 1.0f, false) == 0, "The wall beside it stays");
        Check(a.Add(0xF4, 0.0f) && run(a, 1.0f, false) == 0xF4, "Later blows are not swallowed");
        BlowFilter b;  // fists: the game reports the barrel before our blow lands
        Check(b.Add(0xE5, 0.0f) && run(b, 0.06f, true) == 0, "A report waits for the blow");
        b.OnLanded(true);
        Check(run(b, 1.0f, false) == 0, "The barrel is struck once, its pieces are not");
        BlowFilter c;  // our blow met nothing
        c.OnLanded(false);
        Check(c.Add(1, 0.6f) && c.Add(2, 0.2f) && c.Add(3, 0.4f) && run(c, 0.3f, false) == 2, "Nothing met: the reported one nearest to the aim, only that");
        Check(!c.Add(4, 0.0f), "and nothing more of the same swing");
        BlowFilter d;  // an attack whose animation tells us nothing
        Check(d.Add(7, 0.1f) && run(d, 0.3f, false) == 7, "Without a swing the game's report counts");
        BlowFilter e;
        (void)e.Add(8, 0.1f);
        Check(run(e, 0.6f, true) == 0 && run(e, 0.3f, true) == 8, "A swing that never lands does not lose the report");
    }

    void TestThingsInBuildingFolders()
    {
        using Fluggegecheimen::ObjectClassifier;
        using Kind = Geom::DestructibleKind;
        OverrideDatabase ovr{};  // as shipped
        ovr.protectedEditorIds = { "whiterun", "castle", "wall", "bridge", "floor", "stair", "arch", "foundation" };
        ovr.rules.push_back({ "bush|plants\\", Kind::Bush, 1.0f });
        ovr.rules.push_back({ "tree|pine", Kind::Tree, 1.0f });
        ovr.rules.push_back({ "rock|boulder|stone|ore|cliff", Kind::Rock, 1.0f });
        Settings   s{};
        const auto classify = [&](const char* model, float extent = 300.0f, KnownFormType type = KnownFormType::Static, bool locked = false) {
            ObjectDescriptor d{};
            d.formType = static_cast<std::uint8_t>(type);
            d.modelPath = model;
            d.diagonalExtent = extent;
            d.height = 30.0f;
            d.isLocked = locked;
            return ObjectClassifier::Classify(d, s, ovr);
        };
        Check(!classify("Furniture\\SitCrossLeggedMarker.nif", 100.0f, KnownFormType::Furniture).destructible &&
                  !classify("_pgpatcher_dups/1/furniture/smeltermarker.nif", 100.0f, KnownFormType::Furniture).destructible,
              "Invisible furniture markers cannot be broken");
        Check(classify("Furniture\\CommonChair01.nif", 100.0f, KnownFormType::Furniture).destructible &&
                  classify("Markers\\Furniture\\Bench01.nif", 100.0f, KnownFormType::Furniture).destructible,
              "Real furniture can");
        for (const char* m : { "MarkerXHeading.nif", "MarkerX.nif", "Markers\\Marker_LinkMarker.nif", "meshes/markers/ImpactMarker01.nif" }) {
            Check(!classify(m, 170.0f).destructible && !classify(m, 170.0f, KnownFormType::Activator).destructible, "Invisible editor markers cannot be broken");
        }
        Check(classify("Clutter\\GraveMarker01.nif", 100.0f).destructible && classify("Clutter\\Market\\MarketStall01.nif", 100.0f).destructible,
              "A grave marker and a market stall are real");
        {
            ObjectDescriptor d{};
            d.formType = static_cast<std::uint8_t>(KnownFormType::Static);
            d.modelPath = "Cameras\\CameraTest.nif";
            Check(ObjectClassifier::Classify(d, s, ovr).destructible, "Without the flag nothing tells");
            d.isMarkerForm = true;
            Check(!ObjectClassifier::Classify(d, s, ovr).destructible, "Flagged as a marker");
        }
        s.plantMinHeight = 102.0f;
        for (const char* m : { "Architecture\\Riften\\RTLampPost01.nif", "_pgpatcher_dups\\1\\architecture\\solitude\\clutter\\ssighpost02.nif",
                               "Architecture/Whiterun/WRClutter/WRShutterSingle01.nif", "Dungeons\\Imperial\\ClutterKits\\ImpWoodbeam01.nif",
                               "Dungeons\\Riften\\TGRoom\\RiftenRWTGRoomRoundLadder01.nif", "Architecture\\Farmhouse\\Interior\\Basement\\FarmBDivider03.nif" }) {
            const auto c = classify(m);
            Check(c.destructible && c.kind == Kind::Furniture, "Posts, beams, ladders and partitions break as wood");
        }
        for (const char* m : { "Plants\\ChickenNest01.nif", "Plants\\HangingGarlicBraid01.nif", "Dungeons\\Ship\\Katariah\\ShipKatariahAnchorChain01.nif" }) {
            Check(classify(m, 60.0f).kind == Kind::GenericProp && classify(m, 60.0f).destructible, "Nests, garlic and chains break, however low they are");
        }
        Check(classify("Architecture\\Riften\\RTStableDoor01.nif", 212.0f, KnownFormType::Door).destructible, "A stable door breaks");
        Check(classify("Architecture\\Riften\\RTStableDoor01.nif", 212.0f, KnownFormType::Door, true).reason == std::string("LockedDoor"), "But not a locked one");

        const char* paths[]{ "Architecture\\Farmhouse\\Walkway\\WalkwayEnd01.nif", "Architecture\\Riften\\Clutter\\RTDockRamp01.nif",
                             "DLC02\\Architecture\\RavenRock\\Docks\\DLC2RRDockStr01.nif", "Architecture\\Farmhouse\\Stonewall\\Stonewall01Ivy.NIF" };
        for (const char* m : paths) {
            Check(classify(m).reason == std::string("CategoryDisabled"), "Paths and stone walls stay unless switched on");
        }
        s.destroyWalkwaysAndWalls = true;
        for (const char* m : paths) {
            Check(classify(m).kind == (m == paths[3] ? Kind::Rock : Kind::Furniture) && classify(m).destructible, "Boardwalks are wood even in RavenRock, walls are stone");
        }
        for (const char* m : { "Architecture\\Farmhouse\\Farmhouse05.nif", "Architecture\\Farmhouse\\Farmhouse01Walkway.nif", "Architecture\\Riften\\Docks\\RTDockBldStr01.nif",
                               "Architecture\\Farmhouse\\Stonewall\\StonewallTerrace01.nif", "Architecture\\Windhelm\\InteriorKits\\Docks\\WHIntDockWallStone01.nif",
                               "Architecture\\Whiterun\\WRInteriors\\WRCastle\\WRIntCastleRoofSupportBeam01.nif", "Dungeons\\Caves\\Green\\SmallHall\\CaveGHallRamp01.nif",
                               "Dungeons\\Imperial\\Door\\TrapdoorLadder01.nif", "Architecture\\Solitude\\SMainGate.nif" }) {
            Check(!classify(m).destructible, "Houses, city docks, terraces, roofs, caves and gates stay");
        }
        s.destroyStreetProps = s.destroyWoodenParts = false;
        Check(!classify("Architecture\\Riften\\RTLampPost01.nif").destructible && !classify("Clutter\\Helgen\\BurntWoodBeam01.nif").destructible, "Both groups can be switched off");
    }

    void TestGearDentsStaySmall()
    {
        using S = GearStuff;
        const auto big = GearDentFor(S::Heavy, false, 1.0f, 1.0f);
        Check(big.radius <= 8.01f && big.depth <= 2.2f && big.depth > 1.5f, "The strongest blow leaves a dent of about 3 cm, not 10");
        Check(GearDentFor(S::Heavy, false, 0.1f, 1.0f).depth > 0.6f, "A weak blow still shows on plate");
        Check(GearDentFor(S::Light, false, 1.0f, 1.0f).depth < big.depth && GearDentFor(S::Cloth, false, 1.0f, 1.0f).depth < 0.8f, "Leather gives less, cloth hardly");
        Check(GearDentFor(S::Heavy, true, 1.0f, 1.0f).radius <= 4.6f, "Arms and legs get small dents");
        Check(GearSinkLimit(S::Heavy, false, 1.0f) < 3.0f, "Overlapping dents stop at the limit");
        Check(GearDentFor(S::Heavy, false, 1.0f, 3.0f).radius > big.radius && GearDentFor(S::Heavy, false, 1.0f, 0.25f).depth < big.depth * 0.3f, "The setting works both ways");
        Check(GearBlowStrength(10.0f) < 0.2f && GearBlowStrength(500.0f) == 1.0f, "An iron sword is not the strongest blow");
    }

    void TestShieldPlateGetsPointsToDent()
    {
        RawMesh plate = MakeBoxMesh(20.0f, 1.0f, 25.0f);  // a shield: 12 big triangles
        auto&   sm = plate.submeshes[0];
        RefineNearSphere(sm, { 5.0f, 1.0f, 3.0f }, 12.0f, 3.6f, 5, 20000);
        int near = 0;
        for (const auto& v : sm.vertices) {
            near += (v.pos - Vec3{ 5.0f, 1.0f, 3.0f }).Length() < 12.0f ? 1 : 0;
        }
        Check(near > 30, "A flat plate gets enough points around a blow");
        Check(sm.indices.size() / 3 < 20000, "Refinement stays within its budget");
    }
    // Every edge of a closed piece belongs to two triangles, once in each direction
    int OpenEdges(const RawMesh& mesh)
    {
        using Key = std::array<long, 6>;
        std::map<Key, int> edges;
        const auto r = [](float f) { return std::lround(f * 50.0f); };
        for (const auto& sm : mesh.submeshes) {
            for (std::size_t t = 0; t + 2 < sm.indices.size(); t += 3) {
                for (int e = 0; e < 3; ++e) {
                    const Vec3 a = sm.vertices[sm.indices[t + e]].pos, b = sm.vertices[sm.indices[t + (e + 1) % 3]].pos;
                    ++edges[Key{ r(a.x), r(a.y), r(a.z), r(b.x), r(b.y), r(b.z) }];
                }
            }
        }
        int open = 0;
        for (const auto& [k, n] : edges) {
            const auto back = edges.find(Key{ k[3], k[4], k[5], k[0], k[1], k[2] });
            open += back == edges.end() || back->second != n ? 1 : 0;
        }
        return open;
    }

    double VolumeOf(const RawMesh& mesh)
    {
        double v = 0.0;
        for (const auto& sm : mesh.submeshes) {
            for (std::size_t t = 0; t + 2 < sm.indices.size(); t += 3) {
                v += sm.vertices[sm.indices[t]].pos.Dot(sm.vertices[sm.indices[t + 1]].pos.Cross(sm.vertices[sm.indices[t + 2]].pos)) / 6.0;
            }
        }
        return v;
    }

    void TestTornBreaks()
    {
        const RawMesh box = MakeBoxMesh(20.0f, 30.0f, 40.0f);
        const double  whole = VolumeOf(box);
        const Plane   cut = Plane::FromPointNormal({ 1.0f, 2.0f, 5.0f }, { 0.2f, 0.1f, 1.0f });
        for (const auto style : { BreakStyle::Wood, BreakStyle::Stone, BreakStyle::Pottery }) {
            SliceOptions o{};
            o.roughness = 5.0f;
            o.toothSize = 6.0f;
            o.style = style;
            o.seed = 77;
            const auto res = PlaneSlicer::SliceMesh(box, cut, o);
            Check(res.didSplit, "A torn break splits the box");
            float lo = 0.0f, hi = 0.0f;
            for (const auto& v : res.back.submeshes[0].vertices) {
                const float d = cut.SignedDistance(v.pos);
                hi = std::max(hi, d);
            }
            for (const auto& v : res.front.submeshes[0].vertices) {
                lo = std::min(lo, cut.SignedDistance(v.pos));
            }
            std::cout << "  torn break " << static_cast<int>(style) << ": teeth " << lo << " .. " << hi << ", triangles " << res.front.TotalTriangles() << " + "
                      << res.back.TotalTriangles() << ", open edges " << OpenEdges(res.front) << " / " << OpenEdges(res.back) << "\n";
            Check(hi > 1.0f && lo < -1.0f && hi < 5.1f && lo > -5.1f, "Teeth stick out on both sides, no higher than asked");
            Check(std::abs(VolumeOf(res.front) + VolumeOf(res.back) - whole) < whole * 0.002, "Nothing is lost and nothing overlaps");
            Check(OpenEdges(res.front) == 0 && OpenEdges(res.back) == 0, "Both halves are closed");
            Check(res.front.TotalTriangles() < 2000, "The teeth stay within their budget");
        }
        SliceOptions flat{};
        const auto   res = PlaneSlicer::SliceMesh(box, cut, flat);
        Check(res.front.TotalTriangles() < 30, "Without roughness the cut is flat as before");

        // The whole way: a barrel-sized thing, several cuts one after another
        FractureParams p{};
        p.kind = DestructibleKind::Container;
        p.shardCount = 12;
        p.maxShardsPerBreak = 24;
        p.seed = 5;
        const auto  start = std::chrono::steady_clock::now();
        const auto  pieces = FracturePlanner::PlanFracture(box, p);
        const float ms = std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - start).count();
        double      sum = 0.0;
        std::size_t most = 0;
        for (const auto& s : pieces) {
            sum += VolumeOf(s.mesh);
            most = std::max(most, s.mesh.TotalTriangles());
        }
        std::cout << "  torn barrel: " << pieces.size() << " pieces, most triangles " << most << ", " << ms << " ms\n";
        Check(pieces.size() >= 6 && std::abs(sum - whole) < whole * 0.02, "Torn pieces make up the whole again");
        Check(most < 4000, "No piece goes over the triangle limit");
    }

    void TestShapedCollision()
    {
        const RawMesh box = MakeBoxMesh(20.0f, 30.0f, 40.0f);
        const auto    pts = HullPoints(box, 0.7f, 1.8f);
        Check(pts.size() == 8, "A box keeps its eight corners");
        const auto planes = HullPlanes(pts);
        Check(planes.size() == 6, "And its six faces");
        Check(std::abs(HullReach(pts, { 0.0f, 0.0f, 1.0f }) + 0.7f - 40.0f) < 0.05f, "With Havok's shell it is as big as the piece");
        for (const auto& f : planes) {
            Check(f.SignedDistance({}) < 0.0f, "Normals point out");
        }

        // A wedge: half a box, cut corner to corner
        SliceOptions o{};
        const auto   wedge = PlaneSlicer::SliceMesh(box, Plane::FromPointNormal({}, Vec3{ 1.0f / 20.0f, 0.0f, 1.0f / 40.0f }), o).back;
        const auto   wp = HullPoints(wedge, 0.7f, 1.8f);
        const auto   wf = HullPlanes(wp);
        Check(wf.size() == 5, "A wedge has five faces");
        const Vec3 c = HullCentroid(wp, wf);
        Check(c.x < -4.0f && c.z < -8.0f && std::abs(c.y) < 1.5f, "Its weight is on its thick side");
        Check(std::any_of(wf.begin(), wf.end(), [](const Plane& f) { return f.SignedDistance({ 15.0f, 0.0f, 30.0f }) > 10.0f; }), "Where the piece is not, there is no collision");

        // Torn pieces too, and in little time
        FractureParams p{};
        p.kind = DestructibleKind::Container;
        p.shardCount = 12;
        p.maxShardsPerBreak = 24;
        const auto  pieces = FracturePlanner::PlanFracture(box, p);
        const auto  start = std::chrono::steady_clock::now();
        std::size_t shaped = 0;
        for (const auto& s : pieces) {
            const auto h = HullPoints(s.mesh, 0.7f, 1.8f);
            const auto f = HullPlanes(h);
            shaped += f.size() >= 4 ? 1 : 0;
            Check(h.size() <= 26, "At most 26 points");
            for (const auto& q : h) {
                Check(std::none_of(f.begin(), f.end(), [&](const Plane& x) { return x.SignedDistance(q) > 0.05f; }), "All points lie within the faces");
            }
        }
        std::cout << "  shaped collision: " << shaped << " of " << pieces.size() << " pieces, "
                  << std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - start).count() << " ms\n";
        Check(shaped == pieces.size(), "Every torn piece gets its own shape");
        RawMesh leaf = MakeBoxMesh(10.0f, 10.0f, 1.0f);
        leaf.submeshes[0].alphaTest = true;
        Check(HullPoints(leaf, 0.7f, 1.8f).empty(), "Leaves keep a box");
        const auto thin = HullPoints(MakeBoxMesh(10.0f, 10.0f, 0.4f), 0.7f, 1.8f);
        Check(!thin.empty() && std::abs(HullReach(thin, { 0.0f, 0.0f, 1.0f }) + 0.7f - 1.8f) < 0.05f, "Thin plates get the least thickness");
    }

    // How much of the surface is missing, 0 = closed. Unlike OpenEdges it does not mind an extra point on a shared edge.
    double Missing(const RawMesh& mesh)
    {
        Vec3   sum{};
        double all = 0.0;
        for (const auto& sm : mesh.submeshes) {
            for (std::size_t t = 0; t + 2 < sm.indices.size(); t += 3) {
                const Vec3 a = sm.vertices[sm.indices[t]].pos;
                const Vec3 n = (sm.vertices[sm.indices[t + 1]].pos - a).Cross(sm.vertices[sm.indices[t + 2]].pos - a);
                sum += n;
                all += n.Length();
            }
        }
        return all > 0.0 ? sum.Length() / all : 0.0;
    }

    void TestRocksWithoutABottom()
    {
        // A dome like the game's rocks: nothing below, and an uneven rim
        const auto dome = [](float wave) {
            constexpr int kRound = 20, kUp = 7;
            RawMesh       m;
            auto&         sm = m.submeshes.emplace_back();
            for (int i = 0; i < kUp; ++i) {
                for (int j = 0; j < kRound; ++j) {
                    const float up = static_cast<float>(i) / kUp * kPi * 0.5f, a = static_cast<float>(j) / kRound * 2.0f * kPi;
                    RawVertex   v{};
                    v.pos = { 45.0f * std::cos(up) * std::cos(a), 38.0f * std::cos(up) * std::sin(a), 40.0f * std::sin(up) + (i == 0 ? wave * std::sin(3.0f * a) : 0.0f) };
                    v.normal = v.pos.Normalized();
                    sm.vertices.push_back(v);
                }
            }
            RawVertex top{};
            top.pos = { 0.0f, 0.0f, 40.0f };
            sm.vertices.push_back(top);
            const auto at = [](int i, int j) { return static_cast<std::uint32_t>(i * kRound + j % kRound); };
            for (int j = 0; j < kRound; ++j) {
                for (int i = 0; i + 1 < kUp; ++i) {
                    sm.indices.insert(sm.indices.end(), { at(i, j), at(i, j + 1), at(i + 1, j + 1), at(i, j), at(i + 1, j + 1), at(i + 1, j) });
                }
                sm.indices.insert(sm.indices.end(), { at(kUp - 1, j), at(kUp - 1, j + 1), at(kUp, 0) });
            }
            m.RecomputeBounds();
            return m;
        };
        for (const float wave : { 0.0f, 3.0f }) {
            RawMesh rock = dome(wave);
            Check(OpenEdges(rock) == 20, "The rock is open below");
            RawMesh solid = rock;
            Check(PlaneSlicer::CloseHoles(solid) == 1 && OpenEdges(solid) == 0, "One lid closes it");
            Check(std::abs(VolumeOf(solid) - 2.0 / 3.0 * 3.14159 * 45 * 38 * 40) < 0.08 * VolumeOf(solid), "The lid faces out");
            Check(PlaneSlicer::CloseHoles(solid) == 0, "Closed ones stay as they are");

            for (const float roughness : { 0.0f, 1.0f }) {
                FractureParams p{};
                p.kind = DestructibleKind::Rock;
                p.rockChippingMode = false;
                p.shardCount = 8;
                p.maxShardsPerBreak = 24;
                p.breakRoughness = roughness;
                const auto pieces = FracturePlanner::PlanFracture(rock, p);
                double     volume = 0.0;
                double     open = 0.0;
                for (const auto& s : pieces) {
                    volume += VolumeOf(s.mesh);
                    open = std::max(open, Missing(s.mesh));
                }
                // The same without the lid (as pottery, cut the same way), to see that the measure tells them apart
                p.kind = DestructibleKind::Pottery;
                double hollow = 0.0;
                for (const auto& s : FracturePlanner::PlanFracture(rock, p)) {
                    hollow = std::max(hollow, Missing(s.mesh));
                }
                Check(hollow > 0.1, "Without a lid pieces are hollow");
                std::cout << "  rock without a bottom: " << pieces.size() << " pieces, missing at most " << open << " (without a lid " << hollow << "), volume " << volume / VolumeOf(solid) << "\n";
                Check(pieces.size() >= 4 && open < 0.005, "No piece is hollow");
                Check(std::abs(volume / VolumeOf(solid) - 1.0) < 0.05, "Together they are the whole rock");
            }
        }
        RawMesh moss = dome(0.0f);
        moss.submeshes[0].alphaTest = true;
        Check(PlaneSlicer::CloseHoles(moss) == 0, "Moss stays thin");
    }

    // A ring of wall panels with both faces, like a hollow stump; from: angle where it starts, to: where it ends
    void AddWall(SubMesh& sm, float from, float to, float rLow, float rHigh, float zLow, float zHigh, float thick, int steps)
    {
        for (int i = 0; i < steps; ++i) {
            const float a = from + (to - from) * static_cast<float>(i) / static_cast<float>(steps);
            const float b = from + (to - from) * static_cast<float>(i + 1) / static_cast<float>(steps);
            const auto  base = static_cast<std::uint32_t>(sm.vertices.size());
            for (const float t : { a, b }) {
                for (const auto& [r, z] : { std::pair{ rLow, zLow }, std::pair{ rHigh, zHigh }, std::pair{ rHigh - thick, zHigh }, std::pair{ rLow - thick, zLow } }) {
                    RawVertex v{};
                    v.pos = { std::cos(t) * r, std::sin(t) * r, z };
                    sm.vertices.push_back(v);
                }
            }
            for (std::uint32_t e = 0; e < 4; ++e) {
                const std::uint32_t f = (e + 1) % 4;
                for (const std::uint32_t n : { e, e + 4, f + 4, e, f + 4, f }) {
                    sm.indices.push_back(base + n);
                }
            }
        }
    }

    void TestPiecesHoldTogether()
    {
        const auto Mesh = [](SubMesh sm) {
            RawMesh m;
            m.submeshes.push_back(std::move(sm));
            m.RecomputeBounds();
            return m;
        };
        // Two opposite walls of a hollow cone, as a cut leaves them, with ivy across
        SubMesh walls{};
        AddWall(walls, -0.6f, 0.6f, 150.0f, 90.0f, 0.0f, 300.0f, 12.0f, 10);
        AddWall(walls, kPi - 0.6f, kPi + 0.6f, 150.0f, 90.0f, 0.0f, 300.0f, 12.0f, 10);
        RawMesh pair = Mesh(walls);
        const auto wallTris = pair.TotalTriangles();
        RawMesh ivy = MakeBoxMesh(140.0f, 3.0f, 3.0f, true);
        ivy.submeshes[0].alphaTest = true;
        pair.submeshes.push_back(ivy.submeshes[0]);
        pair.RecomputeBounds();
        auto parts = SplitApart(pair, 500.0f, 4);
        Check(parts.size() == 2, "Two walls of a hollow stump are two pieces");
        std::size_t solid = 0;
        for (const auto& part : parts) {
            Check(part.submeshes[0].bounds.min.x * part.submeshes[0].bounds.max.x > 0.0f, "Each has its own wall");
            solid += part.submeshes[0].TriangleCount();
        }
        Check(solid == wallTris, "Nothing of the walls is lost");

        // A splinter between them does not hold them
        SubMesh bridged = walls;
        AddWall(bridged, 0.0f, kPi, 146.0f, 146.0f, 20.0f, 23.0f, 1.0f, 40);
        Check(SplitApart(Mesh(bridged), 500.0f, 4).size() == 2, "A thin strip does not hold two walls together");
        SubMesh solidLink = walls;
        AddWall(solidLink, 0.0f, kPi, 146.0f, 120.0f, 20.0f, 140.0f, 10.0f, 40);
        Check(SplitApart(Mesh(solidLink), 500.0f, 4).size() == 1, "A real wall does");
        Check(SplitApart(pair, 500.0f, 1).size() == 1, "The limit of pieces is kept");

        // A stump open at the ground: no piece may be a sheet that is drawn from one side only
        RawMesh trunk = MakeTreeMesh(60.0f, 300.0f);
        trunk.submeshes.resize(1);
        auto& bark = trunk.submeshes[0];
        for (std::size_t t = bark.indices.size() / 3; t-- > 0;) {
            const auto* i = &bark.indices[t * 3];
            if (bark.vertices[i[0]].pos.z < 1.0f && bark.vertices[i[1]].pos.z < 1.0f && bark.vertices[i[2]].pos.z < 1.0f) {
                bark.indices.erase(bark.indices.begin() + static_cast<std::ptrdiff_t>(t * 3), bark.indices.begin() + static_cast<std::ptrdiff_t>(t * 3 + 3));
            }
        }
        trunk.RecomputeBounds();
        for (const bool dead : { true, false }) {
            FractureParams p{};
            p.kind = DestructibleKind::Furniture;
            p.hitPointLocal = { 60.0f, 0.0f, 120.0f };
            p.hitDirLocal = { -1.0f, 0.0f, 0.0f };
            p.deadWood = dead;
            for (const auto& piece : FracturePlanner::PlanFracture(trunk, p)) {
                Vec3  sum{};
                float all = 0.0f;
                bool  both = false;
                for (const auto& sm : piece.mesh.submeshes) {
                    both = both || sm.twoSided;
                    for (std::size_t i = 0; i + 2 < sm.indices.size(); i += 3) {
                        const Vec3 a = sm.vertices[sm.indices[i]].pos;
                        const Vec3 n = (sm.vertices[sm.indices[i + 1]].pos - a).Cross(sm.vertices[sm.indices[i + 2]].pos - a);
                        sum += n;
                        all += n.Length();
                    }
                }
                Check(both || sum.Length() <= all * 0.06f, "A piece is closed or drawn from both sides");
                Check(!dead || sum.Length() <= all * 0.06f, "A stump without a bottom gives solid pieces");
            }
        }

        // A big stump does not leave blocks as tall as a man
        RawMesh        giant = MakeTreeMesh(160.0f, 420.0f);
        giant.submeshes.resize(1);
        giant.RecomputeBounds();
        FractureParams big{};
        big.kind = DestructibleKind::Furniture;
        big.deadWood = true;
        big.hitPointLocal = { 160.0f, 0.0f, 120.0f };
        big.hitDirLocal = { -1.0f, 0.0f, 0.0f };
        big.maxShardsPerBreak = 24;  // a giant may take up to twice as many
        const auto chunks = FracturePlanner::PlanFracture(giant, big);
        float      largest = 0.0f;
        for (const auto& c : chunks) {
            largest = std::max(largest, c.mesh.bounds.Diagonal());
        }
        std::cout << "  big stump: " << chunks.size() << " pieces, the largest " << largest << "\n";
        Check(chunks.size() >= 16 && chunks.size() <= 48 && largest < 400.0f, "A big stump breaks into many pieces");

        // A barrel of loose staves and hoops, never joined in the model
        SubMesh barrel{};
        for (int s = 0; s < 12; ++s) {
            const float a = static_cast<float>(s) * kPi / 6.0f;
            AddWall(barrel, a + 0.01f, a + kPi / 6.0f - 0.01f, 25.0f, 25.0f, 0.0f, 80.0f, 2.0f, 2);
        }
        for (const float z : { 10.0f, 40.0f, 70.0f }) {
            AddWall(barrel, 0.0f, 2.0f * kPi, 26.3f, 26.3f, z, z + 3.0f, 1.0f, 24);
        }
        const RawMesh cask = Mesh(barrel);
        Check(SplitApart(cask, cask.bounds.Diagonal(), 4).size() == 1, "Staves and hoops stay together");
        for (int seed = 1; seed <= 8; ++seed) {
            FractureParams p{};
            p.kind = DestructibleKind::Container;
            p.hitPointLocal = { 25.0f, 0.0f, 40.0f };
            p.hitDirLocal = { -1.0f, 0.0f, 0.0f };
            p.shardCount = 6;
            p.maxShardsPerBreak = 12;
            p.seed = static_cast<std::uint64_t>(seed) * 7919;
            const auto pieces = FracturePlanner::PlanFracture(cask, p);
            Check(pieces.size() >= 4 && pieces.size() <= 12, "A barrel breaks into a sensible number of pieces");
        }
    }

    void TestStumps()
    {
        // Stumps and logs are broken like timber, whatever an old overrides file says
        Config::GetSingleton().ResetToDefaults();
        Config::GetSingleton().LoadOverridesFromJsonString(R"({ "overrides": [{ "pattern": "tree|pine|aspen|trees\\", "category": "Tree" }] })");
        const auto old = Config::GetSingleton().GetOverrides();
        Settings   s{};
        const auto kind = [&](const char* path, KnownFormType form) {
            ObjectDescriptor d{};
            d.formType = static_cast<std::uint8_t>(form);
            d.diagonalExtent = 600.0f;
            d.modelPath = path;
            return ObjectClassifier::Classify(d, s, old).kind;
        };
        for (const auto form : { KnownFormType::Static, KnownFormType::Tree }) {
            for (const char* path : { "landscape\\trees\\S3DTrees\\S3DTrees_treepineforeststump01.nif", "Landscape\\Trees\\TreeAspenStump01.nif",
                                      "Landscape\\Trees\\TreePineForestLog01.nif", "Landscape\\Trees\\TreePineForestCutLog01.nif" }) {
                Check(kind(path, form) == DestructibleKind::Furniture, path);
            }
            Check(kind("Landscape\\Trees\\TreePineForest01.nif", form) == DestructibleKind::Tree, "A tree is still felled");
        }
        Config::GetSingleton().ResetToDefaults();

        // What is left of a felled tree has no collision above the cut: roots spread wide, ivy above, and a slanted torn cut
        RawMesh tree = MakeTreeMesh(60.0f, 380.0f);
        for (auto& v : tree.submeshes[0].vertices) {
            if (v.pos.z < 1.0f) {
                v.pos.x *= 3.0f;
                v.pos.y *= 3.0f;
            }
        }
        RawMesh ivy = MakeBoxMesh(90.0f, 90.0f, 60.0f, true);
        ivy.submeshes[0].alphaTest = true;
        for (auto& v : ivy.submeshes[0].vertices) {
            v.pos.z += 60.0f;
        }
        tree.submeshes.push_back(ivy.submeshes[0]);
        tree.RecomputeBounds();
        FractureParams p{};
        p.kind = DestructibleKind::Tree;
        p.hitPointLocal = { 0.0f, 0.0f, 90.0f };
        p.hitDirLocal = { 1.0f, 0.0f, 0.0f };
        float stumpTop = 1e9f, boxTop = 0.0f, trunkLow = 1e9f;
        for (const auto& piece : FracturePlanner::PlanFracture(tree, p)) {
            if (piece.role == ShardRole::Stump) {
                const auto hull = HullPoints(StumpCollisionMesh(piece), 0.7f, 1.8f);
                Check(hull.size() >= 6, "The stump keeps a collision of its own");
                stumpTop = -1e9f;
                for (const auto& q : hull) {
                    stumpTop = std::max(stumpTop, q.z + piece.localOffset.z + 0.7f);
                }
                boxTop = piece.localOffset.z + piece.boxHalfExtents.z;
            } else if (piece.role == ShardRole::Trunk) {
                for (const auto& sm : piece.mesh.submeshes) {
                    for (const auto& v : sm.vertices) {
                        trunkLow = sm.alphaTest ? trunkLow : std::min(trunkLow, v.pos.z + piece.localOffset.z);
                    }
                }
            }
        }
        std::cout << "  stump: collision up to " << stumpTop << " (box " << boxTop << "), the trunk begins at " << trunkLow << "\n";
        Check(stumpTop > 40.0f && stumpTop <= trunkLow + 0.5f, "Nothing of the stump reaches into the trunk");
    }

    void TestDentInAHollow()
    {
        // Inside a hollow the surface faces the middle of the rock: the dent goes into the stone all the same
        RawMesh hollow = MakeBoxMesh(60.0f, 60.0f, 60.0f);
        auto&   sm = hollow.submeshes[0];
        for (std::size_t t = 0; t + 2 < sm.indices.size(); t += 3) {
            std::swap(sm.indices[t + 1], sm.indices[t + 2]);
        }
        for (auto& v : sm.vertices) {
            v.normal = -v.normal;
        }
        Vec3 c{}, at{}, n{};
        Check(PickDentSphere(hollow, { 58.0f, 5.0f, 5.0f }, { 1.0f, 0.0f, 0.0f }, 15.0f, c, at, n) && n.x < -0.9f, "The wall faces inwards");
        Check(CarveSphere(hollow, c, 15.0f, 0.3f, 5, 60000, 0.85f, &n).movedVertices > 0, "And takes a dent");
    }

    void TestWordsInsideOtherWords()
    {
        using K = DestructibleKind;
        Config::GetSingleton().ResetToDefaults();
        Config::GetSingleton().LoadOverridesFromJsonString(R"({ "overrides": [
            { "pattern": "bush|briar", "category": "Bush" }, { "pattern": "tree|pine", "category": "Tree" },
            { "pattern": "rock|boulder|stone|ore|cliff", "category": "Rock" }, { "pattern": "crate", "category": "Container" },
            { "pattern": "urn|pot|jug", "category": "Pottery" }, { "pattern": "table", "category": "Furniture" }] })");
        const auto old = Config::GetSingleton().GetOverrides();  // as players have it
        Settings   s{};
        const auto kind = [&](const char* path, const OverrideDatabase& rules) {
            ObjectDescriptor d{};
            d.formType = static_cast<std::uint8_t>(KnownFormType::MoveableStatic);
            d.diagonalExtent = 90.0f;
            d.modelPath = path;
            return ObjectClassifier::Classify(d, s, rules).kind;
        };
        for (const auto& rules : { old, OverrideDatabase{} }) {
            for (const char* path : { "Weapons\\Iron\\IronClaymore.nif", "Clutter\\Forest01.nif", "Clutter\\Store01.nif", "Clutter\\DynamoCore01.nif", "Mines\\Ore\\IngotIron01.nif",
                                      "Clutter\\StreetLamp01.nif", "Clutter\\RavenRockThing01.nif", "Clutter\\ButterChurn01.nif", "Clutter\\Journal01.nif", "Clutter\\HumanSpine.nif",
                                      "Clutter\\Potato01.nif", "Clutter\\BlackBriarMead.nif", "Clutter\\StableSign.nif", "Clutter\\Crater01.nif" }) {
                Check(kind(path, rules) == K::GenericProp, path);
            }
            for (const char* path : { "Mines\\Ore\\OreIron.nif", "Clutter\\MineOreIron01.nif", "Clutter\\StalhrimOre01.nif", "RavenRock\\RockPile01.nif", "Clutter\\GraveStone01.nif" }) {
                Check(kind(path, rules) == K::Rock, path);
            }
            for (const char* path : { "Clutter\\WRBurialUrn01.nif", "Clutter\\PotteryUrn.nif", "Clutter\\DwemerPot01.nif" }) {
                Check(kind(path, rules) == K::Pottery, path);
            }
            Check(kind("Clutter\\TreePineForest01.nif", rules) == K::Tree, "A pine is a tree");
            Check(kind("Clutter\\NobleTableLong01.nif", rules) == K::Furniture, "A table is furniture");
        }
        Config::GetSingleton().ResetToDefaults();
    }

    void TestHealthBySizeAndEffects()
    {
        using OC = ObjectClassifier;
        using K = DestructibleKind;
        Check(OC::SizeHealthFactor(K::Furniture, 90.0f) == 1.0f && OC::SizeHealthFactor(K::Container, 100.0f) == 1.0f, "Ordinary things keep the health from the settings");
        Check(OC::SizeHealthFactor(K::Furniture, 878.0f) > 4.0f && OC::SizeHealthFactor(K::Furniture, 9000.0f) == 5.0f, "A long wall takes more, but not without end");
        Check(OC::SizeHealthFactor(K::Furniture, 20.0f) == 0.5f, "Small ones take less, not nothing");
        Check(OC::SizeHealthFactor(K::Rock, 3000.0f) == 1.0f && OC::SizeHealthFactor(K::Bush, 500.0f) == 1.0f, "Rocks and plants as before");

        Settings         s{};
        OverrideDatabase none{};
        ObjectDescriptor d{};
        d.formType = static_cast<std::uint8_t>(KnownFormType::Static);
        d.modelPath = "Clutter\\Fence\\WoodFence01.nif";
        d.diagonalExtent = 840.0f;
        const float big = OC::Classify(d, s, none).maxHealth;
        s.healthBySize = false;
        const float plain = OC::Classify(d, s, none).maxHealth;
        Check(plain == s.furnitureHP && big > plain * 3.0f, "The switch works");

        d.formType = static_cast<std::uint8_t>(KnownFormType::MoveableStatic);
        d.diagonalExtent = 200.0f;
        for (const char* path : { "Effects\\Ambient\\FXMotesForest01.nif", "Effects/FXMistStreet01.nif", "meshes\\effects\\FXSmoke.nif" }) {
            d.modelPath = path;
            Check(!OC::Classify(d, s, none).destructible, "Fog and motes do not break");
        }
        d.isLightOnBroken = true;
        Check(OC::Classify(d, s, none).destructible, "The flame of a broken torch goes with it");
        d.isLightOnBroken = false;
        d.modelPath = "Clutter\\SideEffects\\Crate01.nif";
        Check(OC::Classify(d, s, none).destructible, "Only the Effects folder itself counts");
        d.modelPath = "Critters\\CritterMarkerSmall.nif";
        Check(!OC::Classify(d, s, none).destructible, "Markers of critters do not break");
        d.formType = 47;
        d.modelPath = "Marker_Idle.nif";
        Check(!OC::Classify(d, s, none).destructible, "Idle markers do not break");
        d.formType = static_cast<std::uint8_t>(KnownFormType::Furniture);
        d.modelPath = "Furniture\\ChairInvisibleSingle.nif";
        Check(!OC::Classify(d, s, none).destructible, "Nor do invisible chairs");
    }
}

int main()
{
    TestWatertightBoxSliceAndCaps();
    TestConcaveLShapedEarClipping();
    TestTreeFellingAndRecursiveLogChopping();
    TestRockAndTableShatterAndExtentSafety();
    TestClassifierProtectionsAndOverrides();
    TestIniParsingRoundTrip();
    TestSettingsTableAndIniUpdate();
    TestRockChippingPreservesCoreAndSpawnsChips();
    TestBushClassificationAndZeroCollisionRules();
    TestBranchSplitBreaksBushIntoFronds();
    TestFurnitureUrnsAndSupports();
    TestSignRoles();
    TestProjectilesAndEffectsNeverBreak();
    TestBreakQueueSpreadsBursts();
    TestFloorGuard();
    TestDecorationsBreakWithTheirFurniture();
    TestLightsAndTheirSupports();
    TestSupportedObjectsFallWhole();
    TestLandCraters();
    TestPavingCraters();
    TestLandDecalCode();
    TestSwingTiming();
    TestOneSwingOneTarget();
    TestThingsInBuildingFolders();
    TestGearDentsStaySmall();
    TestShieldPlateGetsPointsToDent();
    TestTornBreaks();
    TestShapedCollision();
    TestHealthBySizeAndEffects();
    TestRocksWithoutABottom();
    TestWordsInsideOtherWords();
    TestDentInAHollow();
    TestStumps();
    TestPiecesHoldTogether();

    if (g_failures == 0) {
        std::cout << "[FluggegecheimenTests] All 34 unit test suites PASSED.\n";
        return 0;
    }
    std::cerr << "[FluggegecheimenTests] FAILED suites: " << g_failures << "\n";
    return 1;
}
