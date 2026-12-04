#include "engine/navigation.h"
#include <algorithm>
#include <array>
#include <bit>
#include <chrono>
#include <cmath>
#include <functional>
#include <limits>
#include <map>
#include <numeric>
#include <queue>

namespace OpenBlood2
{
    namespace
    {
        std::uint64_t cell_key(std::int32_t x, std::int32_t z)
        {
            return (std::uint64_t(std::uint32_t(x)) << 32) | std::uint32_t(z);
        }
        float horizontal(DVector a, DVector b)
        {
            return std::hypot(b.x - a.x, b.z - a.z);
        }
        // Original CMoveMgr: ground whose normal has x + z above y is steep: the body
        // is pushed down it and cannot jump (a directional source quirk).
        bool steep(DVector n)
        {
            return n.z + n.x > n.y;
        }
        bool finite_nonnegative(float v)
        {
            return std::isfinite(v) && v >= 0 && v <= 1e6f;
        }
        bool valid_agent(const NavigationAgent& agent)
        {
            return physics_vector(agent.half) && agent.half.x > 0 && agent.half.y > 0 && agent.half.z > 0 &&
                   finite_nonnegative(agent.step) && finite_nonnegative(agent.jump) &&
                   finite_nonnegative(agent.drop) && finite_nonnegative(agent.spacing) &&
                   !(agent.spacing > 0 && agent.spacing < 4) && finite_nonnegative(agent.gravity) &&
                   finite_nonnegative(agent.jump_speed) && finite_nonnegative(agent.run);
        }

        // Cache image: "B2NV", format, key, agent, grid, report, counts, nodes, edges.
        constexpr std::array<std::uint8_t, 4> image_magic{'B', '2', 'N', 'V'};
        constexpr std::uint32_t image_format = 1;
        constexpr std::uint64_t image_header = 4 + 4 + 32 + 10 * 4 + 4 + 3 * 4 + 10 * 8 + 4 + 4;
        constexpr std::uint64_t image_node = 3 * 4 + 5 * 4, image_edge = 4 + 1 + 4;
        struct ImageWriter
        {
            std::vector<std::uint8_t> bytes;
            void u8(std::uint8_t v)
            {
                bytes.push_back(v);
            }
            void u32(std::uint32_t v)
            {
                for (int i = 0; i < 4; ++i)
                    bytes.push_back(std::uint8_t(v >> (8 * i)));
            }
            void u64(std::uint64_t v)
            {
                for (int i = 0; i < 8; ++i)
                    bytes.push_back(std::uint8_t(v >> (8 * i)));
            }
            void f32(float v)
            {
                u32(std::bit_cast<std::uint32_t>(v));
            }
            void vec(DVector v)
            {
                f32(v.x);
                f32(v.y);
                f32(v.z);
            }
        };
        struct ImageReader
        {
            std::span<const std::uint8_t> bytes;
            std::size_t at = 0;
            bool ok = true;
            std::uint64_t take(int count)
            {
                if (!ok || bytes.size() - at < std::size_t(count))
                {
                    ok = false;
                    return 0;
                }
                std::uint64_t v = 0;
                for (int i = 0; i < count; ++i)
                    v |= std::uint64_t(bytes[at + i]) << (8 * i);
                at += count;
                return v;
            }
            std::uint8_t u8()
            {
                return std::uint8_t(take(1));
            }
            std::uint32_t u32()
            {
                return std::uint32_t(take(4));
            }
            std::uint64_t u64()
            {
                return take(8);
            }
            float f32()
            {
                return std::bit_cast<float>(u32());
            }
            DVector vec()
            {
                const float x = f32(), y = f32(), z = f32();
                return {x, y, z};
            }
        };
        void write_agent(ImageWriter& out, const NavigationAgent& a)
        {
            out.vec(a.half);
            for (const float v : {a.step, a.jump, a.drop, a.spacing, a.gravity, a.jump_speed, a.run})
                out.f32(v);
        }
    } // namespace

