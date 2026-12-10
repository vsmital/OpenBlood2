#pragma once
#include "net/admission.h"
#include <array>
#include <cstdint>
#include <filesystem>
#include <span>
#include <string>

namespace OpenBlood2::Net
{
    // The original multiplayer character file (SharedDefs.h B2C): fifteen little-endian
    // DWORDs, character, color, the four attributes and the weapons of slots 1..9.
    // The reference client reads players\<NetConfigFile> (default caleb.b2c) and only
    // falls back to weapons 1..9 when the file cannot be opened.
    inline constexpr std::size_t b2c_record_bytes = 60;
    inline constexpr std::size_t b2c_file_limit = 4096;

    struct CharacterLoadout
    {
        std::array<std::uint8_t, 4> attributes{};
        std::array<std::uint8_t, 9> weapons{};
        bool operator==(const CharacterLoadout&) const = default;
    };

    // The installed file of each selectable character: Caleb, Ophelia, Ishmael, Gabriella, then
    // the Nightmares add-on's Male/Female Cultist, Soul Drudge and Prophet.
    const char* character_file_name(std::uint8_t character);

    // Decodes the record (a longer file is read like the source's single fread)
    // and checks it against the character it was chosen for and the network profile
    // bounds; nothing is changed on failure. With `addon`, slots use the add-on numbering
    // (`_ADD_ON` WEAP_COMBATSHOTGUN 18, WEAP_FLAYER 19), mapped to the port's superset IDs.
    bool decode_b2c(std::span<const std::uint8_t> bytes, std::uint8_t character, CharacterLoadout& output,
                    std::string& error, bool addon = false);

    // Players\<file> of the installation, both names matched case-insensitively.
    bool load_character_loadout(const std::filesystem::path& data_dir, std::uint8_t character, CharacterLoadout& output,
                                std::string& error, bool addon = false);

    inline void apply_loadout(JoinProfile& profile, const CharacterLoadout& loadout)
    {
        profile.attributes = loadout.attributes;
        profile.weapons = loadout.weapons;
    }
} // namespace OpenBlood2::Net
