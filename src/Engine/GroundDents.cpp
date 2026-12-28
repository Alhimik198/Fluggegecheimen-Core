#include "Engine/GroundDents.h"

#include "Engine/LandDecals.h"
#include "Engine/TriShapeCpu.h"
#include "Geometry/LandMesh.h"
#include "Geometry/MeshDent.h"

#include <d3d11.h>

#include <algorithm>
#include <cmath>
#include <cstring>

namespace Fluggegecheimen::Engine
{
    namespace
    {
        // The landscape quadrants share one index list when the shape has none of its own
        // (SkyBuild LandscapeGeometry.cpp, GPL-3.0: Address Library ids 514769/400927, 514770/400928).
        const std::uint16_t* LandIndices(RE::BSTriShape* geom, const RE::BSGraphics::TriShape* r)
        {
            if (r->rawIndexData) {
                return r->rawIndexData;
            }
            const auto& counts = geom->GetTrishapeRuntimeData();
            const REL::Relocation<std::uintptr_t*>        sharedBuffer{ REL::RelocationID(514769, 400927) };
            const REL::Relocation<const std::uint16_t**> sharedIndices{ REL::RelocationID(514770, 400928) };
            const auto wrapper = *sharedBuffer;
            if (counts.vertexCount != 289 || counts.triangleCount != 512 || !wrapper ||
                *reinterpret_cast<void**>(wrapper) != reinterpret_cast<void*>(r->indexBuffer) || !*sharedIndices) {
                return nullptr;
            }
            return *sharedIndices;
        }

        // A landscape quadrant as the game builds it: can its vertices be read, and does it lie under the point?
        bool QuadCovers(RE::BSTriShape* g, const Geom::Vec3& at)
        {
            auto* r = static_cast<RE::BSGraphics::TriShape*>(g->GetGeometryRuntimeData().rendererData);
            if (!g->parent || !r || !r->rawVertexData || g->GetTrishapeRuntimeData().vertexCount != Geom::kLandVerts) {
                return false;
            }
            std::uint64_t bits = 0;
            std::memcpy(&bits, &r->vertexDesc, sizeof(bits));
            const auto& t = g->world.translate;
            return Geom::LandCovers(r->rawVertexData, static_cast<std::uint32_t>(bits & 15) * 4, at.x - t.x, at.y - t.y);
        }

        template <class Fn>
        void EachShape(RE::NiAVObject* obj, const Fn& fn)
        {
            if (!obj) {
                return;
            }
            if (auto* node = obj->AsNode()) {
                for (auto& child : node->children) {
                    EachShape(child.get(), fn);
                }
            } else if (auto* shape = obj->AsTriShape()) {
                fn(shape);
            }
        }

        // Does the game take the indices of such a shape from the landscape's shared list? See LandDecals.h
        bool SharesLandIndices(RE::BSTriShape* geom)
        {
            auto* prop = geom->GetGeometryRuntimeData().shaderProperty.get();
            auto* lit = prop ? netimmerse_cast<RE::BSLightingShaderProperty*>(prop) : nullptr;
            return lit && lit->material && lit->material->GetFeature() == RE::BSShaderMaterial::Feature::kMultiTexLandLODBlend;
        }

        // Clone() copies the material too. Mods that give the ground height maps (Terrain Helper) know the original's only: the
        // copy was drawn with whatever maps were set last, and the ground stood in spikes. So both use the same one.
        // SetMaterial() alone cannot do it: it looks for an equal material by a hash that no longer fits, and copies again.
        void ShareMaterial(RE::BSShaderProperty& from, RE::BSShaderProperty& to)
        {
            if (!from.material || to.material == from.material) {
                return;
            }
            // The clone's own goes back to the game, the default one stands in for it (it is never freed)
            auto* standIn = from.material->GetDefault();
            if (!standIn) {
                return;
            }
            to.SetMaterial(standIn, false);
            from.material->IncRef();  // given back when the property goes
            to.material = from.material;
        }

        RE::BSTriShape* CreateBSTriShape()
        {
            using Fn = RE::BSTriShape* (*)();
            static REL::Relocation<Fn> func{ RELOCATION_ID(69284, 70655) };
            return func();
        }
    }

