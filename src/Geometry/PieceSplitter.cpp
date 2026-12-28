#include "Geometry/PieceSplitter.h"

#include "Geometry/FlatMap.h"

#include <algorithm>
#include <cmath>
#include <numeric>

namespace Fluggegecheimen::Geom
{
    namespace
    {
        constexpr std::int32_t  kBias = 1 << 20;
        constexpr std::uint32_t kLost = 0xFFFFFFFEu;

        std::uint64_t CellKey(std::int32_t x, std::int32_t y, std::int32_t z) noexcept
        {
            return (static_cast<std::uint64_t>(x + kBias) << 42) | (static_cast<std::uint64_t>(y + kBias) << 21) | static_cast<std::uint64_t>(z + kBias);
        }

        struct Cell
        {
            std::int32_t x, y, z;
        };

        struct Groups
        {
            std::vector<std::uint32_t> parent;

            std::uint32_t Find(std::uint32_t i)
            {
                while (parent[i] != i) {
                    parent[i] = parent[parent[i]];
                    i = parent[i];
                }
                return i;
            }
            void Join(std::uint32_t a, std::uint32_t b) { parent[Find(a)] = Find(b); }
        };

        // Everything of a submesh except its triangles
        SubMesh EmptyLike(const SubMesh& src)
        {
            SubMesh out{};
            out.shaderTag = src.shaderTag;
            out.alphaPropTag = src.alphaPropTag;
            out.hasVertexColors = src.hasVertexColors;
            out.hasNormals = src.hasNormals;
            out.hasTangents = src.hasTangents;
            out.hasUVs = src.hasUVs;
            out.isFoliage = src.isFoliage;
            out.twoSided = src.twoSided;
            out.alphaTest = src.alphaTest;
            out.materialHint = src.materialHint;
            out.name = src.name;
            out.sourceIndex = src.sourceIndex;
            out.windingFlipped = src.windingFlipped;
            return out;
        }
    }

