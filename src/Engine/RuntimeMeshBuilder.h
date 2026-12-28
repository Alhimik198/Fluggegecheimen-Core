#pragma once

#include "Engine/TriShapeCpu.h"
#include "Geometry/RawMesh.h"

#include <d3d11.h>
#include <wrl/client.h>

#include <vector>

namespace Fluggegecheimen::Engine
{
    struct GpuShapeAllocation
    {
        RE::BSGraphics::TriShape*            bsTriShape{ nullptr };
        Microsoft::WRL::ComPtr<ID3D11Buffer> vertexBuffer;
        Microsoft::WRL::ComPtr<ID3D11Buffer> indexBuffer;
    };

    struct BuiltShardVisual
    {
        RE::NiPointer<RE::NiNode>       node;
        std::vector<GpuShapeAllocation> allocations;

        BuiltShardVisual() = default;
        BuiltShardVisual(BuiltShardVisual&&) noexcept = default;
        BuiltShardVisual& operator=(BuiltShardVisual&& other) noexcept
        {
            if (this != &other) {
                Dispose();
                node = std::move(other.node);
                allocations = std::move(other.allocations);
                other.allocations.clear();
            }
            return *this;
        }
        ~BuiltShardVisual() { Dispose(); }

        // A visual that was never handed over: our renderer data must not reach the game's own ~BSTriShape,
        // which would release the buffers a second time and free our memory with its allocator.
        void Dispose() noexcept
        {
            bool shared = node && node->GetRefCount() > 1;
            if (node) {
                for (auto& child : node->children) {
                    shared = shared || (child && child->GetRefCount() > 1);
                }
            }
            if (shared) {  // still drawn somewhere: leaking it is the safe choice
                for (auto& a : allocations) {
                    static_cast<void>(a.vertexBuffer.Detach());
                    static_cast<void>(a.indexBuffer.Detach());
                }
            } else {
                if (node) {
                    for (auto& child : node->children) {
                        if (auto* geom = child ? child->AsGeometry() : nullptr) {
                            geom->GetGeometryRuntimeData().rendererData = nullptr;
                        }
                    }
                }
                for (auto& a : allocations) {
                    FreeOwnedTriShape(a.bsTriShape);
                }
            }
            allocations.clear();
            node.reset();
        }
    };

    class RuntimeMeshBuilder
    {
    public:
        [[nodiscard]] static BuiltShardVisual BuildShardNode(
            ID3D11Device*        device,
            const Geom::RawMesh& rawMesh,
            bool                 stripTreeWindAnim = true,
            int                  maxTriangles = 4000);
    };
}
