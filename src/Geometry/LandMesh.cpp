#include "Geometry/LandMesh.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstring>

namespace Fluggegecheimen::Geom
{
    namespace
    {
        float HalfToFloat(std::uint16_t h)
        {
            const float         sign = (h & 0x8000u) ? -1.0f : 1.0f;
            const std::uint32_t exp = (h >> 10) & 0x1F, man = h & 0x3FF;
            if (exp == 0) {
                return sign * std::ldexp(static_cast<float>(man), -24);
            }
            if (exp == 31) {
                return sign * 65504.0f;
            }
            return sign * std::ldexp(static_cast<float>(man | 0x400), static_cast<int>(exp) - 25);
        }

        std::uint16_t FloatToHalf(float value)
        {
            // From SkyBuild TerrainBuffers.h (GPL-3.0)
            const auto bits = std::bit_cast<std::uint32_t>(value);
            const auto sign = (bits >> 16) & 0x8000;
            const int  exponent = int((bits >> 23) & 255) - 112;
            if (exponent <= 0) {
                return static_cast<std::uint16_t>(sign);
            }
            if (exponent >= 31) {
                return static_cast<std::uint16_t>(sign | 0x7BFF);
            }
            return static_cast<std::uint16_t>(sign | (std::uint32_t(exponent) << 10) | ((bits >> 13) & 1023));
        }

        std::uint8_t PackN(float v) { return static_cast<std::uint8_t>(std::clamp(std::lround((v + 1.0f) * 127.5f), 0L, 255L)); }
        float        UnpackN(std::uint8_t b) { return static_cast<float>(b) / 127.5f - 1.0f; }

        Vec3 PosAt(const std::uint8_t* v)
        {
            float p[3];
            std::memcpy(p, v, sizeof(p));
            return { p[0], p[1], p[2] };
        }
    }

    bool ParseLandLayout(std::uint64_t desc, LandLayout& out)
    {
        // Offsets: 4 bits each (in 4-byte steps) from bit 4 up: position, UV, UV2, normal, tangent, colour, skin, weights
        const auto offset = [&](int attribute) { return static_cast<std::uint32_t>((desc >> (4 * attribute + 2)) & 0x3C); };
        const auto flags = static_cast<std::uint32_t>(desc >> 44);
        out = {};
        out.stride = static_cast<std::uint32_t>(desc & 0xF) * 4;
        out.hasUV = (flags & 0x02) != 0;
        out.hasNormal = (flags & 0x08) != 0;
        out.hasColor = (flags & 0x20) != 0;
        out.offUV = out.hasUV ? offset(1) : 0;
        out.offNormal = out.hasNormal ? offset(3) : 0;
        out.offColor = out.hasColor ? offset(5) : 0;
        if ((flags & 0x01) == 0 || offset(0) != 0) {
            return false;
        }
        std::uint32_t next = out.stride;  // where the position's room ends
        for (int attribute : { 1, 3, 4, 5, 6, 7, 8 }) {
            const bool present = (flags & (1u << attribute)) != 0;
            if (present && offset(attribute) != 0) {
                next = std::min(next, offset(attribute));
            }
        }
        if (next < 12 || out.stride < 16) {
            return false;
        }
        out.tail = out.hasUV ? out.offUV + 4 : next;
        const auto fits = [&](bool has, std::uint32_t off) { return !has || (off >= next && off + 4 <= out.stride); };
        return fits(out.hasUV, out.offUV) && fits(out.hasNormal, out.offNormal) && fits(out.hasColor, out.offColor) && out.tail <= out.stride;
    }

    bool LandCovers(const std::uint8_t* blob, std::uint32_t stride, float localX, float localY)
    {
        if (!blob || stride < 12) {
            return false;
        }
        float loX = 1e30f, loY = 1e30f, hiX = -1e30f, hiY = -1e30f;
        for (std::size_t i = 0; i < kLandVerts; ++i) {
            const Vec3 p = PosAt(blob + i * stride);
            loX = std::min(loX, p.x);
            loY = std::min(loY, p.y);
            hiX = std::max(hiX, p.x);
            hiY = std::max(hiY, p.y);
        }
        return localX >= loX - 1.0f && localX <= hiX + 1.0f && localY >= loY - 1.0f && localY <= hiY + 1.0f;
    }

