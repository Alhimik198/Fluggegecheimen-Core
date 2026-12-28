// SPDX-License-Identifier: GPL-3.0-or-later
// Private skin partition copy (PrivateCopy / SharesNothing) and the GPU buffer replacement (PutVertexBuffers /
// PutIndexBuffer) follow Procedural Armor Destruction by nozarashi001 (GPL-3.0-or-later), Cut.cpp.
#include "Destruction/GearVisuals.h"

#include "Destruction/DestructionController.h"
#include "Config/Config.h"
#include "Engine/MeshExtractor.h"
#include "Geometry/GearDentShape.h"
#include "Geometry/MeshDent.h"
#include "Physics/ShardManager.h"

#include <spdlog/spdlog.h>

#include <d3d11.h>

#include <cmath>
#include <cstring>
#include <random>
#include <unordered_map>

namespace Fluggegecheimen
{
    namespace
    {
        using Vec3 = Geom::Vec3;
        using Flag = RE::BSGraphics::Vertex::Flags;
        using Attr = RE::BSGraphics::Vertex::Attribute;

        struct GearKind
        {
            Geom::GearStuff stuff{ Geom::GearStuff::Heavy };
            bool            limb{ false };
        };

        GearKind KindOf(const RE::TESObjectARMO* armo)
        {
            GearKind k{};
            if (!armo) {
                return k;
            }
            using BSlot = RE::BGSBipedObjectForm::BipedObjectSlot;
            const auto mask = armo->GetSlotMask();
            k.limb = !mask.any(BSlot::kBody) && mask.any(BSlot::kHands, BSlot::kFeet, BSlot::kForearms, BSlot::kCalves);
            if (!mask.any(BSlot::kShield)) {
                using Type = RE::BGSBipedObjectForm::ArmorType;
                k.stuff = armo->GetArmorType() == Type::kHeavyArmor ? Geom::GearStuff::Heavy
                          : armo->GetArmorType() == Type::kLightArmor ? Geom::GearStuff::Light
                                                                     : Geom::GearStuff::Cloth;
            }
            return k;
        }

        Vec3         ToGeom(const RE::NiPoint3& p) { return { p.x, p.y, p.z }; }
        RE::NiPoint3 ToNi(const Vec3& v) { return { v.x, v.y, v.z }; }

        float HalfToFloat(std::uint16_t h)
        {
            const std::uint32_t s = (h & 0x8000u) << 16, e = (h >> 10) & 0x1Fu, m = h & 0x3FFu;
            std::uint32_t       f = 0;
            if (e == 0) {
                if (m != 0) {
                    float v = std::ldexp(static_cast<float>(m), -24);
                    return (h & 0x8000u) ? -v : v;
                }
                f = s;
            } else if (e == 31) {
                f = s | 0x7F800000u | (m << 13);
            } else {
                f = s | ((e + 112u) << 23) | (m << 13);
            }
            float out;
            std::memcpy(&out, &f, 4);
            return out;
        }

        std::uint16_t FloatToHalf(float v)
        {
            std::uint32_t f;
            std::memcpy(&f, &v, 4);
            const std::uint32_t s = (f >> 16) & 0x8000u;
            const int           e = static_cast<int>((f >> 23) & 0xFFu) - 127 + 15;
            const std::uint32_t m = f & 0x7FFFFFu;
            if (e <= 0) return static_cast<std::uint16_t>(s);
            if (e >= 31) return static_cast<std::uint16_t>(s | 0x7C00u);
            return static_cast<std::uint16_t>(s | (static_cast<std::uint32_t>(e) << 10) | (m >> 13));
        }

        std::uint32_t StrideOf(const RE::BSGraphics::VertexDesc& d)
        {
            std::uint64_t raw = 0;
            std::memcpy(&raw, &d, sizeof(raw));
            return static_cast<std::uint32_t>(raw & 0xFull) * 4u;
        }

        // ---- vertex bytes -----------------------------------------------------------------------------------

        Vec3 ReadPos(const std::uint8_t* vx, std::uint32_t off, bool f32)
        {
            if (f32) {
                float f[3];
                std::memcpy(f, vx + off, 12);
                return { f[0], f[1], f[2] };
            }
            std::uint16_t h[3];
            std::memcpy(h, vx + off, 6);
            return { HalfToFloat(h[0]), HalfToFloat(h[1]), HalfToFloat(h[2]) };
        }

        void WritePos(std::uint8_t* vx, std::uint32_t off, bool f32, const Vec3& p)
        {
            if (f32) {
                const float f[3]{ p.x, p.y, p.z };
                std::memcpy(vx + off, f, 12);
            } else {
                const std::uint16_t h[3]{ FloatToHalf(p.x), FloatToHalf(p.y), FloatToHalf(p.z) };
                std::memcpy(vx + off, h, 6);
            }
        }

        Vec3 ReadNormal(const std::uint8_t* vx, std::uint32_t off)
        {
            return { vx[off] * (2.0f / 255.0f) - 1.0f, vx[off + 1] * (2.0f / 255.0f) - 1.0f, vx[off + 2] * (2.0f / 255.0f) - 1.0f };
        }

        void WriteNormal(std::uint8_t* vx, std::uint32_t off, const Vec3& n)
        {
            auto q = [](float c) { return static_cast<std::uint8_t>(std::clamp(std::lround((c + 1.0f) * 127.5f), 0l, 255l)); };
            vx[off] = q(n.x);
            vx[off + 1] = q(n.y);
            vx[off + 2] = q(n.z);
        }

        // ---- private partition copy (after Procedural Armor Destruction, Cut.cpp) ---------------------------

        bool Unused(const RE::BSGraphics::TriShape* s) { return s && !s->indexBuffer; }

        bool SharesNothing(const RE::NiSkinPartition* copy, const RE::NiSkinPartition* src)
        {
            if (copy == src || copy->numPartitions != src->numPartitions || copy->vertexCount != src->vertexCount) {
                return false;
            }
            for (std::uint32_t j = 0; j < copy->numPartitions; ++j) {
                const auto* mine = copy->partitions[j].buffData;
                const auto* theirs = src->partitions[j].buffData;
                if (copy->partitions[j].triangles != src->partitions[j].triangles || !mine || mine == theirs) {
                    return false;
                }
                if (Unused(theirs) && !mine->indexBuffer) {
                    continue;
                }
                if (!mine->rawIndexData || !mine->rawVertexData || !mine->indexBuffer || (theirs && mine->indexBuffer == theirs->indexBuffer) ||
                    (theirs && mine->rawVertexData == theirs->rawVertexData)) {
                    return false;
                }
            }
            return true;
        }

