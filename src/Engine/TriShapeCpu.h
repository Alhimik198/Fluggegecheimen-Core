// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// Our runtime shapes carry a CPU copy of their vertices and indices like the game's own: effects such as
// impact decals (BSTempEffectSimpleDecal) read rawVertexData/rawIndexData and crash on null.

#include <cstdint>
#include <cstring>

namespace Fluggegecheimen::Engine
{
    inline void AttachCpuData(RE::BSGraphics::TriShape* t, const void* verts, std::size_t vertBytes, const std::uint16_t* idx,
                              std::size_t indexCount)
    {
        if (!t) {
            return;
        }
        if (verts && vertBytes) {
            t->rawVertexData = new std::uint8_t[vertBytes];
            std::memcpy(t->rawVertexData, verts, vertBytes);
        }
        if (idx && indexCount) {
            t->rawIndexData = new std::uint16_t[indexCount];
            std::memcpy(t->rawIndexData, idx, indexCount * sizeof(std::uint16_t));
        }
    }

    // Frees a TriShape we allocated (with new) together with its CPU copies
    inline void FreeOwnedTriShape(RE::BSGraphics::TriShape* t)
    {
        if (!t) {
            return;
        }
        delete[] t->rawVertexData;
        delete[] t->rawIndexData;
        t->rawVertexData = nullptr;
        t->rawIndexData = nullptr;
        delete t;
    }
}
