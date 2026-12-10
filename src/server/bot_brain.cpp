#include "server/bot_brain.h"
#include "game/original/WeaponDefs.h"
#include "engine/collision.h"
#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <fstream>
#include <cmath>
#include <optional>
#include <string>
#include <vector>

namespace OpenBlood2
{
    const BotSkillTable& default_bot_skills()
    {
        // Reaction s, aim error rad, turn rad/s, fire cone rad, vision, awareness, hearing,
        // agility. Agility (2026-12-09): easy and fair strafed and ran like
        // experienced players and were hard to hit; they now mostly stand or walk.
        // Retuned 2026-12-02 after manual play (easy and fair were too sharp) and
        // relaxed again 2026-12-08: easy reacts in about 1.8 s with about 17 degrees
        // of aim noise, turns slowly and sees and hears less; fair sits between it
        // and normal. Normal, hard and expert are unchanged.
        static constexpr BotSkillTable table{{
            {1.8f, .3f, 2.f, .015f, 1200, .15f, .55f, .1f},
            {1.15f, .17f, 3.2f, .025f, 1800, .3f, .4f, .3f},
            {.5f, .065f, 6.f, .035f, 3000, .65f, .22f, .65f},
            {.3f, .032f, 9.f, .05f, 4000, .85f, .14f, .85f},
            {.2f, .018f, 12.f, .06f, 5000, 1.f, .08f, 1.f},
        }};
        return table;
    }
    BotSkill bot_skill(unsigned level, const BotSkillTable& table)
    {
        return table[std::clamp(level, 1u, 5u) - 1];
    }
    BotSkill bot_skill(unsigned level)
    {
        return bot_skill(level, default_bot_skills());
    }
    namespace
    {
        struct SkillField
        {
            std::string_view name;
            float BotSkill::*member;
            float low, high;
        };
        constexpr std::array<SkillField, 8> skill_fields{{
            {"reaction", &BotSkill::reaction, .05f, 5},
            {"aim_error", &BotSkill::aim_error, 0, .6f},
            {"turn_rate", &BotSkill::turn_rate, .5f, 30},
            {"fire_cone", &BotSkill::fire_cone, 0, .5f},
            {"vision", &BotSkill::vision, 200, 10000},
            {"awareness", &BotSkill::awareness, 0, 1},
            {"hearing", &BotSkill::hearing, 0, 1},
            {"agility", &BotSkill::agility, 0, 1},
        }};
        std::string_view trim(std::string_view text)
        {
            while (!text.empty() && std::isspace(static_cast<unsigned char>(text.front())))
                text.remove_prefix(1);
            while (!text.empty() && std::isspace(static_cast<unsigned char>(text.back())))
                text.remove_suffix(1);
            return text;
        }
    } // namespace
    bool valid_bot_skill(const BotSkill& skill)
    {
        return std::all_of(skill_fields.begin(), skill_fields.end(), [&](const SkillField& field)
                           {
                               const float value = skill.*field.member;
                               return std::isfinite(value) && value >= field.low && value <= field.high;
                           });
    }
    int bot_character(std::string_view name)
    {
        std::string key;
        for (const char c : name)
            if (c != ' ' && c != '\t' && c != '-' && c != '_')
                key += char(std::tolower(static_cast<unsigned char>(c)));
        static constexpr std::array<std::pair<std::string_view, int>, 9> names{{{"caleb", 0},
                                                                                {"ophelia", 1},
                                                                                {"ishmael", 2},
                                                                                {"gabriella", 3},
                                                                                {"gabby", 3},
                                                                                {"malecultist", 4},
                                                                                {"femalecultist", 5},
                                                                                {"souldrudge", 6},
                                                                                {"prophet", 7}}};
        for (const auto& [text, character] : names)
            if (key == text)
                return character;
        return -1;
    }
    bool load_bot_skills(const std::filesystem::path& path, BotSkillTable& table, bool& found, std::string& error)
    {
        std::vector<std::uint8_t> characters;
        return load_bot_skills(path, table, characters, found, error);
    }
    bool load_bot_skills(const std::filesystem::path& path, BotSkillTable& table, std::vector<std::uint8_t>& characters,
                         bool& found, std::string& error)
    {
        error.clear();
        found = false;
        std::error_code ec;
        if (!std::filesystem::exists(path, ec))
        {
            if (ec)
                error = "Cannot inspect bot skills: " + ec.message();
            return !ec;
        }
        found = true;
        const auto size = std::filesystem::file_size(path, ec);
        if (ec || size > 16 * 1024)
        {
            error = "Cannot read bot skills (16 KiB limit)";
            return false;
        }
        std::ifstream input(path, std::ios::binary);
        if (!input)
        {
            error = "Cannot open bot skills";
            return false;
        }
        auto next = table;
        std::optional<std::vector<std::uint8_t>> roster;
        std::array<std::array<bool, skill_fields.size()>, 5> seen{};
        std::string line;
        unsigned number = 0;
        while (std::getline(input, line))
        {
            ++number;
            const auto entry = trim(line);
            if (entry.empty() || entry.front() == '#')
                continue;
            const auto fail = [&](const char* why)
            {
                error = path.filename().string() + " line " + std::to_string(number) + ": " + why;
                return false;
            };
            const auto equals = entry.find('='), dot = entry.find('.');
            if (equals != entry.npos && trim(entry.substr(0, equals)) == "characters")
            {
                if (roster)
                    return fail("duplicate key");
                roster.emplace();
                auto list = trim(entry.substr(equals + 1));
                while (true)
                {
                    const auto comma = list.find(',');
                    const int character = bot_character(trim(list.substr(0, comma)));
                    if (character < 0)
                        return fail("unknown character");
                    if (roster->size() == 16)
                        return fail("more than 16 characters");
                    roster->push_back(std::uint8_t(character));
                    if (comma == list.npos)
                        break;
                    list.remove_prefix(comma + 1);
                }
                continue;
            }
            if (equals == entry.npos || dot == entry.npos || dot > equals || dot != 1 || entry[0] < '1' ||
                entry[0] > '5')
                return fail("expected level.field=value with level 1..5");
            const auto level = std::size_t(entry[0] - '1');
            const auto name = trim(entry.substr(2, equals - 2));
            const auto text = trim(entry.substr(equals + 1));
            const auto field = std::find_if(skill_fields.begin(), skill_fields.end(),
                                            [&](const SkillField& f) { return f.name == name; });
            if (field == skill_fields.end())
                return fail("unknown field");
            const auto index = std::size_t(field - skill_fields.begin());
            if (seen[level][index])
                return fail("duplicate key");
            seen[level][index] = true;
            float value = 0;
            const auto [end, parsed] = std::from_chars(text.data(), text.data() + text.size(), value);
            if (parsed != std::errc{} || end != text.data() + text.size() || !std::isfinite(value) ||
                value < field->low || value > field->high)
                return fail("value missing or out of bounds");
            next[level].*field->member = value;
        }
        if (input.bad())
        {
            error = "Cannot read bot skills";
            return false;
        }
        table = next;
        if (roster)
            characters = std::move(*roster);
        return true;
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
                    weapon.radius = float(data->m_nDamageRadius);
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

    const BotAlternate* bot_alternate(DBYTE type)
    {
        // Alternates worth more than the primary at some range. Left out: the
        // sniper rifle (zoom), the Orb (a guided orb with its own camera), the
        // Death Ray (field-of-view damage, range 1), the Singularity (same as its
        // primary), the Flayer (a stationary trap), Voodoo (a miss costs the
        // shooter 100 damage) and the Beretta/Mac-10/Vulcan (no more damage a
        // second). Near bands keep splash alternates outside their radius.
        struct Row
        {
            DBYTE type;
            float near, far, reserve;
            bool lob;
        };
        static constexpr std::array<Row, 9> rows{{
            {WEAP_SHOTGUN, 0, 300, 1, false},        // Both barrels: 16 vectors of 8-12.
            {WEAP_COMBATSHOTGUN, 260, 550, 1, true}, // Gas grenade, radius 200.
            {WEAP_ASSAULTRIFLE, 260, 550, 1, true},  // Grenade, 100-140, radius 200.
            {WEAP_TESLACANNON, 250, 1500, 2, false}, // 25 cells, 100-150, radius 150.
            {WEAP_HOWITZER, 350, 2000, 1, false},    // Cluster shell, radius 200 (strength 1 holds 5).
            {WEAP_NAPALMCANNON, 400, 1200, 2, false}, // Eight fireballs, radius 250.
            {WEAP_FLAREGUN, 200, 900, 2, false},     // Eight fragments, radius 100.
            {WEAP_LIFELEECH, 0, 300, 1, false},      // Push: 75-100 within 450 (magic 1 holds 100).
            {WEAP_MELEE, 0, 70, 1, false},           // Heavy stab, 35-60.
        }};
        static const auto table = []
        {
            std::array<BotAlternate, rows.size()> out{};
            for (std::size_t i = 0; i < rows.size(); ++i)
            {
                const auto& row = rows[i];
                auto& alternate = out[i];
                alternate = {row.type, row.near, row.far, row.reserve};
                alternate.lob = row.lob;
                if (const auto* data = weapon_definition(row.type))
                {
                    alternate.use = data->m_nAltAmmoUse;
                    if (data->m_szAltProjectileClass && *data->m_szAltProjectileClass)
                        alternate.speed = data->m_fAltProjVelocity;
                    alternate.radius = float(data->m_nAltDamageRadius);
                }
            }
            return out;
        }();
        const auto found = std::find_if(table.begin(), table.end(),
                                        [&](const BotAlternate& alternate) { return alternate.type == type; });
        return found == table.end() ? nullptr : &*found;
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

    bool bot_shot_blocked(DVector eye, DVector point, DVector at, DVector size, float splash)
    {
        const auto offset = vector_subtract(at, point);
        if (splash > 0 && vector_dot(offset, offset) < splash * splash)
            return true;
        const auto line = vector_subtract(point, eye);
        const float length = std::sqrt(vector_dot(line, line));
        if (length < .001f)
            return false;
        const auto along = vector_scale(line, 1 / length);
        const float t = vector_dot(vector_subtract(at, eye), along);
        if (t <= 0 || t >= length)
            return false;
        const auto closest = vector_add(eye, vector_scale(along, t));
        const float side = std::hypot(at.x - closest.x, at.z - closest.z) - size.x - 16 - t * .06f;
        const float up = std::abs(closest.y - at.y) - size.y - 16;
        return side < 0 && up < 0;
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