    void navigation_hash(Sha256& hash, std::uint64_t v)
    {
        std::array<std::uint8_t, 8> bytes{};
        for (int i = 0; i < 8; ++i)
            bytes[i] = std::uint8_t(v >> (8 * i));
        hash.update(bytes);
    }
    void navigation_hash(Sha256& hash, float v)
    {
        navigation_hash(hash, std::uint64_t(std::bit_cast<std::uint32_t>(v)));
    }
    void navigation_hash(Sha256& hash, DVector v)
    {
        navigation_hash(hash, v.x);
        navigation_hash(hash, v.y);
        navigation_hash(hash, v.z);
    }
    Sha256 navigation_key(const CollisionWorld& world, const NavigationAgent& agent, const NavigationLimits& limits)
    {
        Sha256 hash;
        hash.update(image_magic);
        navigation_hash(hash, std::uint64_t(navigation_generator_version));
        ImageWriter a;
        write_agent(a, agent);
        hash.update(a.bytes);
        navigation_hash(hash, std::uint64_t(limits.nodes));
        navigation_hash(hash, std::uint64_t(limits.edges));
        navigation_hash(hash, limits.probes);
        navigation_hash(hash, std::uint64_t(world.triangles()));
        ImageWriter t;
        for (std::size_t i = 0; i < world.triangles(); ++i)
        {
            const auto triangle = world.triangle(i);
            t.bytes.clear();
            for (const auto& p : triangle.points)
                t.vec(p);
            t.u32(triangle.polygon);
            t.u32(triangle.texture_flags);
            hash.update(t.bytes);
        }
        return hash;
    }

    std::uint64_t NavigationGraph::image_limit(const NavigationLimits& limits)
    {
        return image_header + std::uint64_t(limits.nodes) * image_node + std::uint64_t(limits.edges) * image_edge;
    }

    std::vector<std::uint8_t> NavigationGraph::serialize(const Sha256Digest& key) const
    {
        ImageWriter out;
        out.bytes.reserve(image_header + nodes_.size() * image_node + edges_.size() * image_edge);
        out.bytes.insert(out.bytes.end(), image_magic.begin(), image_magic.end());
        out.u32(image_format);
        out.bytes.insert(out.bytes.end(), key.begin(), key.end());
        write_agent(out, agent_);
        out.f32(spacing_);
        out.vec(origin_);
        for (const auto v : {report_.walkable_triangles, report_.candidates, report_.rejected_standing, report_.probes,
                             report_.walks, report_.drops, report_.jumps, report_.components,
                             report_.largest_component})
            out.u64(v);
        out.u64(std::bit_cast<std::uint64_t>(report_.seconds));
        out.u32(std::uint32_t(nodes_.size()));
        out.u32(std::uint32_t(edges_.size()));
        for (const auto& n : nodes_)
        {
            out.vec(n.position);
            out.u32(n.first);
            out.u32(n.count);
            out.u32(n.component);
            out.u32(std::uint32_t(n.cell_x));
            out.u32(std::uint32_t(n.cell_z));
        }
        for (const auto& e : edges_)
        {
            out.u32(e.to);
            out.u8(std::uint8_t(e.kind));
            out.f32(e.cost);
        }
        return std::move(out.bytes);
    }

