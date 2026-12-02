#include "engine/world_model.h"
#include "engine/shape_collision.h"
#include <algorithm>
namespace OpenBlood2
{
    DVector object_bounds_center(const ObjectRecord& object)
    {
        return shape_bounds_center(object.state.m_Pos,
                                   (object.world_model ? object.world_model : object.container()).get());
    }
    bool sweep_object_disjoint(const ObjectRecord& object, DVector from, DVector to, DVector half)
    {
        // A full unit of padding dwarfs every narrowphase tolerance (1e-6 SAT
        // intervals, .001 containment), so a rejected object can never touch,
        // overlap or depart. Plain float arithmetic keeps this cheap: it runs for
        // every object in every scene sweep and touch scan.
        constexpr float margin = 1;
        const auto* shape = (object.world_model ? object.world_model : object.container()).get();
        const auto& position = object.state.m_Pos;
        const bool box = !shape || (object.state.m_Flags & FLAG_BOXPHYSICS);
        DVector low, high;
        if (box)
        {
            // sweep_box's operands (shape_bounds_center's operations, in order).
            const DVector center =
                shape ? DVector{(shape->min.x + shape->max.x) * .5f + (position.x - shape->origin.x),
                                (shape->min.y + shape->max.y) * .5f + (position.y - shape->origin.y),
                                (shape->min.z + shape->max.z) * .5f + (position.z - shape->origin.z)}
                      : position;
            const auto& d = object.dimensions;
            low = {center.x - d.x, center.y - d.y, center.z - d.z};
            high = {center.x + d.x, center.y + d.y, center.z + d.z};
            // Invalid operands stay with the exact query, which reports them.
            if (!physics_vector(center) || !physics_vector(d) || d.x < 0 || d.y < 0 || d.z < 0)
                return false;
        }
        else
        {
            // ContainerShape bounds enclose every boundary triangle and the containment
            // test; sweep_shape queries them displaced by position - origin. Keep the
            // domain-edge segment clipping path with the exact query.
            const DVector offset{position.x - shape->origin.x, position.y - shape->origin.y,
                                 position.z - shape->origin.z};
            if (!physics_vector(offset) || !physics_vector({from.x - offset.x, from.y - offset.y, from.z - offset.z}) ||
                !physics_vector({to.x - offset.x, to.y - offset.y, to.z - offset.z}))
                return false;
            low = {shape->min.x + offset.x, shape->min.y + offset.y, shape->min.z + offset.z};
            high = {shape->max.x + offset.x, shape->max.y + offset.y, shape->max.z + offset.z};
        }
        if (!physics_vector(from) || !physics_vector(to) || !physics_vector(half) || half.x < 0 || half.y < 0 ||
            half.z < 0 || !physics_vector(position) || !physics_vector(low) || !physics_vector(high))
            return false;
        return std::max(from.x, to.x) + half.x + margin < low.x || std::min(from.x, to.x) - half.x - margin > high.x ||
               std::max(from.y, to.y) + half.y + margin < low.y || std::min(from.y, to.y) - half.y - margin > high.y ||
               std::max(from.z, to.z) + half.z + margin < low.z || std::min(from.z, to.z) - half.z - margin > high.z;
    }
    CollisionQuery sweep_object(const ObjectRecord& object, DVector from, DVector to, DVector half, CollisionHit& hit,
                                double allowed_penetration, StartOverlap start)
    {
        if (sweep_object_disjoint(object, from, to, half))
        {
            hit = {};
            return CollisionQuery::Miss;
        }
        return sweep_shape((object.world_model ? object.world_model : object.container()).get(),
                           object.state.m_Flags & FLAG_BOXPHYSICS, object.state.m_Pos, object.dimensions, from, to,
                           half, hit, allowed_penetration, start);
    }
} // namespace OpenBlood2
