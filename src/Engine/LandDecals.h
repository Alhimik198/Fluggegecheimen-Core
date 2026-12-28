#pragma once

// Marks of fire, blood and blows on the ground (BSTempEffectSimpleDecal). For a shape with the landscape's
// material the game takes the number of triangles from the shape, but the indices always from one list shared by the whole
// landscape: 512 triangles. A quadrant with a crater has more, so the game read past the end of the list and crashed.

namespace Fluggegecheimen::Engine::LandDecals
{
    // At start. false: the game's code is not as expected; then no crater may be made in such shapes.
    bool Install();
    [[nodiscard]] bool Installed() noexcept;
}