    bool NavigationGraph::deserialize(std::span<const std::uint8_t> image, const Sha256Digest& key,
                                      std::uint64_t revision, std::string& error, const NavigationLimits& limits)
    {
        clear();
        auto fail = [&](const char* message)
        {
            clear();
            error = message;
            return false;
        };
        if (image.size() < image_header || image.size() > image_limit(limits))
            return fail("Navigation cache size is invalid");
        ImageReader in{image};
        if (!std::equal(image_magic.begin(), image_magic.end(), image.begin()))
            return fail("Navigation cache magic is invalid");
        in.at = image_magic.size();
        if (in.u32() != image_format)
            return fail("Navigation cache format differs");
        if (!std::equal(key.begin(), key.end(), image.begin() + in.at))
            return fail("Navigation cache key differs");
        in.at += key.size();
        NavigationAgent agent;
        agent.half = in.vec();
        for (float* v : {&agent.step, &agent.jump, &agent.drop, &agent.spacing, &agent.gravity, &agent.jump_speed,
                         &agent.run})
            *v = in.f32();
        const float spacing = in.f32();
        const DVector origin = in.vec();
        NavigationReport report;
        for (auto* v : {&report.walkable_triangles, &report.candidates, &report.rejected_standing, &report.probes,
                        &report.walks, &report.drops, &report.jumps, &report.components, &report.largest_component})
            *v = in.u64();
        report.seconds = std::bit_cast<double>(in.u64());
        const std::uint32_t node_count = in.u32(), edge_count = in.u32();
        if (!in.ok || !valid_agent(agent) || !std::isfinite(spacing) || spacing < 4 || spacing > 1e6f ||
            !physics_vector(origin) || !std::isfinite(report.seconds))
            return fail("Navigation cache header is invalid");
        if (node_count > limits.nodes || edge_count > limits.edges ||
            image.size() != image_header + std::uint64_t(node_count) * image_node +
                                std::uint64_t(edge_count) * image_edge)
            return fail("Navigation cache counts are invalid");
        std::vector<NavigationNode> nodes(node_count);
        std::vector<NavigationEdge> edges(edge_count);
        std::unordered_map<std::uint64_t, std::vector<std::uint32_t>> cells;
        std::uint64_t next = 0;
        for (std::uint32_t i = 0; i < node_count; ++i)
        {
            auto& n = nodes[i];
            n.position = in.vec();
            n.first = in.u32();
            n.count = in.u32();
            n.component = in.u32();
            n.cell_x = std::int32_t(in.u32());
            n.cell_z = std::int32_t(in.u32());
            // Edge ranges are contiguous in node order, like build's; cells are the
            // grid cell of the position, so nearest() finds every node.
            if (!physics_vector(n.position) || n.first != next || std::uint64_t(n.first) + n.count > edge_count ||
                n.component >= node_count ||
                std::lround((n.position.x - origin.x) / spacing) != n.cell_x ||
                std::lround((n.position.z - origin.z) / spacing) != n.cell_z)
                return fail("Navigation cache node is invalid");
            next += n.count;
            cells[cell_key(n.cell_x, n.cell_z)].push_back(i);
        }
        if (next != edge_count)
            return fail("Navigation cache edge ranges are invalid");
        for (auto& e : edges)
        {
            e.to = in.u32();
            const auto kind = in.u8();
            e.cost = in.f32();
            if (e.to >= node_count || kind > std::uint8_t(NavigationLink::Jump) || !std::isfinite(e.cost) ||
                e.cost < 0 || e.cost > 1e9f)
                return fail("Navigation cache edge is invalid");
            e.kind = NavigationLink(kind);
        }
        if (!in.ok || in.at != image.size())
            return fail("Navigation cache is truncated");
        nodes_ = std::move(nodes);
        edges_ = std::move(edges);
        cells_ = std::move(cells);
        agent_ = agent;
        report_ = report;
        revision_ = revision ? revision : 1;
        spacing_ = spacing;
        origin_ = origin;
        loaded_ = true;
        error.clear();
        return true;
    }

    void NavigationGraph::clear()
    {
        nodes_.clear();
        edges_.clear();
        cells_.clear();
        agent_ = {};
        report_ = {};
        revision_ = 0;
        spacing_ = 0;
        origin_ = {};
        loaded_ = false;
    }

