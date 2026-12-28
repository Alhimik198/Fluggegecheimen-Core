#include "Geometry/PlaneSlicer.h"

#include "Geometry/FlatMap.h"
#include "Geometry/MeshDent.h"

#include <cmath>
#include <limits>
#include <optional>
#include <unordered_map>

namespace Fluggegecheimen::Geom
{
    namespace
    {
        struct CutEdge
        {
            RawVertex a;
            RawVertex b;
        };

        void AppendTri(
            SubMesh&         out,
            const RawVertex& v0,
            const RawVertex& v1,
            const RawVertex& v2)
        {
            const Vec3 e1 = v1.pos - v0.pos;
            const Vec3 e2 = v2.pos - v0.pos;
            if (e1.Cross(e2).LengthSq() <= 1e-8f) {
                return;
            }
            const auto base = static_cast<std::uint32_t>(out.vertices.size());
            out.vertices.push_back(v0);
            out.vertices.push_back(v1);
            out.vertices.push_back(v2);
            out.indices.push_back(base);
            out.indices.push_back(base + 1);
            out.indices.push_back(base + 2);
        }

        struct SnapKey
        {
            std::int64_t ix{};
            std::int64_t iy{};
            std::int64_t iz{};
            bool operator==(const SnapKey&) const = default;
        };

        struct SnapKeyHash
        {
            std::size_t operator()(const SnapKey& k) const noexcept
            {
                std::size_t h = static_cast<std::size_t>(k.ix) * 73856093ULL;
                h ^= static_cast<std::size_t>(k.iy) * 19349663ULL;
                h ^= static_cast<std::size_t>(k.iz) * 83492791ULL;
                return h;
            }
        };

        void WeldAndCompactSubMesh(SubMesh& sm, float eps)
        {
            if (sm.indices.empty() || sm.vertices.empty()) {
                sm.vertices.clear();
                sm.indices.clear();
                return;
            }

            const float inv = (eps > 1e-6f) ? (1.0f / eps) : 1000.0f;
            struct VertexBucketKey
            {
                std::int64_t px, py, pz;
                std::int32_t nx, ny, nz;
                std::int32_t u, v;
                bool operator==(const VertexBucketKey&) const = default;
            };
            struct BucketHash
            {
                std::uint64_t operator()(const VertexBucketKey& k) const noexcept
                {
                    std::uint64_t h = 0;
                    for (const std::int64_t part : { k.px, k.py, k.pz, std::int64_t{ k.nx } * 4096 + k.ny * 64 + k.nz, (std::int64_t{ k.u } << 32) ^ k.v }) {
                        h = (h ^ static_cast<std::uint64_t>(part)) * 0x100000001B3ull;
                        h ^= h >> 29;
                    }
                    return h;
                }
            };

            std::vector<RawVertex>                    newVerts;
            std::vector<std::uint32_t>                newIndices;
            newVerts.reserve(sm.vertices.size());
            newIndices.reserve(sm.indices.size());
            FlatMap<VertexBucketKey, BucketHash> map(sm.vertices.size() / 3 + 16);

            auto getOrInsert = [&](const RawVertex& rv) -> std::uint32_t {
                const VertexBucketKey key{
                    static_cast<std::int64_t>(Round(rv.pos.x * inv)),
                    static_cast<std::int64_t>(Round(rv.pos.y * inv)),
                    static_cast<std::int64_t>(Round(rv.pos.z * inv)),
                    static_cast<std::int32_t>(Round(rv.normal.x * 16.0f)),
                    static_cast<std::int32_t>(Round(rv.normal.y * 16.0f)),
                    static_cast<std::int32_t>(Round(rv.normal.z * 16.0f)),
                    static_cast<std::int32_t>(Round(rv.uv.x * 512.0f)),
                    static_cast<std::int32_t>(Round(rv.uv.y * 512.0f))
                };
                std::uint32_t& idx = map[key];
                if (idx == map.kNone) {
                    idx = static_cast<std::uint32_t>(newVerts.size());
                    newVerts.push_back(rv);
                }
                return idx;
            };

            for (std::size_t i = 0; i + 2 < sm.indices.size(); i += 3) {
                const auto i0 = getOrInsert(sm.vertices[sm.indices[i]]);
                const auto i1 = getOrInsert(sm.vertices[sm.indices[i + 1]]);
                const auto i2 = getOrInsert(sm.vertices[sm.indices[i + 2]]);
                if (i0 != i1 && i1 != i2 && i0 != i2) {
                    newIndices.push_back(i0);
                    newIndices.push_back(i1);
                    newIndices.push_back(i2);
                }
            }

            sm.vertices = std::move(newVerts);
            sm.indices = std::move(newIndices);
            sm.RecomputeBounds();
        }

