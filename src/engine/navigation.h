#pragma once
#include "engine/collision.h"
#include "engine/sha256.h"
#include <array>
#include <cstdint>
#include <functional>
#include <span>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace OpenBlood2
{
    // The body a graph is built for: half extents (LithTech dimensions), the
    // stair rule's step (half the height, like ClientCollisionWorld::predict),
    // the reachable jump rise (jump_speed^2 / 2g) and the longest accepted drop.
    // Spacing 0 selects max(32, body width).
    // With gravity, jump_speed and run (the running land speed) set, jump and drop
    // edges must also survive a 60 Hz flight of the body: CMoveMgr's jump impulse,
    // gravity, source drag 15 and full air control steering toward the target.
    struct NavigationAgent
    {
        DVector half{};
        float step = 0, jump = 0, drop = 320, spacing = 0;
        float gravity = 0, jump_speed = 0, run = 0;
        bool operator==(const NavigationAgent&) const = default;
    };
    using NavigationSweep = std::function<CollisionQuery(DVector from, DVector to, DVector half, CollisionHit&)>;
    struct NavigationLimits
    {
        // Community maps reach 744,000 nodes and 12.7M probes (2014 megapack, bbhelltechnotronic).
        std::size_t nodes = 1 << 20, edges = 8 << 20;
        std::uint64_t probes = 32000000;
    };
    enum class NavigationLink : std::uint8_t
    {
        Walk,  // Level, ramp or stair-step travel; usable both ways if both edges exist.
        Drop,  // A one-way fall deeper than the step and no deeper than the agent's drop.
        Jump,  // A rise above the step that the agent's jump clears.
        Lift,  // Runtime only (add_links): a mover the agent rides. Never generated or cached.
        Ladder // Runtime only (add_links): a ladder volume the agent climbs or descends.
    };
    // A link added after generation (add_links): kind and cost (at least the
    // endpoints' horizontal distance, so route's heuristic stays admissible).
    struct NavigationLinkSpec
    {
        std::uint32_t from = 0, to = 0;
        NavigationLink kind = NavigationLink::Lift;
        float cost = 0;
    };
    // A standing body center on walkable primary-world ground.
    struct NavigationNode
    {
        DVector position{};
        std::uint32_t first = 0, count = 0; // Outgoing edges.
        std::uint32_t component = 0;
        std::int32_t cell_x = 0, cell_z = 0;
    };
    struct NavigationEdge
    {
        std::uint32_t to = 0;
        NavigationLink kind = NavigationLink::Walk;
        float cost = 0;
    };
    struct NavigationReport
    {
        std::uint64_t walkable_triangles = 0, candidates = 0, rejected_standing = 0, probes = 0;
        std::uint64_t walks = 0, drops = 0, jumps = 0, components = 0, largest_component = 0;
        double seconds = 0;
    };
    // A waypoint graph generated from the primary collision world and optional fixed
    // floor triangles (no moving models, containers or objects). Nodes sample walkable triangles on a grid;
    // every edge is a box sweep of the agent's body with the player's stair rule.
    // Generation is deterministic for the same geometry and agent and bounded by
    // NavigationLimits (exceeding one fails; no partial graph is kept).
    class NavigationGraph
    {
      public:
        // `sweep` replaces the primary-world body sweep (StartOverlap::Leave, .01 allowed)
        // when given, e.g. to add static world-model obstacles. `floors` adds world-space
        // triangles sampled like the primary world's walkable ones (generator 2: fixed
        // world models the sweep also collides with); every node still stands where the
        // sweep puts a body.
        bool build(const CollisionWorld&, const NavigationAgent&, std::string& error,
                   const NavigationLimits& limits = {}, const NavigationSweep& sweep = {},
                   std::span<const std::array<DVector, 3>> floors = {});
        void clear();
        bool empty() const
        {
            return nodes_.empty();
        }
        const std::vector<NavigationNode>& nodes() const
        {
            return nodes_;
        }
        const std::vector<NavigationEdge>& edges() const
        {
            return edges_;
        }
        const NavigationAgent& agent() const
        {
            return agent_;
        }
        const NavigationReport& report() const
        {
            return report_;
        }
        // Grid spacing between node samples (0 when empty).
        float spacing() const
        {
            return spacing_;
        }
        // Collision revision the graph was generated from (0 when empty).
        std::uint64_t revision() const
        {
            return revision_;
        }
        // The closest node to a body center within one cell and one body height,
        // UINT32_MAX when none.
        std::uint32_t nearest(DVector position) const;
        // Every node nearest() could return (two cells around, same height window),
        // closest first (ties by index). Callers that must reach the node pick the
        // first one their own sweep reaches: the nearest can stand behind a wall.
        void near(DVector position, std::vector<std::uint32_t>& out) const;
        // A* over edge costs; `path` receives node indices from `from` to `to`
        // inclusive. False when unreachable or invalid.
        // Edges listed in `blocked` (indices into edges()) are skipped.
        bool route(std::uint32_t from, std::uint32_t to, std::vector<std::uint32_t>& path,
                   const std::unordered_set<std::uint32_t>* blocked = nullptr) const;
        // Appends runtime links (Lift or Ladder, at most 1024) to a built or loaded graph:
        // edges are regrouped by source node, so edge indices change, and weak
        // components are recomputed. All or nothing. A graph with added links is
        // not serialized (its cache image is the generated graph).
        bool add_links(std::span<const NavigationLinkSpec>, std::string& error);
        // Outgoing edge from `from` to `to`, nullptr when absent.
        const NavigationEdge* edge(std::uint32_t from, std::uint32_t to) const;

        // Cache image of a built graph, stamped with the key of its inputs
        // (navigation_key). Little-endian, independent of host layout.
        std::vector<std::uint8_t> serialize(const Sha256Digest& key) const;
        // Replaces the graph with a cache image only when it carries `key` and the
        // current format, stays within `limits` and is internally consistent (edge
        // ranges contiguous, targets/components in range, finite positions and
        // costs). `revision` stamps the loaded graph like build's collision
        // revision. Any refusal leaves the graph empty.
        bool deserialize(std::span<const std::uint8_t> image, const Sha256Digest& key, std::uint64_t revision,
                         std::string& error, const NavigationLimits& limits = {});
        // The largest image deserialize accepts under `limits`.
        static std::uint64_t image_limit(const NavigationLimits& limits = {});
        // True when the graph came from a cache image rather than build.
        bool loaded() const
        {
            return loaded_;
        }

      private:
        std::vector<NavigationNode> nodes_;
        std::vector<NavigationEdge> edges_;
        std::unordered_map<std::uint64_t, std::vector<std::uint32_t>> cells_;
        NavigationAgent agent_;
        NavigationReport report_;
        std::uint64_t revision_ = 0;
        float spacing_ = 0;
        DVector origin_{};
        bool loaded_ = false;
    };
    // Generator revision: part of every cache key. Raise it whenever build's output
    // for the same inputs changes, so older cache files are never reused.
    // 2 (2026-12-03): nodes also sample fixed world-model floors.
    inline constexpr std::uint32_t navigation_generator_version = 2;
    // Starts a cache key over everything build reads: the generator version, the
    // agent, the limits and every primary triangle (points, polygon, flags) in
    // index order. Callers add their sweep's and floors' extra inputs (static obstacles) with
    // navigation_hash before finishing it.
    Sha256 navigation_key(const CollisionWorld&, const NavigationAgent&, const NavigationLimits& = {});
    void navigation_hash(Sha256&, std::uint64_t);
    void navigation_hash(Sha256&, float);
    void navigation_hash(Sha256&, DVector);
} // namespace OpenBlood2
