#include "server/bot_brain.h"
#include "game/original/WeaponDefs.h"
#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <string>

namespace OpenBlood2
{
    BotSkill bot_skill(unsigned level)
    {
        static constexpr std::array<BotSkill, 5> table{{
            {.85f, .11f, 3.5f, .02f, 2000, .3f, .35f},
            {.6f, .075f, 5.f, .03f, 2600, .5f, .28f},
            {.42f, .05f, 7.f, .04f, 3200, .7f, .2f},
            {.3f, .032f, 9.f, .05f, 4000, .85f, .14f},
            {.2f, .018f, 12.f, .06f, 5000, 1.f, .08f},
        }};
        return table[std::clamp(level, 1u, 5u) - 1];
    }

    const BotWeapon* bot_weapon(DBYTE type)
    {
        // Preference and preferred band are bot tuning; projectile speed and
        // splash come from the original weapon definitions below.
        struct Row
        {
            DBYTE type;
            float preference, near, far;
        };
        static constexpr std::array<Row, 18> rows{{
            {WEAP_DEATHRAY, 9, 0, 3000},      {WEAP_TESLACANNON, 8.5f, 0, 1500}, {WEAP_MINIGUN, 8, 0, 2000},
            {WEAP_SHOTGUN, 7.5f, 0, 500},     {WEAP_COMBATSHOTGUN, 7.6f, 0, 600}, {WEAP_ASSAULTRIFLE, 7, 0, 2500},
            {WEAP_NAPALMCANNON, 6.5f, 350, 1500}, {WEAP_HOWITZER, 6.5f, 400, 2500}, {WEAP_SINGULARITY, 6, 400, 2000},
            {WEAP_SNIPERRIFLE, 5.5f, 300, 6000}, {WEAP_LIFELEECH, 5, 0, 1500},  {WEAP_FLAYER, 5, 0, 900},
            {WEAP_FLAREGUN, 4.5f, 0, 1500},   {WEAP_SUBMACHINEGUN, 4, 0, 1500}, {WEAP_BERETTA, 3, 0, 1500},
            {WEAP_VOODOO, 4.2f, 0, 1000},     {WEAP_ORB, 2, 0, 1200},           {WEAP_MELEE, 1, 0, 70},
        }};
        static const auto table = []
        {
            std::array<BotWeapon, rows.size()> out{};
            for (std::size_t i = 0; i < rows.size(); ++i)
            {
                const auto& row = rows[i];
                auto& weapon = out[i];
                weapon = {row.type, row.preference, row.near, row.far, 0, row.type == WEAP_MELEE, false};
                if (const auto* data = weapon_definition(row.type))
                {
                    if (data->m_szProjectileClass && *data->m_szProjectileClass)
                        weapon.speed = data->m_fProjVelocity;
                    weapon.splash = data->m_nDamageRadius > 0;
                    if (data->m_fRange > 0)
                        weapon.far = std::min(weapon.far, data->m_fRange);
                }
            }
            return out;
        }();
        const auto found =
            std::find_if(table.begin(), table.end(), [&](const BotWeapon& weapon) { return weapon.type == type; });
        return found == table.end() ? nullptr : &*found;
    }

    float bot_weapon_score(const BotWeapon& weapon, float distance)
    {
        if (distance > weapon.far * 1.5f)
            return weapon.melee ? 0 : weapon.preference * .25f;
        // Splash weapons are dangerous inside their band: strongly discouraged.
        if (distance < weapon.near)
            return weapon.splash ? weapon.preference * .1f : weapon.preference * .6f;
        return distance > weapon.far ? weapon.preference * .6f : weapon.preference;
    }

    BotItemKind bot_item(std::string_view model)
    {
        std::string name(model);
        std::transform(name.begin(), name.end(), name.begin(),
                       [](unsigned char c) { return char(c == '\\' ? '/' : std::tolower(c)); });
        static constexpr std::string_view prefix = "models/powerups/", suffix = "_pu.abc";
        if (name.size() <= prefix.size() + suffix.size() || name.compare(0, prefix.size(), prefix) ||
            name.compare(name.size() - suffix.size(), suffix.size(), suffix))
            return {};
        const auto base = std::string_view(name).substr(prefix.size(), name.size() - prefix.size() - suffix.size());
        struct Entry
        {
            std::string_view name;
            BotItem item;
            DBYTE weapon;
        };
        static constexpr std::array<Entry, 31> entries{{
            {"health", BotItem::Health, 0},
            {"megahealth", BotItem::MegaHealth, 0},
            {"ward", BotItem::Armor, 0},
            {"necroward", BotItem::Armor, 0},
            {"anger", BotItem::Powerup, 0},
            {"invulnerability", BotItem::Powerup, 0},
            {"stealth", BotItem::Powerup, 0},
            {"beretta", BotItem::Weapon, WEAP_BERETTA},
            {"mac10", BotItem::Weapon, WEAP_SUBMACHINEGUN},
            {"shotgun", BotItem::Weapon, WEAP_SHOTGUN},
            {"combatshotgun", BotItem::Weapon, WEAP_COMBATSHOTGUN},
            {"flayer", BotItem::Weapon, WEAP_FLAYER},
            {"orb", BotItem::Weapon, WEAP_ORB},
            {"lifeleech", BotItem::Weapon, WEAP_LIFELEECH},
            {"singularity", BotItem::Weapon, WEAP_SINGULARITY},
            {"teslacannon", BotItem::Weapon, WEAP_TESLACANNON},
            {"voodoo", BotItem::Weapon, WEAP_VOODOO},
            {"m16", BotItem::Weapon, WEAP_ASSAULTRIFLE},
            {"flarepistol", BotItem::Weapon, WEAP_FLAREGUN},
            {"sniperrifle", BotItem::Weapon, WEAP_SNIPERRIFLE},
            {"howitzer", BotItem::Weapon, WEAP_HOWITZER},
            {"napalmcannon", BotItem::Weapon, WEAP_NAPALMCANNON},
            {"deathray", BotItem::Weapon, WEAP_DEATHRAY},
            {"minigun", BotItem::Weapon, WEAP_MINIGUN},
            {"bulletammo", BotItem::Ammo, 0},
            {"shellammo", BotItem::Ammo, 0},
            {"bmgammo", BotItem::Ammo, 0},
            {"flareammo", BotItem::Ammo, 0},
            {"howitzerammo", BotItem::Ammo, 0},
            {"fuelammo", BotItem::Ammo, 0},
            {"batteryammo", BotItem::Ammo, 0},
        }};
        for (const auto& entry : entries)
            if (entry.name == base)
                return {entry.item, entry.weapon};
        return {};
    }

    float bot_angle(float a, float b)
    {
        constexpr float pi = 3.14159265f;
        float d = std::fmod(a - b, 2 * pi);
        if (d > pi)
            d -= 2 * pi;
        else if (d < -pi)
            d += 2 * pi;
        return d;
    }

    float bot_turn(float current, float wanted, float step)
    {
        const float d = bot_angle(wanted, current);
        return bot_angle(std::abs(d) <= step ? wanted : current + (d > 0 ? step : -step), 0);
    }
} // namespace OpenBlood2