        RE::NiPointer<RE::NiSkinPartition> PrivateCopy(RE::NiSkinPartition* src)
        {
            RE::NiPointer<RE::NiObject> object;
            src->CreateDeepCopy(object);
            RE::NiPointer<RE::NiSkinPartition> ours(object ? netimmerse_cast<RE::NiSkinPartition*>(object.get()) : nullptr);
            if (!ours) {
                return nullptr;
            }
            // The engine's copy of a partition it draws nothing from keeps the source's lists: give it its own
            if (ours.get() != src && ours->numPartitions == src->numPartitions) {
                for (std::uint32_t j = 0; j < ours->numPartitions; ++j) {
                    auto&       part = ours->partitions[j];
                    const auto& theirs = src->partitions[j];
                    auto*       mine = part.buffData;
                    if (!mine || !Unused(theirs.buffData) || mine == theirs.buffData) {
                        continue;
                    }
                    const std::size_t count = std::max<std::size_t>(3, static_cast<std::size_t>(part.triangles) * 3);
                    const std::size_t have = static_cast<std::size_t>(part.triangles) * 3;
                    if (mine->rawIndexData && mine->rawIndexData == theirs.buffData->rawIndexData) {
                        auto* own = static_cast<std::uint16_t*>(RE::malloc(count * sizeof(std::uint16_t)));
                        if (!own) {
                            mine->rawIndexData = nullptr;
                            continue;
                        }
                        std::fill_n(own, count, std::uint16_t{ 0 });
                        std::copy_n(theirs.buffData->rawIndexData, have, own);
                        mine->rawIndexData = own;
                    }
                    if (part.triList && part.triList == theirs.triList) {
                        auto* own = static_cast<std::uint16_t*>(RE::NiMalloc(count * sizeof(std::uint16_t)));
                        if (!own) {
                            part.triList = nullptr;
                            continue;
                        }
                        std::fill_n(own, count, std::uint16_t{ 0 });
                        std::copy_n(theirs.triList, have, own);
                        part.triList = own;
                    }
                }
            }
            return SharesNothing(ours.get(), src) ? ours : nullptr;
        }

        bool PutVertexBuffers(RE::NiSkinPartition* copy, std::size_t bytes)
        {
            auto* device = reinterpret_cast<ID3D11Device*>(RE::BSGraphics::Renderer::GetDevice());
            if (!device) {
                return false;
            }
            std::unordered_map<void*, ID3D11Buffer*> remade;
            for (std::uint32_t j = 0; j < copy->numPartitions; ++j) {
                auto* shape = copy->partitions[j].buffData;
                if (!shape || !shape->rawVertexData) {
                    continue;
                }
                ID3D11Buffer* fresh = nullptr;
                if (auto it = remade.find(shape->rawVertexData); it != remade.end()) {
                    fresh = it->second;
                    fresh->AddRef();
                } else {
                    D3D11_BUFFER_DESC bd{};
                    bd.ByteWidth = static_cast<UINT>(bytes);
                    bd.Usage = D3D11_USAGE_DEFAULT;
                    bd.BindFlags = D3D11_BIND_VERTEX_BUFFER;
                    const D3D11_SUBRESOURCE_DATA init{ shape->rawVertexData, 0, 0 };
                    if (FAILED(device->CreateBuffer(&bd, &init, &fresh)) || !fresh) {
                        return false;
                    }
                    remade.emplace(shape->rawVertexData, fresh);
                }
                auto* old = reinterpret_cast<ID3D11Buffer*>(shape->vertexBuffer);
                shape->vertexBuffer = reinterpret_cast<decltype(shape->vertexBuffer)>(fresh);
                if (old) {
                    old->Release();
                }
            }
            return true;
        }

        bool PutIndexBuffer(RE::BSGraphics::TriShape* shape, const std::vector<std::uint16_t>& list)
        {
            auto* device = reinterpret_cast<ID3D11Device*>(RE::BSGraphics::Renderer::GetDevice());
            if (!device || list.empty()) {
                return false;
            }
            D3D11_BUFFER_DESC bd{};
            bd.ByteWidth = static_cast<UINT>(list.size() * sizeof(std::uint16_t));
            bd.Usage = D3D11_USAGE_IMMUTABLE;
            bd.BindFlags = D3D11_BIND_INDEX_BUFFER;
            const D3D11_SUBRESOURCE_DATA data{ list.data(), 0, 0 };
            ID3D11Buffer*                made = nullptr;
            if (FAILED(device->CreateBuffer(&bd, &data, &made)) || !made) {
                return false;
            }
            auto* old = reinterpret_cast<ID3D11Buffer*>(shape->indexBuffer);
            shape->indexBuffer = reinterpret_cast<decltype(shape->indexBuffer)>(made);
            if (old) {
                old->Release();
            }
            return true;
        }

        // ---- the worn piece's 3D -------------------------------------------------------------------------

        std::vector<RE::NiAVObject*> RootsOf(RE::Actor* actor, RE::TESObjectARMO* armo)
        {
            std::vector<RE::NiAVObject*> out;
            const auto& biped = actor ? actor->GetCurrentBiped() : RE::BSTSmartPointer<RE::BipedAnim>{};
            if (!biped) {
                return out;
            }
            for (auto& obj : biped->objects) {
                if (obj.item == armo && obj.partClone) {
                    if (std::find(out.begin(), out.end(), obj.partClone.get()) == out.end()) {
                        out.push_back(obj.partClone.get());
                    }
                }
            }
            return out;
        }

