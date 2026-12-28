// SPDX-License-Identifier: GPL-3.0-or-later
#include "Engine/PlantTrimmer.h"

#include "Engine/MeshExtractor.h"
#include "Engine/TriShapeCpu.h"

#include <d3d11.h>

#include <algorithm>
#include <cstring>
#include <unordered_set>

namespace Fluggegecheimen::Engine
{
    namespace
    {
        RE::BSTriShape* CreateBSTriShape()
        {
            using Fn = RE::BSTriShape* (*)();
            static REL::Relocation<Fn> func{ RELOCATION_ID(69284, 70655) };
            return func();
        }

        std::unordered_set<const RE::NiAVObject*> g_replacements;
        std::unordered_set<const RE::NiAVObject*> g_originals;
    }

    PlantTrimmer& PlantTrimmer::GetSingleton()
    {
        static PlantTrimmer& inst = *new PlantTrimmer();  // never destroyed: at exit the game and D3D are gone before our DLL
        return inst;
    }

    bool PlantTrimmer::IsReplacement(const RE::NiAVObject* obj) { return g_replacements.contains(obj); }
    bool PlantTrimmer::IsTrimmedOriginal(const RE::NiAVObject* obj) { return g_originals.contains(obj); }

    void PlantTrimmer::RetireState(State& st, bool restoreOriginals)
    {
        for (auto& p : st.patches) {
            if (p.original) {
                g_originals.erase(p.original.get());
                if (restoreOriginals) {
                    p.original->SetAppCulled(false);
                }
            }
            if (p.replacement) {
                g_replacements.erase(p.replacement.get());
                if (p.parent) {
                    p.parent->DetachChild2(p.replacement.get());
                }
                Retired r{};
                r.shape = std::move(p.replacement);
                r.rendererData = p.rendererData;
                r.vb = std::move(p.vb);
                r.ib = std::move(p.ib);
                retired_.push_back(std::move(r));
            }
        }
        st.patches.clear();
        st.root.reset();
    }