    bool NavigationGraph::build(const CollisionWorld& world, const NavigationAgent& agent, std::string& error,
                                const NavigationLimits& limits, const NavigationSweep& sweep,
                                std::span<const std::array<DVector, 3>> floors)
    {
        clear();
        const auto started = std::chrono::steady_clock::now();
        if (!valid_agent(agent))
        {
            error = "Navigation agent is invalid";
            return false;
        }
        if (!world.triangles())
        {
            error = "Navigation needs primary-world geometry";
            return false;
        }
        const float spacing =
            agent.spacing > 0 ? agent.spacing : std::max(32.f, 2 * std::max(agent.half.x, agent.half.z));
        NavigationReport report;
        auto fail = [&](const char* message)
        {
            clear();
            error = message;
            return false;
        };

        DVector low{std::numeric_limits<float>::max(), 0, std::numeric_limits<float>::max()};
        for (std::size_t i = 0; i < world.triangles(); ++i)
            for (const auto& p : world.triangle(i).points)
            {
                low.x = std::min(low.x, p.x);
                low.z = std::min(low.z, p.z);
            }
        const DVector origin{low.x, 0, low.z};

        // 1. Grid samples on upward-facing triangles (the ground test normal.y >= .5).
        std::map<std::pair<std::int32_t, std::int32_t>, std::vector<float>> samples;
        std::uint64_t sample_count = 0;
        // Fixed floors (world space) follow the primary triangles; their samples merge
        // into the same cells and every one is placed by the body probe below.
        const auto sample = [&](const std::array<DVector, 3>& p) -> bool
        {
            const DVector e1 = vector_subtract(p[1], p[0]), e2 = vector_subtract(p[2], p[0]);
            const DVector n{e1.y * e2.z - e1.z * e2.y, e1.z * e2.x - e1.x * e2.z, e1.x * e2.y - e1.y * e2.x};
            const float length = std::sqrt(vector_dot(n, n));
            if (!(length > 1e-6f) || n.y / length < .5f)
                return true;
            ++report.walkable_triangles;
            const float minx = std::min({p[0].x, p[1].x, p[2].x}), maxx = std::max({p[0].x, p[1].x, p[2].x});
            const float minz = std::min({p[0].z, p[1].z, p[2].z}), maxz = std::max({p[0].z, p[1].z, p[2].z});
            const auto x0 = std::int32_t(std::ceil((minx - origin.x) / spacing - 1e-4f));
            const auto x1 = std::int32_t(std::floor((maxx - origin.x) / spacing + 1e-4f));
            const auto z0 = std::int32_t(std::ceil((minz - origin.z) / spacing - 1e-4f));
            const auto z1 = std::int32_t(std::floor((maxz - origin.z) / spacing + 1e-4f));
            const auto edge = [](DVector a, DVector b, float x, float z)
            { return (b.x - a.x) * (z - a.z) - (b.z - a.z) * (x - a.x); };
            const float area = edge(p[0], p[1], p[2].x, p[2].z);
            const float tolerance = std::abs(area) * 1e-5f + 1e-3f;
            for (auto cx = x0; cx <= x1; ++cx)
                for (auto cz = z0; cz <= z1; ++cz)
                {
                    const float x = origin.x + cx * spacing, z = origin.z + cz * spacing;
                    float w0 = edge(p[1], p[2], x, z), w1 = edge(p[2], p[0], x, z), w2 = edge(p[0], p[1], x, z);
                    if (area < 0)
                    {
                        w0 = -w0;
                        w1 = -w1;
                        w2 = -w2;
                    }
                    if (w0 < -tolerance || w1 < -tolerance || w2 < -tolerance)
                        continue;
                    if (++sample_count > limits.nodes * 16)
                        return false;
                    samples[{cx, cz}].push_back(p[0].y - (n.x * (x - p[0].x) + n.z * (z - p[0].z)) / n.y);
                }
            return true;
        };
        for (std::size_t i = 0; i < world.triangles(); ++i)
            if (!sample(world.triangle(i).points))
                return fail("Navigation sample limit exceeded");
        for (const auto& t : floors)
        {
            if (!physics_vector(t[0]) || !physics_vector(t[1]) || !physics_vector(t[2]))
                return fail("Navigation floor triangle is invalid");
            if (!sample(t))
                return fail("Navigation sample limit exceeded");
        }
        report.candidates = sample_count;

        auto probe = [&](DVector from, DVector to, CollisionHit& hit)
        {
            ++report.probes;
            return sweep ? sweep(from, to, agent.half, hit)
                         : world.sweep(from, to, agent.half, hit, .01, StartOverlap::Leave);
        };

        // 2. Standing bodies: dropped from one step above the sample, so stairs whose
        // treads are narrower than the body keep a node on the tread it rests on.
        std::vector<NavigationNode> nodes;
        std::unordered_map<std::uint64_t, std::vector<std::uint32_t>> cells;
        for (auto& [cell, heights] : samples)
        {
            std::sort(heights.begin(), heights.end());
            float previous = -std::numeric_limits<float>::max();
            for (const auto y : heights)
            {
                if (y - previous < 1)
                    continue;
                previous = y;
                const float x = origin.x + cell.first * spacing, z = origin.z + cell.second * spacing;
                CollisionHit hit;
                const DVector from{x, y + agent.half.y + agent.step + .01f, z}, to{x, y + agent.half.y - 2, z};
                if (report.probes >= limits.probes)
                    return fail("Navigation probe limit exceeded");
                if (probe(from, to, hit) != CollisionQuery::Hit || hit.start_solid || hit.normal.y < .5f ||
                    steep(hit.normal))
                {
                    ++report.rejected_standing;
                    continue;
                }
                const auto position = vector_add(hit.point, vector_scale(hit.normal, .001f));
                auto& list = cells[cell_key(cell.first, cell.second)];
                if (std::any_of(list.begin(), list.end(),
                                [&](std::uint32_t n) { return std::abs(nodes[n].position.y - position.y) < 1; }))
                    continue;
                if (nodes.size() >= limits.nodes)
                    return fail("Navigation node limit exceeded");
                NavigationNode node;
                node.position = position;
                node.cell_x = cell.first;
                node.cell_z = cell.second;
                list.push_back(std::uint32_t(nodes.size()));
                nodes.push_back(node);
            }
        }

        // 3. Edges to the eight neighbouring cells, each a sweep of the body.
        const float reach = std::max(agent.jump, agent.drop) + 1;
        bool exhausted = false;
        const bool simulate = agent.gravity > 0 && agent.run > 0 && agent.jump_speed > 0;
        // A 60 Hz flight from rest at a (jumping or walking off), steering toward b with
        // CMoveMgr's air control: horizontal acceleration run*15 against drag 15.
        // Success is standing within two units of b's height; landing lower fails.
        auto fly = [&](DVector a, DVector b, bool jump)
        {
            constexpr float dt = 1.f / 60, drag = 15;
            const float near = std::max(12.f, agent.half.x);
            auto p = a;
            DVector v{0, jump ? agent.jump_speed : 0, 0};
            bool airborne = jump;
            for (int frame = 0; frame < 150; ++frame)
            {
                DVector toward{b.x - p.x, 0, b.z - p.z};
                const float distance = std::hypot(toward.x, toward.z);
                const DVector dir = distance > .5f ? vector_scale(toward, 1 / distance) : DVector{};
                v.x += (dir.x * agent.run - v.x) * drag * dt;
                v.z += (dir.z * agent.run - v.z) * drag * dt;
                v.y -= agent.gravity * dt;
                auto remaining = vector_scale(v, dt);
                bool grounded = false;
                for (int slide = 0; slide < 4 && vector_dot(remaining, remaining) > 1e-8f; ++slide)
                {
                    CollisionHit hit;
                    const auto query = probe(p, vector_add(p, remaining), hit);
                    if (query == CollisionQuery::Invalid || (query == CollisionQuery::Hit && hit.start_solid))
                        return false;
                    if (query == CollisionQuery::Miss)
                    {
                        p = vector_add(p, remaining);
                        break;
                    }
                    p = vector_add(hit.point, vector_scale(hit.normal, .001f));
                    remaining = vector_scale(remaining, float(1 - hit.fraction));
                    const float into = vector_dot(remaining, hit.normal);
                    if (into < 0)
                        remaining = vector_subtract(remaining, vector_scale(hit.normal, into));
                    const float push = vector_dot(v, hit.normal);
                    if (push < 0)
                        v = vector_subtract(v, vector_scale(hit.normal, push));
                    if (hit.normal.y >= .5f && !steep(hit.normal) && v.y <= .01f)
                        grounded = true;
                }
                if (report.probes >= limits.probes)
                {
                    exhausted = true;
                    return false;
                }
                if (!grounded)
                {
                    airborne = true;
                    continue;
                }
                v.y = 0;
                if (p.y < b.y - 2)
                    return false;
                if (std::abs(p.y - b.y) <= 2 && (airborne || distance <= near) && horizontal(p, b) <= near * 4)
                    return true;
            }
            return false;
        };
        auto traverse = [&](const NavigationNode& a, const NavigationNode& b, NavigationLink& kind) -> bool
        {
            const float dy = b.position.y - a.position.y;
            int flight = -1; // One flight per pair, shared by every lift tried.
            auto classify = [&](float lifted)
            {
                if (dy > agent.step + .01f)
                {
                    if (dy > agent.jump || lifted < dy)
                        return false;
                    kind = NavigationLink::Jump;
                }
                else if (dy < -(agent.step + 1))
                {
                    if (-dy > agent.drop)
                        return false;
                    kind = NavigationLink::Drop;
                }
                else
                    kind = NavigationLink::Walk;
                if (kind == NavigationLink::Walk || !simulate)
                    return true;
                if (flight < 0)
                    flight = fly(a.position, b.position, kind == NavigationLink::Jump) ? 1 : 0;
                return flight == 1;
            };
            auto supported = [&](DVector at, float depth)
            {
                CollisionHit ground;
                return probe(at, {at.x, at.y - depth, at.z}, ground) == CollisionQuery::Hit && !ground.start_solid &&
                       ground.normal.y >= .5f;
            };
            CollisionHit hit;
            // Level ground and ramps: the straight segment between the two bodies,
            // supported at its midpoint (gaps narrower than the body cannot swallow it).
            if (probe(a.position, b.position, hit) == CollisionQuery::Miss)
            {
                const auto middle = vector_scale(vector_add(a.position, b.position), .5f);
                if (supported(middle, agent.step + 2 + std::abs(dy) * .5f) && classify(dy > 0 ? dy : 0))
                    return true;
            }
            // Otherwise: rise (none, the step, or the jump), cross, settle onto b.
            const float lifts[3] = {0, agent.step, agent.jump > agent.step ? agent.jump : -1};
            for (const float lift : lifts)
            {
                if (lift < 0 || (lift == 0 && dy > .5f) || (lift > 0 && lift + .01f < dy))
                    continue;
                if (report.probes + 4 > limits.probes)
                {
                    exhausted = true;
                    return false;
                }
                auto up = a.position;
                if (lift > 0)
                {
                    up.y += lift + .002f;
                    const auto query = probe(a.position, up, hit);
                    if (query == CollisionQuery::Invalid || (query == CollisionQuery::Hit && hit.start_solid))
                        continue;
                    if (query == CollisionQuery::Hit)
                        up.y = std::max(a.position.y, hit.point.y - .001f);
                    if (up.y - a.position.y + .01f < std::max(dy, 0.f))
                        continue;
                }
                const DVector across{b.position.x, up.y, b.position.z};
                if (probe(up, across, hit) != CollisionQuery::Miss)
                    continue;
                CollisionHit landing;
                if (probe(across, {b.position.x, b.position.y - 2, b.position.z}, landing) != CollisionQuery::Hit ||
                    landing.start_solid || landing.normal.y < .5f || std::abs(landing.point.y - b.position.y) > 2)
                    continue;
                if (!classify(up.y - a.position.y))
                    continue;
                if (kind == NavigationLink::Walk &&
                    !supported(vector_scale(vector_add(up, across), .5f), up.y - a.position.y + agent.step + 2 +
                                                                              std::max(0.f, -dy)))
                    continue;
                return true;
            }
            return false;
        };
        std::vector<NavigationEdge> edges;
        // The eight neighbours, then the second ring for jumps and drops only: a
        // ledge face leaves a band about one body wide where no body stands.
        std::vector<std::array<std::int32_t, 3>> directions;
        for (std::int32_t ring = 1; ring <= 2; ++ring)
            for (std::int32_t dx = -ring; dx <= ring; ++dx)
                for (std::int32_t dz = -ring; dz <= ring; ++dz)
                    if (std::max(std::abs(dx), std::abs(dz)) == ring)
                        directions.push_back({dx, dz, ring});
        for (std::uint32_t index = 0; index < nodes.size(); ++index)
        {
            auto& a = nodes[index];
            a.first = std::uint32_t(edges.size());
            for (const auto& d : directions)
            {
                const auto found = cells.find(cell_key(a.cell_x + d[0], a.cell_z + d[1]));
                if (found == cells.end())
                    continue;
                for (const auto other : found->second)
                {
                    const auto& b = nodes[other];
                    const float rise = std::abs(b.position.y - a.position.y);
                    if (rise > reach || (d[2] == 2 && rise <= agent.step + 1))
                        continue;
                    if (report.probes >= limits.probes)
                        return fail("Navigation probe limit exceeded");
                    NavigationLink kind{};
                    const bool linked = traverse(a, b, kind);
                    if (exhausted)
                        return fail("Navigation probe limit exceeded");
                    if (!linked)
                        continue;
                    if (edges.size() >= limits.edges)
                        return fail("Navigation edge limit exceeded");
                    const float dy = b.position.y - a.position.y;
                    float cost = horizontal(a.position, b.position) + std::abs(dy) * .3f;
                    if (kind == NavigationLink::Jump)
                    {
                        cost += spacing;
                        ++report.jumps;
                    }
                    else if (kind == NavigationLink::Drop)
                    {
                        cost += spacing * .5f;
                        ++report.drops;
                    }
                    else
                        ++report.walks;
                    edges.push_back({other, kind, cost});
                }
            }
            a.count = std::uint32_t(edges.size()) - a.first;
            if (report.probes > limits.probes)
                return fail("Navigation probe limit exceeded");
        }

        // 4. Weakly connected components, for diagnostics and destination choice.
        std::vector<std::uint32_t> parent(nodes.size());
        std::iota(parent.begin(), parent.end(), 0u);
        auto find = [&](std::uint32_t v)
        {
            while (parent[v] != v)
                v = parent[v] = parent[parent[v]];
            return v;
        };
        for (std::uint32_t i = 0; i < nodes.size(); ++i)
            for (std::uint32_t e = nodes[i].first; e < nodes[i].first + nodes[i].count; ++e)
            {
                const auto x = find(i), y = find(edges[e].to);
                if (x != y)
                    parent[std::max(x, y)] = std::min(x, y);
            }
        std::unordered_map<std::uint32_t, std::uint32_t> component_index, sizes;
        for (std::uint32_t i = 0; i < nodes.size(); ++i)
        {
            const auto root = find(i);
            const auto [it, inserted] = component_index.emplace(root, std::uint32_t(component_index.size()));
            nodes[i].component = it->second;
            report.largest_component = std::max<std::uint64_t>(report.largest_component, ++sizes[it->second]);
        }
        report.components = component_index.size();
        report.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();

        nodes_ = std::move(nodes);
        edges_ = std::move(edges);
        cells_ = std::move(cells);
        agent_ = agent;
        report_ = report;
        revision_ = world.revision() ? world.revision() : 1;
        spacing_ = spacing;
        origin_ = origin;
        error.clear();
        return true;
    }