        bool IsDrawnShape(RE::BSGeometry* g)
        {
            auto* s = g ? g->AsTriShape() : nullptr;
            if (!s || netimmerse_cast<RE::BSDynamicTriShape*>(g) || g->GetAppCulled()) {
                return false;
            }
            const auto& rd = g->GetGeometryRuntimeData();
            if (!netimmerse_cast<RE::BSLightingShaderProperty*>(rd.shaderProperty.get())) {
                return false;
            }
            std::string_view n = g->name.c_str() ? g->name.c_str() : "";
            std::string      lower(n);
            std::ranges::transform(lower, lower.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            if (lower.find("col") != std::string::npos && lower.find("collar") == std::string::npos && lower.find("color") == std::string::npos) {
                return false;  // physics proxies are never drawn
            }
            return true;
        }

        // Clone of a shader for a loose (non-skinned) piece
        RE::NiPointer<RE::BSLightingShaderProperty> LooseShader(RE::BSGeometry* g)
        {
            auto* lsp = netimmerse_cast<RE::BSLightingShaderProperty*>(g->GetGeometryRuntimeData().shaderProperty.get());
            if (!lsp) {
                return nullptr;
            }
            auto* cloned = lsp->Clone();
            auto* c = cloned ? netimmerse_cast<RE::BSLightingShaderProperty*>(cloned) : nullptr;
            if (!c) {
                return nullptr;
            }
            RE::NiPointer<RE::BSLightingShaderProperty> out(c);
            out->SetFlags(RE::BSShaderProperty::EShaderPropertyFlag8::kSkinned, false);
            return out;
        }

        struct BoneMats
        {
            std::vector<RE::NiTransform> m;
            std::vector<bool>            ok;
        };

        BoneMats BonesOf(RE::NiSkinInstance* skin)
        {
            BoneMats b;
            auto*    data = skin ? skin->skinData.get() : nullptr;
            if (!data) {
                return b;
            }
            const std::uint32_t n = data->GetBoneCount();
            b.m.resize(n);
            b.ok.assign(n, false);
            for (std::uint32_t i = 0; i < n; ++i) {
                if (skin->bones && skin->bones[i]) {
                    b.m[i] = skin->bones[i]->world * data->GetBoneDataSkinToBone(i);
                    b.ok[i] = true;
                }
            }
            return b;
        }
    }

    // Skinned vertex in the world (weights of its bones), and the bone that carries it most
    static Vec3 SkinnedWorld(const std::uint8_t* vx, std::uint32_t skinOff, const Vec3& p, const BoneMats& bones, RE::BSGeometry* g, int* outBone)
    {
        std::uint16_t w[4];
        std::memcpy(w, vx + skinOff, 8);
        const std::uint8_t* bi = vx + skinOff + 8;
        RE::NiPoint3        acc{};
        float               sum = 0.0f, best = 0.0f;
        int                 bestBone = -1;
        for (int k = 0; k < 4; ++k) {
            const float wk = HalfToFloat(w[k]);
            if (!(wk > 0.0f) || bi[k] >= bones.m.size() || !bones.ok[bi[k]]) {
                continue;
            }
            acc += (bones.m[bi[k]] * ToNi(p)) * wk;
            sum += wk;
            if (wk > best) {
                best = wk;
                bestBone = bi[k];
            }
        }
        if (outBone) {
            *outBone = bestBone;
        }
        if (sum <= 0.0f) {
            return ToGeom(g->world * ToNi(p));
        }
        return ToGeom(acc / sum);
    }

    GearVisuals& GearVisuals::GetSingleton()
    {
        static GearVisuals& inst = *new GearVisuals();  // never destroyed: at exit the game and D3D are gone before our DLL
        return inst;
    }

    GearVisuals::Piece* GearVisuals::FindPiece(RE::FormID actor, RE::FormID armo)
    {
        for (auto& p : pieces_) {
            if (p.actor == actor && p.armo == armo) {
                return &p;
            }
        }
        return nullptr;
    }

    void GearVisuals::Release(Piece& p)
    {
        for (auto& g : p.skinned) {
            if (g.skin && g.original && g.skin->skinPartition.get() == g.ours.get()) {
                g.skin->skinPartition = g.original;
            }
            if (g.ours) {
                retired_.emplace_back(5.0f, std::move(g.ours));
            }
        }
        for (auto& r : p.rigid) {
            if (r.shown.node) {
                Physics::ShardManager::GetSingleton().RetireVisual(std::move(r.shown));
            }
            if (r.original) {
                r.original->SetAppCulled(false);
            }
        }
        p.skinned.clear();
        p.rigid.clear();
        p.root = nullptr;
        p.built = false;
    }

