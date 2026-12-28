#pragma once

// Reads and writes the vertices of a landscape quadrant (17 x 17 points, 128 units apart), without engine types.

#include "Geometry/RawMesh.h"

#include <algorithm>
#include <cmath>

#include <cstdint>
#include <vector>

namespace Fluggegecheimen::Geom
{
    inline constexpr int         kLandGrid = 17;
    inline constexpr std::size_t kLandVerts = 289;
    inline constexpr float       kLandSpacing = 128.0f;

    struct LandLayout
    {
        std::uint32_t stride{ 0 };
        std::uint32_t offUV{ 0 }, offNormal{ 0 }, offColor{ 0 };
        std::uint32_t tail{ 0 };  // first byte after position and UV: normals, tangents, colours, texture weights (bytes)
        bool          hasUV{ false }, hasNormal{ false }, hasColor{ false };
    };

    // desc: the engine's 64-bit vertex description. The game's landscape keeps full float positions (16 bytes) without
    // setting the "full precision" flag, so the room before the next attribute decides, not the flag.
    [[nodiscard]] bool ParseLandLayout(std::uint64_t desc, LandLayout& out);

    // World box test of a quadrant from its own vertices (where its node stands does not say which part it covers)
    [[nodiscard]] bool LandCovers(const std::uint8_t* blob, std::uint32_t stride, float localX, float localY);

    [[nodiscard]] bool DecodeLand(const std::vector<std::uint8_t>& blob, const LandLayout& l, const std::uint16_t* indices,
                                  std::size_t indexCount, SubMesh& out);

    // Bytes of the refined mesh. Vertices past the first 289 are new: what the mesh does not carry (texture weights,
    // tangents) is blended from the four original points around them.
    [[nodiscard]] std::vector<std::uint8_t> EncodeLand(const SubMesh& mesh, const std::vector<std::uint8_t>& source, const LandLayout& l);

    // Any plain static shape (paving, roads): the same for its own vertex format, full or half float positions.
    struct ShapeLayout
    {
        std::uint32_t stride{ 0 };
        std::uint32_t offUV{ 0 }, offNormal{ 0 }, offTangent{ 0 }, offColor{ 0 };
        bool          fullPos{ false }, hasUV{ false }, hasNormal{ false }, hasTangent{ false }, hasColor{ false };
    };
    // False for what new points could not be made for: skinned, landscape, eye or double-UV vertices
    [[nodiscard]] bool ParseShapeLayout(std::uint64_t desc, ShapeLayout& out);
    [[nodiscard]] bool DecodeShape(const std::uint8_t* verts, std::size_t vertexCount, const ShapeLayout& l, const std::uint16_t* indices,
                                   std::size_t indexCount, SubMesh& out);
    [[nodiscard]] std::vector<std::uint8_t> EncodeShape(const SubMesh& mesh, const ShapeLayout& l);
    // Highest upward facing point of the mesh on the line through p along axis up, at most range from p
    [[nodiscard]] bool SurfaceAlong(const SubMesh& mesh, const Vec3& p, const Vec3& up, float range, float& outShift);

    // Where a blow aimed down meets level ground, from the feet: false when the aim is too level.
    // Not farther away than the weapon reaches.
    [[nodiscard]] inline bool GroundBlowOffset(const Vec3& aim, float eyeHeight, float reach, Vec3& out)
    {
        const float level = std::sqrt(aim.x * aim.x + aim.y * aim.y);
        if (aim.z > -0.4f) {
            return false;
        }
        const float dist = std::clamp(eyeHeight * level / -aim.z, 25.0f, std::max(reach * 0.9f, 25.0f));
        out = level > 1e-3f ? Vec3{ aim.x / level * dist, aim.y / level * dist, 0.0f } : Vec3{};
        return true;
    }
}
