#pragma once
#include "engine/container.h"
#include "engine/objects.h"

namespace OpenBlood2
{
    DVector object_bounds_center(const ObjectRecord&);
    // True only when sweep_object would certainly report a Miss with no departure:
    // all inputs are valid and the swept box's padded bounds are disjoint from the
    // object's collision bounds. Invalid or borderline inputs return false, so the
    // exact query still decides them.
    bool sweep_object_disjoint(const ObjectRecord&, DVector from, DVector to, DVector half);
    CollisionQuery sweep_object(const ObjectRecord&, DVector from, DVector to, DVector half, CollisionHit&,
                                double allowed_penetration = 0, StartOverlap start = StartOverlap::Block);
} // namespace OpenBlood2