    GroundDents& GroundDents::GetSingleton()
    {
        static GroundDents& inst = *new GroundDents();  // never destroyed: at exit the game and D3D are gone before our DLL
        return inst;
    }

    bool GroundDents::Capture(RE::BSTriShape* geom, Patch& p)
    {
        auto* r = static_cast<RE::BSGraphics::TriShape*>(geom->GetGeometryRuntimeData().rendererData);
        const auto& counts = geom->GetTrishapeRuntimeData();
        if (!r || !r->rawVertexData || counts.vertexCount != 289) {
            spdlog::info("GroundDents: land CPU data missing (renderer={}, raw={}, verts={}).", r != nullptr, r && r->rawVertexData, counts.vertexCount);
            return false;
        }
        std::uint64_t bits = 0;
        std::memcpy(&bits, &r->vertexDesc, sizeof(bits));
        p.desc = bits;
        if (!Geom::ParseLandLayout(bits, p.layout)) {
            spdlog::info("GroundDents: land vertex format 0x{:016X} not supported.", bits);
            return false;
        }
        if (std::abs(geom->world.scale - 1.0f) > 1e-4f) {
            spdlog::info("GroundDents: land scale {:.3f} not supported.", geom->world.scale);
            return false;
        }
        const std::uint16_t* idx = LandIndices(geom, r);
        if (!idx) {
            spdlog::info("GroundDents: land index list not found.");
            return false;
        }
        p.sourceBlob.assign(r->rawVertexData, r->rawVertexData + static_cast<std::size_t>(p.layout.stride) * Geom::kLandVerts);
        Geom::SubMesh sm{};
        if (!Geom::DecodeLand(p.sourceBlob, p.layout, idx, static_cast<std::size_t>(counts.triangleCount) * 3, sm)) {
            spdlog::info("GroundDents: land vertices could not be read (format 0x{:016X}).", bits);
            return false;
        }
        p.mesh.submeshes.clear();
        p.mesh.submeshes.push_back(std::move(sm));
        p.mesh.RecomputeBounds();
        return true;
    }

    bool GroundDents::CaptureShape(RE::BSTriShape* geom, Patch& p)
    {
        const auto& gd = geom->GetGeometryRuntimeData();
        auto*       r = static_cast<RE::BSGraphics::TriShape*>(gd.rendererData);
        const auto& counts = geom->GetTrishapeRuntimeData();
        const char* why = nullptr;
        std::uint64_t bits = 0;
        if (r) {
            std::memcpy(&bits, &r->vertexDesc, sizeof(bits));
        }
        if (!r || !r->rawVertexData || !r->rawIndexData) {
            why = "no CPU data";
        } else if (gd.skinInstance || netimmerse_cast<RE::BSDynamicTriShape*>(geom)) {
            why = "it moves";
        } else if (!LandDecals::Installed() && SharesLandIndices(geom)) {
            why = "landscape material, and marks on it would crash";
        } else if (!Geom::ParseShapeLayout(bits, p.shapeLayout)) {
            why = "vertex format";
        } else {
            Geom::SubMesh sm{};
            if (Geom::DecodeShape(r->rawVertexData, counts.vertexCount, p.shapeLayout, r->rawIndexData, static_cast<std::size_t>(counts.triangleCount) * 3, sm)) {
                p.desc = bits;
                p.mesh.submeshes.clear();
                p.mesh.submeshes.push_back(std::move(sm));
                return true;
            }
            why = "unreadable vertices";
        }
        static int s_logged = 0;
        if (s_logged++ < 100) {
            spdlog::info("GroundDents: no craters in shape '{}' of ref=0x{:08X}: {} (format 0x{:016X}, {} verts).", geom->name.c_str() ? geom->name.c_str() : "",
                         p.refID, why, bits, counts.vertexCount);
        }
        return false;
    }