    bool DecodeLand(const std::vector<std::uint8_t>& blob, const LandLayout& l, const std::uint16_t* indices, std::size_t indexCount, SubMesh& out)
    {
        if (l.stride < 16 || blob.size() < kLandVerts * l.stride || !indices || indexCount < 3) {
            return false;
        }
        out.vertices.assign(kLandVerts, {});
        out.hasUVs = l.hasUV;
        out.hasNormals = l.hasNormal;
        for (std::size_t i = 0; i < kLandVerts; ++i) {
            const std::uint8_t* v = blob.data() + i * l.stride;
            auto&               rv = out.vertices[i];
            rv.pos = PosAt(v);
            if (!rv.pos.IsFinite() || std::fabs(rv.pos.x) > 10000.0f || std::fabs(rv.pos.y) > 10000.0f) {
                return false;  // not stored the way we read it
            }
            if (l.hasUV) {
                std::uint16_t uv[2];
                std::memcpy(uv, v + l.offUV, sizeof(uv));
                rv.uv = { HalfToFloat(uv[0]), HalfToFloat(uv[1]) };
            }
            if (l.hasNormal) {
                const auto* n = v + l.offNormal;
                rv.normal = Vec3{ UnpackN(n[0]), UnpackN(n[1]), UnpackN(n[2]) }.Normalized({ 0.0f, 0.0f, 1.0f });
            }
            if (l.hasColor) {
                std::copy_n(v + l.offColor, 4, rv.color.begin());
            }
        }
        for (std::size_t i = 0; i < indexCount; ++i) {
            if (indices[i] >= kLandVerts) {
                return false;
            }
        }
        out.indices.assign(indices, indices + indexCount);
        return true;
    }

    std::vector<std::uint8_t> EncodeLand(const SubMesh& mesh, const std::vector<std::uint8_t>& source, const LandLayout& l)
    {
        if (l.stride < 16 || source.size() < kLandVerts * l.stride || mesh.vertices.size() < kLandVerts) {
            return {};
        }
        // Which original vertex stands at each point of the grid (whatever order and origin the quadrant uses)
        float loX = 1e30f, loY = 1e30f;
        for (std::size_t i = 0; i < kLandVerts; ++i) {
            const Vec3 p = PosAt(source.data() + i * l.stride);
            loX = std::min(loX, p.x);
            loY = std::min(loY, p.y);
        }
        std::array<std::uint16_t, kLandVerts> grid{};
        const auto cell = [](float v) { return std::clamp(static_cast<int>(std::lround(v / kLandSpacing)), 0, kLandGrid - 1); };
        for (std::size_t i = 0; i < kLandVerts; ++i) {
            const Vec3 p = PosAt(source.data() + i * l.stride);
            grid[static_cast<std::size_t>(cell(p.y - loY) * kLandGrid + cell(p.x - loX))] = static_cast<std::uint16_t>(i);
        }

        std::vector<std::uint8_t> blob(mesh.vertices.size() * l.stride);
        for (std::size_t i = 0; i < mesh.vertices.size(); ++i) {
            const auto&   rv = mesh.vertices[i];
            std::uint8_t* v = blob.data() + i * l.stride;
            if (i < kLandVerts) {
                std::memcpy(v, source.data() + i * l.stride, l.stride);
            } else {
                const float gx = std::clamp((rv.pos.x - loX) / kLandSpacing, 0.0f, static_cast<float>(kLandGrid - 1));
                const float gy = std::clamp((rv.pos.y - loY) / kLandSpacing, 0.0f, static_cast<float>(kLandGrid - 1));
                const int   x0 = std::min(static_cast<int>(gx), kLandGrid - 2), y0 = std::min(static_cast<int>(gy), kLandGrid - 2);
                const float fx = gx - static_cast<float>(x0), fy = gy - static_cast<float>(y0);
                const auto  at = [&](int x, int y) { return source.data() + static_cast<std::size_t>(grid[static_cast<std::size_t>(y * kLandGrid + x)]) * l.stride; };
                const std::uint8_t* c[4]{ at(x0, y0), at(x0 + 1, y0), at(x0, y0 + 1), at(x0 + 1, y0 + 1) };
                const float         w[4]{ (1 - fx) * (1 - fy), fx * (1 - fy), (1 - fx) * fy, fx * fy };
                std::memcpy(v, c[(fy > 0.5f ? 2 : 0) + (fx > 0.5f ? 1 : 0)], l.stride);
                for (std::uint32_t b = l.tail; b < l.stride; ++b) {
                    float sum = 0.0f;
                    for (int k = 0; k < 4; ++k) {
                        sum += static_cast<float>(c[k][b]) * w[k];
                    }
                    v[b] = static_cast<std::uint8_t>(std::clamp(std::lround(sum), 0L, 255L));
                }
            }
            const float pos[3]{ rv.pos.x, rv.pos.y, rv.pos.z };
            std::memcpy(v, pos, sizeof(pos));
            if (l.hasUV) {
                const std::uint16_t uv[2]{ FloatToHalf(rv.uv.x), FloatToHalf(rv.uv.y) };
                std::memcpy(v + l.offUV, uv, sizeof(uv));
            }
            if (l.hasNormal) {
                v[l.offNormal] = PackN(rv.normal.x);
                v[l.offNormal + 1] = PackN(rv.normal.y);
                v[l.offNormal + 2] = PackN(rv.normal.z);
            }
            if (l.hasColor) {
                std::copy_n(rv.color.begin(), 3, v + l.offColor);
            }
        }
        return blob;
    }