    std::vector<RawMesh> SplitApart(RawMesh piece, float objectSize, int maxParts)
    {
        std::vector<RawMesh> out;
        const auto           asItWas = [&] {
            out.push_back(std::move(piece));
            return std::move(out);
        };
        piece.RecomputeBounds();
        if (maxParts < 2 || !(objectSize > 1.0f) || piece.TotalTriangles() < 8 || piece.bounds.Diagonal() < objectSize * 0.12f) {
            return asItWas();
        }
        // The surface as cells of a grid: parts are together when their cells touch
        const float        size = std::clamp(objectSize * 0.014f, 0.5f, 6.0f);
        std::vector<Cell>  cells;
        Groups             groups;
        FlatMap<std::uint64_t, NumberHash>      at(piece.TotalTriangles() * 2);
        std::vector<std::vector<std::uint32_t>> cellOf(piece.submeshes.size());  // one cell of each triangle
        std::vector<float>                      area;
        const auto CellAt = [&](const Vec3& p) {
            const Cell c{ static_cast<std::int32_t>(std::floor(p.x / size)), static_cast<std::int32_t>(std::floor(p.y / size)),
                          static_cast<std::int32_t>(std::floor(p.z / size)) };
            auto& n = at[CellKey(c.x, c.y, c.z)];
            if (n == decltype(at)::kNone) {
                n = static_cast<std::uint32_t>(cells.size());
                cells.push_back(c);
                groups.parent.push_back(n);
                area.push_back(0.0f);
            }
            return n;
        };
        float total = 0.0f;
        for (std::size_t s = 0; s < piece.submeshes.size(); ++s) {
            const auto& sm = piece.submeshes[s];
            if (sm.isFoliage || sm.alphaTest) {
                continue;
            }
            cellOf[s].reserve(sm.TriangleCount());
            for (std::size_t i = 0; i + 2 < sm.indices.size(); i += 3) {
                const Vec3  a = sm.vertices[sm.indices[i]].pos;
                const Vec3  u = sm.vertices[sm.indices[i + 1]].pos - a, v = sm.vertices[sm.indices[i + 2]].pos - a;
                const float longest = std::sqrt(std::max({ u.LengthSq(), v.LengthSq(), (u - v).LengthSq() }));
                const int   n = std::isfinite(longest) ? std::clamp(static_cast<int>(std::ceil(longest / (size * 0.9f))), 1, 96) : 1;
                const auto  first = CellAt(a);
                const float   t = u.Cross(v).Length() * 0.5f;
                const float   share = t * 2.0f / static_cast<float>((n + 1) * (n + 2));
                for (int j = 0; j <= n; ++j) {
                    for (int k = 0; j + k <= n; ++k) {
                        area[CellAt(a + u * (static_cast<float>(j) / static_cast<float>(n)) + v * (static_cast<float>(k) / static_cast<float>(n)))] += share;
                    }
                }
                total += t;
                cellOf[s].push_back(first);
            }
        }
        std::vector<std::pair<std::uint32_t, std::uint32_t>> links;
        std::vector<std::uint8_t>                            around(cells.size(), 0);
        std::vector<float>                                   nearArea = area;
        links.reserve(cells.size() * 5);
        for (std::uint32_t i = 0; i < cells.size(); ++i) {
            const Cell c = cells[i];
            for (int d = 14; d < 27; ++d) {  // half of the neighbours, the other half looks back
                if (const auto* n = at.Lookup(CellKey(c.x + d % 3 - 1, c.y + d / 3 % 3 - 1, c.z + d / 9 - 1))) {
                    links.emplace_back(i, *n);
                    ++around[i];
                    ++around[*n];
                    nearArea[i] += area[*n];
                    nearArea[*n] += area[i];
                }
            }
        }
        // A surface has eight neighbours, its edge five, and so has a strip two cells wide: a splinter too thin to hold two large parts together
        const auto Thin = [&](std::uint32_t i) { return around[i] <= 5 || nearArea[i] < 5.0f * size * size; };
        for (const auto& [a, b] : links) {
            if (!Thin(a) && !Thin(b)) {
                groups.Join(a, b);
            }
        }
        std::vector<float> sum(cells.size(), 0.0f);
        const auto SumUp = [&] {
            std::fill(sum.begin(), sum.end(), 0.0f);
            for (std::uint32_t i = 0; i < cells.size(); ++i) {
                sum[groups.Find(i)] += area[i];
            }
        };
        SumUp();
        // Large parts take what hangs on them, step by step; what touches none of them stays a part of its own
        std::vector<std::uint8_t> taken(cells.size(), 0);
        for (std::uint32_t i = 0; i < cells.size(); ++i) {
            taken[i] = sum[groups.Find(i)] > total * 0.06f;
        }
        for (bool more = true; more;) {
            more = false;
            auto before = taken;
            for (auto [a, b] : links) {
                if (before[a] == before[b] || taken[a] == taken[b]) {
                    continue;
                }
                if (!taken[a]) {
                    std::swap(a, b);
                }
                groups.parent[b] = groups.Find(a);
                taken[b] = 1;
                more = true;
            }
        }
        for (const auto& [a, b] : links) {
            if (!taken[a] && !taken[b]) {
                groups.Join(a, b);
            }
        }
        SumUp();
        std::vector<std::uint32_t> large;
        for (std::uint32_t i = 0; i < cells.size(); ++i) {
            if (sum[i] > total * 0.015f) {
                large.push_back(i);
            }
        }
        std::size_t parts = 0;
        for (std::uint32_t i = 0; i < cells.size(); ++i) {
            parts += groups.Find(i) == i;
        }
        if (parts < 2 || large.empty()) {
            return asItWas();
        }
        std::stable_sort(large.begin(), large.end(), [&](auto l, auto r) { return sum[l] > sum[r]; });
        large.resize(std::min<std::size_t>(large.size(), static_cast<std::size_t>(maxParts)));

        std::vector<std::uint32_t> partOf(cells.size(), 0xFFFFFFFFu);
        for (std::uint32_t p = 0; p < large.size(); ++p) {
            partOf[large[p]] = p;
        }
        std::vector<std::vector<Vec3>> points(large.size());  // a sample of each part, to find the nearest
        std::vector<std::uint32_t>     members(large.size(), 0);
        for (std::uint32_t i = 0; i < cells.size(); ++i) {
            if (const auto p = partOf[groups.Find(i)]; p != 0xFFFFFFFFu) {
                ++members[p];
            }
        }
        std::vector<std::uint32_t> seen(large.size(), 0);
        for (std::uint32_t i = 0; i < cells.size(); ++i) {
            if (const auto p = partOf[groups.Find(i)]; p != 0xFFFFFFFFu && seen[p]++ % (members[p] / 300 + 1) == 0) {
                points[p].push_back({ (static_cast<float>(cells[i].x) + 0.5f) * size, (static_cast<float>(cells[i].y) + 0.5f) * size,
                                      (static_cast<float>(cells[i].z) + 0.5f) * size });
            }
        }
        float      bestSq = 1e30f;
        const auto Nearest = [&](const Vec3& at3) {
            std::uint32_t best = 0;
            bestSq = 1e30f;
            for (std::uint32_t p = 0; p < points.size(); ++p) {
                for (const auto& q : points[p]) {
                    if (const float d = (q - at3).LengthSq(); d < bestSq) {
                        bestSq = d;
                        best = p;
                    }
                }
            }
            return best;
        };

        out.resize(large.size());
        for (std::size_t s = 0; s < piece.submeshes.size(); ++s) {
            const auto&                            sm = piece.submeshes[s];
            std::vector<std::vector<std::uint32_t>> remap(large.size());
            std::vector<SubMesh>                    part(large.size(), EmptyLike(sm));
            for (std::size_t t = 0; t < sm.TriangleCount(); ++t) {
                std::uint32_t p = 0xFFFFFFFFu;
                if (!cellOf[s].empty()) {
                    auto& known = partOf[groups.Find(cellOf[s][t])];
                    if (known == 0xFFFFFFFFu) {
                        // A scrap goes as a whole; one that would hang in the air beside the piece is lost
                        known = Nearest(sm.vertices[sm.indices[t * 3]].pos);
                        if (sum[groups.Find(cellOf[s][t])] < total * 0.015f && bestSq > objectSize * objectSize * 0.01f) {
                            known = kLost;
                        }
                    }
                    if (known == kLost) {
                        continue;
                    }
                    p = known;
                } else {
                    p = Nearest((sm.vertices[sm.indices[t * 3]].pos + sm.vertices[sm.indices[t * 3 + 1]].pos + sm.vertices[sm.indices[t * 3 + 2]].pos) * (1.0f / 3.0f));
                }
                auto& map = remap[p];
                if (map.empty()) {
                    map.assign(sm.vertices.size(), 0xFFFFFFFFu);
                }
                for (int k = 0; k < 3; ++k) {
                    const auto v = sm.indices[t * 3 + k];
                    if (map[v] == 0xFFFFFFFFu) {
                        map[v] = static_cast<std::uint32_t>(part[p].vertices.size());
                        part[p].vertices.push_back(sm.vertices[v]);
                    }
                    part[p].indices.push_back(map[v]);
                }
            }
            for (std::size_t p = 0; p < part.size(); ++p) {
                if (!part[p].indices.empty()) {
                    out[p].submeshes.push_back(std::move(part[p]));
                }
            }
        }
        for (auto& m : out) {
            m.RecomputeBounds();
        }
        return out;
    }
}
