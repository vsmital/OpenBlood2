#pragma once
#include "game/polygrid_settings.h"
#include "net/codec.h"
namespace OpenBlood2::Net
{
    inline void write_polygrid(Writer& w, const PolyGridSettings& s)
    {
        for (auto v : {s.dims, s.color1, s.color2})
        {
            w.f32(v.x);
            w.f32(v.y);
            w.f32(v.z);
        }
        for (const auto* pair : {&s.scale_min, &s.scale_max, &s.duration, &s.pan})
        {
            w.f32((*pair)[0]);
            w.f32((*pair)[1]);
        }
        w.f32(s.alpha);
        w.u32(s.polies);
        w.u32(s.plasma);
        for (auto rate : s.rates)
            w.u32(rate);
        w.text(s.sprite, 499);
    }
    inline bool read_polygrid(Reader& r, PolyGridSettings& s)
    {
        for (auto* v : {&s.dims, &s.color1, &s.color2})
            *v = {r.f32(), r.f32(), r.f32()};
        for (auto* pair : {&s.scale_min, &s.scale_max, &s.duration, &s.pan})
        {
            (*pair)[0] = r.f32();
            (*pair)[1] = r.f32();
        }
        s.alpha = r.f32();
        s.polies = r.u32();
        s.plasma = r.u32();
        for (auto& rate : s.rates)
            rate = r.u32();
        s.sprite = r.text(499);
        return r.good() && valid_polygrid(s);
    }
} // namespace OpenBlood2::Net
