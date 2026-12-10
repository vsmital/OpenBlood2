#include "net/character_files.h"
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <vector>

using namespace OpenBlood2;
using namespace OpenBlood2::Net;
#define CHECK(x)                                                                                                       \
    do                                                                                                                 \
    {                                                                                                                  \
        if (!(x))                                                                                                      \
        {                                                                                                              \
            std::cerr << __func__ << ':' << __LINE__ << ": " #x "\n";                                                  \
            return false;                                                                                              \
        }                                                                                                              \
    } while (false)

namespace
{
    std::vector<std::uint8_t> record(std::array<std::uint32_t, 15> fields)
    {
        std::vector<std::uint8_t> bytes;
        for (const auto v : fields)
            for (unsigned shift = 0; shift < 32; shift += 8)
                bytes.push_back(std::uint8_t(v >> shift));
        return bytes;
    }
    // Retail Ophelia.b2c: Ophelia, color 0, 2/5/1/4, Beretta, Sniper, Mac-10, Napalm,
    // Bug Spray, Flare, Death Ray, Voodoo, Orb.
    constexpr std::array<std::uint32_t, 15> ophelia{1, 0, 2, 5, 1, 4, 1, 5, 2, 7, 10, 3, 12, 14, 15};

    bool decode()
    {
        std::string error;
        CharacterLoadout loadout;
        CHECK(decode_b2c(record(ophelia), 1, loadout, error));
        CHECK((loadout.attributes == std::array<std::uint8_t, 4>{2, 5, 1, 4}));
        CHECK((loadout.weapons == std::array<std::uint8_t, 9>{1, 5, 2, 7, 10, 3, 12, 14, 15}));
        JoinProfile profile;
        profile.character = 1;
        apply_loadout(profile, loadout);
        CHECK(valid_profile(profile) && profile.weapons[7] == 14 && profile.attributes[1] == 5);

        // A longer file is read like the source's single fread of the record.
        auto longer = record(ophelia);
        longer.resize(80, 0xcc);
        CharacterLoadout again;
        CHECK(decode_b2c(longer, 1, again, error) && again == loadout);

        // Empty slots and the dual-hand bit are profile values; nothing changes on refusal.
        auto fields = ophelia;
        fields[7] = 0;
        fields[6] = 1 | 0x80;
        CHECK(decode_b2c(record(fields), 1, again, error) && again.weapons[1] == 0 && again.weapons[0] == 0x81);
        const auto kept = again;
        auto refused = [&](std::array<std::uint32_t, 15> f, std::uint8_t character)
        {
            error.clear();
            return !decode_b2c(record(f), character, again, error) && again == kept && !error.empty();
        };
        CHECK(refused(ophelia, 0)); // Another character's file.
        fields = ophelia;
        fields[2] = 0;
        CHECK(refused(fields, 1));
        fields[2] = 6;
        CHECK(refused(fields, 1));
        fields = ophelia;
        fields[14] = 18; // A creature weapon in retail numbering (the add-on files hold 18/19).
        CHECK(refused(fields, 1));
        // The add-on numbering's Combat Shotgun and Flayer (MCULTIST.B2C slots 8 and 9).
        constexpr std::array<std::uint32_t, 15> cultist{4, 0, 4, 4, 3, 1, 1, 2, 4, 6, 9, 12, 15, 18, 19};
        CharacterLoadout addon;
        CHECK(decode_b2c(record(cultist), 4, addon, error, true));
        CHECK((addon.weapons == std::array<std::uint8_t, 9>{1, 2, 4, 6, 9, 12, 15, 52, 53}));
        JoinProfile cultist_profile;
        cultist_profile.character = 4;
        apply_loadout(cultist_profile, addon);
        CHECK(valid_profile(cultist_profile));
        cultist_profile.character = 8;
        CHECK(!valid_profile(cultist_profile));
        CHECK(!decode_b2c(record(cultist), 4, addon, error)); // The retail edition keeps 18/19 refused.
        fields = cultist;
        fields[14] = 20; // Not a player weapon in either numbering.
        CHECK(!decode_b2c(record(fields), 4, addon, error, true));
        fields[14] = 0x101; // Would wrap to the Beretta as a byte.
        CHECK(refused(fields, 1));
        auto truncated = record(ophelia);
        truncated.pop_back();
        CHECK(!decode_b2c(truncated, 1, again, error) && again == kept);
        CHECK(character_file_name(3) == std::string("Gabby.b2c") && character_file_name(7) == std::string("PROPHET.B2C") &&
              !character_file_name(8));
        return true;
    }

    bool files(const char* scratch)
    {
        const std::filesystem::path root = std::filesystem::path(scratch) / "character_files";
        std::filesystem::remove_all(root);
        std::filesystem::create_directories(root / "PLAYERS");
        {
            std::ofstream out(root / "PLAYERS" / "OPHELIA.B2C", std::ios::binary);
            const auto bytes = record(ophelia);
            out.write(reinterpret_cast<const char*>(bytes.data()), std::streamsize(bytes.size()));
        }
        {
            std::ofstream out(root / "PLAYERS" / "caleb.b2c", std::ios::binary);
            out << "short";
        }
        std::string error;
        CharacterLoadout loadout;
        CHECK(load_character_loadout(root, 1, loadout, error)); // Both names case-insensitive.
        CHECK(loadout.weapons[8] == 15);
        CHECK(!load_character_loadout(root, 0, loadout, error) && error.find("bytes") != std::string::npos);
        CHECK(!load_character_loadout(root, 2, loadout, error) && error.find("not found") != std::string::npos);
        CHECK(!load_character_loadout(root / "absent", 1, loadout, error));
        CHECK(loadout.weapons[8] == 15); // Unchanged by the refusals.
        {
            std::ofstream out(root / "PLAYERS" / "Gabby.b2c", std::ios::binary);
            out << std::string(b2c_file_limit + 1, '\0');
        }
        CHECK(!load_character_loadout(root, 3, loadout, error) && error.find("larger") != std::string::npos);
        std::filesystem::remove_all(root);
        return true;
    }

    // The four retail files decode to their characters' original loadouts.
    bool retail(const char* data)
    {
        constexpr std::array<std::array<std::uint8_t, 9>, 4> weapons{{{1, 3, 4, 9, 7, 10, 13, 6, 8},
                                                                      {1, 5, 2, 7, 10, 3, 12, 14, 15},
                                                                      {15, 4, 9, 6, 5, 13, 12, 14, 16},
                                                                      {9, 4, 7, 6, 13, 11, 8, 2, 12}}};
        constexpr std::array<std::array<std::uint8_t, 4>, 4> attributes{
            {{5, 3, 3, 1}, {2, 5, 1, 4}, {1, 3, 3, 5}, {5, 1, 5, 1}}};
        for (std::uint8_t character = 0; character < 4; ++character)
        {
            std::string error;
            CharacterLoadout loadout;
            if (!load_character_loadout(data, character, loadout, error))
                std::cerr << error << '\n';
            CHECK(load_character_loadout(data, character, loadout, error));
            CHECK(loadout.weapons == weapons[character] && loadout.attributes == attributes[character]);
        }
        std::cout << "Retail character files: four original loadouts\n";
        return true;
    }
} // namespace

int main(int argc, char** argv)
{
    if (argc < 2)
        return 2;
    const std::string name = argv[1];
    const bool ok = name == "decode"               ? decode()
                    : name == "files" && argc > 2  ? files(argv[2])
                    : name == "retail" && argc > 2 ? retail(argv[2])
                                                   : false;
    return ok ? 0 : 1;
}