    bool GearVisuals::Prepare(Piece& p, RE::Actor* actor, RE::TESObjectARMO* armo)
    {
        const auto roots = RootsOf(actor, armo);
        if (roots.empty()) {
            return false;
        }
        if (p.built && p.root == roots.front()) {
            return true;
        }
        Release(p);
        p.root = roots.front();
        p.skipped.clear();
        const auto skip = [&p](RE::BSGeometry* g, const char* why) {
            p.skipped += std::format(" '{}' ({})", g->name.c_str() ? g->name.c_str() : "", why);
            return RE::BSVisit::BSVisitControl::kContinue;
        };
        for (auto* root : roots) {
            RE::BSVisit::TraverseScenegraphGeometries(root, [&](RE::BSGeometry* g) {
                if (!IsDrawnShape(g)) {
                    return RE::BSVisit::BSVisitControl::kContinue;
                }
                auto& rd = g->GetGeometryRuntimeData();
                if (auto* skin = rd.skinInstance.get()) {
                    auto* parts = skin->skinPartition.get();
                    if (!parts || !skin->skinData || parts->numPartitions == 0 || parts->numPartitions > 64 || parts->vertexCount == 0 ||
                        parts->vertexCount > 65535) {
                        return skip(g, "no usable skin partitions");
                    }
                    for (std::uint32_t j = 0; j < parts->numPartitions; ++j) {
                        const auto& pt = parts->partitions[j];
                        if (pt.strips != 0 || !pt.buffData || !pt.buffData->rawVertexData || !pt.buffData->rawIndexData) {
                            return skip(g, "no vertex data in memory");
                        }
                    }
                    auto desc = parts->partitions[0].buffData->vertexDesc;
                    if (!desc.HasFlag(Flag::VF_VERTEX) || !desc.HasFlag(Flag::VF_SKINNED)) {
                        return skip(g, "not a skinned vertex format");
                    }
                    SkinGeo sg{};
                    sg.stride = StrideOf(desc);
                    sg.posOff = desc.GetAttributeOffset(Attr::VA_POSITION);
                    sg.skinOff = desc.GetAttributeOffset(Attr::VA_SKINNING);
                    sg.hasNormal = desc.HasFlag(Flag::VF_NORMAL);
                    sg.normOff = sg.hasNormal ? desc.GetAttributeOffset(Attr::VA_NORMAL) : 0;
                    sg.hasUV = desc.HasFlag(Flag::VF_UV);
                    sg.uvOff = sg.hasUV ? desc.GetAttributeOffset(Attr::VA_TEXCOORD0) : 0;
                    const bool uvAt12 = sg.hasUV && sg.uvOff >= 12;
                    sg.f32 = desc.HasFlag(Flag::VF_FULLPREC) || uvAt12;
                    if (sg.stride < 16 || sg.stride > 128 || sg.skinOff + 12 > sg.stride || sg.posOff + (sg.f32 ? 12u : 6u) > sg.stride) {
                        return skip(g, "unknown vertex layout");
                    }
                    auto ours = PrivateCopy(parts);
                    if (!ours) {
                        spdlog::debug("GearVisuals: shape '{}' has no private partition copy; skipped.", g->name.c_str());
                        return skip(g, "no private copy");
                    }
                    const std::size_t bytes = static_cast<std::size_t>(parts->vertexCount) * sg.stride;
                    sg.raw.assign(ours->partitions[0].buffData->rawVertexData, ours->partitions[0].buffData->rawVertexData + bytes);
                    sg.rest.resize(parts->vertexCount);
                    for (std::uint32_t v = 0; v < parts->vertexCount; ++v) {
                        sg.rest[v] = ReadPos(sg.raw.data() + static_cast<std::size_t>(v) * sg.stride, sg.posOff, sg.f32);
                        if (!sg.rest[v].IsFinite() || std::fabs(sg.rest[v].x) > 4000.0f || std::fabs(sg.rest[v].y) > 4000.0f ||
                            std::fabs(sg.rest[v].z) > 4000.0f) {
                            return skip(g, "unreadable positions");  // not read as stored: never written
                        }
                    }
                    sg.tris.resize(ours->numPartitions);
                    sg.gone.resize(ours->numPartitions);
                    for (std::uint32_t j = 0; j < ours->numPartitions; ++j) {
                        const auto& pt = ours->partitions[j];
                        if (!pt.buffData || !pt.buffData->rawIndexData || Unused(pt.buffData)) {
                            continue;
                        }
                        sg.tris[j].assign(pt.buffData->rawIndexData, pt.buffData->rawIndexData + static_cast<std::size_t>(pt.triangles) * 3);
                        sg.gone[j].assign(pt.triangles, 0);
                        for (auto idx : sg.tris[j]) {
                            if (idx >= parts->vertexCount) {
                                return skip(g, "bad index");
                            }
                        }
                    }
                    sg.geom.reset(g);
                    sg.skin.reset(skin);
                    sg.original.reset(parts);
                    sg.ours = ours;  // shown only once something on it changes (ApplyMark)
                    p.skinned.push_back(std::move(sg));
                } else if (rd.rendererData && rd.rendererData->rawVertexData && rd.rendererData->rawIndexData && g->parent) {
                    auto* s = g->AsTriShape();
                    const auto& td = s->GetTrishapeRuntimeData();
                    if (td.vertexCount < 3 || td.triangleCount == 0) {
                        return skip(g, "empty");
                    }
                    Engine::GpuSubMeshSource src{};
                    src.vertexDesc = rd.vertexDesc.HasFlag(Flag::VF_VERTEX) ? rd.vertexDesc : rd.rendererData->vertexDesc;
                    src.vertexCount = td.vertexCount;
                    src.triangleCount = td.triangleCount;
                    src.localToRoot = RE::NiTransform{};
                    src.hasVertexColors = src.vertexDesc.HasFlag(Flag::VF_COLORS);
                    src.hasNormals = src.vertexDesc.HasFlag(Flag::VF_NORMAL);
                    src.hasTangents = src.vertexDesc.HasFlag(Flag::VF_TANGENT);
                    src.hasUVs = src.vertexDesc.HasFlag(Flag::VF_UV);
                    src.name = g->name.c_str() ? g->name.c_str() : "";
                    const std::uint32_t stride = StrideOf(src.vertexDesc);
                    if (stride < 8 || stride > 128) {
                        return skip(g, "unknown vertex size");
                    }
                    Geom::SubMesh sm{};
                    if (!Engine::MeshExtractor::DecodeSubMeshBytes(src, rd.rendererData->rawVertexData,
                                                                   static_cast<std::size_t>(td.vertexCount) * stride, rd.rendererData->rawIndexData,
                                                                   static_cast<std::size_t>(td.triangleCount) * 3, sm)) {
                        return skip(g, "not decoded");
                    }
                    auto& ex = Engine::MeshExtractor::GetSingleton();
                    if (auto* lsp = netimmerse_cast<RE::BSLightingShaderProperty*>(rd.shaderProperty.get())) {
                        if (auto* cl = lsp->Clone()) {
                            if (auto* c = netimmerse_cast<RE::BSLightingShaderProperty*>(cl)) {
                                sm.shaderTag = ex.RegisterPrototype(RE::NiPointer<RE::BSLightingShaderProperty>(c));
                                sm.twoSided = lsp->flags.all(RE::BSShaderProperty::EShaderPropertyFlag::kTwoSided);
                            }
                        }
                    }
                    if (auto* ap = rd.alphaProperty.get()) {
                        sm.alphaTest = ap->GetAlphaTesting() || ap->GetAlphaBlending();
                        if (auto* cl = ap->Clone()) {
                            if (auto* c = netimmerse_cast<RE::NiAlphaProperty*>(cl)) {
                                sm.alphaPropTag = ex.RegisterAlphaPrototype(RE::NiPointer<RE::NiAlphaProperty>(c));
                            }
                        }
                    }
                    sm.materialHint = Geom::MaterialHint::Metal;
                    RigidGeo rg{};
                    rg.original.reset(g);
                    rg.parent.reset(g->parent);
                    rg.name = src.name;
                    rg.mesh.submeshes.push_back(std::move(sm));
                    rg.mesh.RecomputeBounds();
                    p.rigid.push_back(std::move(rg));
                } else {
                    return skip(g, "no vertex data in memory");
                }
                return RE::BSVisit::BSVisitControl::kContinue;
            });
        }
        p.built = !p.skinned.empty() || !p.rigid.empty();
        if (!p.told) {
            p.told = true;
            spdlog::info("GearVisuals: '{}' (0x{:08X}) of actor 0x{:08X}: {} skinned and {} rigid shapes can be dented{}{}.",
                         armo->GetName() ? armo->GetName() : "", armo->GetFormID(), actor->GetFormID(), p.skinned.size(), p.rigid.size(),
                         p.skipped.empty() ? "" : "; skipped:", p.skipped);
        }
        if (!p.built) {
            return false;
        }
        // Marks kept from before (3D rebuilt, save loaded): pressed again, nothing flies off
        const auto marks = p.marks;
        for (const auto& m : marks) {
            ApplyMark(p, m, actor, false, {});
        }
        return true;
    }

