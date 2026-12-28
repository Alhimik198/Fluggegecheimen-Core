#include "Engine/RenderHook.h"

#include "Engine/MeshExtractor.h"
#include "Physics/ShardManager.h"
#include "Plugin.h"

#include <d3d11.h>

namespace Fluggegecheimen::Engine
{
    namespace
    {
        RenderHook::FrameCallback g_onFrame = nullptr;

        struct EndFrameHook
        {
            static void thunk(std::uint32_t windowID)
            {
                if (!IsPluginInactive()) {
                    if (auto* renderer = RE::BSGraphics::Renderer::GetSingleton()) {
                        auto& rd = renderer->GetRuntimeData();
                        auto* dev = reinterpret_cast<ID3D11Device*>(rd.forwarder);
                        auto* ctx = reinterpret_cast<ID3D11DeviceContext*>(rd.context);
                        if (dev && ctx) {
                            MeshExtractor::GetSingleton().PumpGpuReadbacks(dev, ctx);
                        }
                    }
                    Physics::ShardManager::GetSingleton().TickRenderThreadRetire();
                    if (g_onFrame) {
                        g_onFrame();
                    }
                }
                orig(windowID);
            }
            static inline REL::Relocation<decltype(thunk)> orig;
        };
    }

    bool RenderHook::Install(FrameCallback onFrame)
    {
        g_onFrame = onFrame;
        REL::Relocation<std::uintptr_t> target{ RELOCATION_ID(75461, 77246), 0x9 };
        const auto opcode = *reinterpret_cast<const std::uint8_t*>(target.address());
        if (opcode != 0xE8) {
            spdlog::error("RenderHook: unexpected opcode 0x{:02X} at Renderer::End+0x9; some objects will not break.", opcode);
            return false;
        }
        EndFrameHook::orig = SKSE::GetTrampoline().write_call<5>(target.address(), EndFrameHook::thunk);
        spdlog::info("RenderHook: hooked BSGraphics::Renderer::End+0x9 (0x{:X}).", target.address());
        return true;
    }
}
