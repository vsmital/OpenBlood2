#include "../brush_fixture.h"
#include "engine/navigation.h"
#include <iostream>
using namespace OpenBlood2;
#define CHECK(x)                                                                                                       \
    do                                                                                                                 \
    {                                                                                                                  \
        if (!(x))                                                                                                      \
        {                                                                                                              \
            std::cerr << __LINE__ << ": " #x " " << error << '\n';                                                     \
            return false;                                                                                              \
        }                                                                                                              \
    } while (false)
namespace
{
    void append(WorldModel& into, const WorldModel& from)
    {
        const auto points = std::uint16_t(into.points.size());
        const auto surfaces = std::uint32_t(into.surfaces.size());
        const auto planes = std::uint32_t(into.planes.size());
        into.points.insert(into.points.end(), from.points.begin(), from.points.end());
        into.planes.insert(into.planes.end(), from.planes.begin(), from.planes.end());
        for (auto surface : from.surfaces)
        {
            surface.plane += planes;
            surface.flags = 1; // SURF_SOLID
            into.surfaces.push_back(surface);
        }
        for (auto polygon : from.polygons)
        {
            polygon.surface += surfaces;
            for (auto& p : polygon.points)
                p = std::uint16_t(p + points);
            into.polygons.push_back(polygon);
        }
    }
    // A floor, a step (16 <= the 20.5 stair rule), a ledge 34 above the step
    // (jump up, drop down) and a 300-unit tower that can only be left.
    WorldModel arena()
    {
        WorldModel model;
        model.name = "arena";
        append(model, test_brush::box("floor", {-512, -20, -256}, {512, 0, 256}));
        append(model, test_brush::box("step", {100, 0, -256}, {200, 16, 256}));
        append(model, test_brush::box("ledge", {200, 0, -256}, {300, 50, 256}));
        append(model, test_brush::box("tower", {-400, 0, -100}, {-300, 300, 100}));
        return model;
    }
    std::uint32_t node_near(const NavigationGraph& graph, DVector at)
    {
        std::uint32_t best = UINT32_MAX;
        float distance = 1e9f;
        for (std::uint32_t i = 0; i < graph.nodes().size(); ++i)
        {
            const auto& p = graph.nodes()[i].position;
            const float d = std::hypot(p.x - at.x, p.z - at.z) + std::abs(p.y - at.y);
            if (d < distance)
            {
                distance = d;
                best = i;
            }
        }
        return best;
    }
    bool run()
    {
        std::string error;
        CollisionWorld world;
        CHECK(world.build(arena(), error));
        NavigationAgent agent;
        agent.half = {16, 41, 16};
        agent.step = 20.5f;
        agent.jump = 60;
        agent.gravity = 2000;
        agent.jump_speed = 600;
        agent.run = 300;
        NavigationGraph graph;
        CHECK(graph.build(world, agent, error));
        const auto& report = graph.report();
        CHECK(graph.nodes().size() > 100 && report.walks > 0 && report.jumps > 0 && report.drops > 0);
        CHECK(graph.revision() == world.revision());

        const auto floor = node_near(graph, {0, 41, 0}), step = node_near(graph, {150, 57, 0});
        const auto ledge = node_near(graph, {260, 91, 0}), tower = node_near(graph, {-350, 341, 0});
        CHECK(std::abs(graph.nodes()[floor].position.y - 41) < 1 && std::abs(graph.nodes()[step].position.y - 57) < 1);
        CHECK(std::abs(graph.nodes()[ledge].position.y - 91) < 1 &&
              std::abs(graph.nodes()[tower].position.y - 341) < 1);
        CHECK(graph.nearest(graph.nodes()[ledge].position) == ledge);
        CHECK(graph.nearest({0, 5000, 0}) == UINT32_MAX);
        // near(): nearest()'s candidates, closest first.
        {
            std::vector<std::uint32_t> around;
            const DVector at{7, 45, -11};
            graph.near(at, around);
            CHECK(!around.empty() && std::find(around.begin(), around.end(), graph.nearest(at)) != around.end());
            const auto d = [&](std::uint32_t n)
            {
                const auto& p = graph.nodes()[n].position;
                return std::hypot(p.x - at.x, p.z - at.z) + std::abs(p.y - at.y);
            };
            for (std::size_t i = 1; i < around.size(); ++i)
                CHECK(d(around[i - 1]) <= d(around[i]));
            graph.near({0, 5000, 0}, around);
            CHECK(around.empty());
        }

        // Up the step by walking, up the ledge only by jumping.
        std::vector<std::uint32_t> path;
        CHECK(graph.route(floor, step, path) && path.front() == floor && path.back() == step);
        for (std::size_t i = 1; i < path.size(); ++i)
            CHECK(graph.edge(path[i - 1], path[i]) && graph.edge(path[i - 1], path[i])->kind == NavigationLink::Walk);
        CHECK(graph.route(floor, ledge, path));
        bool jumped = false;
        for (std::size_t i = 1; i < path.size(); ++i)
            jumped = jumped || graph.edge(path[i - 1], path[i])->kind == NavigationLink::Jump;
        CHECK(jumped);
        // Down from the ledge without a jump.
        CHECK(graph.route(ledge, floor, path));
        for (std::size_t i = 1; i < path.size(); ++i)
            CHECK(graph.edge(path[i - 1], path[i])->kind != NavigationLink::Jump);
        // The tower top drops to the floor but is unreachable from it.
        CHECK(graph.nodes()[tower].component == graph.nodes()[floor].component);
        CHECK(graph.route(tower, floor, path) && !graph.route(floor, tower, path) && path.empty());

        // Without a jump the ledge is unreachable; a drop limit below 300 isolates the tower.
        auto grounded = agent;
        grounded.jump = 0;
        grounded.drop = 200;
        NavigationGraph walker;
        CHECK(walker.build(world, grounded, error) && walker.report().jumps == 0);
        CHECK(!walker.route(node_near(walker, {0, 41, 0}), node_near(walker, {260, 91, 0}), path));
        CHECK(walker.nodes()[node_near(walker, {-350, 341, 0})].component !=
              walker.nodes()[node_near(walker, {0, 41, 0})].component);

        // Deterministic for the same geometry and agent.
        NavigationGraph again;
        CHECK(again.build(world, agent, error) && again.nodes().size() == graph.nodes().size() &&
              again.edges().size() == graph.edges().size());
        for (std::size_t i = 0; i < graph.nodes().size(); ++i)
            CHECK(again.nodes()[i].position.x == graph.nodes()[i].position.x &&
                  again.nodes()[i].position.y == graph.nodes()[i].position.y &&
                  again.nodes()[i].first == graph.nodes()[i].first && again.nodes()[i].count == graph.nodes()[i].count);
        for (std::size_t i = 0; i < graph.edges().size(); ++i)
            CHECK(again.edges()[i].to == graph.edges()[i].to && again.edges()[i].kind == graph.edges()[i].kind);

        // Bounded: an exceeded limit or an invalid agent keeps no partial graph.
        NavigationLimits tiny;
        tiny.nodes = 10;
        CHECK(!again.build(world, agent, error, tiny) && again.empty() && !error.empty());
        tiny = {};
        tiny.probes = 100;
        CHECK(!again.build(world, agent, error, tiny) && again.empty());
        auto invalid = agent;
        invalid.half.x = std::nanf("");
        CHECK(!again.build(world, invalid, error) && again.empty());
        CHECK(!again.build(CollisionWorld{}, agent, error));

        // Runtime links: a lift from the floor to the tower top makes it routable;
        // invalid links (wrong kind, too cheap, out of range) change nothing.
        {
            NavigationGraph lifted = graph;
            const auto bottom = node_near(lifted, {-250, 41, 0}), top = node_near(lifted, {-350, 341, 0});
            CHECK(!lifted.route(bottom, top, path));
            const float span =
                std::hypot(lifted.nodes()[top].position.x - lifted.nodes()[bottom].position.x,
                           lifted.nodes()[top].position.z - lifted.nodes()[bottom].position.z);
            const auto edges_before = lifted.edges().size();
            const std::array<NavigationLinkSpec, 1> walk{{{bottom, top, NavigationLink::Walk, span + 500}}};
            const std::array<NavigationLinkSpec, 1> cheap{{{bottom, top, NavigationLink::Lift, span * .5f}}};
            const std::array<NavigationLinkSpec, 1> outside{
                {{bottom, std::uint32_t(lifted.nodes().size()), NavigationLink::Lift, 1000}}};
            CHECK(!lifted.add_links(walk, error) && !lifted.add_links(cheap, error) &&
                  !lifted.add_links(outside, error) && lifted.edges().size() == edges_before);
            const std::array<NavigationLinkSpec, 1> lift{{{bottom, top, NavigationLink::Lift, span + 500}}};
            CHECK(lifted.add_links(lift, error) && lifted.edges().size() == edges_before + 1);
            CHECK(lifted.route(bottom, top, path) && path.size() == 2 && lifted.edge(bottom, top) &&
                  lifted.edge(bottom, top)->kind == NavigationLink::Lift);
            // Every generated edge survives the regrouping.
            for (std::uint32_t i = 0; i < graph.nodes().size(); ++i)
                for (auto e = graph.nodes()[i].first; e < graph.nodes()[i].first + graph.nodes()[i].count; ++e)
                    CHECK(lifted.edge(i, graph.edges()[e].to));
        }

        // Fixed floors (generator 2): a 30-unit platform the sweep collides with gets
        // nodes on its top only when its triangles are given as floors, and it is
        // joined to the floor (jump up, drop down) like primary geometry.
        {
            auto scene_model = arena();
            append(scene_model, test_brush::box("platform", {-250, 0, 150}, {-150, 30, 250}));
            CollisionWorld scene;
            CHECK(scene.build(scene_model, error));
            const NavigationSweep sweep = [&](DVector from, DVector to, DVector half, CollisionHit& hit)
            { return scene.sweep(from, to, half, hit, .01, StartOverlap::Leave); };
            const std::array<std::array<DVector, 3>, 2> top{{{DVector{-250, 30, 150}, {-250, 30, 250}, {-150, 30, 250}},
                                                             {DVector{-250, 30, 150}, {-150, 30, 250}, {-150, 30, 150}}}};
            const DVector on_top{-200, 71, 200};
            NavigationGraph bare, floored;
            CHECK(bare.build(world, agent, error, {}, sweep));
            CHECK(std::abs(bare.nodes()[node_near(bare, on_top)].position.y - 71) > 1);
            CHECK(floored.build(world, agent, error, {}, sweep, top));
            const auto platform = node_near(floored, on_top);
            CHECK(std::abs(floored.nodes()[platform].position.y - 71) < 1);
            const auto ground = node_near(floored, {0, 41, 0});
            CHECK(floored.route(ground, platform, path) && floored.route(platform, ground, path));
            const std::array<std::array<DVector, 3>, 1> invalid_floor{
                {{DVector{std::nanf(""), 0, 0}, {0, 0, 1}, {1, 0, 0}}}};
            CHECK(!floored.build(world, agent, error, {}, sweep, invalid_floor) && floored.empty());
        }

        // Cache images: an exact round trip under the inputs' key, keys that follow
        // every input, and refusal of foreign or damaged images (no partial graph).
        const auto key = navigation_key(world, agent).finish();
        CHECK(navigation_key(world, agent).finish() == key);
        auto moved = agent;
        moved.jump += 1;
        CHECK(navigation_key(world, moved).finish() != key);
        NavigationLimits fewer;
        fewer.nodes -= 1;
        CHECK(navigation_key(world, agent, fewer).finish() != key);
        CollisionWorld other;
        auto shifted = arena();
        shifted.points[0].y += 1;
        CHECK(other.build(shifted, error) && navigation_key(other, agent).finish() != key);
        const auto image = graph.serialize(key);
        CHECK(image.size() <= NavigationGraph::image_limit());
        NavigationGraph loaded;
        CHECK(loaded.deserialize(image, key, world.revision(), error) && loaded.loaded() && !graph.loaded());
        CHECK(loaded.nodes().size() == graph.nodes().size() && loaded.edges().size() == graph.edges().size() &&
              loaded.revision() == graph.revision() && loaded.agent().half.y == graph.agent().half.y && loaded.agent().jump == graph.agent().jump &&
              loaded.report().walks == graph.report().walks && loaded.report().seconds == graph.report().seconds);
        for (std::size_t i = 0; i < graph.nodes().size(); ++i)
        {
            const auto &a = loaded.nodes()[i], &b = graph.nodes()[i];
            CHECK(a.position.x == b.position.x && a.position.y == b.position.y && a.position.z == b.position.z &&
                  a.first == b.first && a.count == b.count && a.component == b.component && a.cell_x == b.cell_x &&
                  a.cell_z == b.cell_z);
            CHECK(loaded.nearest(b.position) == graph.nearest(b.position));
        }
        for (std::size_t i = 0; i < graph.edges().size(); ++i)
            CHECK(loaded.edges()[i].to == graph.edges()[i].to && loaded.edges()[i].kind == graph.edges()[i].kind &&
                  loaded.edges()[i].cost == graph.edges()[i].cost);
        std::vector<std::uint32_t> cached_path, built_path;
        CHECK(loaded.route(0, std::uint32_t(graph.nodes().size() - 1), cached_path) ==
                  graph.route(0, std::uint32_t(graph.nodes().size() - 1), built_path) &&
              cached_path == built_path);
        CHECK(loaded.serialize(key) == image);
        auto refused = [&](std::vector<std::uint8_t> bytes, const Sha256Digest& with)
        {
            NavigationGraph g;
            g.deserialize(image, key, 1, error); // Non-empty before the refusal.
            return !g.deserialize(bytes, with, 1, error) && g.empty() && !g.loaded() && !error.empty();
        };
        CHECK(refused(image, navigation_key(world, moved).finish()));
        CHECK(refused({image.begin(), image.end() - 1}, key));
        auto extra = image;
        extra.push_back(0);
        CHECK(refused(extra, key));
        auto magic = image;
        magic[0] ^= 1;
        CHECK(refused(magic, key));
        auto format = image;
        format[4] += 1;
        CHECK(refused(format, key));
        // The last edge's target, then its kind, out of range.
        auto target = image;
        const std::size_t last_edge = image.size() - 9;
        target[last_edge + 3] = 0xff;
        CHECK(refused(target, key));
        auto kind = image;
        kind[last_edge + 4] = 3;
        CHECK(refused(kind, key));
        // The first node's edge range no longer starts at zero.
        const std::size_t first_node = image.size() - graph.edges().size() * 9 - graph.nodes().size() * 32;
        auto range = image;
        range[first_node + 12] = 1;
        CHECK(refused(range, key));
        // The first node's cell no longer matches its position.
        auto cell = image;
        cell[first_node + 24] ^= 1;
        CHECK(refused(cell, key));
        NavigationLimits small;
        small.nodes = graph.nodes().size() - 1;
        CHECK(!loaded.deserialize(image, key, 1, error, small) && loaded.empty());
        std::cout << "Bot navigation cache: " << image.size()
                  << " byte image round trip, input keys and damaged-image refusals passed\n";
        std::cout << "Bot navigation: " << graph.nodes().size() << " nodes, " << graph.edges().size() << " edges ("
                  << report.walks << " walk, " << report.jumps << " jump, " << report.drops << " drop), "
                  << report.components << " components; routes, jump/drop classes, determinism and limits passed\n";
        return true;
    }
} // namespace
int main()
{
    return run() ? 0 : 1;
}
