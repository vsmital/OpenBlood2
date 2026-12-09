#pragma once
#include "engine/model.h"
#include "engine/sprite.h"
#include "game/polygrid_settings.h"
#include <array>
// Selected original CPolyGridFX high-detail rules, with owned storage and checked clocks.
class CPolyGridFX
{
  public:
    bool Init(const OpenBlood2::PolyGridSettings&, OpenBlood2::SpriteStore&, double, std::string&);
    bool Update(double, bool, std::array<float, 4>&);
    OpenBlood2::PolyGridSettings settings;
    OpenBlood2::NodePose pose;
    std::shared_ptr<const OpenBlood2::Sprite> sprite;
    OpenBlood2::SpriteTrack track;
    std::array<DVector, 256> palette{};
    std::vector<std::int8_t> heights;
    std::vector<std::uint8_t> distance;
    std::array<float, 2> scale{1, 1};
    std::array<bool, 2> scaling_up{true, true};
    unsigned width = 0;
    float count = 0;
    double last_time = 0;
    bool visible = false;
    std::uint64_t id = 0, updates = 0;
    std::string error, texture_error;
};
