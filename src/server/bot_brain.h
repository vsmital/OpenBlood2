#pragma once
#include "game/legacy/basedefs_de.h"
#include <array>
#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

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
        float agility = 1;     // 0..1: how much a fighting bot strafes, runs and jumps.
        bool operator==(const BotSkill&) const = default;
    };
    // Levels 1 (easy) to 5 (expert), in order.
    using BotSkillTable = std::array<BotSkill, 5>;
    const BotSkillTable& default_bot_skills();
    // Levels 1 (easy) to 5 (hard); others clamp. The one-argument form uses the defaults.
    BotSkill bot_skill(unsigned level);
    BotSkill bot_skill(unsigned level, const BotSkillTable&);
    // Every field inside its bounds (see load_bot_skills).
    bool valid_bot_skill(const BotSkill&);
    // The optional customization file in the user directory (named bot_skills.cfg
    // until 2026-12-10, a name still read when this one is absent).
    inline constexpr const char* bot_customization_file = "bots_customization.cfg";
    // Its skill lines: `#` comments and
    // `level.field=value` lines, for example `1.reaction=1.5`, where field is one of
    // reaction (0.05..5 s), aim_error (0..0.6 rad), turn_rate (0.5..30 rad/s),
    // fire_cone (0..0.5 rad), vision (200..10000 units), awareness (0..1),
    // hearing (0..1) and agility (0..1). Missing keys keep `table`'s values. All or nothing: an unknown
    // key, a duplicate, a value out of bounds or a file over 16 KiB leaves `table`
    // unchanged and fails. An absent file is not an error (`found` false).
    bool load_bot_skills(const std::filesystem::path&, BotSkillTable& table, bool& found, std::string& error);
    // The same file may also hold one `characters=` line: the characters bots join as,
    // in order and repeating (bot i plays entry i mod count), 1..16 comma-separated
    // names: caleb, ophelia, ishmael, gabriella (or gabby), and the add-on's
    // malecultist, femalecultist, souldrudge, prophet (case, spaces and '-'/'_'
    // ignored). `characters` is left unchanged when the file has no such line.
    bool load_bot_skills(const std::filesystem::path&, BotSkillTable& table, std::vector<std::uint8_t>& characters,
                         bool& found, std::string& error);
    // Character numbers of the characters= names above, or -1.
    int bot_character(std::string_view name);

    // How a bot uses one player weapon. Hitscan weapons aim straight at the body;
    // projectile ones lead the target by `speed`. Ranges are the preferred band.
    struct BotWeapon
    {
        DBYTE type = 0;
        float preference = 0; // Higher first, among owned weapons with ammunition.
        float near = 0, far = 0;
        float speed = 0;      // 0: hitscan or melee.
        bool melee = false, splash = false;
        float radius = 0;     // Original damage radius (splash weapons).
    };
    // Nullptr for a type the brain does not use (bombs, items, NPC weapons).
    const BotWeapon* bot_weapon(DBYTE type);
    // Preference adjusted for the distance to the target (0 when unusable there).
    float bot_weapon_score(const BotWeapon&, float distance);
    // When a bot uses a weapon's alternate fire: within [near, far] of the target,
    // while the alternate ammunition covers `reserve` alternate shots. Band and
    // reserve are bot tuning; ammunition use, projectile speed and damage radius
    // come from the original alternate definition. `lob`: a gravity projectile
    // (grenades), aimed above the target by its drop over the flight.
    struct BotAlternate
    {
        DBYTE type = 0;
        float near = 0, far = 0, reserve = 1;
        float use = 0, speed = 0, radius = 0;
        bool lob = false;
    };
    // Nullptr for a weapon whose alternate the brain does not use.
    const BotAlternate* bot_alternate(DBYTE type);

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

    // Team games: whether a teammate at `at` (half-extents `size`) stops a shot from
    // `eye` at `point`. Blocking means its box, widened by 16 units plus a spread
    // allowance of 0.06 per unit along the line, lies across the segment between
    // the two; with `splash` > 0 (a splash weapon while team damage is on) a
    // teammate within that radius of `point` also blocks.
    bool bot_shot_blocked(DVector eye, DVector point, DVector at, DVector size, float splash);

    // Shortest signed difference a - b, wrapped to [-pi, pi].
    float bot_angle(float a, float b);
    // Moves `current` toward `wanted` by at most `step` radians.
    float bot_turn(float current, float wanted, float step);
} // namespace OpenBlood2