        void BuildLoopsFromCutEdges(
            const std::vector<CutEdge>&           edges,
            float                                 weldEps,
            std::vector<std::vector<RawVertex>>&  outLoops)
        {
            if (edges.empty()) {
                return;
            }

            const float inv = (weldEps > 1e-6f) ? (1.0f / weldEps) : 100.0f;
            auto makeKey = [inv](const Vec3& p) -> SnapKey {
                return {
                    static_cast<std::int64_t>(Round(p.x * inv)),
                    static_cast<std::int64_t>(Round(p.y * inv)),
                    static_cast<std::int64_t>(Round(p.z * inv))
                };
            };

            struct DirectedSeg
            {
                RawVertex a;
                RawVertex b;
                SnapKey   ka;
                SnapKey   kb;
                bool      used{ false };
            };

            std::vector<DirectedSeg> segs;
            segs.reserve(edges.size());
            std::unordered_map<SnapKey, std::vector<std::size_t>, SnapKeyHash> startMap;

            for (const auto& e : edges) {
                if ((e.b.pos - e.a.pos).LengthSq() <= weldEps * weldEps * 0.04f) {
                    continue;
                }
                DirectedSeg s{};
                s.a = e.a;
                s.b = e.b;
                s.ka = makeKey(e.a.pos);
                s.kb = makeKey(e.b.pos);
                if (s.ka == s.kb) {
                    continue;
                }
                const std::size_t id = segs.size();
                segs.push_back(s);
                startMap[s.ka].push_back(id);
            }

            for (std::size_t startIdx = 0; startIdx < segs.size(); ++startIdx) {
                if (segs[startIdx].used) {
                    continue;
                }

                std::vector<RawVertex> loop;
                segs[startIdx].used = true;
                loop.push_back(segs[startIdx].a);
                Vec3   curPos = segs[startIdx].b.pos;
                SnapKey curKey = segs[startIdx].kb;
                const SnapKey loopStartKey = segs[startIdx].ka;
                const Vec3    loopStartPos = segs[startIdx].a.pos;

                std::size_t guard = segs.size() + 4;
                while (guard-- > 0) {
                    if (curKey == loopStartKey || (curPos - loopStartPos).LengthSq() <= weldEps * weldEps) {
                        break;
                    }

                    std::size_t nextSeg = static_cast<std::size_t>(-1);
                    if (auto it = startMap.find(curKey); it != startMap.end()) {
                        for (std::size_t cand : it->second) {
                            if (!segs[cand].used) {
                                nextSeg = cand;
                                break;
                            }
                        }
                    }

                    // Tolerance bridge for NIF open seams (match closest unused start endpoint within small gap)
                    if (nextSeg == static_cast<std::size_t>(-1)) {
                        float bestDistSq = std::max(weldEps * weldEps * 25.0f, 1.5f);
                        for (std::size_t i = 0; i < segs.size(); ++i) {
                            if (segs[i].used) {
                                continue;
                            }
                            const float d2 = (segs[i].a.pos - curPos).LengthSq();
                            if (d2 < bestDistSq) {
                                bestDistSq = d2;
                                nextSeg = i;
                            }
                        }
                    }

                    if (nextSeg == static_cast<std::size_t>(-1)) {
                        break;
                    }

                    segs[nextSeg].used = true;
                    loop.push_back(segs[nextSeg].a);
                    curPos = segs[nextSeg].b.pos;
                    curKey = segs[nextSeg].kb;
                }

                if (loop.size() >= 3) {
                    outLoops.push_back(std::move(loop));
                }
            }
        }

        // Fills an outline (already cut into triangles) with evenly spread points. Long thin triangles would show as rays on
        // a torn break, so edges are flipped until the triangles are as compact as they can be (Delaunay, by Lawson's flips).
        class CapFiller
        {
        public:
            CapFiller(std::vector<Vec2>& points, const std::vector<std::uint32_t>& tris) : p_(points)
            {
                FlatMap<std::uint64_t, NumberHash> open(tris.size());  // directed edge -> triangle * 4 + side
                const auto key = [](std::uint32_t a, std::uint32_t b) { return (static_cast<std::uint64_t>(a) << 32) | b; };
                for (std::size_t t = 0; t + 2 < tris.size(); t += 3) {
                    Tri tri{ { tris[t], tris[t + 1], tris[t + 2] }, { -1, -1, -1 } };
                    if (Area(tri.v[0], tri.v[1], tri.v[2]) <= 0.0f) {
                        std::swap(tri.v[1], tri.v[2]);
                    }
                    const int id = static_cast<int>(t_.size());
                    t_.push_back(tri);
                    for (int e = 0; e < 3; ++e) {
                        const auto a = tri.v[e], b = tri.v[(e + 1) % 3];
                        if (const auto* other = open.Lookup(key(b, a)); other && t_[*other / 4].n[*other % 4] < 0) {
                            t_[id].n[e] = static_cast<int>(*other / 4);
                            t_[*other / 4].n[*other % 4] = id;
                        } else if (auto& mine = open[key(a, b)]; mine == open.kNone) {
                            mine = static_cast<std::uint32_t>(id * 4 + e);
                        }
                    }
                }
                for (int t = 0; t < static_cast<int>(t_.size()); ++t) {
                    for (int e = 0; e < 3; ++e) {
                        stack_.push_back({ t, e });
                    }
                }
                Settle();
            }