    bool GroundDents::AddPavingDent(RE::TESObjectREFR* ref, const Geom::Vec3& worldPos, const Geom::Vec3& dirWorld, float radius, int maxPerShape)
    {
        const auto now = std::chrono::steady_clock::now();
        auto*      root = ref ? ref->Get3D() : nullptr;
        if (!root || root->GetAppCulled() || now - lastDent_ < std::chrono::milliseconds(120)) {
            return false;
        }
        // Visible lit shapes around the point; a shape already swapped is hidden and stands for its copy
        std::vector<RE::BSTriShape*> shapes;
        const RE::NiPoint3           at{ worldPos.x, worldPos.y, worldPos.z };
        const auto                   collect = [&](const auto& self, RE::NiAVObject* obj) -> void {
            if (!obj) {
                return;
            }
            if (auto* geom = obj->AsGeometry()) {
                auto* tri = geom->AsTriShape();
                if (!tri || !tri->parent) {
                    return;
                }
                const auto key = reinterpret_cast<std::uintptr_t>(tri);
                if (tri->GetAppCulled() && !patches_.contains(key)) {
                    return;
                }
                if (std::ranges::any_of(patches_, [&](const auto& kv) { return kv.second.replacement.get() == tri; })) {
                    return;
                }
                const float reach = tri->worldBound.radius + radius * 2.0f + 30.0f;
                auto*       prop = tri->GetGeometryRuntimeData().shaderProperty.get();
                if (tri->worldBound.center.GetSquaredDistance(at) <= reach * reach && prop && netimmerse_cast<RE::BSLightingShaderProperty*>(prop)) {
                    shapes.push_back(tri);
                }
                return;
            }
            if (auto* node = obj->AsNode()) {
                if (obj->GetAppCulled()) {
                    return;
                }
                if (auto* sw = netimmerse_cast<RE::NiSwitchNode*>(obj)) {
                    if (sw->index >= 0 && static_cast<std::size_t>(sw->index) < node->children.size()) {
                        self(self, node->children[static_cast<std::uint16_t>(sw->index)].get());
                    }
                    return;
                }
                for (auto& child : node->children) {
                    self(self, child.get());
                }
            }
        };
        collect(collect, root);

        struct Near
        {
            std::uintptr_t key;
            bool           fresh;
            Geom::Vec3     local, up;
            float          scale;
        };
        std::vector<Near> near_;
        float             top = -1e9f;  // the visible surface next to the collision's, along world up
        for (auto* tri : shapes) {
            const auto key = reinterpret_cast<std::uintptr_t>(tri);
            auto       it = patches_.find(key);
            const bool fresh = it == patches_.end();
            if (fresh) {
                Patch p{};
                p.refID = ref->GetFormID();
                p.root.reset(root);
                p.original.reset(tri);
                p.parent.reset(tri->parent);
                if (!CaptureShape(tri, p)) {
                    continue;
                }
                it = patches_.emplace(key, std::move(p)).first;
            }
            const auto&  tf = tri->world;
            const float  scale = std::max(tf.scale, 1e-3f);
            const auto   inv = tf.rotate.Transpose();
            const auto   l = inv * (at - tf.translate) / scale;
            const auto   u = inv * RE::NiPoint3{ 0.0f, 0.0f, 1.0f };
            const Near   n{ key, fresh, { l.x, l.y, l.z }, { u.x, u.y, u.z }, scale };
            float        shift = 0.0f;
            if (Geom::SurfaceAlong(it->second.mesh.submeshes.front(), n.local, n.up, 30.0f / scale, shift)) {
                top = std::max(top, shift * scale);
            }
            near_.push_back(n);
        }
        const bool found = top > -1e8f;
        int        pressed = 0;
        bool       full = false;
        for (const auto& n : near_) {
            Patch& p = patches_.at(n.key);
            bool   keep = !n.fresh;
            if (found && p.dents >= maxPerShape) {
                full = true;
            } else if (found) {
                const auto       dl = p.original->world.rotate.Transpose() * RE::NiPoint3{ dirWorld.x, dirWorld.y, dirWorld.z };
                const float      r = radius / n.scale;
                const Geom::Vec3 lean = (n.up * 0.85f - Geom::Vec3{ dl.x, dl.y, dl.z } * 0.15f).Normalized(n.up);
                const Geom::Vec3 center = n.local + n.up * (top / n.scale) + lean * (r * 0.5f);
                Geom::RawMesh    backup = p.mesh;
                const auto       tris = p.mesh.TotalTriangles();
                const auto       res = Geom::CarveSphere(p.mesh, center, r, 0.3f, 10, std::min<std::size_t>(65000, tris + 20000), 0.75f, &n.up);
                if (res.movedVertices > 0 && Rebuild(p)) {
                    ++p.dents;
                    ++pressed;
                    keep = true;
                } else {
                    p.mesh = std::move(backup);
                }
            }
            if (!keep) {
                patches_.erase(n.key);
            }
        }
        if (pressed > 0) {
            lastDent_ = now;
        }
        static int s_logged = 0;
        if (s_logged++ < 300) {
            spdlog::info("GroundDents: paving ref=0x{:08X} at ({:.0f},{:.0f},{:.0f}) r={:.0f}: {} of {} shapes pressed in{}{}.", ref->GetFormID(), worldPos.x,
                         worldPos.y, worldPos.z, radius, pressed, near_.size(), found ? "" : ", no surface at the hit point",
                         full ? ", limit iGroundDentMax reached" : "");
        }
        return pressed > 0;
    }