    bool GearVisuals::ApplyMark(Piece& p, const Mark& m, RE::Actor* actor, bool chips, const Vec3& dirWorld)
    {
        const float r2 = m.radius * m.radius;
        const float h2 = m.hole * m.hole;
        const Vec3  dir = m.dir.Normalized({ 0.0f, 0.0f, -1.0f });
        const auto  kind = KindOf(RE::TESForm::LookupByID<RE::TESObjectARMO>(p.armo));
        const float sinkLimit = std::max(m.depth, Geom::GearSinkLimit(kind.stuff, kind.limb, Config::GetSingleton().GetSettings().gearDentSize));
        // Overlapping dents add up only to a limit
        const auto  Limited = [&](const Vec3& rest, const Vec3& pos) {
            const Vec3  off = pos - rest;
            const float len = off.Length();
            return len > sinkLimit ? rest + off * (sinkLimit / len) : pos;
        };
        auto        dentAt = [&](const Vec3& rest, Vec3& pos, Vec3* n) {
            const Vec3  d = rest - m.center;
            const float dd = d.LengthSq();
            if (dd >= r2) {
                return false;
            }
            const float t = 1.0f - dd / r2;
            const float f = t * (2.0f - t);  // flat bottom with a clear rim
            pos = pos + dir * (m.depth * f);
            if (n) {
                // the bowl's wall leans towards its middle
                const Vec3 side = d - dir * d.Dot(dir);
                if (side.LengthSq() > 1e-6f) {
                    const float slope = 4.0f * m.depth * dd * std::sqrt(dd) / (r2 * r2);
                    *n = (*n - side.Normalized({}) * slope).Normalized(*n);
                }
            }
            return true;
        };

        std::vector<Geom::RawMesh> loose;
        RE::NiTransform            looseTf{};
        bool                       haveLooseTf = false;
        bool                       any = false;

        if (!m.rigid) {
            for (auto& g : p.skinned) {
                const std::uint32_t nv = static_cast<std::uint32_t>(g.rest.size());
                bool                moved = false;
                for (std::uint32_t v = 0; v < nv; ++v) {
                    std::uint8_t* vx = g.raw.data() + static_cast<std::size_t>(v) * g.stride;
                    Vec3          pos = ReadPos(vx, g.posOff, g.f32);
                    Vec3          n = g.hasNormal ? ReadNormal(vx, g.normOff) : Vec3{};
                    if (dentAt(g.rest[v], pos, g.hasNormal ? &n : nullptr)) {
                        WritePos(vx, g.posOff, g.f32, Limited(g.rest[v], pos));
                        if (g.hasNormal) {
                            WriteNormal(vx, g.normOff, n);
                        }
                        moved = true;
                    }
                }
                // Knocked-out piece: the triangles all inside the hole radius
                std::vector<std::array<std::uint16_t, 3>> out;
                bool                                      dropped = false;
                if (m.hole > 0.0f) {
                    for (std::size_t j = 0; j < g.tris.size(); ++j) {
                        auto& tl = g.tris[j];
                        for (std::size_t t = 0; t + 2 < tl.size(); t += 3) {
                            if (g.gone[j][t / 3]) {
                                continue;
                            }
                            if ((g.rest[tl[t]] - m.center).LengthSq() < h2 && (g.rest[tl[t + 1]] - m.center).LengthSq() < h2 &&
                                (g.rest[tl[t + 2]] - m.center).LengthSq() < h2) {
                                out.push_back({ tl[t], tl[t + 1], tl[t + 2] });
                            }
                        }
                    }
                    // No hole on worn armour: nothing is drawn under it (the body there is not part of any mesh).
                    // The chip's spot becomes a deeper, sharper gouge instead; the chip itself is a copy of it.
                    for (std::uint32_t v = 0; v < nv; ++v) {
                        const float dd = (g.rest[v] - m.center).LengthSq();
                        if (dd >= h2) {
                            continue;
                        }
                        std::uint8_t* vx = g.raw.data() + static_cast<std::size_t>(v) * g.stride;
                        const float   t = 1.0f - std::sqrt(dd / h2);
                        WritePos(vx, g.posOff, g.f32, Limited(g.rest[v], ReadPos(vx, g.posOff, g.f32) + dir * (m.depth * 0.5f * t)));
                        moved = true;
                    }
                }
                if (!moved && !dropped) {
                    continue;
                }
                any = true;
                auto* ours = g.ours.get();
                const bool first = g.skin->skinPartition.get() != ours;
                // vertex lists: every distinct CPU list gets our bytes, then new GPU buffers
                std::vector<std::uint8_t*> written;
                for (std::uint32_t j = 0; j < ours->numPartitions; ++j) {
                    auto* bd = ours->partitions[j].buffData;
                    if (bd && bd->rawVertexData && std::find(written.begin(), written.end(), bd->rawVertexData) == written.end()) {
                        std::memcpy(bd->rawVertexData, g.raw.data(), g.raw.size());
                        written.push_back(bd->rawVertexData);
                    }
                }
                if ((moved || first) && !PutVertexBuffers(ours, g.raw.size())) {
                    continue;  // no GPU copy: keep showing the original
                }
                if (dropped) {
                    for (std::uint32_t j = 0; j < ours->numPartitions && j < g.tris.size(); ++j) {
                        auto& part = ours->partitions[j];
                        if (g.tris[j].empty() || !part.buffData || !part.buffData->rawIndexData || Unused(part.buffData)) {
                            continue;
                        }
                        std::vector<std::uint16_t> list;
                        for (std::size_t t = 0; t + 2 < g.tris[j].size(); t += 3) {
                            if (!g.gone[j][t / 3]) {
                                list.insert(list.end(), { g.tris[j][t], g.tris[j][t + 1], g.tris[j][t + 2] });
                            }
                        }
                        if (list.empty()) {
                            list.assign(3, 0);
                        }
                        std::copy(list.begin(), list.end(), part.buffData->rawIndexData);
                        if (part.triList) {
                            std::copy(list.begin(), list.end(), part.triList);
                        }
                        if (PutIndexBuffer(part.buffData, list)) {
                            part.triangles = static_cast<std::uint16_t>(list.size() / 3);
                        }
                    }
                }
                if (first) {
                    g.skin->skinPartition = g.ours;
                }
                // The knocked-out piece flies off: its triangles where they are now, plus a thin back face
                if (chips && !out.empty() && actor) {
                    const BoneMats bones = BonesOf(g.skin.get());
                    Geom::SubMesh  sm{};
                    sm.hasNormals = g.hasNormal;
                    sm.hasUVs = g.hasUV;
                    sm.materialHint = Geom::MaterialHint::Metal;
                    sm.twoSided = true;
                    if (g.looseTag == 0) {
                        if (auto shader = LooseShader(g.geom.get())) {
                            g.looseTag = Engine::MeshExtractor::GetSingleton().RegisterPrototype(shader);
                        }
                    }
                    sm.shaderTag = g.looseTag;
                    Vec3 centre{};
                    std::vector<Vec3> wpos;
                    for (const auto& tri : out) {
                        for (auto v : tri) {
                            const std::uint8_t* vx = g.raw.data() + static_cast<std::size_t>(v) * g.stride;
                            const Vec3 w = SkinnedWorld(vx, g.skinOff, ReadPos(vx, g.posOff, g.f32), bones, g.geom.get(), nullptr);
                            wpos.push_back(w);
                            centre = centre + w;
                        }
                    }
                    centre = centre * (1.0f / static_cast<float>(wpos.size()));
                    if (!haveLooseTf) {
                        looseTf.translate = ToNi(centre);
                        haveLooseTf = true;
                    }
                    const Vec3 origin = ToGeom(looseTf.translate);
                    for (std::size_t i = 0; i < out.size(); ++i) {
                        Geom::RawVertex tv[3];
                        for (int k = 0; k < 3; ++k) {
                            const std::uint8_t* vx = g.raw.data() + static_cast<std::size_t>(out[i][k]) * g.stride;
                            tv[k].pos = wpos[i * 3 + k] - origin;
                            if (g.hasUV) {
                                std::uint16_t uv[2];
                                std::memcpy(uv, vx + g.uvOff, 4);
                                tv[k].uv = { HalfToFloat(uv[0]), HalfToFloat(uv[1]) };
                            }
                        }
                        Vec3 fn = (tv[1].pos - tv[0].pos).Cross(tv[2].pos - tv[0].pos).Normalized({ 0.0f, 0.0f, 1.0f });
                        const auto base = static_cast<std::uint32_t>(sm.vertices.size());
                        for (int k = 0; k < 3; ++k) {
                            tv[k].normal = fn;
                            Geom::BuildOrthonormalBasis(fn, tv[k].tangent, tv[k].bitangent);
                            sm.vertices.push_back(tv[k]);
                        }
                        sm.indices.insert(sm.indices.end(), { base, base + 1, base + 2 });
                        // back face, a little behind: the chip has some thickness
                        for (int k = 2; k >= 0; --k) {
                            Geom::RawVertex b = tv[k];
                            b.pos = b.pos - fn * 0.6f;
                            b.normal = fn * -1.0f;
                            sm.vertices.push_back(b);
                        }
                        sm.indices.insert(sm.indices.end(), { base + 3, base + 4, base + 5 });
                    }
                    if (!sm.indices.empty()) {
                        Geom::RawMesh rm;
                        rm.submeshes.push_back(std::move(sm));
                        loose.push_back(std::move(rm));
                    }
                }
            }
        } else {
            for (auto& r : p.rigid) {
                if (r.name != m.shape || r.mesh.submeshes.empty()) {
                    continue;
                }
                auto& sm = r.mesh.submeshes.front();
                // Shields are flat plates of a few big triangles: there must be points to press in
                Geom::RefineNearSphere(sm, m.center, m.radius, m.radius * 0.3f, 5, 20000);
                bool  moved = false;
                for (auto& v : sm.vertices) {
                    const Vec3 restLike = v.pos;  // rigid marks use the current shape (small drift is fine)
                    if (dentAt(restLike, v.pos, &v.normal)) {
                        moved = true;
                    }
                }
                std::vector<std::uint32_t> keep, out;
                if (m.hole > 0.0f) {
                    for (std::size_t t = 0; t + 2 < sm.indices.size(); t += 3) {
                        const bool in = (sm.vertices[sm.indices[t]].pos - m.center).LengthSq() < h2 &&
                                        (sm.vertices[sm.indices[t + 1]].pos - m.center).LengthSq() < h2 &&
                                        (sm.vertices[sm.indices[t + 2]].pos - m.center).LengthSq() < h2;
                        auto& dst = in ? out : keep;
                        dst.insert(dst.end(), { sm.indices[t], sm.indices[t + 1], sm.indices[t + 2] });
                    }
                    if (!out.empty() && !keep.empty()) {
                        sm.indices = keep;
                    } else {
                        out.clear();
                    }
                }
                if (!moved && out.empty()) {
                    continue;
                }
                any = true;
                // Shown: a new dented copy in place of the shape
                auto* device = reinterpret_cast<ID3D11Device*>(RE::BSGraphics::Renderer::GetDevice());
                auto  built = Engine::RuntimeMeshBuilder::BuildShardNode(device, r.mesh, false, 1 << 22);
                if (built.node && r.parent) {
                    built.node->local = r.original->local;
                    if (r.shown.node) {
                        Physics::ShardManager::GetSingleton().RetireVisual(std::move(r.shown));
                    }
                    r.parent->AttachChild(built.node.get());
                    RE::NiUpdateData ud{};
                    built.node->Update(ud);
                    r.original->SetAppCulled(true);
                    r.shown = std::move(built);
                }
                if (chips && !out.empty() && actor) {
                    Geom::SubMesh chip = sm;
                    chip.vertices.clear();
                    chip.indices.clear();
                    const RE::NiTransform& tf = r.original->world;
                    if (!haveLooseTf) {
                        looseTf.translate = tf * ToNi(m.center);
                        haveLooseTf = true;
                    }
                    const Vec3 origin = ToGeom(looseTf.translate);
                    for (std::size_t t = 0; t + 2 < out.size(); t += 3) {
                        Geom::RawVertex tv[3];
                        for (int k = 0; k < 3; ++k) {
                            tv[k] = sm.vertices[out[t + k]];
                            tv[k].pos = ToGeom(tf * ToNi(tv[k].pos)) - origin;
                            tv[k].normal = ToGeom(tf.rotate * ToNi(tv[k].normal)).Normalized({ 0.0f, 0.0f, 1.0f });
                        }
                        const Vec3 fn = (tv[1].pos - tv[0].pos).Cross(tv[2].pos - tv[0].pos).Normalized({ 0.0f, 0.0f, 1.0f });
                        const auto base = static_cast<std::uint32_t>(chip.vertices.size());
                        for (int k = 0; k < 3; ++k) {
                            chip.vertices.push_back(tv[k]);
                        }
                        chip.indices.insert(chip.indices.end(), { base, base + 1, base + 2 });
                        for (int k = 2; k >= 0; --k) {
                            Geom::RawVertex b = tv[k];
                            b.pos = b.pos - fn * 0.8f;
                            b.normal = fn * -1.0f;
                            chip.vertices.push_back(b);
                        }
                        chip.indices.insert(chip.indices.end(), { base + 3, base + 4, base + 5 });
                    }
                    if (!chip.indices.empty()) {
                        Geom::RawMesh rm;
                        rm.submeshes.push_back(std::move(chip));
                        loose.push_back(std::move(rm));
                    }
                }
            }
        }

        if (!loose.empty() && actor) {
            DestructionController::GetSingleton().SpawnLooseChips(actor, looseTf, loose, dirWorld, 0.5f);
        }
        return any;
    }

