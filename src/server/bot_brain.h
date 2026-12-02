#pragma once
#include "game/legacy/basedefs_de.h"
#include <cstdint>
#include <string_view>

namespace OpenBlood2
{
    // Lot B3: replacement bot judgement. None of these values come from the original
    // game, which ships no bots; they are tuning, kept in one place.
    struct BotSkill
    {
        float reaction = 0;    // Seconds from first sight to the first shot.
        float aim_error = 0;   // Radians of aim noise, resampled several times a second.
        float turn_rate = 0;   // Radians per second the view may turn.
        float fire_cone = 0;   // Extra radians of tolerated aim error before firing.
        float vision = 0;      // Units a bot can see an enemy at.
        float awareness = 0;   // 0..1: how readily items are wanted and jumps used.
        float hearing = 1;     // Quietest attenuated loudness (0..1) a bot reacts to.
    };
    // Levels 1 (easy) to 5 (hard); others clamp.
    BotSkill bot_skill(unsigned level);

    // How a bot uses one player weapon. Hitscan weapons aim straight at the body;
    // projectile ones lead the target by `speed`. Ranges are the preferred band.
    struct BotWeapon
    {
        DBYTE type = 0;
        float preference = 0; // Higher first, among owned weapons with ammunition.
        float near = 0, far = 0;
        float speed = 0;      // 0: hitscan or melee.
        bool melee = false, splash = false;
    };
    // Nullptr for a type the brain does not use (bombs, items, NPC weapons).
    const BotWeapon* bot_weapon(DBYTE type);
    // Preference adjusted for the distance to the target (0 when unusable there).
    float bot_weapon_score(const BotWeapon&, float distance);

    // What a powerup model is worth to a bot (Models/Powerups/<name>.abc, the file a
    // client renders), given its health, armor and whether it owns the weapon.
    enum class BotItem
    {
        None,
        Health,
        MegaHealth,
        Armor,
        Powerup,
        Weapon,
        Ammo
    };
    struct BotItemKind
    {
        BotItem item = BotItem::None;
        DBYTE weapon = 0; // Weapon pickups only.
    };
    BotItemKind bot_item(std::string_view model);

    // Shortest signed difference a - b, wrapped to [-pi, pi].
    float bot_angle(float a, float b);
    // Moves `current` toward `wanted` by at most `step` radians.
    float bot_turn(float current, float wanted, float step);
} // namespace OpenBlood2
