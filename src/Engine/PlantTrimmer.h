// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// Boughs knocked off a tree/bush are taken out of the plant's own model: each shape that loses triangles is
// swapped for a copy that draws the same vertex buffer with a shorter index list and a clone of the original
// shader (wind, LOD fade and lighting stay as they were). Visual only; the collision stays.

#include "Geometry/RawMesh.h"

#include <cstdint>
#include <unordered_map>
#include <vector>
#include <wrl/client.h>

struct ID3D11Buffer;

namespace Fluggegecheimen::Engine
{
    class PlantTrimmer
    {
    public:
        static PlantTrimmer& GetSingleton();

        // Main thread. mesh: the plant as read by MeshExtractor (submeshes carry sourceIndex/windingFlipped);
        // removed[s]: triangle numbers of submesh s to hide. Replaces any earlier trim of this reference.
        bool Apply(RE::TESObjectREFR* ref, const Geom::RawMesh& mesh, const std::vector<std::vector<std::uint32_t>>& removed);
        // Puts the original shapes back
        void Restore(RE::FormID refId);
        void RestoreAll();
        // Trimmed, and still on the reference's current 3D
        [[nodiscard]] bool IsApplied(RE::FormID refId, RE::NiAVObject* root) const;
        // Main thread, each frame: drop trims whose 3D was unloaded, free old copies
        void Tick();

        // For the mesh reader (main thread)
        static bool IsReplacement(const RE::NiAVObject* obj);
        static bool IsTrimmedOriginal(const RE::NiAVObject* obj);

    private:
        struct Patch
        {
            RE::NiPointer<RE::BSTriShape>        original;
            RE::NiPointer<RE::NiNode>            parent;
            RE::NiPointer<RE::BSTriShape>        replacement;  // null: the whole shape is gone
            RE::BSGraphics::TriShape*            rendererData{ nullptr };
            Microsoft::WRL::ComPtr<ID3D11Buffer> vb, ib;
        };
        struct State
        {
            RE::NiPointer<RE::NiAVObject> root;
            std::vector<Patch>            patches;
        };
        struct Retired
        {
            RE::NiPointer<RE::BSTriShape>        shape;
            RE::BSGraphics::TriShape*            rendererData{ nullptr };
            Microsoft::WRL::ComPtr<ID3D11Buffer> vb, ib;
            int                                  frames{ 0 };
        };

        void RetireState(State& st, bool restoreOriginals);

        std::unordered_map<RE::FormID, State> states_;
        std::vector<Retired>                  retired_;
    };
}