            // Points outside the outline are left out
            void Add(const Vec2& q, float minGap)
            {
                for (int step = 0, t = last_ < static_cast<int>(t_.size()) ? last_ : 0; step < 64; ++step) {
                    int next = -1;
                    for (int e = 0; e < 3; ++e) {
                        if (Side(t_[t].v[e], t_[t].v[(e + 1) % 3], q) < 0.0f) {
                            next = t_[t].n[e];
                            if (next < 0) {
                                step = 64;  // the outline bends here: look everywhere
                            }
                            break;
                        }
                        if (e == 2) {
                            Split(t, q, minGap);
                            return;
                        }
                    }
                    if (next >= 0) {
                        t = next;
                    }
                }
                for (int t = 0; t < static_cast<int>(t_.size()); ++t) {
                    const auto& v = t_[t].v;
                    if (Side(v[0], v[1], q) >= 0.0f && Side(v[1], v[2], q) >= 0.0f && Side(v[2], v[0], q) >= 0.0f) {
                        Split(t, q, minGap);
                        return;
                    }
                }
            }

            [[nodiscard]] std::vector<std::uint32_t> Triangles() const
            {
                std::vector<std::uint32_t> out;
                out.reserve(t_.size() * 3);
                for (const auto& t : t_) {
                    out.insert(out.end(), { t.v[0], t.v[1], t.v[2] });
                }
                return out;
            }

        private:
            struct Tri
            {
                std::uint32_t v[3];
                int           n[3];  // neighbour across v[i]-v[i+1], -1 = the outline
            };

            float Side(std::uint32_t a, std::uint32_t b, const Vec2& q) const { return (p_[b] - p_[a]).Cross(q - p_[a]); }
            float Area(std::uint32_t a, std::uint32_t b, std::uint32_t c) const { return Side(a, b, p_[c]); }

            void Relink(int t, int from, int to)
            {
                if (t >= 0) {
                    for (int& n : t_[t].n) {
                        if (n == from) {
                            n = to;
                            return;
                        }
                    }
                }
            }

            void Split(int t, const Vec2& q, float minGap)
            {
                last_ = t;
                const Tri old = t_[t];
                for (int e = 0; e < 3; ++e) {
                    const Vec2 a = p_[old.v[e]], ab = p_[old.v[(e + 1) % 3]] - a;
                    if ((q - a).Dot(q - a) < minGap * minGap) {
                        return;
                    }
                    if (old.n[e] < 0) {  // not right at the outline
                        const float len2 = std::max(ab.Dot(ab), 1e-12f);
                        const Vec2  d = q - (a + ab * std::clamp((q - a).Dot(ab) / len2, 0.0f, 1.0f));
                        if (d.Dot(d) < minGap * minGap * 0.5f) {
                            return;
                        }
                    }
                }
                const auto m = static_cast<std::uint32_t>(p_.size());
                p_.push_back(q);
                const int b = static_cast<int>(t_.size()), c = b + 1;
                t_[t] = { { old.v[0], old.v[1], m }, { old.n[0], b, c } };
                t_.push_back({ { old.v[1], old.v[2], m }, { old.n[1], c, t } });
                t_.push_back({ { old.v[2], old.v[0], m }, { old.n[2], t, b } });
                Relink(old.n[1], t, b);
                Relink(old.n[2], t, c);
                stack_.insert(stack_.end(), { { t, 0 }, { b, 0 }, { c, 0 } });
                Settle();
            }

            void Settle()
            {
                std::size_t guard = 40 * t_.size() + 200;
                while (!stack_.empty() && guard-- > 0) {
                    const auto [t, e] = stack_.back();
                    stack_.pop_back();
                    const int o = t_[t].n[e];
                    if (o < 0 || o == t) {
                        continue;
                    }
                    int f = 0;
                    while (f < 3 && t_[o].n[f] != t) {
                        ++f;
                    }
                    const auto a = t_[t].v[e], b = t_[t].v[(e + 1) % 3], c = t_[t].v[(e + 2) % 3];
                    if (f == 3 || t_[o].v[f] != b || t_[o].v[(f + 1) % 3] != a) {
                        continue;
                    }
                    const auto d = t_[o].v[(f + 2) % 3];
                    // Only if d lies within the circle through a, b, c, and the other diagonal lies inside
                    const Vec2  pa = p_[a] - p_[d], pb = p_[b] - p_[d], pc = p_[c] - p_[d];
                    const double det = static_cast<double>(pa.Dot(pa)) * pb.Cross(pc) - static_cast<double>(pb.Dot(pb)) * pa.Cross(pc) + static_cast<double>(pc.Dot(pc)) * pa.Cross(pb);
                    const float tiny = 1e-6f * (p_[a] - p_[b]).Dot(p_[a] - p_[b]);
                    if (det <= 1e-5 * std::abs(static_cast<double>(pa.Dot(pa)) * pb.Dot(pb)) || Area(c, a, d) <= tiny || Area(d, b, c) <= tiny) {
                        continue;
                    }
                    const int nbc = t_[t].n[(e + 1) % 3], nca = t_[t].n[(e + 2) % 3];
                    const int nad = t_[o].n[(f + 1) % 3], ndb = t_[o].n[(f + 2) % 3];
                    t_[t] = { { c, a, d }, { nca, nad, o } };
                    t_[o] = { { d, b, c }, { ndb, nbc, t } };
                    Relink(nad, o, t);
                    Relink(nbc, t, o);
                    stack_.insert(stack_.end(), { { t, 0 }, { t, 1 }, { o, 0 }, { o, 1 } });
                }
                stack_.clear();
            }

            std::vector<Vec2>&               p_;
            std::vector<Tri>                 t_;
            std::vector<std::pair<int, int>> stack_;
            int                              last_{ 0 };
        };

