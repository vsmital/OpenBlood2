#pragma once
#include "engine/body_placement.h"
#include "engine/world.h"
#include <array>
#include <cmath>

namespace OpenBlood2
{
    struct CollisionHit
    {
        double fraction = 1;
        DVector normal{}, point{};
        std::uint32_t polygon = UINT32_MAX;
        HOBJECT object = nullptr;
        bool start_solid = false;
        // A start overlap within the caller's allowed penetration, reported as a
        // fraction-zero contact because the motion would go deeper.
        bool allowed_overlap = false;
        double penetration = 0;
        std::uint16_t texture_flags = 0;
        // Initially overlapped faces ignored under StartOverlap::Leave/LeaveOrSlide.
        std::uint32_t departed = 0;
    };
    // Start overlaps deeper than any allowed penetration. Block: start_solid.
    // Leave: an overlapped face does not block a nonzero displacement leaving it
    // (outward normal . delta > 0). LeaveOrSlide: nor one sliding along it (>= 0).
    // The outward normal is the triangle winding, oriented to its plane at build.
    // Zero-length queries and deeper moves still block.
    enum class StartOverlap
    {
        Block,
        Leave,
        LeaveOrSlide
    };
    // A read-only copy of one indexed triangle, wound toward its plane's empty side.
    struct CollisionTriangle
    {
        std::array<DVector, 3> points{};
        std::uint32_t polygon = UINT32_MAX;
        std::uint16_t texture_flags = 0;
    };
    enum class CollisionQuery
    {
        Invalid,
        Miss,
        Hit
    };
    struct CollisionWork
    {
        std::uint64_t node_tests = 0, node_rejections = 0;
        std::uint64_t triangle_bounds_tests = 0, triangle_rejections = 0, triangle_tests = 0;
    };
    // Continuous axis-aligned box/triangle queries against the primary DAT model.
    // Dynamic world-model transforms, stair stepping and BSP contents are not
    // inferred here. The caller can inspect precisely which geometry is indexed.
    class CollisionWorld
    {
      public:
        bool build(const WorldModel& model, std::string& error);
        bool transform(DRotation, DVector origin, DVector destination);
        void clear()
        {
            revise();
            triangles_.clear();
            nodes_.clear();
            work_ = {};
        }
        // allowed_penetration > 0 tolerates a start overlap up to that depth:
        // motion leaving or parallel to it is free, deeper motion stops at zero.
        // A StartOverlap other than Block also frees deeper overlaps as described above.
        CollisionQuery sweep(DVector from, DVector to, DVector half, CollisionHit& hit, double allowed_penetration = 0,
                             StartOverlap start = StartOverlap::Block) const;
        BodyPlacement place_body(DVector anchor, DVector anchor_half, DVector requested, DVector half) const;
        // Geometry identity survives copies and changes before any build/transform/clear.
        // Query diagnostics do not invalidate a local collision replica.
        std::uint64_t revision() const
        {
            return revision_;
        }
        std::size_t triangles() const
        {
            return triangles_.size();
        }
        std::size_t nodes() const
        {
            return nodes_.size();
        }
        CollisionTriangle triangle(std::size_t index) const
        {
            const auto& t = triangles_.at(index);
            return {t.points, t.polygon, t.texture_flags};
        }
        // Diagnostic work since build/clear, including body-placement queries.
        // Like the collision index's transforms, access is simulation-thread only.
        const CollisionWork& work() const
        {
            return work_;
        }

      private:
        void revise();
        std::uint64_t revision_ = 0;
        struct Triangle
        {
            std::array<DVector, 3> points;
            DVector min, max;
            std::uint32_t polygon;
            std::uint16_t texture_flags = 0;
        };
        struct Node
        {
            DVector min, max;
            std::uint32_t begin = 0, end = 0, left = 0, right = 0;
        };
        std::vector<Triangle> triangles_;
        std::vector<Node> nodes_;
        mutable CollisionWork work_;
        std::uint32_t partition(std::uint32_t begin, std::uint32_t end);
        void query(std::uint32_t node, DVector from, DVector to, DVector half, CollisionHit& hit, bool& found,
                   const PlacementAnchor* anchor = nullptr, const Triangle** selected = nullptr,
                   double allowed_penetration = 0, StartOverlap start = StartOverlap::Block,
                   std::uint32_t* departed = nullptr) const;
    };
    // Repeats of an identical primary-world sweep (a body resting on the floor re-sweeps
    // the same tiny gravity step every substep) return the stored result. The key is
    // every input bit plus the world's identity and geometry revision, and the sweep is
    // a pure function of them, so a hit equals a fresh query (only CollisionWork, a
    // diagnostic, counts less work). Direct-mapped and bounded; misses just replace.
    class SweepMemo
    {
      public:
        CollisionQuery sweep(const CollisionWorld&, DVector from, DVector to, DVector half, CollisionHit& hit,
                             double allowed_penetration = 0, StartOverlap start = StartOverlap::Block);
        void clear()
        {
            entries_.clear();
        }
        std::uint64_t hits = 0, misses = 0;

      private:
        struct Entry
        {
            const CollisionWorld* world = nullptr;
            std::uint64_t revision = 0;
            std::array<std::uint32_t, 12> key{};
            CollisionQuery result = CollisionQuery::Invalid;
            CollisionHit hit;
        };
        static constexpr std::size_t size = 1024;
        std::vector<Entry> entries_; // Allocated on first use.
    };
    DVector rotate_vector(DVector, DRotation);
    DRotation multiply_rotation(DRotation, DRotation);
    DRotation inverse_rotation(DRotation);
    inline bool physics_vector(DVector v)
    {
        // Finite and inside the 1e7 domain. Every comparison with NaN is false and
        // infinities exceed the bound, so the ordered comparisons alone decide it
        // (MSVC lowers std::isfinite to a library call on every physics query).
        return std::abs(v.x) <= 1e7f && std::abs(v.y) <= 1e7f && std::abs(v.z) <= 1e7f;
    }
    CollisionQuery sweep_box(DVector from, DVector to, DVector half, DVector center, DVector other_half,
                             CollisionHit& hit, double allowed_penetration = 0);
    DVector vector_add(DVector a, DVector b);
    DVector vector_subtract(DVector a, DVector b);
    DVector vector_scale(DVector a, float scale);
    float vector_dot(DVector a, DVector b);
} // namespace OpenBlood2