    bool ParseShapeLayout(std::uint64_t desc, ShapeLayout& out)
    {
        const auto offset = [&](int attribute) { return static_cast<std::uint32_t>((desc >> (4 * attribute + 2)) & 0x3C); };
        const auto flags = static_cast<std::uint32_t>(desc >> 44);
        out = {};
        out.stride = static_cast<std::uint32_t>(desc & 0xF) * 4;
        // vertex; no second UV, skin, landscape or eye data
        if ((flags & 0x01) == 0 || (flags & (0x04 | 0x40 | 0x80 | 0x100)) != 0 || offset(0) != 0) {
            return false;
        }
        out.hasUV = (flags & 0x02) != 0;
        out.hasNormal = (flags & 0x08) != 0;
        out.hasTangent = out.hasNormal && (flags & 0x10) != 0;
        out.hasColor = (flags & 0x20) != 0;
        std::uint32_t room = out.stride;
        const auto    take = [&](bool has, int attribute) {
            const auto off = has ? offset(attribute) : 0u;
            if (has) {
                room = std::min(room, off);
            }
            return off;
        };
        out.offUV = take(out.hasUV, 1);
        out.offNormal = take(out.hasNormal, 3);
        out.offTangent = take(out.hasTangent, 4);
        out.offColor = take(out.hasColor, 5);
        out.fullPos = room >= 16;
        const auto fits = [&](bool has, std::uint32_t off) { return !has || off + 4 <= out.stride; };
        return (room == 8 || room == 16) && fits(out.hasUV, out.offUV) && fits(out.hasNormal, out.offNormal) &&
               fits(out.hasTangent, out.offTangent) && fits(out.hasColor, out.offColor);
    }

    bool DecodeShape(const std::uint8_t* verts, std::size_t vertexCount, const ShapeLayout& l, const std::uint16_t* indices,
                     std::size_t indexCount, SubMesh& out)
    {
        if (!verts || !indices || vertexCount < 3 || indexCount < 3 || l.stride < 8) {
            return false;
        }
        out.vertices.assign(vertexCount, {});
        out.hasUVs = l.hasUV;
        out.hasNormals = l.hasNormal;
        out.hasTangents = l.hasTangent;
        for (std::size_t i = 0; i < vertexCount; ++i) {
            const std::uint8_t* v = verts + i * l.stride;
            auto&               rv = out.vertices[i];
            float               w = 0.0f;
            if (l.fullPos) {
                rv.pos = PosAt(v);
                std::memcpy(&w, v + 12, sizeof(w));
            } else {
                std::uint16_t hp[4];
                std::memcpy(hp, v, sizeof(hp));
                rv.pos = { HalfToFloat(hp[0]), HalfToFloat(hp[1]), HalfToFloat(hp[2]) };
                w = HalfToFloat(hp[3]);
            }
            if (!rv.pos.IsFinite()) {
                return false;
            }
            if (l.hasUV) {
                std::uint16_t uv[2];
                std::memcpy(uv, v + l.offUV, sizeof(uv));
                rv.uv = { HalfToFloat(uv[0]), HalfToFloat(uv[1]) };
            }
            if (l.hasNormal) {
                const auto* n = v + l.offNormal;
                rv.normal = Vec3{ UnpackN(n[0]), UnpackN(n[1]), UnpackN(n[2]) }.Normalized({ 0.0f, 0.0f, 1.0f });
                if (l.hasTangent) {
                    const auto* t = v + l.offTangent;
                    rv.tangent = Vec3{ UnpackN(t[0]), UnpackN(t[1]), UnpackN(t[2]) }.Normalized({ 1.0f, 0.0f, 0.0f });
                    rv.bitangent = Vec3{ w, UnpackN(n[3]), UnpackN(t[3]) }.Normalized({ 0.0f, 1.0f, 0.0f });
                }
            }
            if (l.hasColor) {
                std::copy_n(v + l.offColor, 4, rv.color.begin());
            }
        }
        for (std::size_t i = 0; i < indexCount; ++i) {
            if (indices[i] >= vertexCount) {
                return false;
            }
        }
        out.indices.assign(indices, indices + indexCount / 3 * 3);
        return true;
    }