    bool NavigationGraph::add_links(std::span<const NavigationLinkSpec> links, std::string& error)
    {
        if (links.empty())
            return true;
        if (nodes_.empty() || links.size() > 1024)
        {
            error = "Navigation links need a graph and at most 1024 links";
            return false;
        }
        for (const auto& link : links)
            if (link.from >= nodes_.size() || link.to >= nodes_.size() || link.from == link.to ||
                (link.kind != NavigationLink::Lift && link.kind != NavigationLink::Ladder) ||
                !std::isfinite(link.cost) ||
                link.cost < horizontal(nodes_[link.from].position, nodes_[link.to].position) || link.cost > 1e9f)
            {
                error = "Navigation link is invalid";
                return false;
            }
        // Regroup: each node's generated edges, then its added links in input order.
        std::vector<std::vector<NavigationEdge>> extra(nodes_.size());
        for (const auto& link : links)
            extra[link.from].push_back({link.to, link.kind, link.cost});
        auto nodes = nodes_;
        std::vector<NavigationEdge> edges;
        edges.reserve(edges_.size() + links.size());
        for (std::uint32_t i = 0; i < nodes.size(); ++i)
        {
            const auto& old = nodes_[i];
            nodes[i].first = std::uint32_t(edges.size());
            edges.insert(edges.end(), edges_.begin() + old.first, edges_.begin() + old.first + old.count);
            edges.insert(edges.end(), extra[i].begin(), extra[i].end());
            nodes[i].count = std::uint32_t(edges.size()) - nodes[i].first;
        }
        // Weak components again, numbered by first node as build numbers them.
        std::vector<std::uint32_t> parent(nodes.size());
        std::iota(parent.begin(), parent.end(), 0u);
        auto find = [&](std::uint32_t v)
        {
            while (parent[v] != v)
                v = parent[v] = parent[parent[v]];
            return v;
        };
        for (std::uint32_t i = 0; i < nodes.size(); ++i)
            for (std::uint32_t e = nodes[i].first; e < nodes[i].first + nodes[i].count; ++e)
            {
                const auto x = find(i), y = find(edges[e].to);
                if (x != y)
                    parent[std::max(x, y)] = std::min(x, y);
            }
        std::unordered_map<std::uint32_t, std::uint32_t> component_index, sizes;
        std::uint64_t largest = 0;
        for (std::uint32_t i = 0; i < nodes.size(); ++i)
        {
            const auto [it, inserted] = component_index.emplace(find(i), std::uint32_t(component_index.size()));
            nodes[i].component = it->second;
            largest = std::max<std::uint64_t>(largest, ++sizes[it->second]);
        }
        nodes_ = std::move(nodes);
        edges_ = std::move(edges);
        report_.components = component_index.size();
        report_.largest_component = largest;
        error.clear();
        return true;
    }