    bool PlantTrimmer::Apply(RE::TESObjectREFR* ref, const Geom::RawMesh& mesh, const std::vector<std::vector<std::uint32_t>>& removed)
    {
        auto* root = ref ? ref->Get3D() : nullptr;
        auto* device = reinterpret_cast<ID3D11Device*>(RE::BSGraphics::Renderer::GetDevice());
        if (!root || !device) {
            return false;
        }
        const RE::FormID id = ref->GetFormID();

        // The shapes in reading order (trimmed originals count, our copies don't)
        std::vector<RE::BSTriShape*> shapes;
        MeshExtractor::CollectShapes(root, shapes);

        // Check everything first: a half-applied trim would look worse than none
        struct Plan
        {
            RE::BSTriShape*            shape;
            std::vector<std::uint16_t> indices;
        };
        std::vector<Plan> plans;
        for (std::size_t s = 0; s < mesh.submeshes.size() && s < removed.size(); ++s) {
            if (removed[s].empty()) {
                continue;
            }
            const auto& sm = mesh.submeshes[s];
            if (sm.sourceIndex < 0 || static_cast<std::size_t>(sm.sourceIndex) >= shapes.size()) {
                spdlog::info("PlantTrimmer: ref=0x{:08X} submesh {} has no source shape.", id, s);
                return false;
            }
            auto* shape = shapes[static_cast<std::size_t>(sm.sourceIndex)];
            const auto& td = shape->GetTrishapeRuntimeData();
            auto* rd = shape->GetGeometryRuntimeData().rendererData;
            if (!rd || !rd->vertexBuffer || td.vertexCount != sm.vertices.size() || td.triangleCount != sm.TriangleCount() ||
                netimmerse_cast<RE::BSDynamicTriShape*>(shape) || shape->GetGeometryRuntimeData().skinInstance) {
                spdlog::info("PlantTrimmer: ref=0x{:08X} shape '{}' does not match its submesh (verts {}/{}, tris {}/{}).", id,
                             shape->name.c_str() ? shape->name.c_str() : "", td.vertexCount, sm.vertices.size(), td.triangleCount,
                             sm.TriangleCount());
                return false;
            }
            std::vector<bool> drop(sm.TriangleCount(), false);
            for (const auto t : removed[s]) {
                if (t < drop.size()) {
                    drop[t] = true;
                }
            }
            Plan plan{ shape, {} };
            plan.indices.reserve(sm.indices.size());
            for (std::size_t t = 0; t < drop.size(); ++t) {
                if (drop[t]) {
                    continue;
                }
                const auto i0 = static_cast<std::uint16_t>(sm.indices[t * 3]);
                auto       i1 = static_cast<std::uint16_t>(sm.indices[t * 3 + 1]);
                auto       i2 = static_cast<std::uint16_t>(sm.indices[t * 3 + 2]);
                if (sm.windingFlipped) {
                    std::swap(i1, i2);  // back to the shape's own winding
                }
                plan.indices.push_back(i0);
                plan.indices.push_back(i1);
                plan.indices.push_back(i2);
            }
            plans.push_back(std::move(plan));
        }

        // Drop the previous trim (originals come back for a moment within this call only)
        if (auto it = states_.find(id); it != states_.end()) {
            RetireState(it->second, true);
            states_.erase(it);
        }
        if (plans.empty()) {
            return true;
        }

        State st{};
        st.root.reset(root);
        for (auto& plan : plans) {
            auto* orig = plan.shape;
            Patch p{};
            p.original.reset(orig);
            p.parent.reset(orig->parent);
            if (!p.parent) {
                continue;
            }
            if (!plan.indices.empty()) {
                auto*              ord = orig->GetGeometryRuntimeData().rendererData;
                D3D11_BUFFER_DESC  ibDesc{};
                ibDesc.Usage = D3D11_USAGE_IMMUTABLE;
                ibDesc.ByteWidth = static_cast<UINT>(plan.indices.size() * sizeof(std::uint16_t));
                ibDesc.BindFlags = D3D11_BIND_INDEX_BUFFER;
                D3D11_SUBRESOURCE_DATA ibInit{ plan.indices.data(), 0, 0 };
                Microsoft::WRL::ComPtr<ID3D11Buffer> ib;
                if (FAILED(device->CreateBuffer(&ibDesc, &ibInit, &ib)) || !ib) {
                    RetireState(st, true);
                    return false;
                }
                // Shares the original vertex buffer (kept alive by our reference)
                Microsoft::WRL::ComPtr<ID3D11Buffer> vb(reinterpret_cast<ID3D11Buffer*>(ord->vertexBuffer));

                auto* srcProp = orig->GetGeometryRuntimeData().shaderProperty.get();
                RE::BSShaderProperty* prop = nullptr;
                if (srcProp) {
                    if (auto* cl = srcProp->Clone()) {
                        prop = netimmerse_cast<RE::BSShaderProperty*>(cl);
                    }
                }
                RE::BSTriShape* shape = prop ? CreateBSTriShape() : nullptr;
                if (!shape) {
                    if (prop) {
                        RE::NiPointer<RE::BSShaderProperty> drop(prop);
                    }
                    RetireState(st, true);
                    return false;
                }
                auto* tri = new RE::BSGraphics::TriShape{};
                std::memset(tri, 0, sizeof(RE::BSGraphics::TriShape));
                tri->vertexBuffer = ord->vertexBuffer;
                tri->indexBuffer = reinterpret_cast<RE::ID3D11Buffer*>(ib.Get());
                tri->vertexDesc = ord->vertexDesc;
                tri->refCount = 1;
                {
                    // CPU copy like the game's own shapes (decals read it): the original's vertices + our indices
                    std::uint64_t descBits = 0;
                    std::memcpy(&descBits, &ord->vertexDesc, sizeof(descBits));
                    const std::size_t stride = static_cast<std::size_t>(descBits & 15) * 4;
                    const std::size_t vbytes = stride * orig->GetTrishapeRuntimeData().vertexCount;
                    AttachCpuData(tri, ord->rawVertexData, ord->rawVertexData ? vbytes : 0, plan.indices.data(), plan.indices.size());
                }
                auto& td = shape->GetTrishapeRuntimeData();
                td.vertexCount = orig->GetTrishapeRuntimeData().vertexCount;
                td.triangleCount = static_cast<std::uint16_t>(plan.indices.size() / 3);
                auto& gd = shape->GetGeometryRuntimeData();
                gd.vertexDesc = orig->GetGeometryRuntimeData().vertexDesc;
                gd.rendererData = tri;
                gd.alphaProperty = orig->GetGeometryRuntimeData().alphaProperty;
                shape->GetModelData().modelBound = orig->GetModelData().modelBound;
                shape->local = orig->local;
                shape->name = orig->name;
                gd.shaderProperty.reset(prop);
                shape->SetAppCulled(false);
                p.parent->AttachChild(shape, true);
                prop->DoClearRenderPasses();
                prop->SetupGeometry(shape);
                prop->FinishSetupGeometry(shape);
                RE::NiUpdateData ud{};
                shape->Update(ud);

                p.replacement.reset(shape);
                p.rendererData = tri;
                p.vb = std::move(vb);
                p.ib = std::move(ib);
                g_replacements.insert(shape);
            }
            orig->SetAppCulled(true);
            g_originals.insert(orig);
            st.patches.push_back(std::move(p));
        }
        states_[id] = std::move(st);
        return true;
    }

    void PlantTrimmer::Restore(RE::FormID refId)
    {
        if (auto it = states_.find(refId); it != states_.end()) {
            const bool sameRoot = [&] {
                auto* ref = RE::TESForm::LookupByID<RE::TESObjectREFR>(refId);
                return ref && ref->Get3D() == it->second.root.get();
            }();
            RetireState(it->second, sameRoot);
            states_.erase(it);
        }
    }

    void PlantTrimmer::RestoreAll()
    {
        for (auto& [id, st] : states_) {
            RetireState(st, true);
        }
        states_.clear();
    }

    bool PlantTrimmer::IsApplied(RE::FormID refId, RE::NiAVObject* root) const
    {
        const auto it = states_.find(refId);
        return it != states_.end() && root && it->second.root.get() == root;
    }

    void PlantTrimmer::Tick()
    {
        for (auto it = states_.begin(); it != states_.end();) {
            auto* ref = RE::TESForm::LookupByID<RE::TESObjectREFR>(it->first);
            // The reference unloaded or got a new 3D: our copies go with the old one
            const bool gone = !ref || ref->Get3D() != it->second.root.get() || it->second.root->GetRefCount() <= 1;
            if (gone) {
                RetireState(it->second, false);
                it = states_.erase(it);
                continue;
            }
            ++it;
        }
        for (auto it = retired_.begin(); it != retired_.end();) {
            // Free only when nothing but us holds the shape (a light list may keep it a while)
            if (++it->frames < 120 || (it->shape && it->shape->GetRefCount() > 1)) {
                ++it;
                continue;
            }
            if (it->shape) {
                it->shape->GetGeometryRuntimeData().rendererData = nullptr;
            }
            FreeOwnedTriShape(it->rendererData);
            it = retired_.erase(it);
        }
    }
}
