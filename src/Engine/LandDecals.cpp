#include "Engine/LandDecals.h"

#include "Engine/LandDecalCode.h"

#include <cstring>

namespace Fluggegecheimen::Engine::LandDecals
{
    namespace
    {
        bool s_installed = false;
    }

    bool Installed() noexcept { return s_installed; }

    bool Install()
    {
        // The only caller of the function that returns the shared list, both in 1.5.97 and in 1.6.1170
        const REL::Relocation<std::uintptr_t> function{ RELOCATION_ID(29259, 30114) };
        const bool                            ae = REL::Module::IsAE();
        const std::uintptr_t                  site = function.address() + (ae ? 0x131 : 0x120);
        // call; mov r15|r12, rax; jmp; mov r15|r12, [r12|r13 + 8]
        constexpr std::uint8_t kAE[]{ 0x4C, 0x8B, 0xF8, 0xEB, 0x05, 0x4D, 0x8B, 0x7C, 0x24, 0x08 };
        constexpr std::uint8_t kSE[]{ 0x4C, 0x8B, 0xE0, 0xEB, 0x04, 0x4D, 0x8B, 0x65, 0x08 };
        const auto*            code = reinterpret_cast<const std::uint8_t*>(site);
        const bool             known = code[0] == 0xE8 && (ae ? std::memcmp(code + 5, kAE, sizeof(kAE)) : std::memcmp(code + 5, kSE, sizeof(kSE))) == 0;
        if (REL::Module::IsVR() || !known) {
            spdlog::error("LandDecals: the game's code at 0x{:X} is not as expected; no craters in the landscape.", site);
            return false;
        }
        std::int32_t offset = 0;
        std::memcpy(&offset, code + 1, sizeof(offset));
        const auto stub = OwnIndicesFirst(!ae, site + 5 + offset);
        auto&      trampoline = SKSE::GetTrampoline();
        auto*      memory = trampoline.allocate(stub.size());
        std::memcpy(memory, stub.data(), stub.size());
        trampoline.write_call<5>(site, reinterpret_cast<std::uintptr_t>(memory));
        s_installed = true;
        spdlog::info("LandDecals: hooked at 0x{:X}.", site);
        return true;
    }
}