    bool GroundDents::Rebuild(Patch& p)
    {
        auto* device = reinterpret_cast<ID3D11Device*>(RE::BSGraphics::Renderer::GetDevice());
        const auto& sm = p.mesh.submeshes.front();
        if (!device || sm.vertices.size() > 65535 || sm.indices.size() / 3 > 65535) {
            return false;
        }
        RE::BSGraphics::VertexDesc vd{};
        std::memcpy(&vd, &p.desc, sizeof(p.desc));
        const std::vector<std::uint8_t> blob = p.refID ? Geom::EncodeShape(sm, p.shapeLayout) : Geom::EncodeLand(sm, p.sourceBlob, p.layout);
        if (blob.empty()) {
            return false;
        }
        std::vector<std::uint16_t> idx(sm.indices.begin(), sm.indices.end());

        D3D11_BUFFER_DESC vbDesc{};
        vbDesc.Usage = D3D11_USAGE_IMMUTABLE;
        vbDesc.ByteWidth = static_cast<UINT>(blob.size());
        vbDesc.BindFlags = D3D11_BIND_VERTEX_BUFFER;
        D3D11_SUBRESOURCE_DATA vbInit{ blob.data(), 0, 0 };
        Microsoft::WRL::ComPtr<ID3D11Buffer> vb, ib;
        if (FAILED(device->CreateBuffer(&vbDesc, &vbInit, &vb)) || !vb) {
            return false;
        }
        D3D11_BUFFER_DESC ibDesc{};
        ibDesc.Usage = D3D11_USAGE_IMMUTABLE;
        ibDesc.ByteWidth = static_cast<UINT>(idx.size() * sizeof(std::uint16_t));
        ibDesc.BindFlags = D3D11_BIND_INDEX_BUFFER;
        D3D11_SUBRESOURCE_DATA ibInit{ idx.data(), 0, 0 };
        if (FAILED(device->CreateBuffer(&ibDesc, &ibInit, &ib)) || !ib) {
            return false;
        }

        RE::BSTriShape* shape = CreateBSTriShape();
        if (!shape) {
            return false;
        }
        auto* tri = new RE::BSGraphics::TriShape{};
        std::memset(tri, 0, sizeof(RE::BSGraphics::TriShape));
        tri->vertexBuffer = reinterpret_cast<RE::ID3D11Buffer*>(vb.Get());
        tri->indexBuffer = reinterpret_cast<RE::ID3D11Buffer*>(ib.Get());
        tri->vertexDesc = vd;
        tri->refCount = 1;
        AttachCpuData(tri, blob.data(), blob.size(), idx.data(), idx.size());
        auto& td = shape->GetTrishapeRuntimeData();
        td.vertexCount = static_cast<std::uint16_t>(sm.vertices.size());
        td.triangleCount = static_cast<std::uint16_t>(idx.size() / 3);
        auto& gd = shape->GetGeometryRuntimeData();
        gd.vertexDesc = vd;
        gd.rendererData = tri;
        shape->GetModelData().modelBound = p.original->GetModelData().modelBound;
        shape->local = p.original->local;
        shape->name = p.original->name;
        gd.alphaProperty = p.original->GetGeometryRuntimeData().alphaProperty;

        // Same landscape material: a clone of the quadrant's own shader property
        auto* srcProp = p.original->GetGeometryRuntimeData().shaderProperty.get();
        RE::BSShaderProperty* prop = nullptr;
        if (srcProp) {
            if (auto* cl = srcProp->Clone()) {
                prop = netimmerse_cast<RE::BSShaderProperty*>(cl);
            }
        }
        if (!prop) {
            gd.rendererData = nullptr;
            FreeOwnedTriShape(tri);
            RE::NiPointer<RE::BSTriShape> drop(shape);  // never attached: released here
            return false;
        }
        ShareMaterial(*srcProp, *prop);
        gd.shaderProperty.reset(prop);
        shape->SetAppCulled(false);
        p.parent->AttachChild(shape, true);
        prop->DoClearRenderPasses();
        prop->SetupGeometry(shape);
        prop->FinishSetupGeometry(shape);
        RE::NiUpdateData ud{};
        shape->Update(ud);

        // Swap: hide the original quadrant, retire the previous copy
        if (p.replacement) {
            Retired r{};
            p.parent->DetachChild2(p.replacement.get());
            r.shape = std::move(p.replacement);
            r.rendererData = p.rendererData;
            r.vb = std::move(p.vb);
            r.ib = std::move(p.ib);
            retired_.push_back(std::move(r));
        }
        p.replacement.reset(shape);
        p.rendererData = tri;
        p.vb = std::move(vb);
        p.ib = std::move(ib);
        p.original->SetAppCulled(true);
        return true;
    }