    void NavigationGraph::near(DVector position, std::vector<std::uint32_t>& out) const
    {
        out.clear();
        if (nodes_.empty() || !physics_vector(position))
            return;
        const auto cx = std::int32_t(std::lround((position.x - origin_.x) / spacing_));
        const auto cz = std::int32_t(std::lround((position.z - origin_.z) / spacing_));
        std::vector<std::pair<float, std::uint32_t>> found;
        for (std::int32_t x = cx - 2; x <= cx + 2; ++x)
            for (std::int32_t z = cz - 2; z <= cz + 2; ++z)
            {
                const auto cell = cells_.find(cell_key(x, z));
                if (cell == cells_.end())
                    continue;
                for (const auto n : cell->second)
                {
                    const auto& p = nodes_[n].position;
                    if (p.y - position.y > agent_.step + 2 || position.y - p.y > 2 * agent_.half.y)
                        continue;
                    found.emplace_back(horizontal(p, position) + std::abs(p.y - position.y), n);
                }
            }
        std::sort(found.begin(), found.end());
        for (const auto& [distance, n] : found)
            out.push_back(n);
    }
    std::uint32_t NavigationGraph::nearest(DVector position) const
    {
        if (nodes_.empty() || !physics_vector(position))
            return UINT32_MAX;
        const auto cx = std::int32_t(std::lround((position.x - origin_.x) / spacing_));
        const auto cz = std::int32_t(std::lround((position.z - origin_.z) / spacing_));
        std::uint32_t best = UINT32_MAX;
        float best_distance = std::numeric_limits<float>::max();
        // Nodes no higher than a step above the body (a node above needs a jump to
        // reach) and at most a body height below it; the second ring only if needed.
        for (std::int32_t ring = 1; ring <= 2 && best == UINT32_MAX; ++ring)
            for (std::int32_t x = cx - ring; x <= cx + ring; ++x)
                for (std::int32_t z = cz - ring; z <= cz + ring; ++z)
                {
                    const auto found = cells_.find(cell_key(x, z));
                    if (found == cells_.end())
                        continue;
                    for (const auto n : found->second)
                    {
                        const auto& p = nodes_[n].position;
                        if (p.y - position.y > agent_.step + 2 || position.y - p.y > 2 * agent_.half.y)
                            continue;
                        const float d = horizontal(p, position) + std::abs(p.y - position.y);
                        if (d < best_distance || (d == best_distance && n < best))
                        {
                            best_distance = d;
                            best = n;
                        }
                    }
                }
        return best;
    }