        void EmitCapsForLoops(
            const std::vector<std::vector<RawVertex>>& loops,
            const BreakSurface&                        surface,
            const SliceOptions&                        options,
            std::size_t                                extraTriangles,
            SubMesh&                                   frontSubMesh,
            SubMesh&                                   backSubMesh,
            std::size_t&                               outCapTriangles)
        {
            if (loops.empty()) {
                return;
            }

            const Plane& plane = surface.plane;
            const bool   torn = surface.amplitude > 0.0f;
            Vec3 uAxis, vAxis;
            BuildOrthonormalBasis(plane.normal, uAxis, vAxis);

            for (const auto& loop : loops) {
                if (loop.size() < 3) {
                    continue;
                }

                std::vector<Vec2> poly2D;
                poly2D.reserve(loop.size());
                for (const auto& rv : loop) {
                    poly2D.emplace_back(rv.pos.Dot(uAxis), rv.pos.Dot(vAxis));
                }

                // Compute signed area
                double area2 = 0.0;
                for (std::size_t i = 0; i < poly2D.size(); ++i) {
                    const auto& a = poly2D[i];
                    const auto& b = poly2D[(i + 1) % poly2D.size()];
                    area2 += static_cast<double>(a.x) * static_cast<double>(b.y) -
                             static_cast<double>(b.x) * static_cast<double>(a.y);
                }

                if (options.dropTinyCapIslands && std::abs(area2) < 1e-2) {
                    continue;
                }

                std::vector<RawVertex> orderedVerts = loop;
                std::vector<Vec2>      orderedPoly = poly2D;
                if (area2 < 0.0) {
                    std::reverse(orderedVerts.begin(), orderedVerts.end());
                    std::reverse(orderedPoly.begin(), orderedPoly.end());
                }

                const auto tris = PlaneSlicer::TriangulatePolygon2D(orderedPoly);
                if (tris.size() < 3) {
                    continue;
                }

                // Both halves get the same points, once from either side
                SubMesh cap{};
                cap.vertices = std::move(orderedVerts);
                cap.indices = tris;
                std::vector<Vec3> normals;  // out of the back half
                if (torn) {
                    const auto rim = static_cast<std::uint32_t>(cap.vertices.size());
                    const float area = static_cast<float>(std::abs(area2)) * 0.5f;
                    const float gap = std::max(surface.cell * 0.7f, std::sqrt(area / static_cast<float>(std::max<std::size_t>(extraTriangles / 3, 30))));
                    if (area > gap * gap * 1.5f) {
                        Vec2 lo = orderedPoly.front(), hi = lo;
                        for (const auto& q : orderedPoly) {
                            lo = { std::min(lo.x, q.x), std::min(lo.y, q.y) };
                            hi = { std::max(hi.x, q.x), std::max(hi.y, q.y) };
                        }
                        CapFiller filler(orderedPoly, tris);
                        FastRng   rng(surface.seed + 1u);
                        int       row = 0;
                        for (float y = lo.y + gap * 0.5f; y < hi.y; y += gap * 0.87f, ++row) {
                            for (float x = lo.x + gap * ((row & 1) ? 0.25f : 0.75f); x < hi.x; x += gap) {
                                filler.Add({ x + gap * rng.NextRange(-0.25f, 0.25f), y + gap * rng.NextRange(-0.25f, 0.25f) }, gap * 0.45f);
                            }
                        }
                        cap.indices = filler.Triangles();
                    }
                    const RawVertex like = cap.vertices.front();
                    for (std::size_t i = rim; i < orderedPoly.size(); ++i) {
                        RawVertex  added = like;
                        const Vec3 flat = uAxis * orderedPoly[i].x + vAxis * orderedPoly[i].y;
                        added.pos = flat - plane.normal * surface.SignedDistance(flat);
                        cap.vertices.push_back(added);
                    }
                    normals.resize(cap.vertices.size());
                    for (std::size_t t = 0; t + 2 < cap.indices.size(); t += 3) {
                        const auto a = cap.indices[t], b = cap.indices[t + 1], c = cap.indices[t + 2];
                        const Vec3 n = (cap.vertices[b].pos - cap.vertices[a].pos).Cross(cap.vertices[c].pos - cap.vertices[a].pos);
                        normals[a] += n;
                        normals[b] += n;
                        normals[c] += n;
                    }
                }

                // Wood and pottery break with sharp edges, stone looks softer
                const float sharp = options.style == BreakStyle::Stone ? 0.35f : 0.8f;
                auto makeCapVertex = [&](std::size_t idx, float side, const Vec3& face) -> RawVertex {
                    RawVertex rv = cap.vertices[idx];
                    const Vec3 out = torn ? Lerp(normals[idx].Normalized(plane.normal), face, sharp).Normalized(plane.normal) : plane.normal;
                    rv.normal = out * side;
                    rv.tangent = (uAxis - out * uAxis.Dot(out)).Normalized(uAxis);
                    rv.bitangent = out.Cross(rv.tangent) * side;
                    rv.uv = {
                        rv.pos.Dot(uAxis) * options.capUVScale,
                        rv.pos.Dot(vAxis) * options.capUVScale
                    };
                    // Teeth catch the light, the gaps between them are darker
                    const float relief = torn ? 0.22f * side * plane.SignedDistance(rv.pos) / surface.amplitude : 0.0f;
                    const float shade = std::clamp(options.interiorCapDarken * (1.0f + std::clamp(relief, -0.22f, 0.22f)), 0.25f, 1.0f);
                    rv.color[0] = static_cast<std::uint8_t>(Round(static_cast<float>(rv.color[0]) * shade));
                    rv.color[1] = static_cast<std::uint8_t>(Round(static_cast<float>(rv.color[1]) * shade));
                    rv.color[2] = static_cast<std::uint8_t>(Round(static_cast<float>(rv.color[2]) * shade));
                    return rv;
                };

                // OrderedPoly is CCW in (uAxis, vAxis) where uAxis x vAxis = +plane.normal.
                // So (i0, i2, i1) faces -plane.normal (outward normal for Front mesh),
                // and (i0, i1, i2) faces +plane.normal (outward normal for Back mesh).
                for (std::size_t t = 0; t + 2 < cap.indices.size(); t += 3) {
                    const std::uint32_t i0 = cap.indices[t];
                    const std::uint32_t i1 = cap.indices[t + 1];
                    const std::uint32_t i2 = cap.indices[t + 2];
                    const Vec3& p0 = cap.vertices[i0].pos;
                    const Vec3  face = (cap.vertices[i1].pos - p0).Cross(cap.vertices[i2].pos - p0).Normalized(plane.normal);

                    AppendTri(
                        frontSubMesh,
                        makeCapVertex(i0, -1.0f, face),
                        makeCapVertex(i2, -1.0f, face),
                        makeCapVertex(i1, -1.0f, face));
                    AppendTri(
                        backSubMesh,
                        makeCapVertex(i0, 1.0f, face),
                        makeCapVertex(i1, 1.0f, face),
                        makeCapVertex(i2, 1.0f, face));
                    outCapTriangles += 2;
                }
            }
        }

