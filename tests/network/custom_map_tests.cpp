// Custom multiplayer maps. Nightmares: the add-on's worlds_ao/multi_ao/ Bloodbath maps on a
// Nightmares server, joined by a Nightmares client; a retail client is refused for its edition
// and a retail server cannot select the add-on maps. Bots play every add-on map. Data mods: a
// generated REZ adds a worlds/multi/ map that a server with the mod plays, a client with the
// same mod joins and a client without it is refused for its content.
#include "../resource_fixture.h"
#include "app/multiplayer_setup.h"
#include "client/network_client.h"
#include "game/original/PlayerObj.h"
#include "game/original/SoccerObjects.h"
#include "game/original/Spawner.h"
#include "game/original/WeaponDefs.h"
#include "net/character_files.h"
#include "game/game_settings.h"
#include "game/world_validation.h"
#include "server/network.h"
#include "server/session.h"
#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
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
        // The original prefix-only filter: community names without '_' or with punctuation.
        CHECK(multiplayer_map_path("worlds/multi/bbtower.dat", GAMETYPE_BLOODBATH, false));
        CHECK(multiplayer_map_path("worlds/multi/bb_hang'em high2.dat", GAMETYPE_TEAMPLAY, false));
        CHECK(multiplayer_map_path("worlds/multi/bb_2dm(castle).dat", GAMETYPE_BLOODBATH, false));
        CHECK(!multiplayer_map_path("worlds/multi/ctfx.dat", GAMETYPE_BLOODBATH, false));
        CHECK(multiplayer_map_path("worlds/multi/ctfx.dat", GAMETYPE_CTF, false));
        CHECK(!multiplayer_map_path("worlds/multi/bb.dat", GAMETYPE_BLOODBATH, false));
        CHECK(!multiplayer_map_path("worlds/multi/b.dat", GAMETYPE_BLOODBATH, false));
        CHECK(!multiplayer_map_path("worlds/multi/bb_Crypt.dat", GAMETYPE_BLOODBATH, false));
        CHECK(!multiplayer_map_path("worlds/multi/bb_../x.dat", GAMETYPE_BLOODBATH, false));
        CHECK(!multiplayer_map_path("worlds/multi/bb_crypt.dat", GAMETYPE_SINGLE, false));
        // Soccer: "soc" maps, only in the Nightmares edition (the ball is add-on art).
        CHECK(multiplayer_map_path("worlds_ao/multi_ao/soc_kickthehead1.dat", GAMETYPE_SOCCER, true));
        CHECK(multiplayer_map_path("worlds/multi/soc_custom.dat", GAMETYPE_SOCCER, true));
        CHECK(!multiplayer_map_path("worlds/multi/soc_custom.dat", GAMETYPE_SOCCER, false));
        CHECK(!multiplayer_map_path("worlds_ao/multi_ao/bb_techno.dat", GAMETYPE_SOCCER, true));
        CHECK(team_game_type(GAMETYPE_SOCCER) && network_game_type(GAMETYPE_SOCCER));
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
        // The add-on Male Cultist joins with MCULTIST.B2C: slots 8 and 9 hold the add-on numbering's
        // Combat Shotgun (18) and Flayer (19), the port's 52 and 53. The retail edition refuses them.
        profile.character = 4;
        CharacterLoadout loadout;
        CHECK(!load_character_loadout(retail.data_dir, 4, loadout, error));
        CHECK(load_character_loadout(nightmares.data_dir, 4, loadout, error, true));
        CHECK((loadout.weapons == std::array<std::uint8_t, 9>{1, 2, 4, 6, 9, 12, 15, 52, 53}) &&
              (loadout.attributes == std::array<std::uint8_t, 4>{4, 4, 3, 1}));
        apply_loadout(profile, loadout);
        CHECK(addon.prepare(nightmares, error) && plain.prepare(retail, error));
        auto now = NetworkClient::Clock::now();
        CHECK(addon.connect("127.0.0.1", network.port(), profile, now, error));
        profile = {};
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
        // The Male Cultist selects both add-on weapons from its file's slots (keys 9 and 0).
        const auto select = [&](DBYTE slot, DBYTE weapon)
        {
            CHECK(addon.command({CommandKind::WeaponSlot, slot}, error));
            for (unsigned tick = 0; tick < 120; ++tick)
            {
                now += std::chrono::microseconds(16667);
                CHECK(session.tick(error) && network.pump(now, error) && addon.update(now, {}, true, error));
                const auto& state = addon.weapons().state();
                if (state && state->weapons[0] == weapon)
                    return state->character == 4;
            }
            std::cerr << "slot " << int(slot) << " did not select weapon " << int(weapon) << '\n';
            return false;
        };
        CHECK(select(8, WEAP_COMBATSHOTGUN) && select(9, WEAP_FLAYER));
        const auto& roster = addon.players().roster();
        CHECK(std::any_of(roster.begin(), roster.end(),
                          [](const auto& p) { return p.name == "Nightmare" && p.character == 4; }));
        CHECK(addon.disconnect(now));
        CHECK(network.close());
        std::cout << "Nightmares server on bb_techno: add-on client joined beside two bots, retail client refused "
                     "for its edition, retail server refused the add-on map\n";
        return true;
    }
    // Soccer over the network: a goal and an own goal through the authored goal objects reach
    // every client's scores, notices and crowd sounds; the Spawner throws in the next ball.
    bool soccer(const char* data)
    {
        std::string error;
        Config retail;
        retail.data_dir = path_from_utf8(data);
        Config config = retail;
        config.nightmares = true;
        MultiplayerRules rules;
        rules.end = MatchEnd::Never;
        rules.zombie_ball = true;
        constexpr const char* map = "worlds_ao/multi_ao/soc_kickthehead1";
        {
            ServerSession refused;
            CHECK(!refused.start(retail, map, GAMETYPE_SOCCER, error, rules));
            ServerSession wrong_mode;
            CHECK(!wrong_mode.start(config, map, GAMETYPE_BLOODBATH, error, rules));
            error.clear();
        }
        ServerSession server;
        CHECK(server.start(config, map, GAMETYPE_SOCCER, error, rules));
        ServerNetwork network(server);
        network.lan_discovery = false;
        CHECK(network.listen("127.0.0.1", 0, 3, error));
        NetworkClient clients[2];
        auto now = NetworkClient::Clock::now();
        for (unsigned i = 0; i < 2; ++i)
        {
            JoinProfile profile;
            profile.team = DBYTE(i + 1);
            profile.name = i ? "Red striker" : "Blue striker";
            CHECK(clients[i].prepare(config, error) &&
                  clients[i].connect("127.0.0.1", network.port(), profile, now, error));
        }
        const auto until = [&](auto condition)
        {
            for (unsigned tick = 0; tick < 1200; ++tick)
            {
                now += std::chrono::microseconds(16667);
                CHECK(server.tick(error) && network.pump(now, error));
                for (auto& client : clients)
                {
                    CHECK(client.update(now, {}, true, error));
                    std::vector<PrivateEvent> events;
                    client.take_events(events);
                }
                if (condition())
                    return true;
            }
            error = "Soccer condition deadline";
            return false;
        };
        CHECK(until([&] { return clients[0].ready() && clients[1].ready() && clients[1].players().roster().size() == 2; }));
        CHECK(clients[0].players().mode() == GAMETYPE_SOCCER && clients[0].players().team() == 1);
        auto& game = const_cast<GameSession&>(server.game());
        SoccerBall* ball = nullptr;
        SoccerGoal* goals[2]{};
        Spawner* spawn = nullptr;
        for (auto id : game.objects.snapshot())
        {
            auto* object = game.objects.get(id)->game.get();
            if (auto* b = dynamic_cast<SoccerBall*>(object))
                ball = b;
            else if (auto* g = dynamic_cast<SoccerGoal*>(object))
                goals[g->team - 1] = g;
            else if (auto* s = dynamic_cast<Spawner*>(object))
                spawn = s;
        }
        CHECK(ball && goals[0] && goals[1] && spawn);
        const auto ball_id = game.objects.get(ball->m_hObject)->id;
        CHECK(same_name(game.objects.get(ball_id)->state.m_Filename, "models_ao/worldobjects_ao/headball.abc"));
        CHECK(until([&] { return clients[0].world().get(ball_id) && clients[1].world().get(ball_id); }));
        auto* blue = dynamic_cast<CPlayerObj*>(game.objects.get(clients[0].joined().object)->game.get());
        CHECK(blue && game.server.GetClientTeam(blue->GetClient()) == 1);
        // Explicit stimuli through the original touch handlers: the striker touches the ball,
        // then the ball touches the red team's goal.
        CHECK(game.objects.engine_message(ball->m_hObject, MID_TOUCHNOTIFY, blue->m_hObject) &&
              ball->last_player == blue->m_hObject);
        CHECK(game.objects.engine_message(goals[1]->m_hObject, MID_TOUCHNOTIFY, ball->m_hObject));
        CHECK(goals[1]->scores == 1 && goals[1]->score_error.empty() && blue->m_Frags == 5 && spawn->spawned == 1);
        CHECK(until(
            [&]
            {
                return clients[0].players().team_frags()[0] == 5 && clients[1].players().team_frags()[0] == 5 &&
                       clients[0].speech().goal_notices == 1 && clients[1].speech().goal_notices == 1;
            }));
        CHECK(clients[1].players().player(clients[0].joined().object)->frags == 5);
        CHECK(clients[0].speech().goal_sounds == 1 && clients[1].speech().goal_sounds == 1);
        const auto& mine = clients[0].speech().notices();
        const auto& theirs = clients[1].speech().notices();
        CHECK(!mine.empty() && mine.back().text == "You scored a goal!");
        CHECK(!theirs.empty() && theirs.back().text.starts_with("Blue striker scored a goal for "));
        // The thrown-in replacement ball scores into the striker's own goal (NegTeamFrags is on).
        auto* next = dynamic_cast<SoccerBall*>(game.server.HandleToObject(spawn->last_child));
        CHECK(next && next != ball && same_name(game.objects.get(spawn->last_child)->state.m_Filename,
                                                "models_ao/worldobjects_ao/headball.abc"));
        CHECK(game.objects.engine_message(next->m_hObject, MID_TOUCHNOTIFY, blue->m_hObject));
        CHECK(game.objects.engine_message(goals[0]->m_hObject, MID_TOUCHNOTIFY, next->m_hObject));
        CHECK(goals[0]->scores == 1 && blue->m_Frags == 0 && spawn->spawned == 2);
        CHECK(until(
            [&]
            {
                return clients[1].players().team_frags()[0] == 0 && clients[0].speech().goal_notices == 2 &&
                       clients[1].speech().goal_notices == 2;
            }));
        CHECK(clients[0].speech().notices().back().text == "You scored in the wrong goal!");
        // CMSG_PLAYERMESSAGE: "<name>:" + text with %n expanded, %k/%s empty (never
        // assigned in the source), other %x kept; every client shows it with the sound.
        CHECK(clients[0].chat("gg %n%k%s 100%% %", error));
        CHECK(until([&] { return clients[0].speech().chat_lines == 1 && clients[1].speech().chat_lines == 1; }));
        for (const auto& client : clients)
            CHECK(client.speech().notices().back().text == "Blue striker:gg Blue striker 100%% %" &&
                  client.speech().chat_sounds == 1);
        const auto console = server.take_chat();
        CHECK(console.size() == 1 && console[0] == "Blue striker:gg Blue striker 100%% %");
        // Flood bound: a burst of four lines, the rest dropped until the allowance returns.
        for (int i = 0; i < 6; ++i)
            CHECK(clients[1].chat("spam", error));
        CHECK(until([&] { return clients[0].speech().chat_lines == 5 && server.chat_drops == 2; }));
        CHECK(server.chat_messages == 5 && server.chat_failures == 0);
        // SMSG_PINGTIMES: both clients learn both measured pings (at least 1 ms).
        CHECK(until(
            [&]
            {
                for (const auto& client : clients)
                    for (const auto& p : client.players().roster())
                        if (p.ping <= 0)
                            return false;
                return network.ping_updates > 0;
            }));
        for (auto& client : clients)
            CHECK(client.disconnect(now));
        CHECK(network.close());
        std::cout << "Soccer on soc_kickthehead1: retail refused, replicated ball, goal and own goal scores, "
                     "notices and crowd sounds on both clients, thrown-in balls, pings passed\n";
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
        // Soccer: two bots per team go for the ball on both soccer maps.
        for (const char* map : {"worlds_ao/multi_ao/soc_kickthehead1", "worlds_ao/multi_ao/soc_kickthehead2"})
        {
            MultiplayerRules rules;
            rules.bots = 4;
            rules.end = MatchEnd::Never;
            ServerSession session;
            CHECK(session.start(config, map, GAMETYPE_SOCCER, error, rules));
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(240);
            while (!session.bot_navigation_builds && std::chrono::steady_clock::now() < deadline)
                CHECK(session.tick(error));
            CHECK(session.bot_navigation_builds == 1);
            for (unsigned i = 0; i < 120 * 60; ++i)
            {
                CHECK(session.tick(error));
                for (const auto& warning : session.take_warnings())
                {
                    error = warning;
                    CHECK(warning.find("Bot") == std::string::npos);
                }
            }
            const auto& teams = session.game().server.team_frags;
            std::cout << map << ": ball goals " << session.bot_ball_goals << ", team scores " << teams[0] << '/'
                      << teams[1] << ", shots " << session.bot_shots << std::endl;
            CHECK(session.bot_ball_goals > 0 && session.bot_failures == 0 && session.movement_failures == 0 &&
                  session.control_failures == 0);
        }
        return true;
    }
    // A data-only mod archive holding `bytes` as worlds/multi/<name>.dat.
    bool write_mod(const std::filesystem::path& file, const std::string& name, const std::vector<std::uint8_t>& bytes)
    {
        test_resource::Directory dir;
        dir.children["worlds"].children["multi"].files[name + ".dat"] = bytes;
        test_resource::Writer archive;
        archive.b.resize(168);
        archive.b[0] = archive.b[62] = archive.b[124] = 13;
        archive.b[1] = archive.b[63] = archive.b[125] = 10;
        archive.b[126] = 26;
        archive.patch(127, 1);
        const auto [offset, size] = test_resource::write_dir(archive, dir);
        archive.patch(131, offset);
        archive.patch(135, size);
        std::error_code ec;
        std::filesystem::create_directories(file.parent_path(), ec);
        std::ofstream out(file, std::ios::binary);
        out.write(reinterpret_cast<const char*>(archive.b.data()), static_cast<std::streamsize>(archive.b.size()));
        return !ec && out.good();
    }
    bool mods(const char* data, const char* scratch)
    {
        std::string error;
        Config retail;
        retail.data_dir = path_from_utf8(data);
        // The custom map is a renamed copy of a retail one; a second mod differs in one byte.
        std::vector<std::uint8_t> crypt;
        {
            Resources base;
            CHECK(base.mount_game(retail, error) && base.read("worlds/multi/bb_crypt.dat", crypt, error));
        }
        const auto directory = std::filesystem::absolute(path_from_utf8(scratch));
        const auto mod = directory / "custom_maps.rez", other = directory / "other_maps.rez";
        CHECK(write_mod(mod, "bb_modcrypt", crypt));
        auto changed = crypt;
        changed.back() ^= 1;
        CHECK(write_mod(other, "bb_modcrypt", changed));
        Config modded = retail, different = retail;
        modded.overlays = {mod};
        different.overlays = {other};
        // The host page lists the mod's map beside the retail ones.
        {
            Resources resources;
            CHECK(resources.mount_game(modded, error));
            MultiplayerSetup setup;
            CHECK(setup.load(resources, modded, error));
            const auto maps = setup.mode_maps();
            CHECK(std::find(maps.begin(), maps.end(), "worlds/multi/bb_modcrypt.dat") != maps.end() &&
                  std::find(maps.begin(), maps.end(), "worlds/multi/bb_crypt.dat") != maps.end());
        }
        MultiplayerRules rules;
        rules.end = MatchEnd::Never;
        {
            ServerSession missing;
            CHECK(!missing.start(retail, "multi/bb_modcrypt", GAMETYPE_BLOODBATH, error, rules));
            error.clear();
        }
        // A community map's object the port cannot create is left out in a network game only: a copy
        // whose RandomSoundFX class is renamed to an unknown one plays over the network, counted as
        // skipped, and stays refused when the same world loads as a local game.
        {
            const auto class_name = std::string_view("\x0d\0RandomSoundFX", 15);
            const auto found = std::search(crypt.begin(), crypt.end(), class_name.begin(), class_name.end());
            CHECK(found != crypt.end());
            auto unknown = crypt;
            unknown[std::size_t(found - crypt.begin()) + class_name.size() - 1] = 'Y';
            const auto unknown_mod = directory / "unknown_maps.rez";
            CHECK(write_mod(unknown_mod, "bb_modunknown", unknown));
            Config custom = retail;
            custom.overlays = {unknown_mod};
            {
                ServerSession network_game;
                CHECK(network_game.start(custom, "multi/bb_modunknown", GAMETYPE_BLOODBATH, error, rules));
                const auto& entries = network_game.game().entries;
                CHECK(std::count_if(entries.begin(), entries.end(), [](const WorldEntry& e)
                                    { return e.state == EntryState::SkippedCustom; }) == 1);
                for (unsigned i = 0; i < 120; ++i)
                    CHECK(network_game.tick(error));
            }
            auto local = std::make_unique<GameSession>();
            CHECK(local->initialize() && local->resources.mount_game(custom, error));
            WorldValidation local_report;
            CHECK(!local->request_world("multi/bb_modunknown", error) ||
                  !check_world_initialization(*local, local_report, error));
            CHECK(local_report.unknown == 1);
            error.clear();
        }
        rules.bots = 2;
        ServerSession session;
        CHECK(session.start(modded, "multi/bb_modcrypt", GAMETYPE_BLOODBATH, error, rules));
        CHECK(session.game().world_path == "worlds/multi/bb_modcrypt.dat");
        ServerNetwork network(session);
        network.lan_discovery = false;
        CHECK(network.listen("127.0.0.1", 0, unsigned(max_players), error));
        NetworkClient with_mod, without, other_mod;
        JoinProfile profile;
        CHECK(with_mod.prepare(modded, error) && without.prepare(retail, error) && other_mod.prepare(different, error));
        auto now = NetworkClient::Clock::now();
        profile.name = "Modded";
        CHECK(with_mod.connect("127.0.0.1", network.port(), profile, now, error));
        profile.name = "Plain";
        CHECK(without.connect("127.0.0.1", network.port(), profile, now, error));
        profile.name = "Other";
        CHECK(other_mod.connect("127.0.0.1", network.port(), profile, now, error));
        const auto closed = [](const NetworkClient& c) { return c.phase() == NetworkClient::Phase::Closed; };
        bool joined = false;
        for (unsigned tick = 0; tick < 1800 && !(joined && closed(without) && closed(other_mod)); ++tick)
        {
            now += std::chrono::microseconds(16667);
            CHECK(session.tick(error) && network.pump(now, error));
            CHECK(with_mod.update(now, {}, true, error) && !closed(with_mod));
            for (auto* refused : {&without, &other_mod})
                if (!closed(*refused))
                    CHECK(refused->update(now, {}, true, error));
            joined = joined || with_mod.ready();
        }
        const auto content = reject_text(std::uint32_t(Reject::Content));
        CHECK(joined && with_mod.offer().path == "worlds/multi/bb_modcrypt.dat");
        CHECK(closed(without) && without.reason() == content && closed(other_mod) && other_mod.reason() == content);
        CHECK(session.player_count() == 3 && session.bot_count() == 2);
        // Bots route on the mod map like any other.
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(180);
        while (!session.bot_navigation_builds && std::chrono::steady_clock::now() < deadline)
        {
            now += std::chrono::microseconds(16667);
            CHECK(session.tick(error) && network.pump(now, error) && with_mod.update(now, {}, true, error));
        }
        for (unsigned i = 0; i < 60 * 20; ++i)
        {
            now += std::chrono::microseconds(16667);
            CHECK(session.tick(error) && network.pump(now, error) && with_mod.update(now, {}, true, error));
        }
        CHECK(session.bot_navigation_builds == 1 && session.bot_routes > 0 && session.bot_failures == 0 &&
              session.movement_failures == 0);
        CHECK(with_mod.disconnect(now));
        CHECK(network.close());
        std::cout << "Mod map bb_modcrypt: listed for hosting, played by a modded server with bots, joined by a "
                     "client with the same mod; clients without it or with a different mod refused for content\n";
        return true;
    }
    // Diagnostic (not registered): every multiplayer map a mod archive adds, started on a server
    // with that mod and simulated for five seconds; with bots > 0 also until their navigation
    // graph and 20 s more. Prints one line per map and passes only when every map runs.
    bool pack(const char* data, const char* archive, bool nightmares, unsigned bots, std::string_view only)
    {
        std::string error;
        Config config;
        config.data_dir = path_from_utf8(data);
        config.nightmares = nightmares;
        config.overlays = {std::filesystem::absolute(path_from_utf8(archive))};
        Resources mod;
        CHECK(mod.mount(config.overlays.front(), error));
        std::vector<std::pair<std::string, unsigned>> maps;
        for (const auto& [path, entry] : mod.index())
            for (const unsigned mode : {unsigned(GAMETYPE_BLOODBATH), unsigned(GAMETYPE_CTF)})
                if (multiplayer_map_path(path, mode, nightmares) && path.find(only) != std::string::npos)
                    maps.emplace_back(path, mode);
        std::size_t passed = 0;
        for (const auto& [path, mode] : maps)
        {
            MultiplayerRules rules;
            rules.end = MatchEnd::Never;
            rules.bots = bots;
            ServerSession session;
            std::string failure;
            const auto started = std::chrono::steady_clock::now();
            bool ok = session.start(config, path, mode, failure, rules);
            for (unsigned i = 0; ok && i < 300; ++i)
                ok = session.tick(failure);
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(240);
            while (ok && bots && !session.bot_navigation_builds && std::chrono::steady_clock::now() < deadline)
                ok = session.tick(failure);
            for (unsigned i = 0; ok && bots && i < 60 * 20; ++i)
                ok = session.tick(failure);
            std::vector<std::string> warnings = session.take_warnings();
            const double seconds =
                std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();
            std::cout << (ok ? "OK   " : "FAIL ") << path << (mode == GAMETYPE_CTF ? " (CTF)" : "") << " "
                      << int(seconds) << " s";
            if (ok && bots)
                std::cout << ", navigation " << session.bot_navigation_builds << ", routes " << session.bot_routes
                          << ", shots " << session.bot_shots << ", bot failures " << session.bot_failures
                          << ", nodes " << session.bot_navigation().nodes().size() << ", edges "
                          << session.bot_navigation().edges().size() << ", probes "
                          << session.bot_navigation().report().probes << ", candidates "
                          << session.bot_navigation().report().candidates << ", generation "
                          << session.bot_navigation().report().seconds << " s, largest component "
                          << session.bot_navigation().report().largest_component;
            if (!ok)
                std::cout << ": " << failure;
            for (const auto& warning : warnings)
                std::cout << "\n     warning: " << warning;
            std::cout << std::endl;
            passed += ok;
        }
        std::cout << passed << " of " << maps.size() << " maps run" << std::endl;
        return passed == maps.size();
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
    if (argc == 3 && mode == "soccer")
        return soccer(argv[2]) ? 0 : 1;
    if (argc >= 4 && argc <= 7 && mode == "pack")
        return pack(argv[2], argv[3], argc > 4 && std::string_view(argv[4]) == "nightmares",
                    argc > 5 ? unsigned(std::atoi(argv[5])) : 0, argc > 6 ? std::string_view(argv[6]) : "")
                   ? 0
                   : 1;
    if (argc == 4 && mode == "mods")
        return mods(argv[2], argv[3]) ? 0 : 1;
    return 1;
}