    bool GearVisuals::NearestPoint(RE::Actor* actor, RE::TESObjectARMO* armo, const Vec3& probe, Vec3& outPoint, float& outDist)
    {
        if (!actor || !armo) {
            return false;
        }
        Piece* p = FindPiece(actor->GetFormID(), armo->GetFormID());
        if (!p) {
            pieces_.push_back(Piece{ actor->GetFormID(), armo->GetFormID() });
            p = &pieces_.back();
        }
        if (!Prepare(*p, actor, armo)) {
            return false;
        }
        float best = std::numeric_limits<float>::max();
        for (auto& g : p->skinned) {
            const BoneMats bones = BonesOf(g.skin.get());
            for (std::size_t v = 0; v < g.rest.size(); v += 2) {  // every other vertex is plenty to aim
                const std::uint8_t* vx = g.raw.data() + v * g.stride;
                const Vec3          w = SkinnedWorld(vx, g.skinOff, ReadPos(vx, g.posOff, g.f32), bones, g.geom.get(), nullptr);
                const float         d = (w - probe).LengthSq();
                if (d < best) {
                    best = d;
                    outPoint = w;
                }
            }
        }
        for (auto& r : p->rigid) {
            if (r.mesh.submeshes.empty()) {
                continue;
            }
            for (const auto& v : r.mesh.submeshes.front().vertices) {
                const Vec3  w = ToGeom(r.original->world * ToNi(v.pos));
                const float d = (w - probe).LengthSq();
                if (d < best) {
                    best = d;
                    outPoint = w;
                }
            }
        }
        if (best == std::numeric_limits<float>::max()) {
            return false;
        }
        outDist = std::sqrt(best);
        return true;
    }