        bool PointInTriangle2D(const Vec2& p, const Vec2& a, const Vec2& b, const Vec2& c) noexcept
        {
            const float c1 = (b - a).Cross(p - a);
            const float c2 = (c - b).Cross(p - b);
            const float c3 = (a - c).Cross(p - c);
            return c1 >= -1e-6f && c2 >= -1e-6f && c3 >= -1e-6f;
        }
    }

    std::size_t PlaneSlicer::CloseHoles(RawMesh& mesh, const SliceOptions& options)
    {
        struct Edge
        {
            std::uint32_t a{}, b{}, shape{}, vertex{};  // points a -> b, and the vertex at a
        };
        const float                        inv = 1.0f / std::max(options.weldEpsilon, 1e-4f);
        FlatMap<SnapKey, SnapKeyHash>      points(mesh.TotalVertices() + 16);
        std::uint32_t                      count = 0;
        std::vector<Edge>                  edges;
        FlatMap<std::uint64_t, NumberHash> known(mesh.TotalTriangles() * 3 + 16);
        std::vector<int>                   uses;  // by entry in known
        const auto key = [](std::uint32_t a, std::uint32_t b) { return (static_cast<std::uint64_t>(a) << 32) | b; };

        for (std::uint32_t s = 0; s < mesh.submeshes.size(); ++s) {
            const auto& sm = mesh.submeshes[s];
            if (sm.isFoliage || sm.alphaTest || sm.alphaPropTag != 0) {
                continue;  // moss and other sheets are meant to be thin
            }
            std::vector<std::uint32_t> id(sm.vertices.size());
            for (std::size_t v = 0; v < id.size(); ++v) {
                const Vec3&    p = sm.vertices[v].pos;
                std::uint32_t& slot = points[{ static_cast<std::int64_t>(Round(p.x * inv)), static_cast<std::int64_t>(Round(p.y * inv)), static_cast<std::int64_t>(Round(p.z * inv)) }];
                if (slot == points.kNone) {
                    slot = count++;
                }
                id[v] = slot;
            }
            for (std::size_t t = 0; t + 2 < sm.indices.size(); t += 3) {
                const std::uint32_t v[3]{ sm.indices[t], sm.indices[t + 1], sm.indices[t + 2] };
                if (id[v[0]] == id[v[1]] || id[v[1]] == id[v[2]] || id[v[2]] == id[v[0]]) {
                    continue;
                }
                for (int e = 0; e < 3; ++e) {
                    const auto     a = id[v[e]], b = id[v[(e + 1) % 3]];
                    std::uint32_t& slot = known[key(a, b)];
                    if (slot == known.kNone) {
                        slot = static_cast<std::uint32_t>(edges.size());
                        edges.push_back({ a, b, s, v[e] });
                        uses.push_back(0);
                    }
                    ++uses[slot];
                }
            }
        }

        // Edges with a triangle on one side only
        std::unordered_map<std::uint32_t, std::vector<std::uint32_t>> from;
        std::vector<std::uint32_t>                                    rim;
        for (std::uint32_t e = 0; e < edges.size(); ++e) {
            const auto* back = known.Lookup(key(edges[e].b, edges[e].a));
            if (uses[e] > (back ? uses[*back] : 0)) {
                rim.push_back(e);
                from[edges[e].a].push_back(e);
            }
        }

        std::vector<char> used(edges.size(), 0);
        std::size_t       closed = 0;
        const auto        close = [&](const std::vector<std::uint32_t>& loop) {
            // The lid runs against the rim, so that it faces out of the hole
            std::vector<RawVertex> ring;
            for (auto it = loop.rbegin(); it != loop.rend(); ++it) {
                ring.push_back(mesh.submeshes[edges[*it].shape].vertices[edges[*it].vertex]);
            }
            Vec3 area{}, middle{};
            for (std::size_t i = 0; i < ring.size(); ++i) {
                area += (ring[i].pos - ring[0].pos).Cross(ring[(i + 1) % ring.size()].pos - ring[0].pos);
                middle += ring[i].pos * (1.0f / static_cast<float>(ring.size()));
            }
            if (ring.size() < 3 || area.LengthSq() < 1e-4f) {
                return;
            }
            const Vec3 normal = area.Normalized();
            Vec3       uAxis, vAxis;
            BuildOrthonormalBasis(normal, uAxis, vAxis);
            std::vector<Vec2> flat;
            for (const auto& v : ring) {
                flat.emplace_back(v.pos.Dot(uAxis), v.pos.Dot(vAxis));
            }
            auto tris = TriangulatePolygon2D(flat);
            if (tris.size() != (ring.size() - 2) * 3) {
                // The rim crosses itself when seen from there: a fan around the middle is always closed
                RawVertex centre = ring.front();
                centre.pos = middle;
                const auto m = static_cast<std::uint32_t>(ring.size());
                ring.push_back(centre);
                tris.clear();
                for (std::uint32_t i = 0; i < m; ++i) {
                    tris.insert(tris.end(), { i, (i + 1) % m, m });
                }
            }
            for (auto& v : ring) {
                v.normal = normal;
                v.tangent = uAxis;
                v.bitangent = vAxis;
                v.uv = { v.pos.Dot(uAxis) * options.capUVScale, v.pos.Dot(vAxis) * options.capUVScale };
                for (int c = 0; c < 3; ++c) {
                    v.color[c] = static_cast<std::uint8_t>(Round(static_cast<float>(v.color[c]) * options.interiorCapDarken));
                }
            }
            auto&      sm = mesh.submeshes[edges[loop.front()].shape];
            const auto base = static_cast<std::uint32_t>(sm.vertices.size());
            sm.vertices.insert(sm.vertices.end(), ring.begin(), ring.end());
            for (const auto i : tris) {
                sm.indices.push_back(base + i);
            }
            ++closed;
        };

        for (const auto first : rim) {
            std::vector<std::uint32_t>                     path;
            std::unordered_map<std::uint32_t, std::size_t> at;  // point -> its place in the path
            for (auto e = first; !used[e];) {
                used[e] = 1;
                at[edges[e].a] = path.size();
                path.push_back(e);
                const auto end = edges[e].b;
                if (const auto it = at.find(end); it != at.end()) {
                    // Back at a point of the path: that part is a ring
                    const auto                 start = it->second;
                    std::vector<std::uint32_t> loop(path.begin() + static_cast<std::ptrdiff_t>(start), path.end());
                    close(loop);
                    for (const auto l : loop) {
                        at.erase(edges[l].a);
                    }
                    path.resize(start);
                }
                const auto next = from.find(end);
                if (next == from.end()) {
                    break;
                }
                const auto free = std::find_if(next->second.begin(), next->second.end(), [&](std::uint32_t c) { return !used[c]; });
                if (free == next->second.end()) {
                    break;
                }
                e = *free;
            }
        }
        return closed;
    }

