#pragma once
#include "game/original/BloodSplatFX.h"
namespace OpenBlood2
{
    struct BloodSplatReport
    {
        std::uint64_t id = 0, effect = 0;
        BloodSplatSettings settings;
        bool reused = false;
        std::string source, error;
    };
    class BloodSplats
    {
      public:
        std::uint64_t publish(const BloodSplatSettings&, std::string_view, SpriteStore&, double, std::string&);
        bool advance(double);
        bool terminate(std::uint64_t);
        void clear();
        // Original CSFXMgr list sizes: dynamic list 5 (gibs, blood trails, splats) holds
        // 80 effects; the shared terminating list holds STATIC_LIST_SIZE 50.
        static constexpr std::size_t live_limit = 80, terminating_limit = 50;
        // Every living splat in creation order (CBloodSplatFX::m_BloodSplatList),
        // terminating ones included.
        std::vector<CBloodSplatFX> active;
        std::vector<BloodSplatReport> reports;
        std::uint64_t started = 0, reused = 0, expired = 0, failed = 0;
        // Splats moved to the terminating list when list 5 was full, and terminating
        // splats deleted outright when that list was full in turn.
        std::uint64_t evicted = 0, dropped = 0;
        std::string update_error;

      private:
        void evict_oldest();
        std::minstd_rand random_{1};
        std::uint64_t next_id_ = 1, next_event_ = 1, next_added_ = 1;
    };
} // namespace OpenBlood2
