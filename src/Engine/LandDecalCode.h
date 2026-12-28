#pragma once

// Machine code for LandDecals.cpp, apart from it so that the tests can run it.

#include <array>
#include <cstdint>
#include <cstring>

namespace Fluggegecheimen::Engine
{
    // At the call the game holds { vertices, indices } of the shape in r12 (1.6) or r13 (1.5.97).
    // Returns the shape's own indices, if it has any; otherwise goes on to the game's function (the shared list).
    // Only rax is changed, as by the function it stands for.
    inline std::array<std::uint8_t, 25> OwnIndicesFirst(bool r13, std::uintptr_t gameFunction)
    {
        std::array<std::uint8_t, 25> code{ 0x90, 0x90, 0x90, 0x90, 0x90 };
        std::size_t                  at = 0;
        const auto                   put = [&](std::initializer_list<std::uint8_t> bytes) {
            for (const auto b : bytes) {
                code[at++] = b;
            }
        };
        if (r13) {
            put({ 0x49, 0x8B, 0x45, 0x08, 0x90 });  // mov rax, [r13+8]; nop
        } else {
            put({ 0x49, 0x8B, 0x44, 0x24, 0x08 });  // mov rax, [r12+8]
        }
        put({ 0x48, 0x85, 0xC0, 0x74, 0x01, 0xC3 });  // test rax, rax; jz +1; ret
        put({ 0xFF, 0x25, 0x00, 0x00, 0x00, 0x00 });  // jmp [rip]
        const std::uint64_t target = gameFunction;
        std::memcpy(code.data() + at, &target, sizeof(target));
        return code;
    }
}