    std::vector<std::uint32_t> PlaneSlicer::TriangulatePolygon2D(const std::vector<Vec2>& polygon)
    {
        std::vector<std::uint32_t> result;
        if (polygon.size() < 3) {
            return result;
        }

        std::vector<std::uint32_t> remaining;
        remaining.reserve(polygon.size());
        for (std::uint32_t i = 0; i < static_cast<std::uint32_t>(polygon.size()); ++i) {
            remaining.push_back(i);
        }

        // Remove near-collinear consecutive vertices first while keeping polygon closed
        std::size_t iter = 0;
        const std::size_t maxIter = polygon.size() * polygon.size() + 8;

        // Only corners that bend inwards can lie inside an ear, and the search goes on where the last ear was: torn
        // outlines have hundreds of points
        std::vector<char> bendsIn(polygon.size(), 0);
        const auto        judge = [&](std::size_t i) {
            const std::size_t n = remaining.size();
            const Vec2 &a = polygon[remaining[(i + n - 1) % n]], &b = polygon[remaining[i % n]], &c = polygon[remaining[(i + 1) % n]];
            bendsIn[remaining[i % n]] = (b - a).Cross(c - b) <= 1e-6f ? 1 : 0;
        };
        for (std::size_t i = 0; i < remaining.size(); ++i) {
            judge(i);
        }
        std::size_t from = 0;

        while (remaining.size() > 3 && iter++ < maxIter) {
            bool earFound = false;
            const std::size_t n = remaining.size();

            for (std::size_t tried = 0; tried < n; ++tried) {
                const std::size_t   i = (from + tried) % n;
                const std::uint32_t prevIdx = remaining[(i + n - 1) % n];
                const std::uint32_t currIdx = remaining[i];
                const std::uint32_t nextIdx = remaining[(i + 1) % n];

                const Vec2& a = polygon[prevIdx];
                const Vec2& b = polygon[currIdx];
                const Vec2& c = polygon[nextIdx];

                const float cross = (b - a).Cross(c - b);
                if (cross <= 1e-6f) {
                    continue;  // Reflex or collinear vertex
                }

                bool containsOther = false;
                for (std::size_t j = 0; j < n; ++j) {
                    const std::uint32_t testIdx = remaining[j];
                    if (!bendsIn[testIdx] || testIdx == prevIdx || testIdx == currIdx || testIdx == nextIdx) {
                        continue;
                    }
                    if (PointInTriangle2D(polygon[testIdx], a, b, c)) {
                        containsOther = true;
                        break;
                    }
                }

                if (!containsOther) {
                    result.push_back(prevIdx);
                    result.push_back(currIdx);
                    result.push_back(nextIdx);
                    remaining.erase(remaining.begin() + static_cast<std::ptrdiff_t>(i));
                    judge((i + n - 2) % (n - 1));
                    judge(i % (n - 1));
                    from = (i + 1) % (n - 1);  // not the same corner again: that would make a fan
                    earFound = true;
                    break;
                }
            }

            if (!earFound) {
                break;
            }
        }

        if (remaining.size() == 3) {
            result.push_back(remaining[0]);
            result.push_back(remaining[1]);
            result.push_back(remaining[2]);
        } else if (remaining.size() > 3) {
            // Robust fan fallback for self-intersecting / imperfect NIF boundaries
            for (std::size_t i = 1; i + 1 < remaining.size(); ++i) {
                result.push_back(remaining[0]);
                result.push_back(remaining[i]);
                result.push_back(remaining[i + 1]);
            }
        }

        return result;
    }

