#include "blood_splats.h"
#include "engine/collision.h"
#include <algorithm>
#include <cmath>
namespace OpenBlood2
{
    std::uint64_t BloodSplats::publish(const BloodSplatSettings& settings, std::string_view source, SpriteStore& store,
                                       double now, std::string& error)
    {
        error.clear();
        if (source.size() > 100 || source.find('\0') != std::string_view::npos || next_event_ == UINT64_MAX)
        {
            error = "Invalid blood splat source/event identity";
            return 0;
        }
        BloodSplatReport report;
        report.id = next_event_++;
        report.source = source;

        CBloodSplatFX effect;
        if (!std::isfinite(now) || now < 0)
            report.error = "Invalid blood splat publication clock";
        else if (effect.Init(settings, report.error))
        {
            report.settings = settings;
            // Original CreateObject list scan: stop at the eleventh EXISTING nearby
            // object; move only the nearest seen so far, preserving all other state.
            CBloodSplatFX* closest = nullptr;
            float closest_distance = 100;
            unsigned nearby = 0;
            for (auto& old : active)
            {
                const auto d = vector_subtract(old.position, settings.position);
                const float distance = vector_dot(d, d);
                if (distance >= 100)
                    continue;
                if (distance < closest_distance)
                {
                    closest = &old;
                    closest_distance = distance;
                }
                if (++nearby > 10)
                {
                    closest->position = settings.position;
                    report.effect = closest->id;
                    report.reused = true;
                    ++reused;
                    break;
                }
            }
            if (!report.reused)
            {
                if (next_id_ == UINT64_MAX || next_added_ == UINT64_MAX)
                    report.error = "Blood splat identity exhausted";
                else if (effect.CreateObject(store, now, random_, report.error))
                {
                    effect.id = report.effect = next_id_++;
                    effect.event = report.id;
                    effect.added = next_added_++;
                    evict_oldest();
                    active.push_back(std::move(effect));
                    ++started;
                }
            }
        }
        if (!report.error.empty())
            ++failed;
        error = report.error;
        const auto event = report.id;
        if (reports.size() == 64)
            reports.erase(reports.begin());
        reports.push_back(std::move(report));
        return event; // Retained request, not an unconditional successful service.
    }
    void BloodSplats::evict_oldest()
    {
        // CSpecialFXList::Add on a full list replaces its oldest member (every Add
        // ages the occupied slots, so the oldest is the earliest one still added).
        // AddDynamicSpecialFX then calls Term(): a splat returns false and moves to
        // the terminating list, shrinking away; a full terminating list deletes its
        // own oldest member outright.
        const auto oldest = [&](bool terminating)
        {
            auto found = active.end();
            for (auto it = active.begin(); it != active.end(); ++it)
                if (it->terminating == terminating && (found == active.end() || it->added < found->added))
                    found = it;
            return found;
        };
        const auto members = [&](bool terminating)
        {
            return std::size_t(std::count_if(active.begin(), active.end(),
                                             [&](const auto& e) { return e.terminating == terminating; }));
        };
        if (members(false) < live_limit)
            return;
        auto replaced = oldest(false);
        ++evicted;
        replaced->Term(); // Always false for a splat: it stays, shrinking.
        replaced->terminating = true;
        replaced->added = next_added_++;
        if (members(true) > terminating_limit)
        {
            active.erase(oldest(true));
            ++dropped;
        }
    }
    bool BloodSplats::advance(double now)
    {
        bool ok = true;
        std::erase_if(active,
                      [&](auto& effect)
                      {
                          if (effect.Update(now, random_))
                              return false;
                          if (effect.error.empty())
                              ++expired;
                          else
                          {
                              ++failed;
                              ok = false;
                              update_error = effect.error;
                          }
                          return true;
                      });
        return ok;
    }
    bool BloodSplats::terminate(std::uint64_t id)
    {
        for (auto& effect : active)
            if (effect.id == id)
            {
                effect.Term();
                return true;
            }
        return false;
    }
    void BloodSplats::clear()
    {
        active.clear();
        reports.clear();
        update_error.clear();
        started = reused = expired = failed = 0; // IDs deliberately survive unload.
    }
} // namespace OpenBlood2
