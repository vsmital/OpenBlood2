#include "net/character_files.h"
#include <algorithm>
#include <cctype>
#include <fstream>
#include <optional>
#include <string_view>
#include <system_error>
#include <vector>

namespace OpenBlood2::Net
{
    namespace
    {
        bool same_name(std::string_view a, std::string_view b)
        {
            return a.size() == b.size() &&
                   std::equal(a.begin(), a.end(), b.begin(),
                              [](unsigned char x, unsigned char y) { return std::tolower(x) == std::tolower(y); });
        }
        std::optional<std::filesystem::path> find_entry(const std::filesystem::path& directory, std::string_view name,
                                                        bool want_directory)
        {
            std::error_code ec;
            for (std::filesystem::directory_iterator it(directory, ec), end; !ec && it != end; it.increment(ec))
            {
                const bool kind = want_directory ? it->is_directory(ec) : it->is_regular_file(ec);
                if (!ec && kind && same_name(it->path().filename().string(), name))
                    return it->path();
            }
            return std::nullopt;
        }
    } // namespace

    const char* character_file_name(std::uint8_t character)
    {
        static constexpr std::array<const char*, 8> names{"Caleb.b2c",    "Ophelia.b2c",  "Ishmael.b2c",
                                                          "Gabby.b2c",    "MCULTIST.B2C", "FCULTIST.B2C",
                                                          "SOULDRUD.B2C", "PROPHET.B2C"};
        return character < names.size() ? names[character] : nullptr;
    }

    bool decode_b2c(std::span<const std::uint8_t> bytes, std::uint8_t character, CharacterLoadout& output,
                    std::string& error, bool addon)
    {
        if (bytes.size() < b2c_record_bytes)
        {
            error = "character file holds " + std::to_string(bytes.size()) + " bytes, expected " +
                    std::to_string(b2c_record_bytes);
            return false;
        }
        std::array<std::uint32_t, 15> fields{};
        for (std::size_t i = 0; i < fields.size(); ++i)
            fields[i] = std::uint32_t(bytes[i * 4]) | std::uint32_t(bytes[i * 4 + 1]) << 8 |
                        std::uint32_t(bytes[i * 4 + 2]) << 16 | std::uint32_t(bytes[i * 4 + 3]) << 24;
        if (fields[0] != character)
        {
            error =
                "character file is for character " + std::to_string(fields[0]) + ", not " + std::to_string(character);
            return false;
        }
        CharacterLoadout loadout;
        for (std::size_t i = 0; i < loadout.attributes.size(); ++i)
        {
            if (fields[2 + i] < 1 || fields[2 + i] > 5)
            {
                error = "character file attribute " + std::to_string(i + 1) + " is " + std::to_string(fields[2 + i]) +
                        " (1..5)";
                return false;
            }
            loadout.attributes[i] = std::uint8_t(fields[2 + i]);
        }
        for (std::size_t i = 0; i < loadout.weapons.size(); ++i)
        {
            auto value = fields[6 + i];
            // The add-on's two player weapons follow the Chosen's 17 (WeaponDefs.h superset IDs 52, 53).
            if (addon && ((value & 127) == 18 || (value & 127) == 19))
                value = (value & ~127u) | ((value & 127) == 18 ? 52u : 53u);
            loadout.weapons[i] = std::uint8_t(value);
            // The same bounds as a joining profile: none, or a player weapon (dual-hand bit allowed).
            JoinProfile probe;
            probe.weapons[0] = loadout.weapons[i];
            if (value > 0xff || !valid_profile(probe))
            {
                error = "character file slot " + std::to_string(i + 1) + " holds weapon " + std::to_string(value) +
                        ", which a network player cannot carry";
                return false;
            }
        }
        output = loadout;
        return true;
    }

    bool load_character_loadout(const std::filesystem::path& data_dir, std::uint8_t character, CharacterLoadout& output,
                                std::string& error, bool addon)
    {
        const auto* name = character_file_name(character);
        if (!name)
        {
            error = "no character file for character " + std::to_string(character);
            return false;
        }
        const auto players = find_entry(data_dir, "players", true);
        const auto path = players ? find_entry(*players, name, false) : std::nullopt;
        if (!path)
        {
            error = std::string("Players/") + name + " not found";
            return false;
        }
        std::error_code ec;
        const auto size = std::filesystem::file_size(*path, ec);
        if (ec || size > b2c_file_limit)
        {
            error = path->filename().string() + (ec ? " cannot be read" : " is larger than a character file");
            return false;
        }
        std::vector<std::uint8_t> bytes(static_cast<std::size_t>(size));
        std::ifstream input(*path, std::ios::binary);
        if (!input || !input.read(reinterpret_cast<char*>(bytes.data()), std::streamsize(bytes.size())))
        {
            error = path->filename().string() + " cannot be read";
            return false;
        }
        if (!decode_b2c(bytes, character, output, error, addon))
        {
            error = path->filename().string() + ": " + error;
            return false;
        }
        return true;
    }
} // namespace OpenBlood2::Net