    SliceResult PlaneSlicer::SliceMesh(
        const RawMesh&      mesh,
        const Plane&        plane,
        const SliceOptions& options)
    {
        SliceResult result{};
        if (mesh.IsEmpty()) {
            return result;
        }

        bool anyFront = false;
        bool anyBack = false;

        // Teeth no higher than what is left on either side of the cut: otherwise they would come out of its far face
        BreakSurface surface(plane, 0.0f, options.toothSize, options.style, options.grain,
                             options.seed ^ (static_cast<std::uint32_t>(Round(std::clamp(plane.d, -1e6f, 1e6f) * 37.0f)) * 2654435761u));
        std::size_t  extraTriangles = 0;
        if (options.roughness > 0.0f) {
            float lo = 0.0f, hi = 0.0f;
            for (const auto& sm : mesh.submeshes) {
                for (const auto& v : sm.vertices) {
                    const float d = plane.SignedDistance(v.pos);
                    lo = std::min(lo, d);
                    hi = std::max(hi, d);
                }
            }
            const float height = std::min(options.roughness, 0.35f * std::min(-lo, hi));
            if (height > 0.05f) {
                surface.amplitude = height;
                const int spare = options.maxTriangles - static_cast<int>(mesh.TotalTriangles());
                extraTriangles = static_cast<std::size_t>(std::clamp(spare / 6, 120, 450));
            }
        }

        for (const auto& source : mesh.submeshes) {
            if (source.indices.size() < 3 || source.vertices.empty()) {
                continue;
            }
            SubMesh refined;
            if (surface.amplitude > 0.0f && !source.isFoliage && !source.alphaTest) {
                refined = source;
                RefineAlong(refined, surface, surface.cell * 0.6f, 8, source.TriangleCount() + extraTriangles);
            }
            const SubMesh& sm = refined.vertices.empty() ? source : refined;
            const auto     distance = [&](const Vec3& p) {
                const float d = surface.SignedDistance(p);
                return std::abs(d) <= options.planeEpsilon ? 0.0f : d;  // one answer for all triangles that share the point
            };

            SubMesh frontSm{};
            frontSm.shaderTag = sm.shaderTag;
            frontSm.alphaPropTag = sm.alphaPropTag;
            frontSm.hasVertexColors = sm.hasVertexColors;
            frontSm.hasNormals = sm.hasNormals;
            frontSm.hasTangents = sm.hasTangents;
            frontSm.hasUVs = sm.hasUVs;
            frontSm.isFoliage = sm.isFoliage;
            frontSm.twoSided = sm.twoSided;
            frontSm.alphaTest = sm.alphaTest;
            frontSm.materialHint = sm.materialHint;
            frontSm.name = sm.name;

            SubMesh backSm = frontSm;
            std::vector<CutEdge> cutEdges;

            const bool splitIndividualTris = !(sm.isFoliage || sm.alphaTest);

            for (std::size_t t = 0; t + 2 < sm.indices.size(); t += 3) {
                const auto i0 = sm.indices[t];
                const auto i1 = sm.indices[t + 1];
                const auto i2 = sm.indices[t + 2];
                if (i0 >= sm.vertices.size() || i1 >= sm.vertices.size() || i2 >= sm.vertices.size()) {
                    continue;
                }

                const RawVertex& v0 = sm.vertices[i0];
                const RawVertex& v1 = sm.vertices[i1];
                const RawVertex& v2 = sm.vertices[i2];

                const float d0 = distance(v0.pos);
                const float d1 = distance(v1.pos);
                const float d2 = distance(v2.pos);

                const bool f0 = d0 >= 0.0f;
                const bool f1 = d1 >= 0.0f;
                const bool f2 = d2 >= 0.0f;

                if (!splitIndividualTris) {
                    const Vec3 centroid = (v0.pos + v1.pos + v2.pos) * (1.0f / 3.0f);
                    if (plane.SignedDistance(centroid) >= 0.0f) {
                        AppendTri(frontSm, v0, v1, v2);
                        anyFront = true;
                    } else {
                        AppendTri(backSm, v0, v1, v2);
                        anyBack = true;
                    }
                    continue;
                }

                const int frontCount = (f0 ? 1 : 0) + (f1 ? 1 : 0) + (f2 ? 1 : 0);
                if (frontCount == 3) {
                    AppendTri(frontSm, v0, v1, v2);
                    anyFront = true;
                    continue;
                }
                if (frontCount == 0) {
                    AppendTri(backSm, v0, v1, v2);
                    anyBack = true;
                    continue;
                }

                // Straddling triangle: Sutherland-Hodgman style split keeping winding
                anyFront = true;
                anyBack = true;

                const RawVertex verts[3]{ v0, v1, v2 };
                const float     dists[3]{ d0, d1, d2 };
                const bool      sides[3]{ d0 >= 0.0f, d1 >= 0.0f, d2 >= 0.0f };

                std::vector<RawVertex> frontPoly;
                std::vector<RawVertex> backPoly;
                // Where the outline of the triangle comes to the front side and where it leaves it. The cut runs from the
                // one to the other in every triangle, so the pieces of the outline join up however steep a tooth is.
                std::optional<RawVertex> enters, leaves;
                frontPoly.reserve(4);
                backPoly.reserve(4);

                for (int e = 0; e < 3; ++e) {
                    const int next = (e + 1) % 3;
                    const RawVertex& a = verts[e];
                    const RawVertex& b = verts[next];
                    const float da = dists[e];
                    const float db = dists[next];
                    const bool  sa = sides[e];
                    const bool  sb = sides[next];

                    if (sa) {
                        frontPoly.push_back(a);
                    } else {
                        backPoly.push_back(a);
                    }

                    if (sa != sb) {
                        const float denom = da - db;
                        const float alpha = (std::abs(denom) > 1e-8f) ? std::clamp(da / denom, 0.0f, 1.0f) : 0.5f;
                        const RawVertex mid = LerpVertex(a, b, alpha);
                        frontPoly.push_back(mid);
                        backPoly.push_back(mid);
                        (sb ? enters : leaves) = mid;
                    }
                }

                if (frontPoly.size() >= 3) {
                    AppendTri(frontSm, frontPoly[0], frontPoly[1], frontPoly[2]);
                    if (frontPoly.size() == 4) {
                        AppendTri(frontSm, frontPoly[0], frontPoly[2], frontPoly[3]);
                    }
                }
                if (backPoly.size() >= 3) {
                    AppendTri(backSm, backPoly[0], backPoly[1], backPoly[2]);
                    if (backPoly.size() == 4) {
                        AppendTri(backSm, backPoly[0], backPoly[2], backPoly[3]);
                    }
                }

                if (enters && leaves) {
                    const Vec3 triNormal = (v1.pos - v0.pos).Cross(v2.pos - v0.pos);
                    if (triNormal.LengthSq() > 1e-8f) {
                        cutEdges.push_back({ *enters, *leaves });
                    }
                }
            }

            if (options.generateCaps && !sm.isFoliage && !sm.alphaTest && !sm.twoSided && cutEdges.size() >= 3) {
                std::vector<std::vector<RawVertex>> loops;
                BuildLoopsFromCutEdges(cutEdges, options.weldEpsilon, loops);
                EmitCapsForLoops(loops, surface, options, extraTriangles, frontSm, backSm, result.capTriangles);
            }

            WeldAndCompactSubMesh(frontSm, options.weldEpsilon * 0.25f);
            WeldAndCompactSubMesh(backSm, options.weldEpsilon * 0.25f);

            if (frontSm.TriangleCount() > 0) {
                result.front.submeshes.push_back(std::move(frontSm));
            }
            if (backSm.TriangleCount() > 0) {
                result.back.submeshes.push_back(std::move(backSm));
            }
        }

        result.front.RecomputeBounds();
        result.back.RecomputeBounds();
        result.didSplit = anyFront && anyBack && !result.front.IsEmpty() && !result.back.IsEmpty();
        return result;
    }

    Vec3 PlaneSlicer::RebaseToCentroid(RawMesh& mesh)
    {
        if (mesh.IsEmpty()) {
            return {};
        }

        Vec3 sum{};
        std::size_t count = 0;
        for (const auto& sm : mesh.submeshes) {
            for (const auto& v : sm.vertices) {
                if (v.pos.IsFinite()) {
                    sum += v.pos;
                    ++count;
                }
            }
        }

        if (count == 0) {
            return {};
        }

        const Vec3 centroid = sum / static_cast<float>(count);
        for (auto& sm : mesh.submeshes) {
            for (auto& v : sm.vertices) {
                v.pos -= centroid;
            }
            sm.RecomputeBounds();
        }
        mesh.RecomputeBounds();
        return centroid;
    }
}