    bool GearVisuals::RandomPoint(RE::Actor* actor, RE::TESObjectARMO* armo, Vec3& outPoint)
    {
        if (!actor || !armo) {
            return false;
        }
        Piece* p = FindPiece(actor->GetFormID(), armo->GetFormID());
        if (!p) {
            pieces_.push_back(Piece{ actor->GetFormID(), armo->GetFormID() });
            p = &pieces_.back();
        }
        if (!Prepare(*p, actor, armo)) {
            return false;
        }
        static thread_local std::mt19937 rng{ std::random_device{}() };
        if (!p->skinned.empty()) {
            auto&          g = p->skinned[std::uniform_int_distribution<std::size_t>(0, p->skinned.size() - 1)(rng)];
            const auto     v = std::uniform_int_distribution<std::size_t>(0, g.rest.size() - 1)(rng);
            const BoneMats bones = BonesOf(g.skin.get());
            const auto*    vx = g.raw.data() + v * g.stride;
            outPoint = SkinnedWorld(vx, g.skinOff, ReadPos(vx, g.posOff, g.f32), bones, g.geom.get(), nullptr);
            return true;
        }
        auto& r = p->rigid[std::uniform_int_distribution<std::size_t>(0, p->rigid.size() - 1)(rng)];
        if (r.mesh.submeshes.empty() || r.mesh.submeshes.front().vertices.empty()) {
            return false;
        }
        const auto& vs = r.mesh.submeshes.front().vertices;
        outPoint = ToGeom(r.original->world * ToNi(vs[std::uniform_int_distribution<std::size_t>(0, vs.size() - 1)(rng)].pos));
        return true;
    }

