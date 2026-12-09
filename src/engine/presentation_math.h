#pragma once
#include "engine/collision.h"

// Inline copies of the shared vector helpers for presentation-only hot loops
// (sprite batching). The shared helpers stay out of line on purpose: client
// prediction must match the server bit for bit. These copies perform the same
// operations in the same order, one per statement, so no compiler can contract
// them differently from the out-of-line versions; the presentation math tests
// check that they are bit-identical to rotate_vector and vector_add.
namespace OpenBlood2::presentation
{
    inline DVector add(DVector a, DVector b)
    {
        return {a.x + b.x, a.y + b.y, a.z + b.z};
    }
    inline DVector subtract(DVector a, DVector b)
    {
        return {a.x - b.x, a.y - b.y, a.z - b.z};
    }
    inline DVector scale(DVector a, float s)
    {
        return {a.x * s, a.y * s, a.z * s};
    }
    inline DVector cross(DVector a, DVector b)
    {
        return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
    }
    // rotate_vector: v + 2 * (q x (q x v + v * w)).
    inline DVector rotate(DVector v, DRotation q)
    {
        const DVector inner = add(cross(q.m_Vec, v), scale(v, q.m_Spin));
        const DVector outer = cross(q.m_Vec, inner);
        return add(v, scale(outer, 2));
    }
} // namespace OpenBlood2::presentation
