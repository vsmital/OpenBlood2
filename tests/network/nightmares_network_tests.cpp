// Nightmares multiplayer: the add-on's worlds_ao/multi_ao/ Bloodbath maps on a Nightmares
// server, joined by a Nightmares client; a retail client is refused for its edition and a
// retail server cannot select the add-on maps. Bots play every add-on map.
#include "client/network_client.h"
#include "game/game_settings.h"
#include "server/network.h"
#include "server/session.h"
#include <chrono>
#include <iostream>
using namespace OpenBlood2;
using namespace OpenBlood2::Net;
#define CHECK(x)                                                                                                       \
    do                                                                                                                 \
    {                                                                                                                  \
        if (!(x))                                                                                                      \
        {                                                                                                              \
            std::cerr << __LINE__ << ": " #x " : " << error << '\n';                                                   \
            return false;                                                                                              \
        }                                                                                                              \
    } while (false)
namespace
{
    constexpr const char* addon_maps[] = {"worlds_ao/multi_ao/bb_techno", "worlds_ao/multi_ao/bb_sewers",
                                          "worlds_ao/multi_ao/bb_dungeon", "worlds_ao/multi_ao/bb_grayskull"};
    bool paths()
    {
        const std::string error;
        CHECK(multiplayer_map_path("worlds/multi/bb_crypt.dat", GAMETYPE_BLOODBATH, false));
        CHECK(multiplayer_map_path("worlds/multi/bb_crypt.dat", GAMETYPE_TEAMPLAY, true));
        CHECK(!multiplayer_map_path("worlds/multi/bb_crypt.dat", GAMETYPE_CTF, true));
        CHECK(multiplayer_map_path("worlds/multi/ctf_temple.dat", GAMETYPE_CTF, false));
        CHECK(multiplayer_map_path("worlds_ao/multi_ao/bb_techno.dat", GAMETYPE_BLOODBATH, true));
        CHECK(!multiplayer_map_path("worlds_ao/multi_ao/bb_techno.dat", GAMETYPE_BLOODBATH, false));
        CHECK(!multiplayer_map_path("worlds_ao/multi_ao/soc_kickthehead1.dat", GAMETYPE_BLOODBATH, true));
        CHECK(!multiplayer_map_path("worlds_ao/caleb1_cc_c.dat", GAMETYPE_BLOODBATH, true));
        CHECK(!multiplayer_map_path("worlds/multi/bb_.dat", GAMETYPE_BLOODBATH, false));
        CHECK(!multiplayer_map_path("worlds/multi/bb_Crypt.dat", GAMETYPE_BLOODBATH, false));
        CHECK(!multiplayer_map_path("worlds/multi/bb_../x.dat", GAMETYPE_BLOODBATH, false));
        CHECK(!multiplayer_map_path("worlds/multi/bb_crypt.dat", GAMETYPE_SINGLE, false));
        // The join offer names a map either edition may hold; Hello decides which one applies.
        std::vector<std::uint8_t> bytes;
        WorldOffer offer{1, GAMETYPE_BLOODBATH, 16, "worlds_ao/multi_ao/bb_techno.dat"};
        AdmissionMessage decoded;
        CHECK(encode_admission(offer, bytes) && decode_admission(bytes, decoded) == DecodeAdmission::Ok &&
              std::get<WorldOffer>(decoded) == offer);
        offer.path = "worlds_ao/multi_ao/soc_kickthehead1.dat";
        CHECK(!encode_admission(offer, bytes));
        offer.path = "worlds_ao/caleb1_cc_c.dat";
        CHECK(!encode_admission(offer, bytes));
        std::cout << "Multiplayer map paths: retail and add-on Bloodbath/CTF folders, refusals passed\n";
        return true;
    }
    bool join(const char* data)
    {
        std::string error;
        Config retail;
        retail.data_dir = path_from_utf8(data);
        Config nightmares = retail;
        nightmares.nightmares = true;
        MultiplayerRules rules;
        rules.end = MatchEnd::Never;
        {
            ServerSession refused;
            CHECK(!refused.start(retail, addon_maps[0], GAMETYPE_BLOODBATH, error, rules));
            error.clear();
        }
        rules.bots = 2;
        for (std::size_t i = 1; i < std::size(addon_maps); ++i)
            rules.following_maps.push_back(addon_maps[i]);
        rules.following_maps.push_back("multi/bb_crypt"); // Retail maps stay in the add-on rotation.
        ServerSession session;
        CHECK(session.start(nightmares, addon_maps[0], GAMETYPE_BLOODBATH, error, rules));
        CHECK(session.edition() == Edition::Nightmares &&
              session.game().world_path == "worlds_ao/multi_ao/bb_techno.dat");
        ServerNetwork network(session);
        network.lan_discovery = false;
        CHECK(network.listen("127.0.0.1", 0, unsigned(max_players), error));
        NetworkClient addon, plain;
        JoinProfile profile;
        profile.name = "Nightmare";
        CHECK(addon.prepare(nightmares, error) && plain.prepare(retail, error));
        auto now = NetworkClient::Clock::now();
        CHECK(addon.connect("127.0.0.1", network.port(), profile, now, error));
        profile.name = "Retail";
        CHECK(plain.connect("127.0.0.1", network.port(), profile, now, error));
        bool joined = false;
        for (unsigned tick = 0; tick < 1800 && !(joined && plain.phase() == NetworkClient::Phase::Closed); ++tick)
        {
            now += std::chrono::microseconds(16667);
            CHECK(session.tick(error) && network.pump(now, error));
            CHECK(addon.update(now, {}, true, error) && addon.phase() != NetworkClient::Phase::Closed);
            if (plain.phase() != NetworkClient::Phase::Closed)
                CHECK(plain.update(now, {}, true, error));
            joined = joined || addon.ready();
        }
        CHECK(joined && addon.offer().path == "worlds_ao/multi_ao/bb_techno.dat");
        CHECK(plain.phase() == NetworkClient::Phase::Closed &&
              plain.reason() == reject_text(std::uint32_t(Reject::Edition)));
        CHECK(session.player_count() == 3 && session.bot_count() == 2);
        CHECK(addon.disconnect(now));
        CHECK(network.close());
        std::cout << "Nightmares server on bb_techno: add-on client joined beside two bots, retail client refused "
                     "for its edition, retail server refused the add-on map\n";
        return true;
    }
    // Three bots on every add-on map for a minute after their navigation graph.
    bool bots(const char* data)
    {
        std::string error;
        Config config;
        config.data_dir = path_from_utf8(data);
        config.nightmares = true;
        for (const char* map : addon_maps)
        {
            MultiplayerRules rules;
            rules.bots = 3;
            rules.bot_skill = 4;
            rules.end = MatchEnd::Never;
            ServerSession session;
            CHECK(session.start(config, map, GAMETYPE_BLOODBATH, error, rules));
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(240);
            while (!session.bot_navigation_builds && std::chrono::steady_clock::now() < deadline)
                CHECK(session.tick(error));
            CHECK(session.bot_navigation_builds == 1);
            for (unsigned i = 0; i < 60 * 60; ++i)
            {
                CHECK(session.tick(error));
                for (const auto& warning : session.take_warnings())
                {
                    error = warning;
                    CHECK(warning.find("Bot") == std::string::npos);
                }
            }
            std::cout << map << ": routes " << session.bot_routes << ", sightings " << session.bot_sightings
                      << ", shots " << session.bot_shots << ", items " << session.bot_item_goals << ", respawns "
                      << session.bot_respawns << std::endl;
            CHECK(session.bot_routes > 0 && session.bot_failures == 0 && session.movement_failures == 0 &&
                  session.control_failures == 0);
        }
        std::cout << "Bots on every Nightmares Bloodbath map passed\n";
        return true;
    }
} // namespace
int main(int argc, char** argv)
{
    const std::string_view mode = argc > 1 ? argv[1] : "";
    if (mode == "paths")
        return paths() ? 0 : 1;
    if (argc == 3 && mode == "join")
        return join(argv[2]) ? 0 : 1;
    if (argc == 3 && mode == "bots")
        return bots(argv[2]) ? 0 : 1;
    return 1;
}