    bool GearVisuals::Strike(RE::Actor* actor, RE::TESObjectARMO* armo, const Vec3& hitWorld, const Vec3& dirWorld, float strength, bool chips)
    {
        if (!actor || !armo) {
            return false;
        }
        Piece* p = FindPiece(actor->GetFormID(), armo->GetFormID());
        if (!p) {
            pieces_.push_back(Piece{ actor->GetFormID(), armo->GetFormID() });
            p = &pieces_.back();
        }
        if (!Prepare(*p, actor, armo)) {
            return false;
        }
        if (p->marks.size() >= Geom::kMaxGearMarks) {
            return true;  // worn enough: no more marks
        }
        strength = std::clamp(strength, 0.0f, 1.0f);

        // The vertex nearest to the hit, in whichever shape it is
        float        best = std::numeric_limits<float>::max();
        Mark         mark{};
        bool         found = false;
        Vec3         surface{};  // surface normal there, same frame as mark.dir
        const Vec3   dirW = dirWorld.Normalized({ 0.0f, 0.0f, -1.0f });
        for (auto& g : p->skinned) {
            const BoneMats bones = BonesOf(g.skin.get());
            for (std::size_t v = 0; v < g.rest.size(); ++v) {
                const std::uint8_t* vx = g.raw.data() + v * g.stride;
                int                 bone = -1;
                const Vec3          w = SkinnedWorld(vx, g.skinOff, ReadPos(vx, g.posOff, g.f32), bones, g.geom.get(), &bone);
                const float         d = (w - hitWorld).LengthSq();
                if (d < best) {
                    best = d;
                    mark.rigid = false;
                    mark.center = g.rest[v];
                    surface = g.hasNormal ? ReadNormal(vx, g.normOff) : Vec3{};
                    // the blow's direction in the rest pose: through the bone that carries this vertex
                    const RE::NiMatrix3 rot = bone >= 0 ? bones.m[bone].rotate : g.geom->world.rotate;
                    mark.dir = ToGeom(rot.Transpose() * ToNi(dirW)).Normalized({ 0.0f, 0.0f, -1.0f });
                    found = true;
                }
            }
        }
        for (auto& r : p->rigid) {
            if (r.mesh.submeshes.empty()) {
                continue;
            }
            for (const auto& v : r.mesh.submeshes.front().vertices) {
                const Vec3  w = ToGeom(r.original->world * ToNi(v.pos));
                const float d = (w - hitWorld).LengthSq();
                if (d < best) {
                    best = d;
                    mark.rigid = true;
                    mark.shape = r.name;
                    mark.center = v.pos;
                    surface = v.normal;
                    mark.dir = ToGeom(r.original->world.rotate.Transpose() * ToNi(dirW)).Normalized({ 0.0f, 0.0f, -1.0f });
                    found = true;
                }
            }
        }
        if (!found) {
            return false;
        }
        // Pressed in rather than dragged along: mostly against the surface
        if (surface.Dot(mark.dir) < 0.0f) {
            mark.dir = (mark.dir * 0.4f - surface * 0.6f).Normalized(mark.dir);
        }
        const auto kind = KindOf(armo);
        const auto dent = Geom::GearDentFor(kind.stuff, kind.limb, strength, Config::GetSingleton().GetSettings().gearDentSize);
        mark.radius = dent.radius;
        mark.depth = dent.depth;
        // Blows on the same spot press it in less and less, or it would come out on the other side
        int same = 0;
        for (const auto& o : p->marks) {
            if (o.rigid == mark.rigid && o.shape == mark.shape && (o.center - mark.center).LengthSq() < mark.radius * mark.radius) {
                ++same;
            }
        }
        mark.depth /= static_cast<float>((1 + same) * (1 + same));
        mark.hole = chips ? mark.radius * (0.35f + 0.2f * strength) : 0.0f;
        const bool any = ApplyMark(*p, mark, actor, chips, dirW);
        if (any) {
            p->marks.push_back(mark);
        }
        spdlog::debug("GearVisuals: actor=0x{:08X} armo=0x{:08X} {} mark r={:.1f} depth={:.1f} hole={:.1f} applied={} marks={}",
                      actor->GetFormID(), armo->GetFormID(), mark.rigid ? "rigid" : "skinned", mark.radius, mark.depth, mark.hole, any,
                      p->marks.size());
        return any;
    }

    bool GearVisuals::Repair(RE::FormID actor, RE::FormID armo)
    {
        const auto it = std::find_if(pieces_.begin(), pieces_.end(), [&](const Piece& p) { return p.actor == actor && p.armo == armo; });
        if (it == pieces_.end()) {
            return false;
        }
        const bool had = !it->marks.empty();
        Release(*it);
        pieces_.erase(it);
        return had;
    }

    void GearVisuals::Tick(float dt)
    {
        for (auto& r : retired_) {
            r.first -= dt;
        }
        std::erase_if(retired_, [](const auto& r) { return r.first <= 0.0f; });
        tickAcc_ += dt;
        if (tickAcc_ < 0.5f) {
            return;
        }
        tickAcc_ = 0.0f;
        for (auto it = pieces_.begin(); it != pieces_.end();) {
            auto* actor = RE::TESForm::LookupByID<RE::Actor>(it->actor);
            auto* armo = RE::TESForm::LookupByID<RE::TESObjectARMO>(it->armo);
            if (!actor || !armo) {
                Release(*it);
                it = pieces_.erase(it);
                continue;
            }
            if (!actor->Is3DLoaded()) {
                if (it->built) {
                    Release(*it);
                }
                if (it->marks.empty()) {
                    it = pieces_.erase(it);
                    continue;
                }
                ++it;
                continue;
            }
            const auto roots = RootsOf(actor, armo);
            if (roots.empty()) {
                if (it->built) {
                    Release(*it);  // taken off
                }
            } else if (it->root != roots.front() && !it->marks.empty()) {
                Prepare(*it, actor, armo);  // 3D rebuilt: press the marks again
            }
            ++it;
        }
    }

    void GearVisuals::Clear()
    {
        for (auto& p : pieces_) {
            Release(p);
        }
        pieces_.clear();
    }

    std::vector<GearVisuals::SavedPiece> GearVisuals::Snapshot()
    {
        std::vector<SavedPiece> out;
        for (const auto& p : pieces_) {
            if (!p.marks.empty()) {
                out.push_back({ p.actor, p.armo, p.marks });
            }
        }
        return out;
    }

    void GearVisuals::Restore(std::vector<SavedPiece>&& saved)
    {
        Clear();
        for (auto& s : saved) {
            Piece p{};
            p.actor = s.actor;
            p.armo = s.armo;
            p.marks = std::move(s.marks);
            // Saves from 1.10.0 hold far larger dents, and more of them
            const auto kind = KindOf(RE::TESForm::LookupByID<RE::TESObjectARMO>(p.armo));
            const auto most = Geom::GearDentFor(kind.stuff, kind.limb, 1.0f, Config::GetSingleton().GetSettings().gearDentSize);
            if (p.marks.size() > Geom::kMaxGearMarks) {
                p.marks.resize(Geom::kMaxGearMarks);
            }
            for (auto& m : p.marks) {
                if (m.radius > most.radius) {
                    m.hole *= most.radius / m.radius;
                    m.radius = most.radius;
                }
                m.depth = std::min(m.depth, most.depth);
            }
            pieces_.push_back(std::move(p));
        }
    }
}
