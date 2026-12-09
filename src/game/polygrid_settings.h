#pragma once
#include "game/legacy/basedefs_de.h"
#include <array>
#include <cmath>
#include <string>
namespace OpenBlood2
{
    // Original CPolyGridFX creation values (VolumeBrush surfaces). Header-only so the
    // network codec can validate network descriptors without the game library.
    struct PolyGridSettings
    {
        DVector dims{32, 32, 0}, color1{50, 50, 200}, color2{0, 0, 220};
        std::array<float, 2> scale_min{15, 15}, scale_max{15, 15}, duration{10, 10}, pan{10, 10};
        float alpha = .7f;
        unsigned polies = 160, plasma = 1;
        std::array<unsigned, 4> rates{50, 10, 30, 20};
        std::string sprite;
    };
    inline bool valid_polygrid(const PolyGridSettings& s)
    {
        // Finite and inside the 1e7 physics domain (engine physics_vector).
        const auto vector = [](DVector v)
        { return std::abs(v.x) <= 1e7f && std::abs(v.y) <= 1e7f && std::abs(v.z) <= 1e7f; };
        const auto color = [&](DVector v)
        { return vector(v) && v.x >= 0 && v.y >= 0 && v.z >= 0 && v.x <= 255 && v.y <= 255 && v.z <= 255; };
        if (!vector(s.dims) || s.dims.x < 0 || s.dims.z < 0 || s.dims.y < 0 || !color(s.color1) || !color(s.color2) ||
            !std::isfinite(s.alpha) || s.alpha < 0 || s.alpha > 1 || s.polies < 4 || s.plasma > 1 ||
            s.sprite.size() > 499 || s.sprite.find('\0') != std::string::npos)
            return false;
        for (unsigned i = 0; i < 2; ++i)
            if (!std::isfinite(s.scale_min[i]) || !std::isfinite(s.scale_max[i]) || !std::isfinite(s.duration[i]) ||
                !std::isfinite(s.pan[i]) || std::abs(s.pan[i]) > 1000000 || s.scale_min[i] <= 0 ||
                s.scale_max[i] < s.scale_min[i] || s.scale_max[i] > 1000000 || std::abs(s.duration[i]) > 1000000)
                return false;
        for (auto rate : s.rates)
            if (rate > 255)
                return false;
        return true;
    }
    inline bool same_polygrid(const PolyGridSettings& a, const PolyGridSettings& b)
    {
        const auto same = [](DVector x, DVector y) { return x.x == y.x && x.y == y.y && x.z == y.z; };
        return same(a.dims, b.dims) && same(a.color1, b.color1) && same(a.color2, b.color2) &&
               a.scale_min == b.scale_min && a.scale_max == b.scale_max && a.duration == b.duration && a.pan == b.pan &&
               a.alpha == b.alpha && a.polies == b.polies && a.plasma == b.plasma && a.rates == b.rates &&
               a.sprite == b.sprite;
    }
} // namespace OpenBlood2