    void GroundDents::Retire(Patch& p, bool restoreOriginal)
    {
        if (restoreOriginal && p.original) {
            p.original->SetAppCulled(false);
        }
        if (p.replacement) {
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

    bool GroundDents::AddDent(const Geom::Vec3& worldPos, const Geom::Vec3& dirWorld, float radius, int maxPerQuad)
    {
        const auto now = std::chrono::steady_clock::now();
        if (now - lastDent_ < std::chrono::milliseconds(120)) {
            return false;  // one blow = one crater
        }
        if (!LandDecals::Installed()) {
            return false;  // said in the log at start
        }
        auto* tes = RE::TES::GetSingleton();
        auto* cell = tes ? tes->GetCell(RE::NiPoint3{ worldPos.x, worldPos.y, worldPos.z }) : nullptr;
        auto* land = cell ? cell->GetRuntimeData().cellLand : nullptr;
        auto* ld = land ? land->loadedData : nullptr;
        if (!ld) {
            spdlog::info("GroundDents: no loaded land at ({:.0f},{:.0f}) cell={}.", worldPos.x, worldPos.y, cell ? "yes" : "no");
            return false;
        }
        // The four quadrants' nodes can all stand in the middle of the cell, so ask their vertices what they cover
        RE::BSTriShape* geom = nullptr;
        std::string     seen;
        for (int q = 0; q < 4 && !geom; ++q) {
            auto* g = ld->geom[q].get();
            auto* r = g ? static_cast<RE::BSGraphics::TriShape*>(g->GetGeometryRuntimeData().rendererData) : nullptr;
            if (!g || !g->parent || !r || !r->rawVertexData || g->GetTrishapeRuntimeData().vertexCount != Geom::kLandVerts) {
                const auto* node = ld->mesh[q];
                seen += !g          ? std::format(" [{}: no shape, node {}]", q, node ? "yes" : "no")
                        : !g->parent ? std::format(" [{}: not in the scene]", q)
                        : !r         ? std::format(" [{}: no renderer data]", q)
                        : !r->rawVertexData
                            ? std::format(" [{}: no vertices in memory, {} verts]", q, g->GetTrishapeRuntimeData().vertexCount)
                            : std::format(" [{}: {} verts, {} tris '{}']", q, g->GetTrishapeRuntimeData().vertexCount, g->GetTrishapeRuntimeData().triangleCount,
                                          g->name.c_str() ? g->name.c_str() : "");
                continue;
            }
            std::uint64_t bits = 0;
            std::memcpy(&bits, &r->vertexDesc, sizeof(bits));
            const auto& at = g->world.translate;
            if (Geom::LandCovers(r->rawVertexData, static_cast<std::uint32_t>(bits & 15) * 4, worldPos.x - at.x, worldPos.y - at.y)) {
                geom = g;
            } else {
                seen += std::format(" [{}: at {:.0f},{:.0f}]", q, at.x, at.y);
            }
        }
        if (!geom) {
            // Often only spares hang on the landscape record; the shapes that are drawn are in the scene below its nodes
            for (auto* node : ld->mesh) {
                EachShape(node, [&](RE::BSTriShape* g) {
                    if (!geom && QuadCovers(g, worldPos)) {
                        geom = g;
                    }
                });
            }
        }
        if (!geom) {
            spdlog::info("GroundDents: no land quadrant contains ({:.0f},{:.0f}):{}", worldPos.x, worldPos.y, seen);
            return false;
        }
        const auto key = reinterpret_cast<std::uintptr_t>(geom);
        auto it = patches_.find(key);
        if (it == patches_.end()) {
            Patch p{};
            p.original.reset(geom);
            p.parent.reset(geom->parent);
            if (!Capture(geom, p)) {
                spdlog::info("GroundDents: land quadrant format not supported, no craters here.");
                return false;
            }
            it = patches_.emplace(key, std::move(p)).first;
        }
        Patch& p = it->second;
        if (p.dents >= maxPerQuad) {
            if (!p.fullLogged) {
                p.fullLogged = true;
                spdlog::info("GroundDents: this land quadrant already has {} craters (iGroundDentMax).", p.dents);
            }
            return false;
        }
        const auto&      t = geom->world.translate;
        const Geom::Vec3 local{ worldPos.x - t.x, worldPos.y - t.y, worldPos.z - t.z };
        // Sphere a little above the hit point, tilted against the blow: a shallow bowl in the ground
        const Geom::Vec3 d = dirWorld.Normalized({ 0.0f, 0.0f, -1.0f });
        const Geom::Vec3 up = (Geom::Vec3{ 0.0f, 0.0f, 1.0f } * 0.75f - d * 0.25f).Normalized({ 0.0f, 0.0f, 1.0f });
        const Geom::Vec3 center = local + up * (radius * 0.5f);
        Geom::RawMesh backup = p.mesh;
        const auto res = Geom::CarveSphere(p.mesh, center, radius, 0.3f, 6, 30000, 0.72f);
        if (res.movedVertices == 0) {
            spdlog::info("GroundDents: crater moved no vertices (local {:.0f},{:.0f},{:.0f}).", local.x, local.y, local.z);
            p.mesh = std::move(backup);
            return false;
        }
        if (!Rebuild(p)) {
            spdlog::info("GroundDents: rebuilding the land quadrant failed.");
            p.mesh = std::move(backup);
            return false;
        }
        ++p.dents;
        lastDent_ = now;
        spdlog::info("GroundDents: crater at ({:.0f},{:.0f},{:.0f}) r={:.0f}, quadrant now {} verts / {} tris ({} craters).",
                     worldPos.x, worldPos.y, worldPos.z, radius, p.mesh.TotalVertices(), p.mesh.TotalTriangles(), p.dents);
        return true;
    }

    void GroundDents::Tick()
    {
        for (auto it = patches_.begin(); it != patches_.end();) {
            auto& p = it->second;
            // The land unloaded or rebuilt its quadrant (or the street its 3D): our copy goes with it
            const auto* ref = p.refID ? RE::TESForm::LookupByID<RE::TESObjectREFR>(p.refID) : nullptr;
            const bool  gone = (p.refID && (!ref || ref->Get3D() != p.root.get())) || !p.original || !p.original->parent || p.original->parent != p.parent.get() ||
                              p.original->GetRefCount() <= 1;
            if (gone) {
                Retire(p, false);
                it = patches_.erase(it);
                continue;
            }
            ++it;
        }
        for (auto it = retired_.begin(); it != retired_.end();) {
            // Free only when nothing but us holds the shape (a light list may keep it a while); never force it
            if (++it->frames < 120 || (it->shape && it->shape->GetRefCount() > 1)) {
                if (it->frames == 2000) {
                    spdlog::warn("GroundDents: an old crater mesh is still referenced after 2000 frames; keeping it.");
                }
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

    void GroundDents::Forget()
    {
        // Save load: hand everything to the retire list (freed once no one references it) instead of
        // deleting GPU data a frame may still be drawing.
        for (auto& [k, p] : patches_) {
            if (p.original) {
                p.original->SetAppCulled(false);  // loading in the same place keeps the 3D: it must not stay hidden
            }
            if (p.replacement) {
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
            p.original.reset();
            p.parent.reset();
        }
        patches_.clear();
    }
}
