#pragma once
#include <string_view>
// Values from original Shared/SharedDefs.h and Shared/NetDefs.h.
enum GameType
{
    GAMETYPE_SINGLE = 0,
    GAMETYPE_BLOODBATH,
    GAMETYPE_CTF,
    GAMETYPE_COOP,
    GAMETYPE_TEAMPLAY,
    GAMETYPE_SOCCER,
    GAMETYPE_TAG,
    GAMETYPE_LEVELRACE,
    GAMETYPE_ACTION,
    GAMETYPE_CUSTOM
};
// The game types the original client starts locally (STARTGAME_NORMAL, no NetGame): story
// single player, Single Player > CHOSEN (CMenuDifficulty::StartGame) and custom levels. The
// server shell treats all three as single player (ServerDE::net_game_type); saves accept them.
constexpr bool local_game_type(unsigned type)
{
    return type == GAMETYPE_SINGLE || type == GAMETYPE_ACTION || type == GAMETYPE_CUSTOM;
}
constexpr bool network_game_type(unsigned type)
{
    return type == GAMETYPE_BLOODBATH || type == GAMETYPE_TEAMPLAY || type == GAMETYPE_CTF ||
           type == GAMETYPE_SOCCER;
}
// CBloodServerShell::IsMultiplayerTeamBasedGame: CTF, Teams and the add-on's Soccer.
constexpr bool team_game_type(unsigned type)
{
    return type == GAMETYPE_TEAMPLAY || type == GAMETYPE_CTF || type == GAMETYPE_SOCCER;
}
// A normalized (lowercase) world path the network modes play: a DAT under worlds/multi/ whose
// name starts with "bb" (Bloodbath and Team), "ctf" (CTF) or "soc" (Soccer, Nightmares only: the
// ball is add-on art), and with `addon` (the Nightmares edition) the same under worlds_ao/multi_ao/. This is the original server's level filter
// (NetStart_FillLevelList, NetStart_IsOkToDisplayLevel: prefix only, any case), so custom maps
// such as "bbtower" or "bb_hang'em high2" qualify. Names are printable ASCII without
// separators or ':'; paths stay within 100 bytes.
constexpr bool multiplayer_map_path(std::string_view path, unsigned mode, bool addon)
{
    constexpr std::string_view retail = "worlds/multi/", nightmares = "worlds_ao/multi_ao/", extension = ".dat";
    const std::string_view prefix = mode == GAMETYPE_CTF ? "ctf" : mode == GAMETYPE_SOCCER ? "soc" : "bb";
    std::size_t folder = 0;
    if (path.starts_with(retail))
        folder = retail.size();
    else if (addon && path.starts_with(nightmares))
        folder = nightmares.size();
    if (!network_game_type(mode) || (mode == GAMETYPE_SOCCER && !addon) || !folder || path.size() > 100 || !path.ends_with(extension) ||
        path.size() <= folder + prefix.size() + extension.size())
        return false;
    const auto name = path.substr(folder, path.size() - folder - extension.size());
    if (!name.starts_with(prefix))
        return false;
    for (const char c : name)
        if (c < ' ' || c > '~' || (c >= 'A' && c <= 'Z') || c == '/' || c == '\\' || c == ':')
            return false;
    return true;
}
enum SaveType
{
    SAVETYPE_AUTO = 0,
    SAVETYPE_CURRENT
};
enum Difficulty
{
    DIFFICULTY_EASY = 0,
    DIFFICULTY_MEDIUM,
    DIFFICULTY_HARD,
    DIFFICULTY_INSANE
};
// Original Shared/SharedDefs.h CheatCodes (the retail build, without _ADD_ON), the byte of
// CMSG_CHEAT. CHEAT_ALLKEYS is a replacement code for the Options > CHEATS ALL KEYS row: the
// original has no key cheat.
enum CheatCodes
{
    CHEAT_NONE = -1,
    CHEAT_GOD,
    CHEAT_KFA,
    CHEAT_AMMO,
    CHEAT_CLIP,
    CHEAT_HEALTH,
    CHEAT_WHEREAMI,
    CHEAT_STEALTH,
    CHEAT_TRIPLEDAMAGE,
    CHEAT_KILLALLAI,
    CHEAT_INCSPEED,
    CHEAT_INCSTRENGTH,
    CHEAT_CALEB,
    CHEAT_OPHELIA,
    CHEAT_ISHMAEL,
    CHEAT_GABRIELLA,
    CHEAT_BERETTA,
    CHEAT_MAC10,
    CHEAT_FLAREGUN,
    CHEAT_SHOTGUN,
    CHEAT_SNIPERRIFLE,
    CHEAT_HOWITZER,
    CHEAT_NAPALMCANNON,
    CHEAT_SINGULARITY,
    CHEAT_ASSAULTRIFLE,
    CHEAT_BUGSPRAY,
    CHEAT_MINIGUN,
    CHEAT_DEATHRAY,
    CHEAT_TESLACANNON,
    CHEAT_VOODOO,
    CHEAT_ORB,
    CHEAT_LIFELEECH,
    CHEAT_KNIFE,
    CHEAT_GOBLE,
    CHEAT_SCORPIO,
    CHEAT_TOTARO,
    CHEAT_DEMOLEVEL2,
    CHEAT_GIVEALLINV,
    CHEAT_POW_HEALTH,
    CHEAT_POW_MEGAHEALTH,
    CHEAT_POW_WARD,
    CHEAT_POW_NECROWARD,
    CHEAT_POW_INVULN,
    CHEAT_POW_STEALTH,
    CHEAT_POW_ANGER,
    CHEAT_KFA2,
    CHEAT_CHASEVIEW,
    CHEAT_MAX,
    CHEAT_ALLKEYS = 100
};