    const NavigationEdge* NavigationGraph::edge(std::uint32_t from, std::uint32_t to) const
    {
        if (from >= nodes_.size())
            return nullptr;
        const auto& n = nodes_[from];
        for (auto e = n.first; e < n.first + n.count; ++e)
            if (edges_[e].to == to)
                return &edges_[e];
        return nullptr;
    }

    bool NavigationGraph::route(std::uint32_t from, std::uint32_t to, std::vector<std::uint32_t>& path,
                                const std::unordered_set<std::uint32_t>* blocked) const
    {
        path.clear();
        if (from >= nodes_.size() || to >= nodes_.size() || nodes_[from].component != nodes_[to].component)
            return false;
        const auto goal = nodes_[to].position;
        std::vector<float> cost(nodes_.size(), std::numeric_limits<float>::infinity());
        std::vector<std::uint32_t> parent(nodes_.size(), UINT32_MAX);
        std::vector<bool> closed(nodes_.size());
        using Entry = std::pair<float, std::uint32_t>;
        std::priority_queue<Entry, std::vector<Entry>, std::greater<>> open;
        cost[from] = 0;
        open.push({horizontal(nodes_[from].position, goal), from});
        while (!open.empty())
        {
            const auto current = open.top().second;
            open.pop();
            if (closed[current])
                continue;
            closed[current] = true;
            if (current == to)
            {
                for (auto n = to; n != UINT32_MAX; n = parent[n])
                    path.push_back(n);
                std::reverse(path.begin(), path.end());
                return true;
            }
            const auto& node = nodes_[current];
            for (auto e = node.first; e < node.first + node.count; ++e)
            {
                const auto& edge = edges_[e];
                const float next = cost[current] + edge.cost;
                if (closed[edge.to] || next >= cost[edge.to] || (blocked && blocked->count(e)))
                    continue;
                cost[edge.to] = next;
                parent[edge.to] = current;
                open.push({next + horizontal(nodes_[edge.to].position, goal), edge.to});
            }
        }
        return false;
    }
} // namespace OpenBlood2