    std::vector<std::uint8_t> EncodeShape(const SubMesh& mesh, const ShapeLayout& l)
    {
        std::vector<std::uint8_t> blob(mesh.vertices.size() * l.stride);
        for (std::size_t i = 0; i < mesh.vertices.size(); ++i) {
            const auto&   rv = mesh.vertices[i];
            std::uint8_t* v = blob.data() + i * l.stride;
            if (l.fullPos) {
                const float p[4]{ rv.pos.x, rv.pos.y, rv.pos.z, l.hasTangent ? rv.bitangent.x : 0.0f };
                std::memcpy(v, p, sizeof(p));
            } else {
                const std::uint16_t p[4]{ FloatToHalf(rv.pos.x), FloatToHalf(rv.pos.y), FloatToHalf(rv.pos.z),
                                          FloatToHalf(l.hasTangent ? rv.bitangent.x : 0.0f) };
                std::memcpy(v, p, sizeof(p));
            }
            if (l.hasUV) {
                const std::uint16_t uv[2]{ FloatToHalf(rv.uv.x), FloatToHalf(rv.uv.y) };
                std::memcpy(v + l.offUV, uv, sizeof(uv));
            }
            if (l.hasNormal) {
                const std::uint8_t n[4]{ PackN(rv.normal.x), PackN(rv.normal.y), PackN(rv.normal.z), PackN(rv.bitangent.y) };
                std::memcpy(v + l.offNormal, n, sizeof(n));
            }
            if (l.hasTangent) {
                const std::uint8_t t[4]{ PackN(rv.tangent.x), PackN(rv.tangent.y), PackN(rv.tangent.z), PackN(rv.bitangent.z) };
                std::memcpy(v + l.offTangent, t, sizeof(t));
            }
            if (l.hasColor) {
                std::copy_n(rv.color.begin(), 4, v + l.offColor);
            }
        }
        return blob;
    }

    bool SurfaceAlong(const SubMesh& mesh, const Vec3& p, const Vec3& up, float range, float& outShift)
    {
        bool found = false;
        for (std::size_t t = 0; t + 2 < mesh.indices.size(); t += 3) {
            const Vec3& a = mesh.vertices[mesh.indices[t]].pos;
            const Vec3  e1 = mesh.vertices[mesh.indices[t + 1]].pos - a, e2 = mesh.vertices[mesh.indices[t + 2]].pos - a;
            const Vec3  q = up.Cross(e2);
            const float det = e1.Dot(q);
            // Steeper than about 60 degrees is a wall. (Either winding: the vertex normal decides below.)
            if (std::fabs(det) < 0.5f * e1.Cross(e2).Length() || std::fabs(det) < 1e-6f) {
                continue;
            }
            const Vec3  s = p - a;
            const float u = s.Dot(q) / det;
            const Vec3  r = s.Cross(e1);
            const float v = up.Dot(r) / det;
            const float along = e2.Dot(r) / det;
            if (u < -0.001f || v < -0.001f || u + v > 1.002f || std::fabs(along) > range ||
                mesh.vertices[mesh.indices[t]].normal.Dot(up) < 0.1f) {
                continue;
            }
            if (!found || along > outShift) {
                outShift = along;
                found = true;
            }
        }
        return found;
    }
}
