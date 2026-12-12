#include "game/client_replication.h"
#include "game/game_settings.h"
#include "game/original/Door.h"
#include "game/original/FlagObjects.h"
#include "game/original/RotatingDoor.h"
#include "game/original/GameStartPoint.h"
#include "game/original/PickupObject.h"
#include "game/original/PlayerObj.h"
#include "game/original/ProximityBomb.h"
#include "game/original/Trigger.h"
#include "game/weapon_messages.h"
#include "game/original/WeaponDefs.h"
#include "server/bot_brain.h"
#include "server/bots.h"
#include "server/host_thread.h"
#include "server/session.h"
#include "engine/atomic_file.h"
#include "engine/resources.h"
#include "engine/user_directory.h"
#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <functional>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <map>
#include <set>
#include <sstream>
#include <thread>
using namespace OpenBlood2;
using namespace OpenBlood2::Net;
#define CHECK(x)                                                                                                       \
    do                                                                                                                 \
    {                                                                                                                  \
        if (!(x))                                                                                                      \
        {                                                                                                              \
            std::cerr << __LINE__ << ": " #x " " << error << '\n';                                                     \
            return false;                                                                                              \
        }                                                                                                              \
    } while (false)
namespace
{
    std::size_t crypt_nodes = 0, crypt_edges = 0; // run()'s generated bb_crypt graph, for cache().
    // Headless: names, profile validity and the shared --bots option.
    bool profiles()
    {
        std::string error;
        for (std::uint64_t i = 0; i < 16; ++i)
        {
            const auto profile = bot_profile(i);
            CHECK(valid_profile(profile) && profile.character == i % 4 && profile.team == 0);
            for (std::uint64_t j = 0; j < i; ++j)
                CHECK(bot_profile(j).name != profile.name);
        }
        CHECK(bot_profile(0).name == "Caleb (bot)" && bot_profile(5).name == "Ophelia (bot 2)");
        // A configured list repeats in order; names count each character's own bots.
        const std::vector<std::uint8_t> chosen{2, 2, 7};
        CHECK(bot_profile(0, chosen).name == "Ishmael (bot)" && bot_profile(1, chosen).name == "Ishmael (bot 2)" &&
              bot_profile(2, chosen).name == "Prophet (bot)" && bot_profile(2, chosen).character == 7 &&
              bot_profile(3, chosen).name == "Ishmael (bot 3)" && bot_profile(5, chosen).name == "Prophet (bot 2)");
        for (std::uint64_t i = 0; i < 16; ++i)
            for (std::uint64_t j = 0; j < i; ++j)
                CHECK(bot_profile(j, chosen).name != bot_profile(i, chosen).name);
        MultiplayerRules rules;
        CHECK(rules.bots == 0 && rules.valid());
        CHECK(parse_match_option("--bots", "15", rules) && rules.bots == 15 && rules.valid());
        CHECK(!parse_match_option("--bots", "16", rules) && !parse_match_option("--bots", "-1", rules));
        rules.bots = 16;
        CHECK(!rules.valid());
        rules = {};
        CHECK(rules.bot_skill == 3 && parse_match_option("--bot-skill", "5", rules) && rules.bot_skill == 5);
        CHECK(!parse_match_option("--bot-skill", "0", rules) && !parse_match_option("--bot-skill", "6", rules));
        rules.bot_skill = 0;
        CHECK(!rules.valid());
        std::cout << "Bot profiles and --bots option passed\n";
        return true;
    }
    std::vector<std::string> bot_names(const ServerSession& session)
    {
        return session.bot_names();
    }
    // Headless: B3 tables and angle helpers.
    bool brain(const char* example)
    {
        std::string error;
        // Harder skills react faster, aim tighter, turn faster and see further.
        for (unsigned level = 1; level < 5; ++level)
        {
            const auto a = bot_skill(level), b = bot_skill(level + 1);
            CHECK(b.reaction < a.reaction && b.aim_error < a.aim_error && b.turn_rate > a.turn_rate &&
                  b.vision > a.vision && b.awareness > a.awareness && b.agility > a.agility);
        }
        CHECK(bot_skill(0).reaction == bot_skill(1).reaction && bot_skill(9).reaction == bot_skill(5).reaction);
        for (const auto& skill : default_bot_skills())
            CHECK(valid_bot_skill(skill));
        // Optional bots_customization.cfg: overrides by level.field, all or nothing.
        {
            std::filesystem::path dir;
            CHECK(user_directory(dir, error));
            const auto path = dir / "bot_skills_test.cfg";
            const auto write = [&](std::string_view text)
            {
                std::ofstream out(path, std::ios::binary | std::ios::trunc);
                out << text;
                return out.good();
            };
            auto table = default_bot_skills();
            bool found = true;
            std::filesystem::remove(path);
            CHECK(load_bot_skills(path, table, found, error) && !found && table == default_bot_skills());
            CHECK(write("# Gentler easy bots\n1.reaction = 2.5\r\n1.aim_error=0.4\n\n5.vision=8000\n"));
            CHECK(load_bot_skills(path, table, found, error) && found);
            CHECK(table[0].reaction == 2.5f && table[0].aim_error == .4f && table[4].vision == 8000 &&
                  table[0].turn_rate == default_bot_skills()[0].turn_rate);
            CHECK(bot_skill(1, table).reaction == 2.5f && bot_skill(1).reaction == default_bot_skills()[0].reaction);
            const auto refused = [&](std::string_view text)
            {
                auto before = table;
                return write(text) && !load_bot_skills(path, before, found, error) && before == table &&
                       !error.empty();
            };
            CHECK(refused("1.speed=3\n"));                  // Unknown field.
            CHECK(refused("6.reaction=1\n"));               // No such level.
            CHECK(refused("1.reaction=1\n1.reaction=2\n")); // Duplicate.
            CHECK(refused("1.reaction=9\n"));               // Out of bounds.
            CHECK(refused("1.hearing=nan\n"));              // Not a number in range.
            CHECK(refused("1.reaction=0.5x\n"));            // Trailing text.
            CHECK(refused("1reaction=1\n"));                // Malformed key.
            CHECK(refused(std::string(17 * 1024, '#')));    // Over 16 KiB.
            // characters=: names in order, add-on ones included; all or nothing.
            std::vector<std::uint8_t> characters{9};
            CHECK(write("characters = Ishmael, gabby,Soul-Drudge, prophet\n1.reaction=2\n") &&
                  load_bot_skills(path, table, characters, found, error) &&
                  (characters == std::vector<std::uint8_t>{2, 3, 6, 7}) && table[0].reaction == 2);
            CHECK(write("1.reaction=2\n") && load_bot_skills(path, table, characters, found, error) &&
                  characters.size() == 4); // No line: unchanged.
            const auto refused_list = [&](std::string_view text)
            {
                auto before = table;
                auto list = characters;
                return write(text) && !load_bot_skills(path, before, list, found, error) && before == table &&
                       list == characters;
            };
            CHECK(refused_list("characters=caleb,nobody\n"));
            CHECK(refused_list("characters=caleb,\n"));
            CHECK(refused_list("characters=caleb\ncharacters=ophelia\n"));
            CHECK(refused_list("characters=" + std::string(16, 'x') + "\n"));
            std::string seventeen = "characters=caleb";
            for (int i = 0; i < 16; ++i)
                seventeen += ",caleb";
            CHECK(refused_list(seventeen + "\n"));
            std::filesystem::remove(path);
            // The shipped example lists exactly the built-in values.
            if (example)
            {
                auto loaded = default_bot_skills();
                for (auto& skill : loaded)
                    skill = {};
                CHECK(load_bot_skills(example, loaded, found, error) && found && loaded == default_bot_skills());
            }
        }
        // Weapons: original projectile data, preference and the splash band.
        const auto* beretta = bot_weapon(WEAP_BERETTA);
        const auto* ray = bot_weapon(WEAP_DEATHRAY);
        const auto* howitzer = bot_weapon(WEAP_HOWITZER);
        const auto* knife = bot_weapon(WEAP_MELEE);
        CHECK(beretta && ray && howitzer && knife && !bot_weapon(WEAP_PROXIMITYBOMB) && !bot_weapon(0));
        CHECK(beretta->speed == 0 && howitzer->speed > 0 && howitzer->splash && knife->melee);
        CHECK(bot_weapon_score(*ray, 500) > bot_weapon_score(*beretta, 500));
        CHECK(bot_weapon_score(*howitzer, 100) < bot_weapon_score(*beretta, 100));
        CHECK(bot_weapon_score(*knife, 40) > 0 && bot_weapon_score(*knife, 1000) == 0);
        // Pickup models as a client renders them.
        CHECK(bot_item("Models/Powerups/Health_pu.abc").item == BotItem::Health);
        CHECK(bot_item("models\\powerups\\NecroWard_pu.abc").item == BotItem::Armor);
        const auto tesla = bot_item("Models/Powerups/TeslaCannon_pu.abc");
        CHECK(tesla.item == BotItem::Weapon && tesla.weapon == WEAP_TESLACANNON);
        CHECK(bot_item("Models/Powerups/key.abc").item == BotItem::None &&
              bot_item("Models/Characters/Caleb.abc").item == BotItem::None);
        // Angles wrap; turning is capped and normalized.
        constexpr float pi = 3.14159265f;
        CHECK(std::abs(bot_angle(pi - .1f, -pi + .1f) + .2f) < 1e-4f);
        CHECK(std::abs(bot_turn(0, 1, .25f) - .25f) < 1e-6f && bot_turn(0, .1f, .25f) == .1f);
        CHECK(std::abs(bot_turn(pi - .05f, -pi + .05f, .25f) - (-pi + .05f)) < 1e-4f);
        // Teammate fire holds: in the line (with spread room), never behind the
        // shooter, beside the line or overhead; splash only near the target.
        {
            const DVector eye{0, 0, 0}, point{0, 0, 1000}, size{16, 32, 16};
            CHECK(bot_shot_blocked(eye, point, {0, 0, 500}, size, 0));
            CHECK(bot_shot_blocked(eye, point, {50, 0, 500}, size, 0));   // 50 < 16 + 16 + 30.
            CHECK(!bot_shot_blocked(eye, point, {100, 0, 500}, size, 0)); // Beside the line.
            CHECK(!bot_shot_blocked(eye, point, {0, 200, 500}, size, 0)); // Overhead.
            CHECK(!bot_shot_blocked(eye, point, {0, 0, -100}, size, 0));  // Behind the shooter.
            CHECK(!bot_shot_blocked(eye, point, {0, 0, 1200}, size, 0));  // Behind the target.
            CHECK(bot_shot_blocked(eye, point, {0, 0, 1200}, size, 250)); // Inside the splash.
            CHECK(!bot_shot_blocked(eye, eye, {0, 0, 0}, size, 0));       // Degenerate line.
            CHECK(howitzer->radius > 0 && beretta->radius == 0);
        }
        std::cout << "Bot brain tables, weapon scores, pickup models, aim angles and teammate holds passed\n";
        return true;
    }
    bool run(const char* data)
    {
        std::string error;
        Config config;
        config.data_dir = path_from_utf8(data);
        // CTest keeps each test's user directory between runs: start without a cache.
        {
            std::filesystem::path user;
            CHECK(user_directory(user, error));
            std::error_code ec;
            std::filesystem::remove_all(user / "cache" / "navigation", ec);
            CHECK(!ec);
        }
        MultiplayerRules rules;
        rules.bots = 3;
        rules.end = MatchEnd::Never;
        ServerSession session;
        CHECK(session.start(config, "multi/bb_crypt", GAMETYPE_BLOODBATH, error, rules));
        CHECK(session.bot_count() == 3 && session.player_count() == 3);
        const auto bots = session.bot_players();
        CHECK(bots.size() == 3 && session.is_bot(bots[0]) && !session.is_bot(0));
        const auto ticks = [&](unsigned count) -> bool
        {
            for (unsigned i = 0; i < count; ++i)
            {
                CHECK(session.tick(error));
                for (const auto& warning : session.take_warnings())
                {
                    error = warning;
                    CHECK(warning.find("Bot") == std::string::npos);
                }
            }
            return true;
        };
        // B1 checks drive the bots by intent; roaming (B2) is checked below.
        for (const auto bot : bots)
            CHECK(session.set_bot_roaming(bot, false));
        CHECK(ticks(180));
        CHECK(session.bot_collision_frames >= 60 && session.bot_reports > 0 && session.bot_weapon_frames > 0);
        CHECK(session.bot_failures == 0 && session.movement_failures == 0 && session.control_failures == 0);
        // Reports are replayed by the authoritative server: the ACK position moves.
        const auto position = [&](std::uint64_t player, DVector& out) -> bool
        {
            std::optional<MovementAck> ack;
            CHECK(session.movement_ack(player, ack) && ack);
            out = ack->accepted.position;
            return true;
        };
        bool moved = false;
        for (unsigned turn = 0; turn < 4 && !moved; ++turn)
        {
            DVector before, after;
            CHECK(position(bots[0], before));
            BotIntent walk;
            walk.input.forward = walk.input.run = true;
            walk.aim = PlayerRotation{0, float(turn) * 1.5707964f};
            CHECK(session.set_bot_intent(bots[0], walk));
            CHECK(ticks(60) && position(bots[0], after));
            moved = std::hypot(after.x - before.x, after.z - before.z) > 32;
        }
        CHECK(moved && session.set_bot_intent(bots[0], {}));
        BotIntent invalid;
        invalid.aim = PlayerRotation{std::nanf(""), 0};
        CHECK(!session.set_bot_intent(bots[0], invalid) && !session.set_bot_intent(999999, {}));
        // Hearing (B5): a bot firing is heard through the client audio stream by
        // the bots within its sound's radius, attributed to its object and position.
        {
            MovementSetup shooter;
            CHECK(session.movement_setup(bots[1], shooter, error));
            BotIntent fire;
            fire.primary = true;
            CHECK(session.set_bot_intent(bots[1], fire));
            const auto heard = session.bot_sounds_heard;
            CHECK(ticks(60) && session.set_bot_intent(bots[1], {}));
            const auto at = session.bot_position(bots[1]);
            CHECK(at);
            unsigned listeners = 0;
            for (const auto listener : {bots[0], bots[2]})
            {
                const auto* mind = session.bot_mind(listener);
                CHECK(mind);
                // Earlier footsteps of the walking bot may be what it remembers.
                if (mind->heard != shooter.owner.object)
                    continue;
                ++listeners;
                CHECK(std::hypot(mind->heard_at.x - at->x, mind->heard_at.z - at->z) < 600);
            }
            const auto* self = session.bot_mind(bots[1]);
            CHECK(self && self->heard != shooter.owner.object); // Never its own noise.
            std::cout << "Bot hearing: " << listeners << " of 2 bots heard the shots ("
                      << session.bot_sounds_heard - heard << " perceptions)\n";
        }
        // Death through the original damage path, then the bot's own USE respawn.
        auto& game = const_cast<GameSession&>(session.game());
        MovementSetup attacker_setup, victim_setup;
        CHECK(session.movement_setup(bots[0], attacker_setup, error) &&
              session.movement_setup(bots[1], victim_setup, error));
        auto* attacker = dynamic_cast<CPlayerObj*>(game.objects.get(attacker_setup.owner.object)->game.get());
        auto* victim = dynamic_cast<CPlayerObj*>(game.objects.get(victim_setup.owner.object)->game.get());
        CHECK(attacker && victim && !victim->m_bDead);
        DVector target;
        CHECK(game.server.GetObjectPos(victim->m_hObject, &target) == DE_OK);
        auto message = game.server.StartMessageToObject(attacker, victim->m_hObject, damage_message);
        CHECK(message &&
              game.server.WriteDamage(message, {{0, 0, 1}, target, 1000, DamageType::Normal, attacker->m_hObject}) ==
                  DE_OK);
        CHECK(game.server.EndMessage(message) == DE_OK);
        CHECK(ticks(2) && victim->m_damage.IsDead());
        // Slow death (original 10 %) keeps the loadout alive for up to 15
        // seconds; the bot requests USE only once its loadout reports death.
        for (unsigned i = 0; i < 25 && !session.bot_respawns; ++i)
            CHECK(ticks(60));
        CHECK(!victim->m_bDead && !victim->m_damage.IsDead() && session.bot_respawn_requests > 0 &&
              session.bot_respawns == 1 && attacker->m_Frags == 1);
        // Ordered commands use the client sequence and are acknowledged.
        const auto commands = session.bot_commands;
        CHECK(session.queue_bot_command(bots[2], {CommandKind::NextWeapon}));
        CHECK(ticks(30) && session.bot_commands == commands + 1);
        // Navigation (B2): one generated graph, then a long routed walk driven
        // only by the bot's ordinary inputs, then free roaming.
        // Generation runs on a worker thread; wait (in wall time) for it to land.
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(180);
        while (!session.bot_navigation_builds && !session.bot_navigation_failures &&
               std::chrono::steady_clock::now() < deadline)
            CHECK(ticks(1));
        CHECK(session.bot_navigation_builds == 1 && session.bot_navigation_failures == 0);
        // Generated, then written to the (test-isolated) user directory cache.
        CHECK(!session.bot_navigation().loaded() && session.bot_navigation_cache_writes == 1 &&
              session.bot_navigation_cache_loads == 0 && session.bot_navigation_cache_failures == 0);
        crypt_nodes = session.bot_navigation().nodes().size();
        crypt_edges = session.bot_navigation().edges().size();
        const auto& graph = session.bot_navigation();
        const auto& report = graph.report();
        std::cout << "bb_crypt navigation: " << graph.nodes().size() << " nodes, " << graph.edges().size()
                  << " edges (" << report.walks << " walk, " << report.jumps << " jump, " << report.drops
                  << " drop), " << report.components << " components (largest " << report.largest_component
                  << "), " << report.probes << " probes, " << report.seconds << " s; agent half "
                  << graph.agent().half.x << 'x' << graph.agent().half.y << ", step " << graph.agent().step
                  << ", jump " << graph.agent().jump << '\n';
        CHECK(graph.nodes().size() > 100 && report.walks > graph.nodes().size());
        const auto start = session.bot_position(bots[0]);
        CHECK(start);
        const auto from = graph.nearest(*start);
        CHECK(from != UINT32_MAX);
        // The farthest node reachable along at most 40 route nodes, so the walk fits the budget.
        std::uint32_t goal = UINT32_MAX;
        float farthest = 0;
        std::vector<std::uint32_t> path;
        for (std::uint32_t n = 0; n < graph.nodes().size(); n += 7)
        {
            const auto& p = graph.nodes()[n].position;
            const float d = std::hypot(p.x - start->x, p.z - start->z);
            if (d > farthest && graph.route(from, n, path) && path.size() <= 40)
            {
                farthest = d;
                goal = n;
            }
        }
        CHECK(goal != UINT32_MAX && farthest > 300);
        const auto destination = graph.nodes()[goal].position;
        const auto arrivals = session.bot_arrivals;
        CHECK(session.set_bot_destination(bots[0], destination) && session.bot_routing(bots[0]));
        // Jump/drop edges on the plan were proven with the real client movement.
        CHECK(session.bot_edge_probes > 0);
        std::cout << "Edge probes " << session.bot_edge_probes << ", rejected " << session.bot_edge_rejections << '\n';
        for (unsigned i = 0; i < 40 && session.bot_routing(bots[0]); ++i)
            CHECK(ticks(30));
        const auto reached = session.bot_position(bots[0]);
        std::cout << "Routed walk: " << farthest << " units, arrivals " << session.bot_arrivals - arrivals
                  << ", replans " << session.bot_replans << ", jumps " << session.bot_jumps << ", failures "
                  << session.bot_route_failures << '\n';
        CHECK(reached && session.bot_arrivals == arrivals + 1 &&
              std::hypot(reached->x - destination.x, reached->z - destination.z) < 64);
        for (const auto bot : bots)
            CHECK(session.set_bot_roaming(bot, true));
        // Autonomous bots now also fight (B3): count planned routes, not only arrivals.
        const auto roamed = session.bot_arrivals, planned = session.bot_routes;
        CHECK(ticks(60 * 30));
        std::cout << "Roaming 30 s: arrivals " << session.bot_arrivals - roamed << ", routes " << session.bot_routes
                  << ", replans " << session.bot_replans << ", failures " << session.bot_route_failures << '\n';
        CHECK(session.bot_routes >= planned + 3 && session.bot_failures == 0 && session.movement_failures == 0);
        for (const auto bot : bots)
            CHECK(session.set_bot_roaming(bot, false));
        // A human shares the match; removing a bot releases its slot.
        JoinProfile human;
        human.name = "Bot fixture human";
        Joined joined;
        CHECK(session.join(human, joined, error) && session.player_count() == 4 && !session.is_bot(joined.player));
        // Kept count (B4): with room for four, a second human evicts a bot (as
        // network admission does); the bot keeps its name and returns once the
        // human leaves. Only an explicit removal lowers the count.
        session.set_bot_capacity(4);
        const auto evicted = bot_names(session).back();
        CHECK(session.bot_target() == 3 && session.evict_bot(error) && session.bot_target() == 3);
        JoinProfile second = human;
        second.name = "Second fixture human";
        Joined second_joined;
        CHECK(session.join(second, second_joined, error) && session.player_count() == 4);
        CHECK(ticks(120) && session.bot_count() == 2 && session.bot_refills == 0);
        CHECK(session.leave(second_joined.player) && ticks(90) && session.bot_count() == 3 &&
              session.bot_refills == 1 && bot_names(session).back() == evicted);
        session.set_bot_capacity(16);
        CHECK(ticks(60) && session.remove_bot(error) && session.bot_count() == 2 && session.player_count() == 3);
        CHECK(session.bot_target() == 2 && ticks(120) && session.bot_count() == 2);
        CHECK(ticks(60) && session.bot_failures == 0 && session.movement_failures == 0);
        CHECK(session.leave(joined.player) && session.clear_players());
        std::cout << "Retail Bloodbath bots: admission, shared 20 Hz collision replica, replayed movement, weapon "
                     "frames, original death and USE respawn, ordered commands, human coexistence and removal "
                     "passed\n";
        return true;
    }
    // B3: an autonomous Bloodbath match. Only inputs and commands reach the server;
    // frags, deaths and respawns come from the original game rules.
    bool match(const char* data)
    {
        std::string error;
        Config config;
        config.data_dir = path_from_utf8(data);
        MultiplayerRules rules;
        rules.bots = 4;
        rules.bot_skill = 4;
        rules.end = MatchEnd::Never;
        ServerSession session;
        CHECK(session.start(config, "multi/bb_crypt", GAMETYPE_BLOODBATH, error, rules));
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(180);
        while (!session.bot_navigation_builds && std::chrono::steady_clock::now() < deadline)
            CHECK(session.tick(error));
        CHECK(session.bot_navigation_builds == 1);
        for (unsigned i = 0; i < 60 * 90; ++i)
        {
            CHECK(session.tick(error));
            for (const auto& warning : session.take_warnings())
            {
                error = warning;
                CHECK(warning.find("Bot") == std::string::npos);
            }
            // BLOOD2_BOT_TRACE: every bot every ten seconds.
            if (std::getenv("BLOOD2_BOT_TRACE") && i % 600 == 0)
                for (const auto bot : session.bot_players())
                {
                    const auto body = session.bot_body(bot);
                    const auto* mind = session.bot_mind(bot);
                    std::vector<std::uint32_t> route;
                    std::size_t next = 0;
                    session.bot_route(bot, route, next);
                    std::cout << "  t " << i / 60 << " bot " << bot;
                    if (body)
                        std::cout << " at " << body->position.x << ',' << body->position.y << ','
                                  << body->position.z << (body->standing ? " standing" : " air");
                    if (mind)
                        std::cout << " health " << (mind->stats ? mind->stats->health : -1) << " mode "
                                  << int(mind->mode) << (mind->item ? " item" : "") << (mind->target ? " target" : "")
                                  << (mind->chasing ? " chasing" : "") << " goal " << mind->goal.x << ','
                                  << mind->goal.y << ',' << mind->goal.z;
                    std::cout << " route " << next << '/' << route.size() << " routes " << session.bot_routes
                              << '\n';
                }
        }
        int frags = 0;
        for (const auto id : session.game().objects.snapshot())
            if (const auto* record = session.game().objects.get(id);
                const auto* player = record ? dynamic_cast<const CPlayerObj*>(record->game.get()) : nullptr)
                frags += player->m_Frags;
        std::cout << "Bot match 90 s: sightings " << session.bot_sightings << ", shots " << session.bot_shots
                  << ", switches " << session.bot_weapon_switches << ", items " << session.bot_item_goals
                  << ", chases " << session.bot_chases << ", heard " << session.bot_sounds_heard << ", hearings "
                  << session.bot_hearings << ", frags " << frags << ", respawns " << session.bot_respawns
                  << '\n';
        CHECK(session.bot_sightings > 0 && session.bot_shots > 0 && session.bot_chases > 0);
        CHECK(session.bot_sounds_heard > 0 && session.bot_hearings > 0); // Hearing (B5) takes part.
        CHECK(frags >= 2 && session.bot_respawns >= 2);
        CHECK(session.bot_failures == 0 && session.movement_failures == 0 && session.control_failures == 0);
        std::cout << "Retail Bloodbath bot match: sight, aim and fire, weapon choice, chases, original frags and "
                     "respawns passed\n";
        return true;
    }
    // A Team match: bots fight only the other team and hold a ready shot while a
    // teammate stands in the way. Kills are classified from the original death
    // record (the last attacker of each player as it dies).
    bool team(const char* data)
    {
        std::string error;
        Config config;
        config.data_dir = path_from_utf8(data);
        MultiplayerRules rules;
        rules.bots = 6;
        rules.bot_skill = 4;
        rules.end = MatchEnd::Never;
        ServerSession session;
        CHECK(session.start(config, "multi/bb_crypt", GAMETYPE_TEAMPLAY, error, rules));
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(180);
        while (!session.bot_navigation_builds && std::chrono::steady_clock::now() < deadline)
            CHECK(session.tick(error));
        CHECK(session.bot_navigation_builds == 1);
        struct Tracked
        {
            ObjectId id;
            bool dead = false;
            float points = 0;
        };
        std::vector<Tracked> tracked;
        unsigned enemy_kills = 0, team_kills = 0, suicides = 0;
        float enemy_damage = 0, team_damage = 0;
        // Cohesion: once a second, the mean horizontal distance between living teammates.
        double spread = 0;
        unsigned spread_pairs = 0;
        for (unsigned i = 0; i < 60 * 90; ++i)
        {
            CHECK(session.tick(error));
            for (const auto& warning : session.take_warnings())
            {
                error = warning;
                CHECK(warning.find("Bot") == std::string::npos);
            }
            std::vector<const CPlayerObj*> players;
            std::vector<ObjectId> ids;
            for (const auto id : session.game().objects.snapshot())
                if (const auto* record = session.game().objects.get(id);
                    const auto* player = record ? dynamic_cast<const CPlayerObj*>(record->game.get()) : nullptr)
                {
                    players.push_back(player);
                    ids.push_back(id);
                }
            for (std::size_t p = 0; p < players.size(); ++p)
            {
                const auto& damage = players[p]->m_damage;
                auto entry = std::find_if(tracked.begin(), tracked.end(),
                                          [&](const Tracked& t) { return t.id == ids[p]; });
                if (entry == tracked.end())
                {
                    tracked.push_back({ids[p], damage.IsDead(), damage.m_fHitPoints + damage.m_fArmorPoints});
                    continue;
                }
                // Who the original death/damage record names: a teammate, an enemy or neither.
                const auto attacker = damage.last_damage.attacker;
                const auto source = std::find_if(players.begin(), players.end(), [&](const CPlayerObj* other)
                                                 { return other->m_hObject == attacker; });
                const int side = source == players.end() || *source == players[p]                 ? 0
                                 : (*source)->GetTeamID() == players[p]->GetTeamID() ? 1
                                                                                      : 2;
                const float points = damage.m_fHitPoints + damage.m_fArmorPoints;
                if (!entry->dead && points < entry->points && side)
                    (side == 1 ? team_damage : enemy_damage) += entry->points - points;
                const bool now = damage.IsDead();
                if (now && !entry->dead)
                    ++(side == 1 ? team_kills : side == 2 ? enemy_kills : suicides);
                entry->dead = now;
                entry->points = points;
            }
            if (i % 60 == 0 && i >= 60 * 10) // After ten seconds of spreading out from the spawns.
                for (std::size_t a = 0; a < players.size(); ++a)
                    for (std::size_t b = a + 1; b < players.size(); ++b)
                    {
                        const auto* x = session.game().objects.get(ids[a]);
                        const auto* y = session.game().objects.get(ids[b]);
                        if (!x || !y || players[a]->m_damage.IsDead() || players[b]->m_damage.IsDead() ||
                            players[a]->GetTeamID() != players[b]->GetTeamID())
                            continue;
                        spread +=
                            std::hypot(x->state.m_Pos.x - y->state.m_Pos.x, x->state.m_Pos.z - y->state.m_Pos.z);
                        ++spread_pairs;
                    }
        }
        std::cout << "Team bot match 90 s: enemy kills " << enemy_kills << ", team kills " << team_kills
                  << ", suicides/world " << suicides << ", damage to enemies " << enemy_damage << ", to teammates "
                  << team_damage << ", shots " << session.bot_shots << ", held for teammates "
                  << session.bot_friendly_holds << ", regroups " << session.bot_regroups << ", escort walks "
                  << session.bot_escort_walks << ", mean teammate distance "
                  << (spread_pairs ? spread / spread_pairs : 0) << '\n';
        CHECK(enemy_kills >= 2 && session.bot_shots > 0 && session.bot_friendly_holds > 0);
        // Regrouping (2026-12-09) plans routes to the leader; how close teams stay
        // varies by map and is compared in the bot report, not asserted.
        CHECK(session.bot_regroups > 0);
        // Measured 2026-12-03 over fresh runs: with the hold 0 to 1/27 of enemy damage
        // went to teammates (7 runs), with it disabled 1/13 to 1/38 (5 runs). One match
        // cannot separate the two; this guards against gross regressions (targeting
        // or ignoring teammates), and the comparison lives in the bot report.
        CHECK(team_kills * 5 <= enemy_kills && team_damage * 10 <= enemy_damage);
        CHECK(session.bot_failures == 0 && session.movement_failures == 0 && session.control_failures == 0);
        std::cout << "Retail Team bot match: enemy-only targets and teammate fire holds passed\n";
        return true;
    }
    // Flag counters of one CTF session: grabs and returns per the original
    // FlagObjects, captures as the players' capture-only scores.
    struct FlagTotals
    {
        std::uint64_t grabs = 0, returns = 0, drops = 0;
        int captured = 0;
    };
    FlagTotals flag_totals(ServerSession& session)
    {
        FlagTotals totals;
        for (const auto id : session.game().objects.snapshot())
        {
            const auto* record = session.game().objects.get(id);
            if (const auto* flag = record ? dynamic_cast<const FlagObject*>(record->game.get()) : nullptr)
            {
                totals.grabs += flag->grabs;
                totals.returns += flag->returns;
                totals.drops += flag->drops;
            }
            if (const auto* player = record ? dynamic_cast<const CPlayerObj*>(record->game.get()) : nullptr)
                totals.captured += player->ctf_score;
        }
        return totals;
    }
    // A CTF match (lot B6): bots take the enemy flag, carry it to their own stand
    // and capture, return their dropped flag and guard; the original FlagObjects
    // and CPlayerObj rules count every grab and capture.
    bool ctf(const char* data, const char* world)
    {
        std::string error;
        Config config;
        config.data_dir = path_from_utf8(data);
        MultiplayerRules rules;
        rules.bots = 8;
        rules.bot_skill = 4;
        rules.end = MatchEnd::Never;
        ServerSession session;
        CHECK(session.start(config, std::string("multi/") + world, GAMETYPE_CTF, error, rules));
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(240);
        while (!session.bot_navigation_builds && std::chrono::steady_clock::now() < deadline)
            CHECK(session.tick(error));
        CHECK(session.bot_navigation_builds == 1);
        for (unsigned i = 0; i < 60 * 240; ++i)
        {
            CHECK(session.tick(error));
            for (const auto& warning : session.take_warnings())
            {
                error = warning;
                CHECK(warning.find("Bot") == std::string::npos);
            }
            if (std::getenv("BLOOD2_BOT_TRACE") && i == 600)
            {
                const auto& bases = session.bot_bases();
                std::cout << "  bases ready " << session.bot_bases_ready() << ", stands "
                          << bases[0].stand.slot << '/' << bases[1].stand.slot << " guard "
                          << bases[0].guard.size() << '/' << bases[1].guard.size() << '\n';
                for (const auto id : session.game().objects.snapshot())
                    if (const auto* record = session.game().objects.get(id);
                        record && (dynamic_cast<const FlagObject*>(record->game.get()) ||
                                   dynamic_cast<const FlagStand*>(record->game.get())))
                        std::cout << "  flag object " << id.slot << ' ' << record->state.m_Filename << " at "
                                  << record->state.m_Pos.x << ',' << record->state.m_Pos.y << ','
                                  << record->state.m_Pos.z << " dims " << record->dimensions.x << ','
                                  << record->dimensions.y << ',' << record->dimensions.z << '\n';
                for (const auto& base : bases)
                    if (base.node != UINT32_MAX)
                    {
                        const auto& p = session.bot_navigation().nodes()[base.node].position;
                        std::cout << "  base node at " << p.x << ',' << p.y << ',' << p.z << '\n';
                    }
                if (const auto* mind = session.bot_mind(session.bot_players().front()))
                    for (const auto& player : mind->roster)
                        std::cout << "  roster " << player.name << " team " << int(player.team) << '\n';
            }
            // Each bot's goal every BLOOD2_BOT_TRACE ticks (600 when not a number).
            if (const char* trace = std::getenv("BLOOD2_BOT_TRACE");
                trace && i % std::max(1, std::atoi(trace) > 1 ? std::atoi(trace) : 600) == 0)
                for (const auto bot : session.bot_players())
                {
                    const auto body = session.bot_body(bot);
                    const auto* mind = session.bot_mind(bot);
                    if (!body || !mind)
                        continue;
                    std::vector<std::uint32_t> route;
                    std::size_t next = 0;
                    session.bot_route(bot, route, next);
                    std::cout << "  t " << i / 60 << " bot " << bot << " objective " << int(mind->objective)
                              << " base " << int(mind->objective_base) << " at " << body->position.x << ','
                              << body->position.y << ',' << body->position.z << " to " << mind->objective_at.x << ','
                              << mind->objective_at.y << ',' << mind->objective_at.z << " route " << next << '/'
                              << route.size() << (mind->target ? " target" : "") << (mind->visible ? " visible" : "")
                              << " hold " << mind->objective_hold << " health "
                              << (mind->stats ? mind->stats->health : -1) << '\n';
                }
        }
        const auto totals = flag_totals(session);
        std::cout << "CTF bot match " << world << " 240 s: grabs " << totals.grabs << ", returns " << totals.returns
                  << ", drops " << totals.drops << ", capture points " << totals.captured << ", flag goals "
                  << session.bot_flag_goals << ", guard walks " << session.bot_guard_walks << ", frags";
        for (const auto score : session.game().server.team_frags)
            std::cout << ' ' << score;
        std::cout << ", lift rides " << session.bot_lift_rides << " given up " << session.bot_lift_failures
                  << ", ladder climbs " << session.bot_ladder_climbs << '\n';
        CHECK(session.bot_flag_goals > 0 && session.bot_guard_walks > 0);
        CHECK(totals.grabs >= 2 && totals.captured > 0);
        CHECK(session.bot_failures == 0 && session.movement_failures == 0 && session.control_failures == 0);
        std::cout << "Retail CTF bot match: grabs, captures and guards passed\n";
        return true;
    }
    // The navigation cache across sessions: run() wrote bb_crypt's graph, a new
    // session loads it instead of generating, and a damaged file is refused,
    // regenerated and replaced.
    bool cache(const char* data)
    {
        std::string error;
        Config config;
        config.data_dir = path_from_utf8(data);
        MultiplayerRules rules;
        rules.bots = 1;
        rules.end = MatchEnd::Never;
        const auto wait = [&](ServerSession& session) -> bool
        {
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(180);
            while (!session.bot_navigation_builds && !session.bot_navigation_failures &&
                   std::chrono::steady_clock::now() < deadline)
                CHECK(session.tick(error));
            return true;
        };
        std::filesystem::path directory;
        CHECK(user_directory(directory, error));
        directory /= "cache";
        directory /= "navigation";
        std::vector<std::filesystem::path> files;
        {
            ServerSession session;
            CHECK(session.start(config, "multi/bb_crypt", GAMETYPE_BLOODBATH, error, rules));
            const auto started = std::chrono::steady_clock::now();
            CHECK(wait(session));
            const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();
            const auto& graph = session.bot_navigation();
            CHECK(session.bot_navigation_builds == 1 && session.bot_navigation_cache_loads == 1 &&
                  session.bot_navigation_cache_writes == 0 && session.bot_navigation_cache_failures == 0);
            CHECK(graph.loaded() && graph.nodes().size() == crypt_nodes && graph.edges().size() == crypt_edges);
            std::cout << "bb_crypt navigation from cache in " << seconds << " s (generated in "
                      << graph.report().seconds << " s)\n";
            for (unsigned i = 0; i < 120; ++i)
                CHECK(session.tick(error));
            CHECK(session.bot_routes > 0 && session.bot_failures == 0 && session.movement_failures == 0);
            for (const auto& entry : std::filesystem::directory_iterator(directory))
                if (entry.path().extension() == ".b2nav")
                    files.push_back(entry.path());
            CHECK(files.size() == 1);
        }
        {
            // Damage the image (its last edge's kind) without changing its size.
            std::vector<std::uint8_t> bytes;
            CHECK(read_file_bounded(files[0], NavigationGraph::image_limit(), bytes, error));
            bytes[bytes.size() - 5] = 0xff;
            CHECK(write_file_atomic(files[0], bytes, "test", error));
            ServerSession session;
            CHECK(session.start(config, "multi/bb_crypt", GAMETYPE_BLOODBATH, error, rules));
            CHECK(wait(session));
            CHECK(session.bot_navigation_builds == 1 && session.bot_navigation_cache_loads == 0 &&
                  session.bot_navigation_cache_writes == 1 && session.bot_navigation_cache_failures == 1);
            CHECK(!session.bot_navigation().loaded() && session.bot_navigation().nodes().size() == crypt_nodes);
            const auto warnings = session.take_warnings();
            CHECK(std::any_of(warnings.begin(), warnings.end(), [](const std::string& w)
                              { return w.find("Bot navigation cache: refused") != std::string::npos; }));
            std::vector<std::uint8_t> replaced;
            CHECK(read_file_bounded(files[0], NavigationGraph::image_limit(), replaced, error) && replaced != bytes);
        }
        std::cout << "Retail Bloodbath bot navigation cache: reuse across sessions and damaged-file regeneration "
                     "passed\n";
        return true;
    }
    // A separate session: original globals allow one bound game session per process.
    bool rotation(const char* data)
    {
        std::string error;
        Config config;
        config.data_dir = path_from_utf8(data);
        // Rotation: bots rejoin the new world at once with fresh identities.
        MultiplayerRules rotating;
        rotating.bots = 2;
        rotating.frags = 0; // Immediate end once a player exists.
        rotating.following_maps = {"multi/bb_fields"};
        ServerSession rotation;
        CHECK(rotation.start(config, "multi/bb_crypt", GAMETYPE_BLOODBATH, error, rotating));
        const auto old_bots = rotation.bot_players();
        for (unsigned i = 0; i < 600 && !rotation.rotation_due(); ++i)
            CHECK(rotation.tick(error));
        CHECK(rotation.rotation_due() && rotation.rotate(error));
        CHECK(rotation.game().world_path == "worlds/multi/bb_fields.dat" && rotation.bot_count() == 2 &&
              rotation.player_count() == 2 && rotation.bot_players()[0] > old_bots.back());
        const auto reports = rotation.bot_reports;
        for (unsigned i = 0; i < 120; ++i)
            CHECK(rotation.tick(error));
        CHECK(rotation.bot_reports > reports && rotation.bot_failures == 0 && rotation.movement_failures == 0);
        std::cout << "Retail Bloodbath bot rotation: immediate rejoin with fresh identities and continued reports "
                     "passed\n";
        return true;
    }
    // Session strings: released handles are reused only after max_retired_strings
    // later releases (stale handles stay detectable until then), so a server
    // creating and freeing strings every frame never reaches the live limit.
    bool strings()
    {
        std::string error; // Printed by CHECK.
        GameSession g;
        CHECK(g.initialize());
        auto& s = g.server;
        const auto first = s.CreateString("first");
        CHECK(first && std::string(s.GetStringData(first)) == "first");
        s.FreeString(first);
        CHECK(!s.GetStringData(first)); // Released: stale until reused.
        const auto errors = g.objects.failure_count();
        s.FreeString(first);            // A stale release is refused and recorded.
        CHECK(g.objects.failure_count() == errors + 1);
        // Four times the old session-long limit of creations, never more than two live.
        HSTRING kept = s.CreateString("kept");
        CHECK(kept);
        for (std::size_t i = 0; i < 4 * ServerAdapter::max_live_strings; ++i)
        {
            const auto h = s.CreateString("churn");
            CHECK(h && h != kept && s.string_count() == 2);
            s.FreeString(h);
        }
        CHECK(std::string(s.GetStringData(kept)) == "kept" && s.reused_strings() > 0 &&
              s.string_tokens() <= ServerAdapter::max_retired_strings + 2);
        // The live limit still holds.
        std::vector<HSTRING> live;
        while (live.size() + 1 < ServerAdapter::max_live_strings)
        {
            live.push_back(s.CreateString("live"));
            CHECK(live.back());
        }
        CHECK(!s.CreateString("over") && s.string_count() == ServerAdapter::max_live_strings);
        s.FreeString(live.back());
        live.pop_back();
        CHECK(s.CreateString("again"));
        std::cout << "Session strings: " << 4 * ServerAdapter::max_live_strings << " creations reused "
                  << s.reused_strings() << " handles over " << s.string_tokens()
                  << " tokens; stale release and live limit passed\n";
        return true;
    }
    // Soak: every retail Bloodbath map (or those containing `filter`) with `bots`
    // bots for `seconds` simulated seconds after the graph is ready. A bot is
    // stuck when it is alive, sees no enemy and stays within 64 units for 10 s;
    // each episode is reported with the bot's state. Fails on bot, movement or
    // control failures, bot warnings, a missing graph or more than `stuck_limit`
    // episodes on any map.
    struct SoakRow
    {
        std::string map;
        std::size_t nodes = 0, components = 0;
        std::uint64_t frags = 0, respawns = 0, sightings = 0, shots = 0, items = 0, routes = 0, arrivals = 0;
        std::uint64_t route_failures = 0, stuck = 0;
        double longest = 0, wall = 0;
    };
    // Lifts: one bot, brain and roaming off, is sent beside a bb_area15 lift, then to
    // its top. The only route up is the lift link, so arriving needs a real ride:
    // the bot calls nothing (the lift rests at the bottom), boards it, is carried
    // up by the original Door and steps off at the top node.
    bool lift(const char* data)
    {
        std::string error;
        Config config;
        config.data_dir = path_from_utf8(data);
        MultiplayerRules rules;
        rules.bots = 1;
        rules.end = MatchEnd::Never;
        ServerSession session;
        CHECK(session.start(config, "multi/bb_area15", GAMETYPE_BLOODBATH, error, rules));
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(300);
        while (!session.bot_navigation_builds && std::chrono::steady_clock::now() < deadline)
            CHECK(session.tick(error));
        CHECK(session.bot_navigation_builds == 1 && session.bot_lifts().size() == 5);
        const auto bot = session.bot_players().front();
        CHECK(session.set_bot_roaming(bot, false));
        const auto& graph = session.bot_navigation();
        const auto& lift = session.bot_lifts().front();
        const auto bottom = graph.nodes()[lift.from].position, top = graph.nodes()[lift.to].position;
        const auto travel = [&](DVector goal, unsigned seconds) -> bool
        {
            CHECK(session.set_bot_destination(bot, goal));
            for (unsigned i = 0; i < seconds * 4 && session.bot_routing(bot); ++i)
            {
                for (unsigned t = 0; t < 15; ++t)
                    CHECK(session.tick(error));
                if (std::getenv("BLOOD2_BOT_TRACE") && i % 4 == 0)
                    if (const auto body = session.bot_body(bot))
                        std::cout << "  t " << i / 4 << " at " << body->position.x << ',' << body->position.y << ','
                                  << body->position.z << (body->standing ? " standing" : " air") << " rides "
                                  << session.bot_lift_rides << " given up " << session.bot_lift_failures << '\n';
            }
            const auto body = session.bot_body(bot);
            CHECK(body && std::hypot(body->position.x - goal.x, body->position.z - goal.z) < 48 &&
                  std::abs(body->position.y - goal.y) < 24);
            return true;
        };
        CHECK(travel(bottom, 60));
        CHECK(session.set_bot_destination(bot, top) && session.bot_routing(bot));
        CHECK(travel(top, 40));
        std::cout << "bb_area15 lift: " << session.bot_lifts().size() << " links, rides " << session.bot_lift_rides
                  << ", given up " << session.bot_lift_failures << '\n';
        CHECK(session.bot_lift_rides == 1 && session.bot_lift_failures == 0);
        CHECK(session.bot_failures == 0 && session.movement_failures == 0 && session.control_failures == 0);
        std::cout << "Retail bb_area15 lift ride: boarded, carried up by the original Door and stepped off passed\n";
        return true;
    }
    // Alternate fire: four skill-5 bots on bb_crypt, each holding only one weapon
    // with infinite ammunition (re-armed after every respawn), 40 s per weapon.
    // The weapon frames must make the server fire that weapon's alternate.
    // Each bot joins with its character's retail Players file: attributes and the
    // weapon of every slot, as the original client sends them.
    bool loadouts(const char* data)
    {
        std::string error;
        Config config;
        config.data_dir = path_from_utf8(data);
        MultiplayerRules rules;
        rules.bots = 4;
        rules.end = MatchEnd::Never;
        ServerSession session;
        CHECK(session.start(config, "multi/bb_crypt", GAMETYPE_BLOODBATH, error, rules));
        for (const auto& warning : session.take_warnings())
            CHECK(warning.find("loadout") == std::string::npos);
        for (std::size_t c = 0; c < session.bot_loadouts().size(); ++c)
            CHECK(session.bot_loadouts()[c].has_value() == (c < 4)); // Add-on files: Nightmares only.
        CHECK((session.bot_loadouts()[1]->weapons == std::array<std::uint8_t, 9>{1, 5, 2, 7, 10, 3, 12, 14, 15}));
        for (unsigned i = 0; i < 3; ++i)
            CHECK(session.tick(error));
        std::array<bool, 4> seen{};
        for (const auto id : session.game().objects.snapshot())
            if (auto* record = session.game().objects.get(id))
                if (auto* player = dynamic_cast<CPlayerObj*>(record->game.get()))
                {
                    const auto character = player->m_nCharacter;
                    CHECK(character < 4 && !seen[character]);
                    seen[character] = true;
                    const auto& loadout = *session.bot_loadouts()[character];
                    CHECK(player->m_nAttribStrength == loadout.attributes[0] &&
                          player->m_nAttribSpeed == loadout.attributes[1] &&
                          player->m_nAttribResistance == loadout.attributes[2] &&
                          player->m_nAttribMagic == loadout.attributes[3]);
                    auto& inventory = player->m_InventoryMgr;
                    CHECK(inventory.GetWeapon(0) && inventory.GetWeapon(0)->data.m_nType == WEAP_MELEE);
                    for (unsigned slot = 0; slot < loadout.weapons.size(); ++slot)
                    {
                        const auto* weapon = inventory.GetWeapon(slot + 1);
                        if (!weapon || weapon->data.m_nType != loadout.weapons[slot])
                            std::cerr << "character " << int(character) << " slot " << slot + 1 << '\n';
                        CHECK(weapon && weapon->data.m_nType == loadout.weapons[slot]);
                    }
                }
        CHECK(seen == (std::array<bool, 4>{true, true, true, true}));
        CHECK(session.bot_failures == 0);
        std::cout << "Retail bot loadouts: four characters joined with their Players files\n";
        return true;
    }
    // bots_customization.cfg characters=: the add-on Prophet is skipped in a retail game
    // and joins a Nightmares one with its own file.
    bool characters(const char* data)
    {
        std::string error;
        Config config;
        config.data_dir = path_from_utf8(data);
        MultiplayerRules rules;
        rules.end = MatchEnd::Never;
        std::filesystem::path user;
        CHECK(user_directory(user, error));
        const auto file = user / bot_customization_file;
        struct Remove
        {
            std::filesystem::path path;
            ~Remove()
            {
                std::error_code ec;
                std::filesystem::remove(path, ec); // Also after a failed check.
            }
        } cleanup{file};
        {
            std::ofstream out(file, std::ios::binary | std::ios::trunc);
            out << "characters=prophet, ishmael\n";
        }
        for (const bool nightmares : {false, true})
        {
            Config chosen = config;
            chosen.nightmares = nightmares;
            MultiplayerRules two = rules;
            two.bots = 2;
            ServerSession configured;
            CHECK(configured.start(chosen, "multi/bb_crypt", GAMETYPE_BLOODBATH, error, two));
            bool skipped = false;
            for (const auto& warning : configured.take_warnings())
                skipped |= warning.find("add-on characters skipped") != std::string::npos;
            const auto names = configured.bot_names();
            if (nightmares)
                CHECK(!skipped && (names == std::vector<std::string>{"Prophet (bot)", "Ishmael (bot)"}) &&
                      configured.bot_loadouts()[7].has_value());
            else
                CHECK(skipped && (names == std::vector<std::string>{"Ishmael (bot)", "Ishmael (bot 2)"}));
        }
        // The file's former name is still read when the new one is absent, with a warning.
        std::filesystem::remove(file);
        const auto old = user / "bot_skills.cfg";
        {
            std::ofstream out(old, std::ios::binary | std::ios::trunc);
            out << "characters=ophelia\n";
        }
        {
            Remove old_cleanup{old};
            MultiplayerRules one = rules;
            one.bots = 1;
            ServerSession renamed;
            CHECK(renamed.start(config, "multi/bb_crypt", GAMETYPE_BLOODBATH, error, one));
            bool told = false;
            for (const auto& warning : renamed.take_warnings())
                told |= warning.find("rename it to bots_customization.cfg") != std::string::npos;
            CHECK(told && (renamed.bot_names() == std::vector<std::string>{"Ophelia (bot)"}));
        }
        std::cout << "Configured bot characters: add-on Prophet skipped in retail, joined in Nightmares\n";
        return true;
    }
    // Aim report: four bots of each skill level on bb_crypt for 60 s, holding only
    // the Beretta (hitscan, no alternate) with infinite ammunition. Damage is every
    // drop of a living player's health plus armor. Higher levels must deal more
    // damage per round fired.
    bool accuracy(const char* data)
    {
        std::string error;
        Config config;
        config.data_dir = path_from_utf8(data);
        std::array<double, 5> per_round{};
        for (unsigned level = 1; level <= 5; ++level)
        {
            MultiplayerRules rules;
            rules.bots = 4;
            rules.bot_skill = level;
            rules.end = MatchEnd::Never;
            ServerSession session;
            CHECK(session.start(config, "multi/bb_crypt", GAMETYPE_BLOODBATH, error, rules));
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(300);
            while (!session.bot_navigation_builds && std::chrono::steady_clock::now() < deadline)
                CHECK(session.tick(error));
            CHECK(session.bot_navigation_builds == 1);
            const auto fires = session.weapon_fires, shots = session.bot_shots;
            std::map<CPlayerObj*, float> last;
            double damage = 0;
            for (unsigned i = 0; i < 60 * 60; ++i)
            {
                for (const auto id : session.game().objects.snapshot())
                    if (auto* record = session.game().objects.get(id))
                        if (auto* player = dynamic_cast<CPlayerObj*>(record->game.get()))
                        {
                            const bool alive = !player->m_damage.IsDead();
                            const float total = player->m_damage.m_fHitPoints + player->m_damage.m_fArmorPoints;
                            if (const auto found = last.find(player); alive && found != last.end() &&
                                                                       total < found->second)
                                damage += found->second - total;
                            if (alive)
                                last[player] = total;
                            else
                                last.erase(player);
                            if (alive && i % 30 == 0)
                            {
                                auto& inventory = player->m_InventoryMgr;
                                const auto* current = inventory.CurrentWeapon();
                                if (!current || current->data.m_nType != WEAP_BERETTA || inventory.GetWeapon(2))
                                {
                                    inventory.ClearWeapons();
                                    inventory.ObtainWeapon(WEAP_BERETTA);
                                    inventory.ChangeWeapon(WEAP_BERETTA);
                                }
                                inventory.SetInfiniteAmmo(true);
                            }
                        }
                CHECK(session.tick(error));
                session.take_warnings();
            }
            const auto rounds = session.weapon_fires - fires;
            per_round[level - 1] = rounds ? damage / double(rounds) : 0;
            std::cout << "  skill " << level << ": rounds " << rounds << ", firing ticks "
                      << session.bot_shots - shots << ", damage " << damage << ", damage per round "
                      << per_round[level - 1] << '\n';
            CHECK(rounds > 0 && session.bot_failures == 0);
        }
        CHECK(per_round[4] > per_round[0]);
        std::cout << "Bot aim report: expert bots deal more damage per round than easy ones\n";
        return true;
    }
    bool alternate(const char* data, const char* only)
    {
        std::string error;
        Config config;
        config.data_dir = path_from_utf8(data);
        MultiplayerRules rules;
        rules.bots = 4;
        rules.bot_skill = 5;
        rules.end = MatchEnd::Never;
        ServerSession session;
        CHECK(session.start(config, "multi/bb_crypt", GAMETYPE_BLOODBATH, error, rules));
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(300);
        while (!session.bot_navigation_builds && std::chrono::steady_clock::now() < deadline)
            CHECK(session.tick(error));
        CHECK(session.bot_navigation_builds == 1);
        struct Row
        {
            DBYTE type;
            const char* name;
            std::uint64_t alternates = 0, shots = 0;
        };
        // The Combat Shotgun (52) is a Nightmares add-on weapon: retail data cannot obtain it.
        std::vector<Row> rows{{WEAP_SHOTGUN, "shotgun"},   {WEAP_ASSAULTRIFLE, "m16"}, {WEAP_TESLACANNON, "tesla"},
                              {WEAP_HOWITZER, "howitzer"}, {WEAP_NAPALMCANNON, "napalm"}, {WEAP_FLAREGUN, "flare"},
                              {WEAP_LIFELEECH, "life leech"}, {WEAP_MELEE, "knife"}};
        bool ok = true;
        for (auto& row : rows)
        {
            if (only && std::string_view(row.name) != only)
                continue;
            const auto fires = session.weapon_alternate_fires, shots = session.bot_shots;
            for (unsigned i = 0; i < 60 * 40; ++i)
            {
                if (i % 30 == 0)
                    for (const auto id : session.game().objects.snapshot())
                        if (auto* record = session.game().objects.get(id))
                            if (auto* player = dynamic_cast<CPlayerObj*>(record->game.get());
                                player && !player->m_damage.IsDead())
                            {
                                auto& inventory = player->m_InventoryMgr;
                                const auto* current = inventory.CurrentWeapon();
                                if (!current || current->data.m_nType != row.type || inventory.HasWeapon(WEAP_BERETTA))
                                {
                                    inventory.ClearWeapons();
                                    inventory.ObtainWeapon(row.type);
                                    inventory.ChangeWeapon(row.type);
                                }
                                inventory.SetInfiniteAmmo(true);
                            }
                CHECK(session.tick(error));
                for (const auto& warning : session.take_warnings())
                {
                    error = warning;
                    CHECK(warning.find("Bot") == std::string::npos);
                }
            }
            row.alternates = session.weapon_alternate_fires - fires;
            row.shots = session.bot_shots - shots;
            std::cout << "  " << row.name << ": alternate fires " << row.alternates << ", firing ticks " << row.shots
                      << '\n';
            ok = ok && row.alternates > 0;
        }
        std::cout << "alternate ticks " << session.bot_alternate_shots << " of " << session.bot_shots << '\n';
        CHECK(ok);
        CHECK(session.bot_failures == 0 && session.movement_failures == 0 && session.control_failures == 0);
        std::cout << "Retail bot alternate fire: every chosen alternate fired by the server passed\n";
        return true;
    }
    // Item use: four skill-5 bots on bb_crypt are given, in turn, a medkit
    // while wounded, remote bombs and proximity bombs; they must use each by
    // commands and weapon frames only (medkit charges spent, charges thrown and
    // detonated, bombs laid).
    bool items(const char* data)
    {
        std::string error;
        Config config;
        config.data_dir = path_from_utf8(data);
        MultiplayerRules rules;
        rules.bots = 4;
        rules.bot_skill = 5;
        rules.end = MatchEnd::Never;
        ServerSession session;
        CHECK(session.start(config, "multi/bb_crypt", GAMETYPE_BLOODBATH, error, rules));
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(300);
        while (!session.bot_navigation_builds && std::chrono::steady_clock::now() < deadline)
            CHECK(session.tick(error));
        CHECK(session.bot_navigation_builds == 1);
        const auto living = [&]
        {
            std::vector<CPlayerObj*> players;
            for (const auto id : session.game().objects.snapshot())
                if (auto* record = session.game().objects.get(id))
                    if (auto* player = dynamic_cast<CPlayerObj*>(record->game.get());
                        player && !player->m_damage.IsDead())
                        players.push_back(player);
            return players;
        };
        // Deaths, and those the original damage record gives to the player itself
        // (its own bombs), over each phase.
        std::map<std::uint64_t, bool> dead; // By object slot and generation.
        unsigned deaths = 0, self_deaths = 0;
        const auto run = [&](unsigned seconds, const std::function<void()>& every)
        {
            deaths = self_deaths = 0;
            for (unsigned i = 0; i < 60 * seconds; ++i)
            {
                if (i % 120 == 0)
                    every();
                CHECK(session.tick(error));
                for (const auto& warning : session.take_warnings())
                {
                    error = warning;
                    CHECK(warning.find("Bot") == std::string::npos);
                }
                for (const auto id : session.game().objects.snapshot())
                    if (const auto* record = session.game().objects.get(id);
                        const auto* player = record ? dynamic_cast<const CPlayerObj*>(record->game.get()) : nullptr)
                    {
                        const bool now = player->m_damage.IsDead();
                        auto& was = dead[(std::uint64_t(id.slot) << 32) | id.generation];
                        if (now && !was)
                        {
                            ++deaths;
                            self_deaths += player->m_damage.last_damage.attacker == player->m_hObject;
                        }
                        was = now;
                    }
            }
            return true;
        };
        // Medkit: wounded to 30 with a full medkit; charges spent are real uses.
        unsigned spent = 0;
        CHECK(run(40,
                  [&]
                  {
                      for (auto* player : living())
                      {
                          auto& inventory = player->m_InventoryMgr;
                          if (inventory.medkit)
                              spent += 100 - std::min<unsigned>(100, unsigned(inventory.medkit->count));
                          if (inventory.medkit)
                              inventory.medkit->count = 100;
                          else
                              inventory.AddItem(1, 100);
                          if (player->m_damage.m_fHitPoints > 60)
                              player->m_damage.SetHitPoints(30);
                      }
                  }));
        std::cout << "medkit: commands " << session.bot_medkit_uses << ", charges spent " << spent << ", refused "
                  << session.bot_item_refusals << ", deaths " << deaths << " (own " << self_deaths << ")" << std::endl;
        CHECK(session.bot_medkit_uses > 0 && spent > 0);
        CHECK(run(120,
                  [&]
                  {
                      for (auto* player : living())
                          player->m_InventoryMgr.AddInventoryWeapon(8, 2);
                  }));
        std::cout << "remote bombs: throws " << session.bot_bomb_throws << ", detonations " << session.bot_detonations
                  << ", deaths " << deaths << " (own " << self_deaths << ")" << std::endl;
        CHECK(session.bot_bomb_throws > 0 && session.bot_detonations > 0);
        CHECK(run(60,
                  [&]
                  {
                      for (auto* player : living())
                          player->m_InventoryMgr.AddInventoryWeapon(7, 2);
                  }));
        unsigned laid = 0;
        for (const auto id : session.game().objects.snapshot())
            if (auto* record = session.game().objects.get(id); record && record->type &&
                                                               std::string_view(record->type->name) == "CProximityBomb")
                ++laid;
        std::cout << "proximity bombs: laid " << session.bot_mines_laid << ", in the world " << laid
                  << ", item refusals " << session.bot_item_refusals << ", deaths " << deaths << " (own "
                  << self_deaths << ")" << std::endl;
        CHECK(session.bot_mines_laid > 0);
        CHECK(session.bot_failures == 0 && session.movement_failures == 0 && session.control_failures == 0);
        std::cout << "Retail bot item use: medkits, remote and proximity bombs passed" << std::endl;
        return true;
    }
    // The playable host's server thread (HostThread): bot changes requested from
    // this thread are applied by it, the published counts follow, it ticks at
    // 60 Hz on its own, and once stopped the session is usable here again.
    bool host_thread(const char* data)
    {
        std::string error;
        Config config;
        config.data_dir = path_from_utf8(data);
        MultiplayerRules rules;
        rules.bots = 2;
        rules.end = MatchEnd::Never;
        ServerSession session;
        CHECK(session.start(config, "multi/bb_crypt", GAMETYPE_BLOODBATH, error, rules));
        ServerNetwork network(session);
        network.lan_discovery = false;
        CHECK(network.listen("127.0.0.1", 0, unsigned(Net::max_players), error));
        HostThread host(session, network);
        host.start();
        CHECK(host.status().bots == 2 && host.status().mode == GAMETYPE_BLOODBATH);
        const auto wait_for = [&](std::size_t bots)
        {
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(20);
            while (host.status().bots != bots && std::chrono::steady_clock::now() < deadline && !host.failed(error))
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
            return host.status().bots == bots;
        };
        host.request_bot_change(true);
        CHECK(wait_for(3));
        host.request_bot_change(false);
        host.request_bot_change(false);
        CHECK(wait_for(1));
        host.request_bot_change(false);
        host.request_bot_change(false); // No bot left: refused, logged as a message.
        CHECK(wait_for(0));
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        const auto messages = host.take_messages();
        CHECK(std::any_of(messages.begin(), messages.end(),
                          [](const std::string& m) { return m.find("Bot change refused") == 0; }));
        std::uint64_t ticks = 0;
        double spent = 0;
        host.take_cost(ticks, spent);
        std::this_thread::sleep_for(std::chrono::seconds(2));
        host.take_cost(ticks, spent);
        std::cout << "Host thread: " << ticks << " ticks in 2 s, " << spent << " ms" << std::endl;
        CHECK(ticks >= 100 && ticks <= 140);
        std::uint64_t seen = 0;
        host.inspect([&](ServerSession& s, ServerNetwork&, const ServerClock&) { seen = s.total_ticks(); });
        CHECK(seen > 0);
        CHECK(host.stop(error));
        CHECK(!host.failed(error));
        const auto before = session.total_ticks();
        CHECK(session.tick(error) && session.total_ticks() == before + 1);
        CHECK(network.close());
        std::cout << "Host thread passed" << std::endl;
        return true;
    }
    // Mine avoidance: four skill-4 bots on bb_crypt with an armed proximity bomb
    // planted on every pickup no player is within 400 units of (again 5 s after
    // one goes off). Bots that saw a
    // bomb route around it, skip its pickup and step away from it in fights.
    bool mines(const char* data)
    {
        std::string error;
        Config config;
        config.data_dir = path_from_utf8(data);
        MultiplayerRules rules;
        rules.bots = 4;
        rules.bot_skill = 4;
        rules.end = MatchEnd::Never;
        ServerSession session;
        CHECK(session.start(config, "multi/bb_crypt", GAMETYPE_BLOODBATH, error, rules));
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(300);
        while (!session.bot_navigation_builds && std::chrono::steady_clock::now() < deadline)
            CHECK(session.tick(error));
        CHECK(session.bot_navigation_builds == 1);
        // The test plants bombs between ticks, as a player's throw would create them.
        auto& g = const_cast<GameSession&>(session.game());
        std::vector<DVector> spots;
        HOBJECT owner = nullptr;
        for (const auto id : g.objects.snapshot())
            if (const auto* record = g.objects.get(id); record && record->game)
            {
                if (dynamic_cast<const PickupObject*>(record->game.get()))
                    spots.push_back(record->state.m_Pos);
                else if (const auto* player = dynamic_cast<const CPlayerObj*>(record->game.get()); player && !owner)
                    owner = player->m_hObject;
            }
        CHECK(!spots.empty() && owner);
        // One bomb per spot: its handle, and when it may be planted again.
        std::vector<std::pair<HOBJECT, unsigned>> planted(spots.size(), {nullptr, 0});
        // Bombs a character set off (detection or touch), not gunfire or splash.
        std::vector<bool> walked(spots.size()), knew(spots.size());
        unsigned laid = 0, triggered = 0, walked_into = 0, known_into = 0;
        for (unsigned i = 0; i < 60 * 120; ++i)
        {
            for (std::size_t s = 0; s < spots.size(); ++s)
            {
                auto& [bomb, again] = planted[s];
                if (bomb && !g.server.IsObjectAlive(bomb))
                {
                    bomb = nullptr;
                    again = i + 300;
                    ++triggered;
                    walked_into += walked[s];
                    known_into += walked[s] && knew[s];
                }
                else if (const auto* live = bomb ? dynamic_cast<CProximityBomb*>(g.server.HandleToObject(bomb)) : nullptr)
                {
                    // Whether the bot that set it off had seen it: the bot whose body
                    // is where the detected character is.
                    if (!walked[s] && live->detected)
                        if (const auto* who = g.objects.get(live->detected))
                            for (const auto player : session.bot_players())
                                if (const auto body = session.bot_body(player);
                                    body && std::hypot(body->position.x - who->state.m_Pos.x,
                                                       body->position.z - who->state.m_Pos.z) < 40)
                                    if (const auto* mind = session.bot_mind(player))
                                        knew[s] = std::any_of(mind->seen_mines.begin(), mind->seen_mines.end(),
                                                              [&](const auto& mine)
                                                              { return mine.first == g.objects.get(bomb)->id; });
                    walked[s] = live->detected || live->hit_character;
                }
                if (bomb || i < again)
                    continue;
                // Only out of everyone's reach, so it can be seen coming.
                bool clear = true;
                for (const auto id : g.objects.snapshot())
                    if (const auto* record = g.objects.get(id);
                        record && dynamic_cast<const CPlayerObj*>(record->game.get()))
                    {
                        const auto d = vector_subtract(record->state.m_Pos, spots[s]);
                        clear = clear && vector_dot(d, d) > 400.f * 400.f;
                    }
                if (!clear)
                    continue;
                ObjectCreateStruct state;
                state.m_Pos = vector_add(spots[s], {0, 16, 0});
                legacy_copy(state.m_Name, "Planted mine");
                auto* created =
                    dynamic_cast<CProximityBomb*>(g.server.CreateObject(g.server.GetClass("CProximityBomb"), &state));
                CHECK(created && created->Setup({0, -1, 0}, WEAP_PROXIMITYBOMB, 100, 0, 250, owner));
                bomb = created->m_hObject;
                walked[s] = knew[s] = false;
                ++laid;
            }
            CHECK(session.tick(error));
            for (const auto& warning : session.take_warnings())
            {
                error = warning;
                CHECK(warning.find("Bot") == std::string::npos);
            }
        }
        std::cout << "Mines 120 s: planted " << laid << ", set off " << triggered << " (by a character "
                  << walked_into << ", by a bot that had seen it " << known_into << "), seen by bots "
                  << session.bot_mines_seen << ", ticks steered away " << session.bot_mine_dodges
                  << ", careful passes " << session.bot_mine_passes << std::endl;
        CHECK(session.bot_mines_seen > 0);
        // Without sight of the bombs (measured 2026-12-09) bots set off nearly all
        // of them (171-189 of 194-211 in 120 s); with it, 3-42 of 32-74 (the
        // match before the planting depends on the navigation worker's timing).
        CHECK(triggered * 3 < laid * 2);
        CHECK(session.bot_failures == 0 && session.movement_failures == 0 && session.control_failures == 0);
        std::cout << "Retail bot mine avoidance passed" << std::endl;
        return true;
    }
    // Ladders: one bot, brain and roaming off, is sent to the foot of the first
    // ladder on `world` whose shortest route up is its ladder link (or ladder
    // `index` when not negative), then up to the top node and back down, by
    // inputs only (jump climbs, crouch descends).
    bool ladder(const char* data, const char* world, int index)
    {
        std::string error;
        Config config;
        config.data_dir = path_from_utf8(data);
        MultiplayerRules rules;
        rules.bots = 1;
        rules.end = MatchEnd::Never;
        ServerSession session;
        CHECK(session.start(config, std::string("multi/") + world, GAMETYPE_BLOODBATH, error, rules));
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(300);
        while (!session.bot_navigation_builds && std::chrono::steady_clock::now() < deadline)
            CHECK(session.tick(error));
        CHECK(session.bot_navigation_builds == 1);
        const auto& graph = session.bot_navigation();
        std::cout << world << ": " << session.bot_ladders().size() << " ladders, " << session.bot_ladder_links
                  << " links\n";
        const BotLadder* chosen = nullptr;
        std::vector<std::uint32_t> path;
        for (const auto& l : session.bot_ladders())
        {
            const auto& a = graph.nodes()[l.bottom].position;
            const auto& b = graph.nodes()[l.top].position;
            const bool up = graph.route(l.bottom, l.top, path) && path.size() == 2;
            std::cout << "  ladder " << l.min.x << ',' << l.min.y << ',' << l.min.z << " .. " << l.max.x << ','
                      << l.max.y << ',' << l.max.z << ": foot " << a.x << ',' << a.y << ',' << a.z << " top " << b.x
                      << ',' << b.y << ',' << b.z << " entry ";
            if (l.open)
                std::cout << l.entry.x << ',' << l.entry.y << ',' << l.entry.z;
            else
                std::cout << "none";
            std::cout << (up ? " (direct)" : "") << '\n';
            if (index < 0 ? up && !chosen : &l - session.bot_ladders().data() == index)
                chosen = &l;
        }
        CHECK(chosen);
        const auto bot = session.bot_players().front();
        CHECK(session.set_bot_roaming(bot, false));
        const auto bottom = graph.nodes()[chosen->bottom].position, top = graph.nodes()[chosen->top].position;
        const auto travel = [&](DVector goal, unsigned seconds) -> bool
        {
            CHECK(session.set_bot_destination(bot, goal));
            unsigned reissued = 0;
            for (unsigned i = 0; i < seconds * 4; ++i)
            {
                if (!session.bot_routing(bot))
                {
                    const auto here = session.bot_body(bot);
                    if (here && std::hypot(here->position.x - goal.x, here->position.z - goal.z) < 48 &&
                        std::abs(here->position.y - goal.y) < 24)
                        break;
                    CHECK(++reissued <= 4 && session.set_bot_destination(bot, goal));
                }
                for (unsigned t = 0; t < 15; ++t)
                    CHECK(session.tick(error));
                if (std::getenv("BLOOD2_BOT_TRACE") && i % 2 == 0)
                    if (const auto body = session.bot_body(bot))
                        std::cout << "  t " << i / 4.f << " at " << body->position.x << ',' << body->position.y << ','
                                  << body->position.z << (body->standing ? " standing" : " air") << " climbs "
                                  << session.bot_ladder_climbs << " given up " << session.bot_ladder_failures << '\n';
            }
            const auto body = session.bot_body(bot);
            CHECK(body && std::hypot(body->position.x - goal.x, body->position.z - goal.z) < 48 &&
                  std::abs(body->position.y - goal.y) < 24);
            return true;
        };
        CHECK(travel(bottom, 90));
        const auto before = session.bot_ladder_climbs;
        CHECK(travel(top, 30));
        CHECK(session.bot_ladder_climbs == before + 1 && session.bot_ladder_failures == 0);
        CHECK(travel(bottom, 30));
        std::cout << world << " ladder: climbs " << session.bot_ladder_climbs << ", given up "
                  << session.bot_ladder_failures << '\n';
        CHECK(session.bot_ladder_failures == 0);
        CHECK(session.bot_failures == 0 && session.movement_failures == 0 && session.control_failures == 0);
        std::cout << "Retail " << world << " ladder: climbed up and came back down by inputs passed\n";
        return true;
    }
    // Doors: one bot, brain and roaming off, is sent beside bb_bridge's closed
    // RotatingDoor door02 (across z -888) and then through it. The graph leaves
    // usable doors out of its obstacles, so the route passes the doorway; the bot
    // must open the door with USE through its own trigger, as a player does.
    bool door(const char* data)
    {
        std::string error;
        Config config;
        config.data_dir = path_from_utf8(data);
        MultiplayerRules rules;
        rules.bots = 1;
        rules.end = MatchEnd::Never;
        ServerSession session;
        CHECK(session.start(config, "multi/bb_bridge", GAMETYPE_BLOODBATH, error, rules));
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(300);
        while (!session.bot_navigation_builds && std::chrono::steady_clock::now() < deadline)
            CHECK(session.tick(error));
        CHECK(session.bot_navigation_builds == 1 && session.bot_doors >= 1);
        const auto bot = session.bot_players().front();
        CHECK(session.set_bot_roaming(bot, false));
        // A long first leg can meet solid props the graph does not know (models, not
        // world models): reissue the destination after a route failure, as the
        // brain picks its goal again, up to four times.
        const auto travel = [&](DVector goal, unsigned seconds) -> bool
        {
            CHECK(session.set_bot_destination(bot, goal));
            unsigned reissued = 0;
            for (unsigned i = 0; i < seconds * 4; ++i)
            {
                if (!session.bot_routing(bot))
                {
                    const auto here = session.bot_body(bot);
                    if (here && std::hypot(here->position.x - goal.x, here->position.z - goal.z) < 48)
                        break;
                    CHECK(++reissued <= 4 && session.set_bot_destination(bot, goal));
                }
                for (unsigned t = 0; t < 15; ++t)
                    CHECK(session.tick(error));
                std::vector<std::uint32_t> route;
                std::size_t next = 0;
                session.bot_route(bot, route, next);
                if (std::getenv("BLOOD2_BOT_TRACE") && i % 2 == 0)
                    if (const auto b = session.bot_body(bot); b && next < route.size())
                    {
                        const auto& p = session.bot_navigation().nodes()[route[next]].position;
                        std::cout << "    t " << i / 4.0 << " at " << b->position.x << ',' << b->position.y << ','
                                  << b->position.z << (b->standing ? " standing" : " air") << " -> " << p.x << ','
                                  << p.y << ',' << p.z << " (" << next << '/' << route.size() << ")\n";
                    }
            }
            const auto body = session.bot_body(bot);
            if (std::getenv("BLOOD2_BOT_TRACE") && body)
                std::cout << "  at " << body->position.x << ',' << body->position.y << ',' << body->position.z
                          << " door uses " << session.bot_door_uses << " routes " << session.bot_routes
                          << " replans " << session.bot_replans << " failures " << session.bot_route_failures
                          << " arrivals " << session.bot_arrivals << '\n';
            CHECK(body && std::hypot(body->position.x - goal.x, body->position.z - goal.z) < 48);
            return true;
        };
        CHECK(travel({2784, -110.5f, -1000}, 120)); // Out of the door's swing.
        // Let the door close again (wait 4 s, then its slow closing swing).
        const auto door02 = [&]() -> const Door*
        {
            for (const auto id : session.game().objects.snapshot())
                if (const auto* record = session.game().objects.get(id))
                    if (const auto* d = dynamic_cast<const Door*>(record->game.get());
                        d && std::string_view(record->state.m_Name) == "door02")
                        return d;
            return nullptr;
        };
        CHECK(door02());
        for (unsigned t = 0; t < 60 * 30 && door02()->state != Door::Closed; ++t)
            CHECK(session.tick(error));
        CHECK(door02()->state == Door::Closed);
        const auto uses = session.bot_door_uses;
        CHECK(travel({2784, -110.5f, -850}, 30));
        std::cout << "bb_bridge door: " << session.bot_doors << " usable doors, uses " << session.bot_door_uses - uses
                  << '\n';
        CHECK(session.bot_door_uses > uses);
        CHECK(session.bot_failures == 0 && session.movement_failures == 0 && session.control_failures == 0);
        std::cout << "Retail bb_bridge door: opened with USE through its trigger and passed\n";
        return true;
    }
    // Diagnostic: the graph edges near a segment, and a body sweep along the segment
    // in the graph's obstacle scene (what generation saw), with what it hits.
    bool crossing(const char* data, const char* world, DVector from, DVector to)
    {
        std::string error;
        Config config;
        config.data_dir = path_from_utf8(data);
        MultiplayerRules rules;
        rules.bots = 1;
        rules.end = MatchEnd::Never;
        ServerSession session;
        CHECK(session.start(config, world, GAMETYPE_BLOODBATH, error, rules));
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(300);
        while (!session.bot_navigation_builds && std::chrono::steady_clock::now() < deadline)
            CHECK(session.tick(error));
        const auto& graph = session.bot_navigation();
        const auto a = graph.nearest(from), b = graph.nearest(to);
        std::cout << "nodes " << a << " and " << b;
        if (a != UINT32_MAX && b != UINT32_MAX)
        {
            const auto& pa = graph.nodes()[a].position;
            const auto& pb = graph.nodes()[b].position;
            std::cout << " at " << pa.x << ',' << pa.y << ',' << pa.z << " / " << pb.x << ',' << pb.y << ',' << pb.z;
            std::vector<std::uint32_t> path;
            std::cout << "; route " << (graph.route(a, b, path) ? path.size() : 0) << " nodes";
            for (std::size_t i = 1; i < path.size(); ++i)
            {
                const auto& p = graph.nodes()[path[i - 1]].position;
                const auto& q = graph.nodes()[path[i]].position;
                const auto* e = graph.edge(path[i - 1], path[i]);
                std::cout << "\n  " << p.x << ',' << p.y << ',' << p.z << " -> " << q.x << ',' << q.y << ',' << q.z
                          << " kind " << int(e->kind);
            }
        }
        std::cout << '\n';
        const auto& scene = session.bot_static_scene();
        const auto half = graph.agent().half;
        const ClientObjectId nobody{scene.frame().world, {}};
        ClientCollisionHit hit;
        const auto query = scene.sweep(nobody, from, to, half, hit, ObjectId{}, .01, StartOverlap::Leave);
        std::cout << "static scene sweep: " << (query == CollisionQuery::Hit ? "hit" : "miss") << " fraction "
                  << hit.fraction << " object " << hit.object.slot << " start_solid " << hit.start_solid << " normal "
                  << hit.normal.x << ',' << hit.normal.y << ',' << hit.normal.z << "; scene objects "
                  << scene.frame().objects.size() << '\n';
        for (const auto& object : scene.frame().objects)
            if (std::abs(object.position.x - (from.x + to.x) / 2) < 200 &&
                std::abs(object.position.z - (from.z + to.z) / 2) < 200)
                std::cout << "  static object " << object.id.slot << " at " << object.position.x << ','
                          << object.position.y << ',' << object.position.z << " dims " << object.dimensions.x << ','
                          << object.dimensions.y << ',' << object.dimensions.z << " flags " << std::hex
                          << object.flags << std::dec << (object.shape ? " shape" : "") << '\n';
        return true;
    }
    // Diagnostic: per Bloodbath map, the world models and containers bots may meet,
    // with the walkable (normal.y >= 0.5) top area of each class against the primary
    // world's, which is the only geometry navigation nodes sample.
    bool survey(const char* data, const char* filter = nullptr)
    {
        // A filter starting "ctf" surveys the CTF maps in CTF mode, else Bloodbath maps.
        const bool ctf = filter && std::string_view(filter).starts_with("ctf");
        std::string error;
        Config config;
        config.data_dir = path_from_utf8(data);
        std::vector<std::string> maps;
        {
            Resources resources;
            CHECK(resources.mount_game(config, error));
            for (const auto& [path, entry] : resources.index())
                if (path.starts_with(ctf ? "worlds/multi/ctf_" : "worlds/multi/bb_") && path.ends_with(".dat") &&
                    (!filter || path.find(filter) != std::string::npos))
                    maps.push_back(path.substr(7, path.size() - 11));
        }
        std::sort(maps.begin(), maps.end());
        const auto walkable = [](const std::array<DVector, 3>& t)
        {
            const auto a = vector_subtract(t[1], t[0]), b = vector_subtract(t[2], t[0]);
            const DVector n{a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
            const float length = std::sqrt(vector_dot(n, n));
            return length > 1e-6f && n.y / length >= .5f ? length * .5f : 0.f;
        };
        for (const auto& map : maps)
        {
            MultiplayerRules rules;
            rules.end = MatchEnd::Never;
            rules.bots = 1; // Its body sizes the navigation graph.
            ServerSession session;
            CHECK(session.start(config, map, ctf ? GAMETYPE_CTF : GAMETYPE_BLOODBATH, error, rules));
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(600);
            while (!session.bot_navigation_builds && !session.bot_navigation_failures &&
                   std::chrono::steady_clock::now() < deadline)
                CHECK(session.tick(error));
            auto& game = session.game();
            double primary = 0;
            if (const auto* world = game.server.collision)
                for (std::size_t i = 0; i < world->triangles(); ++i)
                    primary += walkable(world->triangle(i).points);
            struct Row
            {
                unsigned count = 0;
                double area = 0;
                std::set<std::string> names;
            };
            std::map<std::string, Row> models, volumes;
            std::vector<std::string> details;
            struct Place
            {
                std::string what;
                DVector min, max;
            };
            std::vector<Place> places; // Fixed floors, lifts and ladders, for the pickups below.
            for (const auto id : game.objects.snapshot())
            {
                const auto* record = game.objects.get(id);
                if (!record || !record->type)
                    continue;
                const std::string type = record->type->name;
                if (record->container())
                {
                    auto& row = volumes[type];
                    ++row.count;
                    if (row.names.size() < 4)
                        row.names.insert(record->state.m_Name);
                    if (type == "Ladder")
                        places.push_back({"ladder '" + std::string(record->state.m_Name) + "'" +
                                              ((record->state.m_Flags & FLAG_VISIBLE) ? "" : " (hidden)"),
                                          record->container()->min,
                                          record->container()->max});
                }
                else if (record->world_model)
                {
                    auto key = type + ((record->state.m_Flags & FLAG_SOLID) ? "" : " (nonsolid)") +
                               (record->world_body ? " (body)" : "");
                    auto& row = models[key];
                    ++row.count;
                    double area = 0;
                    for (const auto& t : record->world_model->triangles)
                        area += walkable(t);
                    row.area += area;
                    if (row.names.size() < 4)
                        row.names.insert(record->state.m_Name);
                    // Shell points are authored-frame: world = point + (position - origin).
                    const auto shift = vector_subtract(record->state.m_Pos, record->world_model->origin);
                    struct
                    {
                        DVector min, max;
                    } box{vector_add(record->world_model->min, shift), vector_add(record->world_model->max, shift)};
                    const auto* door = dynamic_cast<const Door*>(record->game.get());
                    // Movers, and solid fixed models with a usable top (not sky layers).
                    if ((door && (door->move_dist > 0 || dynamic_cast<const RotatingDoor*>(door))) ||
                        (!door && (record->state.m_Flags & FLAG_SOLID) && area >= 2000 && area < 1000000))
                    {
                        std::ostringstream line;
                        line << "    " << type << " '" << record->state.m_Name << "' walkable " << std::lround(area)
                             << " box " << std::lround(box.min.x) << ',' << std::lround(box.min.y) << ','
                             << std::lround(box.min.z) << " .. " << std::lround(box.max.x) << ','
                             << std::lround(box.max.y) << ',' << std::lround(box.max.z);
                        if (door)
                            line << " move " << door->move_dir.x << ',' << door->move_dir.y << ','
                                 << door->move_dir.z << " x" << door->move_dist << " speed " << door->speed
                                 << " wait " << door->wait_time << (door->self_trigger ? " self" : "")
                                 << (door->touch_activate ? " touch" : "")
                                 << (door->player_activate ? " use" : "") << (door->remains_open ? " stays" : "")
                                 << (door->start_open ? " startopen" : "");
                        if (record->world_body)
                            line << " body";
                        if (const auto* rotating = dynamic_cast<const RotatingDoor*>(door))
                            line << " rotates " << rotating->rotation_angles.x << ',' << rotating->rotation_angles.y
                                 << ',' << rotating->rotation_angles.z;
                        details.push_back(line.str());
                        places.push_back({(door ? (std::abs(door->move_dir.y) > .5f ? "lift '" : "door '") : "floor '") +
                                              std::string(record->state.m_Name) + "'",
                                          box.min, box.max});
                    }
                }
                else if (type == "KeyFramer")
                    ++models["KeyFramer (controller)"].count;
                // Solid model props (not world models, not players): what the graph
                // does not see. Dimensions are half extents.
                else if (record->state.m_ObjectType == OT_MODEL && (record->state.m_Flags & FLAG_SOLID) &&
                         !dynamic_cast<const CPlayerObj*>(record->game.get()))
                {
                    auto& row = models["prop " + type + ((record->state.m_Flags & FLAG_GRAVITY) ? " (gravity)" : "") +
                                       (record->model_body ? " (body)" : "")];
                    ++row.count;
                    if (row.names.size() < 4)
                        row.names.insert(std::string(record->state.m_Name) + " " +
                                         std::to_string(std::lround(record->dimensions.x)) + "x" +
                                         std::to_string(std::lround(record->dimensions.y)) + "x" +
                                         std::to_string(std::lround(record->dimensions.z)));
                }
                // Map triggers (not a door's own): what they send, how they fire.
                if (const auto* trigger = dynamic_cast<const Trigger*>(record->game.get());
                    trigger && !trigger->owner_door)
                {
                    std::ostringstream line;
                    line << "    trigger '" << record->state.m_Name << "' at " << std::lround(record->state.m_Pos.x)
                         << ',' << std::lround(record->state.m_Pos.y) << ',' << std::lround(record->state.m_Pos.z)
                         << " dims " << std::lround(record->dimensions.x) << ',' << std::lround(record->dimensions.y)
                         << ',' << std::lround(record->dimensions.z) << (trigger->touch_activate ? " touch" : "")
                         << (trigger->player_activate ? " use" : "") << (trigger->locked ? " locked" : "") << " ->";
                    for (const auto& slot : trigger->slots)
                        if (!slot.target.empty())
                            line << ' ' << slot.target << ':' << slot.message << '@' << slot.delay;
                    line << " reset " << trigger->reset_time;
                    details.push_back(line.str());
                }
            }
            std::cout << map << ": primary walkable area " << std::lround(primary) << '\n';
            for (const auto& [type, row] : models)
            {
                std::cout << "  model " << type << " x" << row.count << " walkable " << std::lround(row.area);
                for (const auto& name : row.names)
                    std::cout << " [" << name << ']';
                std::cout << '\n';
            }
            for (const auto& line : details)
                std::cout << line << '\n';
            for (const auto& [type, row] : volumes)
            {
                std::cout << "  volume " << type << " x" << row.count;
                for (const auto& name : row.names)
                    std::cout << " [" << name << ']';
                std::cout << '\n';
            }
            // Reach: graph nodes a forward search from the spawn points finds, and
            // pickups with no reached node nearby (what bots cannot collect).
            const auto& graph = session.bot_navigation();
            const auto& regions = session.bot_regions();
            if (graph.empty() || regions.empty())
            {
                std::cout << "  no navigation graph\n";
                continue;
            }
            // Nodes also cover walkable tops outside the play area, so reach is what a
            // forward search finds from the node nearest each spawn point.
            // Spawn markers can float above the floor (the player drops onto it):
            // take the highest node within 96 units horizontally and at most 112 above.
            const auto nearest = [&](DVector at)
            {
                std::uint32_t best = UINT32_MAX;
                float best_height = -1e30f;
                for (std::uint32_t n = 0; n < graph.nodes().size(); ++n)
                {
                    const auto& p = graph.nodes()[n].position;
                    if (std::hypot(p.x - at.x, p.z - at.z) <= 96 && p.y - at.y <= 112 && p.y > best_height)
                    {
                        best_height = p.y;
                        best = n;
                    }
                }
                return best;
            };
            std::vector<char> main(graph.nodes().size());
            std::vector<std::uint32_t> open;
            unsigned spawns = 0, spawns_off = 0;
            for (const auto id : game.objects.snapshot())
                if (const auto* record = game.objects.get(id);
                    record && dynamic_cast<const GameStartPoint*>(record->game.get()))
                {
                    ++spawns;
                    const auto node = nearest(record->state.m_Pos);
                    if (node == UINT32_MAX)
                        ++spawns_off;
                    else if (!main[node])
                    {
                        main[node] = 1;
                        open.push_back(node);
                    }
                }
            std::size_t reached = 0;
            while (!open.empty())
            {
                const auto node = open.back();
                open.pop_back();
                ++reached;
                const auto& n = graph.nodes()[node];
                for (auto e = n.first; e < n.first + n.count; ++e)
                    if (const auto to = graph.edges()[e].to; !main[to])
                    {
                        main[to] = 1;
                        open.push_back(to);
                    }
            }
            std::cout << "  graph " << graph.nodes().size() << " nodes, " << regions.size() << " regions, "
                      << spawns << " spawns (" << spawns_off << " off-graph), reached from spawns " << reached
                      << " (" << std::lround(100.0 * reached / graph.nodes().size()) << " %)\n";
            unsigned pickups = 0, missed = 0;
            for (const auto id : game.objects.snapshot())
            {
                const auto* record = game.objects.get(id);
                if (!record || !dynamic_cast<const PickupObject*>(record->game.get()))
                    continue;
                ++pickups;
                const auto at = record->state.m_Pos;
                // Nodes are body centres about 40 above the floor; pickups sit near it.
                int found = 0; // 0 no node, 1 nodes not reached from a spawn, 2 reached.
                for (std::size_t n = 0; n < graph.nodes().size() && found < 2; ++n)
                {
                    const auto& p = graph.nodes()[n].position;
                    if (std::hypot(p.x - at.x, p.z - at.z) <= 96 && p.y - at.y >= -32 && p.y - at.y <= 112)
                        found = std::max(found, main[n] ? 2 : 1);
                }
                if (found == 2)
                    continue;
                ++missed;
                std::cout << "    pickup " << record->type->name << " at " << std::lround(at.x) << ','
                          << std::lround(at.y) << ',' << std::lround(at.z)
                          << (found ? ": not reached from any spawn" : ": no node nearby");
                for (const auto& place : places)
                {
                    const float dx = std::max({place.min.x - at.x, 0.f, at.x - place.max.x});
                    const float dz = std::max({place.min.z - at.z, 0.f, at.z - place.max.z});
                    const float dy = std::max({place.min.y - at.y, 0.f, at.y - place.max.y});
                    if (std::hypot(dx, dz) <= 64 && dy <= 96)
                        std::cout << "; near " << place.what;
                }
                std::cout << '\n';
            }
            std::cout << "  pickups " << pickups << ", missed " << missed << '\n';
            // CTF stands: the node the bases bound and whether a spawn reaches it.
            if (ctf)
            {
                for (unsigned i = 0; i < 300 && !session.bot_bases_ready(); ++i)
                    CHECK(session.tick(error));
                // Reach per team: a forward search from that team's spawn markers.
                std::array<std::vector<char>, 3> team_reach;
                for (int team = 1; team <= 2; ++team)
                {
                    auto& seen = team_reach[team];
                    seen.assign(graph.nodes().size(), 0);
                    std::vector<std::uint32_t> queue;
                    for (const auto id : game.objects.snapshot())
                        if (const auto* record = game.objects.get(id))
                            if (auto* start = dynamic_cast<GameStartPoint*>(record->game.get());
                                start && start->GetTeamID() == team)
                            {
                                const auto& p = record->state.m_Pos;
                                std::cout << "  team " << team << " spawn " << std::lround(p.x) << ','
                                          << std::lround(p.y) << ',' << std::lround(p.z) << '\n';
                                if (const auto node = nearest(p); node != UINT32_MAX && !seen[node])
                                {
                                    seen[node] = 1;
                                    queue.push_back(node);
                                }
                            }
                    std::size_t count = 0;
                    while (!queue.empty())
                    {
                        const auto node = queue.back();
                        queue.pop_back();
                        ++count;
                        const auto& n = graph.nodes()[node];
                        for (auto e = n.first; e < n.first + n.count; ++e)
                            if (const auto to = graph.edges()[e].to; !seen[to])
                            {
                                seen[to] = 1;
                                queue.push_back(to);
                            }
                    }
                    std::cout << "  team " << team << " reaches " << count << " nodes\n";
                }
                for (std::size_t b = 0; b < session.bot_bases().size(); ++b)
                {
                    const auto& base = session.bot_bases()[b];
                    std::cout << "  stand " << b + 1 << " at " << std::lround(base.at.x) << ','
                              << std::lround(base.at.y) << ',' << std::lround(base.at.z) << " node ";
                    if (base.node == UINT32_MAX)
                        std::cout << "none";
                    else
                        std::cout << base.node << " at y " << std::lround(graph.nodes()[base.node].position.y)
                                  << (team_reach[1][base.node] ? ", team 1 reaches" : ", team 1 does not reach")
                                  << (team_reach[2][base.node] ? ", team 2 reaches" : ", team 2 does not reach");
                    std::cout << ", " << base.guard.size() << " guard nodes\n";
                }
                std::cout << "  lift links " << session.bot_lift_links << ", ladder links " << session.bot_ladder_links
                          << '\n';
                if (session.bot_bases().size() == 2 && session.bot_bases()[0].node != UINT32_MAX &&
                    session.bot_bases()[1].node != UINT32_MAX)
                {
                    std::vector<std::uint32_t> route;
                    const auto a = session.bot_bases()[0].node, b = session.bot_bases()[1].node;
                    const bool up = graph.route(a, b, route);
                    const auto up_nodes = route.size();
                    const bool down = graph.route(b, a, route);
                    std::cout << "  route stand 1 -> 2 " << (up ? std::to_string(up_nodes) + " nodes" : "none")
                              << ", stand 2 -> 1 " << (down ? std::to_string(route.size()) + " nodes" : "none")
                              << '\n';
                }
            }
            // Ladders, fixed floors and lifts (every map): graph nodes around each box,
            // the lowest and highest within two cells, and on CTF maps whether each
            // stand routes to them and they route to each stand.
            {
                const auto& agent = graph.agent();
                const auto describe = [&](std::uint32_t node)
                {
                    std::ostringstream text;
                    if (node == UINT32_MAX)
                        return std::string("none");
                    const auto& p = graph.nodes()[node].position;
                    text << node << " (" << std::lround(p.x) << ',' << std::lround(p.y) << ',' << std::lround(p.z)
                         << ")";
                    std::vector<std::uint32_t> route;
                    for (std::size_t b = 0; b < session.bot_bases().size(); ++b)
                        if (const auto s = session.bot_bases()[b].node; s != UINT32_MAX)
                            text << " s" << b + 1 << (graph.route(s, node, route) ? "->" : "-/>") << "n"
                                 << (graph.route(node, s, route) ? "->" : "-/>") << "s" << b + 1;
                    return text.str();
                };
                const auto around = [&](DVector min, DVector max, float low_feet, float high_feet)
                {
                    std::vector<std::uint32_t> found;
                    for (std::uint32_t i = 0; i < graph.nodes().size(); ++i)
                    {
                        const auto& p = graph.nodes()[i].position;
                        const float feet = p.y - agent.half.y;
                        const float dx = std::max({min.x - p.x, 0.f, p.x - max.x});
                        const float dz = std::max({min.z - p.z, 0.f, p.z - max.z});
                        if (feet >= low_feet && feet <= high_feet && std::hypot(dx, dz) <= graph.spacing() * 2)
                            found.push_back(i);
                    }
                    return found;
                };
                for (const auto& place : places)
                {
                    std::cout << "  " << place.what << ' ' << std::lround(place.min.x) << ','
                              << std::lround(place.min.y) << ',' << std::lround(place.min.z) << " .. "
                              << std::lround(place.max.x) << ',' << std::lround(place.max.y) << ','
                              << std::lround(place.max.z) << '\n';
                    const auto nodes = around(place.min, place.max, place.min.y - 64, place.max.y + 64);
                    std::uint32_t low = UINT32_MAX, high = UINT32_MAX;
                    for (const auto n : nodes)
                    {
                        if (low == UINT32_MAX || graph.nodes()[n].position.y < graph.nodes()[low].position.y)
                            low = n;
                        if (high == UINT32_MAX || graph.nodes()[n].position.y > graph.nodes()[high].position.y)
                            high = n;
                    }
                    std::cout << "    " << nodes.size() << " nodes; lowest " << describe(low) << "; highest "
                              << describe(high) << '\n';
                }
                // The lift's stops: nodes beside the footprint at each stop's top.
                for (const auto id : game.objects.snapshot())
                {
                    const auto* record = game.objects.get(id);
                    const auto* door = record ? dynamic_cast<const Door*>(record->game.get()) : nullptr;
                    if (!door || !record->world_model || std::abs(door->move_dir.y) < .9f || door->move_dist <= 0)
                        continue;
                    const auto& shape = *record->world_model;
                    const auto offset = vector_subtract(record->state.m_Pos, shape.origin);
                    const auto min = vector_add(shape.min, offset), max = vector_add(shape.max, offset);
                    const float top = shape.max.y - shape.origin.y;
                    for (const float stop : {door->closed_pos.y + top, door->open_pos.y + top})
                    {
                        const auto nodes = around(min, max, stop - agent.step - 2, stop + agent.step + 2);
                        std::cout << "  lift '" << record->state.m_Name << "' stop " << std::lround(stop) << ": "
                                  << nodes.size() << " nodes beside";
                        if (!nodes.empty())
                            std::cout << "; e.g. " << describe(nodes.front());
                        for (const auto n : nodes)
                            std::cout << " (" << std::lround(graph.nodes()[n].position.x) << ','
                                      << std::lround(graph.nodes()[n].position.z) << ')';
                        std::cout << '\n';
                    }
                }
            }
        }
        return true;
    }
    bool soak(const char* data, unsigned seconds, unsigned bots, unsigned stuck_limit, const char* filter)
    {
        std::string error;
        // A filter starting "ctf" soaks the CTF maps in CTF mode (lot B6), else Bloodbath maps.
        const bool ctf = filter && std::string_view(filter).starts_with("ctf");
        Config config;
        config.data_dir = path_from_utf8(data);
        std::vector<std::string> maps;
        {
            Resources resources;
            CHECK(resources.mount_game(config, error));
            for (const auto& [path, entry] : resources.index())
                if (path.starts_with(ctf ? "worlds/multi/ctf_" : "worlds/multi/bb_") && path.ends_with(".dat") &&
                    (!filter || path.find(filter) != std::string::npos))
                    maps.push_back(path.substr(std::string("worlds/").size(),
                                               path.size() - std::string("worlds/").size() - 4));
        }
        std::sort(maps.begin(), maps.end());
        CHECK(!maps.empty());
        std::vector<SoakRow> rows;
        bool ok = true;
        for (const auto& map : maps)
        {
            const auto wall = std::chrono::steady_clock::now();
            MultiplayerRules rules;
            rules.bots = bots;
            rules.end = MatchEnd::Never;
            ServerSession session;
            CHECK(session.start(config, map, ctf ? GAMETYPE_CTF : GAMETYPE_BLOODBATH, error, rules));
            SoakRow row;
            row.map = map;
            bool clean = true;
            const auto tick = [&]() -> bool
            {
                CHECK(session.tick(error));
                for (const auto& warning : session.take_warnings())
                {
                    std::cout << "  " << map << " warning: " << warning << '\n';
                    clean = clean && warning.find("Bot") == std::string::npos;
                }
                return true;
            };
            const auto deadline = wall + std::chrono::seconds(240);
            while (!session.bot_navigation_builds && !session.bot_navigation_failures &&
                   std::chrono::steady_clock::now() < deadline)
                CHECK(tick());
            const auto& graph = session.bot_navigation();
            row.nodes = graph.nodes().size();
            row.components = graph.report().components;
            struct Anchor
            {
                DVector at{};
                std::uint64_t since = 0;
                bool reported = false; // One episode per stall, however long.
            };
            std::map<std::uint64_t, Anchor> anchors;
            std::map<std::uint64_t, std::uint64_t> traced; // BLOOD2_BOT_TRACE: bot -> last traced tick.
            const auto sightings = session.bot_sightings, shots = session.bot_shots, items = session.bot_item_goals;
            const auto routes = session.bot_routes, arrivals = session.bot_arrivals;
            const auto failures = session.bot_route_failures, respawns = session.bot_respawns;
            for (std::uint64_t t = 0; t < std::uint64_t(seconds) * 60; ++t)
            {
                CHECK(tick());
                for (const auto bot : session.bot_players())
                {
                    const auto body = session.bot_body(bot);
                    const auto* mind = session.bot_mind(bot);
                    auto& anchor = anchors[bot];
                    const bool alive = body && mind && mind->stats && mind->stats->health > 0;
                    if (!alive || mind->visible)
                    {
                        anchor = {body ? body->position : DVector{}, t};
                        continue;
                    }
                    const auto d = vector_subtract(body->position, anchor.at);
                    if (vector_dot(d, d) > 64 * 64)
                    {
                        anchor = {body->position, t};
                        continue;
                    }
                    if (t - anchor.since >= 600 && !anchor.reported)
                    {
                        ++row.stuck;
                        std::vector<std::uint32_t> route;
                        std::size_t next = 0;
                        session.bot_route(bot, route, next);
                        const auto node = graph.nearest(body->position);
                        std::cout << "  " << map << " stuck bot " << bot << " t " << t / 60 << " at "
                                  << body->position.x << ',' << body->position.y << ',' << body->position.z
                                  << (body->standing ? " standing" : " air") << " health " << mind->stats->health
                                  << (mind->item ? " item" : "") << (mind->target ? " target" : "")
                                  << (mind->chasing ? " chasing" : "") << " goal " << mind->goal.x << ','
                                  << mind->goal.y << ',' << mind->goal.z << " route " << next << '/'
                                  << route.size() << " node "
                                  << (node == UINT32_MAX ? std::string("none")
                                                         : std::to_string(node) + " component " +
                                                               std::to_string(graph.nodes()[node].component))
                                  << '\n';
                        anchor.reported = true;
                        if (std::getenv("BLOOD2_BOT_TRACE"))
                            traced[bot] = t + 300;
                    }
                    if (anchor.reported)
                        row.longest = std::max(row.longest, (t - anchor.since) / 60.0);
                }
                for (const auto& [bot, until] : traced)
                {
                    if (t > until || t % 15)
                        continue;
                    const auto body = session.bot_body(bot);
                    const auto* mind = session.bot_mind(bot);
                    std::vector<std::uint32_t> route;
                    std::size_t next = 0;
                    session.bot_route(bot, route, next);
                    if (!body || !mind)
                        continue;
                    std::cout << "    trace bot " << bot << " t " << t / 60.0 << " at " << body->position.x << ','
                              << body->position.y << ',' << body->position.z << " vel " << body->velocity.x << ','
                              << body->velocity.y << ',' << body->velocity.z << (body->standing ? " standing" : " air")
                              << " route " << next << '/' << route.size();
                    if (next < route.size())
                    {
                        const auto& p = graph.nodes()[route[next]].position;
                        std::cout << " -> " << p.x << ',' << p.y << ',' << p.z;
                    }
                    std::cout << (mind->item ? " item" : "") << (mind->target ? " target" : "")
                              << (mind->visible ? " visible" : "") << " routes " << session.bot_routes << " replans "
                              << session.bot_replans << " failures " << session.bot_route_failures << " escapes "
                              << session.bot_escapes << '\n';
                }
            }
            // Stalls still open at the end are already included above.
            for (const auto id : session.game().objects.snapshot())
                if (const auto* record = session.game().objects.get(id);
                    const auto* player = record ? dynamic_cast<const CPlayerObj*>(record->game.get()) : nullptr)
                    row.frags += std::max(0, player->m_Frags);
            row.respawns = session.bot_respawns - respawns;
            row.sightings = session.bot_sightings - sightings;
            row.shots = session.bot_shots - shots;
            row.items = session.bot_item_goals - items;
            row.routes = session.bot_routes - routes;
            row.arrivals = session.bot_arrivals - arrivals;
            row.route_failures = session.bot_route_failures - failures;
            row.wall = std::chrono::duration<double>(std::chrono::steady_clock::now() - wall).count();
            const bool passed = clean && row.nodes && session.bot_failures == 0 && session.movement_failures == 0 &&
                                session.control_failures == 0 && row.stuck <= stuck_limit;
            if (!passed)
                std::cout << "  " << map << " FAILED: nodes " << row.nodes << ", bot failures "
                          << session.bot_failures << ", movement failures " << session.movement_failures
                          << ", control failures " << session.control_failures << ", clean " << clean << '\n';
            ok = ok && passed;
            if (ctf)
            {
                const auto totals = flag_totals(session);
                std::cout << "  " << map << " flags: grabs " << totals.grabs << ", returns " << totals.returns
                          << ", drops " << totals.drops << ", capture points " << totals.captured << ", flag goals "
                          << session.bot_flag_goals << ", guard walks " << session.bot_guard_walks << '\n';
            }
            std::cout << map << ": frags " << row.frags << ", escapes " << session.bot_escapes << ", item approaches "
                      << session.bot_item_approaches << " (abandoned " << session.bot_items_abandoned << "), lifts "
                      << session.bot_lift_links << " (rides " << session.bot_lift_rides << ", given up "
                      << session.bot_lift_failures << "), doors " << session.bot_doors << " (uses "
                      << session.bot_door_uses << "), ladders " << session.bot_ladder_links << " (climbs "
                      << session.bot_ladder_climbs << ", given up " << session.bot_ladder_failures << "), stuck "
                      << row.stuck << " (longest "
                      << row.longest << " s), " << row.wall << " s wall\n";
            {
                const auto& calls = session.game().server.service_calls;
                const auto count = [&](const char* name)
                {
                    const auto found = calls.find(std::string_view(name));
                    return found == calls.end() ? std::uint64_t(0) : found->second;
                };
                std::cout << "  " << map << " strings: CreateString " << count("CreateString")
                          << ", ReadFromMessageHString " << count("ReadFromMessageHString") << ", live "
                          << session.game().server.string_count() << '\n';
            }
            rows.push_back(row);
        }
        std::cout << "\n| Map | Nodes | Components | Frags | Respawns | Sightings | Shots | Items | Routes | Arrivals "
                     "| Route failures | Stuck | Wall s |\n| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: "
                     "| ---: | ---: | ---: | ---: |\n";
        for (const auto& r : rows)
            std::cout << "| `" << r.map.substr(6) << "` | " << r.nodes << " | " << r.components << " | " << r.frags
                      << " | " << r.respawns << " | " << r.sightings << " | " << r.shots << " | " << r.items << " | "
                      << r.routes << " | " << r.arrivals << " | " << r.route_failures << " | " << r.stuck << " | "
                      << std::lround(r.wall) << " |\n";
        std::cout << "Bot soak: " << rows.size() << " maps, " << bots << " bots, " << seconds << " s each "
                  << (ok ? "passed" : "FAILED") << '\n';
        return ok;
    }
    // Diagnostic (not a CTest case): what a box at a point overlaps on a map, in the
    // primary world and in the replicated object scene, plus the floor below it.
    bool probe(const char* data, const char* world, DVector at, DVector half)
    {
        std::string error;
        Config config;
        config.data_dir = path_from_utf8(data);
        MultiplayerRules rules;
        rules.end = MatchEnd::Never;
        ServerSession session;
        CHECK(session.start(config, world, GAMETYPE_BLOODBATH, error, rules));
        CHECK(session.tick(error));
        auto& game = const_cast<GameSession&>(session.game());
        ClientWorld replica;
        NetworkCollisionReceiver receiver;
        ClientWorldFrame frame;
        frame.world = 1;
        frame.sequence = 1;
        CHECK(replica.begin(1) && receiver.begin(1, game.world, error));
        CHECK(capture_client_objects(game, frame, error, true) && replica.apply(std::move(frame), error) &&
              receiver.receive(replica, error));
        const auto& scene = receiver.world();
        CollisionHit primary;
        const auto pq = scene.frame().primary->sweep(at, at, half, primary);
        std::cout << "primary: " << (pq == CollisionQuery::Hit ? "hit" : "miss") << " start_solid "
                  << primary.start_solid << " penetration " << primary.penetration << " normal " << primary.normal.x
                  << ',' << primary.normal.y << ',' << primary.normal.z << " polygon " << primary.polygon << '\n';
        for (const auto& object : scene.frame().objects)
        {
            const auto& d = object.dimensions;
            const auto& p = object.position;
            if (std::abs(at.x - p.x) > d.x + half.x || std::abs(at.y - p.y) > d.y + half.y ||
                std::abs(at.z - p.z) > d.z + half.z)
                continue;
            std::cout << "object " << object.id.slot << " type " << object.type << " at " << p.x << ',' << p.y << ','
                      << p.z << " dims " << d.x << ',' << d.y << ',' << d.z << " flags " << std::hex << object.flags
                      << std::dec << (object.world_model ? " world_model" : "") << (object.container ? " container" : "")
                      << " class " << [&] { const auto* r = game.objects.get(object.id); return r && r->type ? std::string(r->type->name) + " " + r->state.m_Name : std::string("?"); }()
                      << '\n';
        }
        const ClientObjectId nobody{scene.frame().world, {}};
        ClientCollisionHit hit;
        const auto sq = scene.sweep(nobody, at, at, half, hit);
        std::cout << "scene: " << (sq == CollisionQuery::Hit ? "hit" : "miss") << " start_solid " << hit.start_solid
                  << " object " << hit.object.slot << " penetration " << hit.penetration << '\n';
        CollisionHit floor;
        const DVector below{at.x, at.y - 400, at.z};
        if (scene.frame().primary->sweep(at, below, {}, floor) == CollisionQuery::Hit)
            std::cout << "primary floor (ray) at y " << floor.point.y << '\n';
        ClientSegmentHit ray;
        if (scene.intersect(at, below, nobody, ray) == SegmentResult::Hit)
            std::cout << "scene floor (ray) at y " << ray.point.y << " object " << ray.object.slot << '\n';
        return true;
    }
    // Diagnostic (not a CTest case): roam bots on a map and report where they stall.
    bool roam(const char* data, const char* world, unsigned seconds, unsigned bots)
    {
        std::string error;
        Config config;
        config.data_dir = path_from_utf8(data);
        MultiplayerRules rules;
        rules.bots = bots;
        rules.end = MatchEnd::Never;
        ServerSession session;
        CHECK(session.start(config, world, GAMETYPE_BLOODBATH, error, rules));
        std::map<std::uint64_t, std::pair<std::uint64_t, DVector>> last;
        std::uint64_t replans = 0;
        for (unsigned tick = 0; tick < seconds * 60; ++tick)
        {
            // The steered edge of each routing bot, remembered for the next replan.
            for (const auto bot : session.bot_players())
            {
                std::vector<std::uint32_t> route;
                std::size_t next = 0;
                const auto body = session.bot_position(bot);
                if (body && session.bot_route(bot, route, next) && next < route.size())
                    last[bot] = {next ? route[next - 1] * 1000003ull + route[next] : route[next], *body};
            }
            CHECK(session.tick(error));
            for (const auto& warning : session.take_warnings())
                std::cout << "warning: " << warning << '\n';
            // BLOOD2_BOT_TRACE: the first bot's route twice a second.
            if (std::getenv("BLOOD2_BOT_TRACE") && tick % 30 == 0 && !session.bot_players().empty())
            {
                const auto bot = session.bot_players().front();
                std::vector<std::uint32_t> route;
                std::size_t next = 0;
                const auto body = session.bot_body(bot);
                const auto* mind = session.bot_mind(bot);
                if (body && mind && session.bot_route(bot, route, next))
                {
                    std::cout << "  t " << tick / 60.f << " at " << body->position.x << ',' << body->position.y << ','
                              << body->position.z << (body->standing ? " standing" : " air") << " route " << next
                              << '/' << route.size();
                    if (next < route.size())
                    {
                        const auto& p = session.bot_navigation().nodes()[route[next]].position;
                        std::cout << " -> " << p.x << ',' << p.y << ',' << p.z;
                    }
                    std::cout << " routes " << session.bot_routes << (mind->item ? " item" : "")
                              << (mind->target ? " target" : "") << '\n';
                }
            }
            if (session.bot_replans != replans)
            {
                replans = session.bot_replans;
                const auto& graph = session.bot_navigation();
                for (const auto& [bot, value] : last)
                {
                    const auto from = std::uint32_t(value.first / 1000003ull);
                    const auto to = std::uint32_t(value.first % 1000003ull);
                    const auto* edge = from < graph.nodes().size() ? graph.edge(from, to) : nullptr;
                    if (!edge)
                        continue;
                    const auto& a = graph.nodes()[from].position;
                    const auto& b = graph.nodes()[to].position;
                    std::cout << "replan near bot " << bot << " at " << value.second.x << ',' << value.second.y << ','
                              << value.second.z << " edge " << int(edge->kind) << ' ' << a.x << ',' << a.y << ','
                              << a.z << " -> " << b.x << ',' << b.y << ',' << b.z << '\n';
                }
            }
        }
        // Volumes and world models around each stalled bot.
        ClientWorldFrame frame;
        CHECK(capture_client_objects(const_cast<GameSession&>(session.game()), frame, error, true));
        for (const auto& [bot, value] : last)
            for (const auto& object : frame.objects)
            {
                const auto& c = object.collision;
                const auto& d = c.motion.dimensions;
                const auto& p = object.pose.position;
                if (!c.enabled || !(c.world_model || c.container) || std::abs(value.second.x - p.x) > d.x + 64 ||
                    std::abs(value.second.y - p.y) > d.y + 64 || std::abs(value.second.z - p.z) > d.z + 64)
                    continue;
                std::cout << "  near bot " << bot << ": "
                          << (object.world_model_index < session.game().world.models.size()
                                  ? session.game().world.models[object.world_model_index].name
                                  : std::string("?"))
                          << (c.container ? " container" : "") << (c.volume_brush ? " volume" : "") << " code "
                          << (c.environment ? int(c.environment->code) : -1) << " flags " << std::hex << object.flags
                          << std::dec << '\n';
            }
        {
            ClientWorldFrame items;
            CHECK(capture_client_objects(const_cast<GameSession&>(session.game()), items, error, true));
            unsigned known = 0, shown = 0, named = 0, unrouted = 0;
            for (const auto& object : items.objects)
            {
                named += !object.filename.empty();
                if (bot_item(object.filename).item != BotItem::None)
                {
                    ++known;
                    shown += (object.flags & FLAG_VISIBLE) != 0;
                    auto lifted = object.pose.position;
                    lifted.y += session.bot_navigation().agent().half.y;
                    if (session.bot_navigation().nearest(lifted) == UINT32_MAX &&
                        session.bot_navigation().nearest(object.pose.position) == UINT32_MAX)
                    {
                        ++unrouted;
                        if (unrouted <= 3)
                            std::cout << "  no node near pickup " << object.filename << " at " << object.pose.position.x
                                      << ',' << object.pose.position.y << ',' << object.pose.position.z << '\n';
                    }
                }
            }
            std::cout << "items: " << known << " pickups (" << shown << " shown, " << unrouted
                      << " with no nearby graph node), " << named << " of " << items.objects.size()
                      << " objects named\n";
            for (const auto bot : session.bot_players())
                if (const auto* mind = session.bot_mind(bot))
                {
                    std::cout << "  bot " << bot << " roster " << mind->roster.size();
                    if (mind->stats)
                    {
                        std::cout << " health " << mind->stats->health << " armor " << mind->stats->armor
                                  << " slots";
                        for (const auto type : mind->stats->weapon_slots)
                            std::cout << ' ' << int(type);
                    }
                    else
                        std::cout << " no stats";
                    std::cout << (mind->target ? " target" : "") << (mind->item ? " item" : "");
                    if (const auto at = session.bot_position(bot))
                    {
                        const auto node = session.bot_navigation().nearest(*at);
                        std::cout << " at " << at->x << ',' << at->y << ',' << at->z << " component "
                                  << (node == UINT32_MAX ? -1 : int(session.bot_navigation().nodes()[node].component));
                    }
                    std::cout << '\n';
                }
        }
        int frags = 0, deaths = 0;
        for (const auto id : session.game().objects.snapshot())
            if (const auto* record = session.game().objects.get(id);
                const auto* player = record ? dynamic_cast<const CPlayerObj*>(record->game.get()) : nullptr)
            {
                frags += player->m_Frags;
                deaths += int(player->deaths);
            }
        std::cout << "combat: sightings " << session.bot_sightings << ", shots " << session.bot_shots << ", switches "
                  << session.bot_weapon_switches << ", item goals " << session.bot_item_goals << ", chases "
                  << session.bot_chases << ", respawns " << session.bot_respawns << ", frags " << frags
                  << ", deaths " << deaths << ", weapon frames " << session.bot_weapon_frames << '\n';
        std::cout << "time: bots " << session.bot_seconds << " s (think " << session.bot_think_seconds << " s), step "
                  << session.step_seconds << " s (players " << session.player_seconds << " s) for " << seconds
                  << " simulated s\n";
        const auto& report = session.bot_navigation().report();
        std::cout << world << ": nodes " << session.bot_navigation().nodes().size() << ", build " << report.seconds
                  << " s, routes " << session.bot_routes << ", arrivals " << session.bot_arrivals << ", replans "
                  << session.bot_replans << ", route failures " << session.bot_route_failures << ", probes "
                  << session.bot_edge_probes << " (rejected " << session.bot_edge_rejections << "), blocked "
                  << session.bot_blocked_edges << ", obstacles " << session.bot_navigation_obstacles << ", failures "
                  << session.bot_failures << '\n';
        return true;
    }
} // namespace
int main(int argc, char** argv)
{
    if (argc == 2 && std::string_view(argv[1]) == "profiles")
        return profiles() ? 0 : 1;
    if ((argc == 5 || argc == 6) && std::string_view(argv[1]) == "roam")
        return roam(argv[2], argv[3], unsigned(std::atoi(argv[4])), argc == 6 ? unsigned(std::atoi(argv[5])) : 6)
                   ? 0
                   : 1;
    // soak <data> [seconds=300] [bots=6] [stuck limit per map=0] [map filter]
    if (argc >= 3 && argc <= 7 && std::string_view(argv[1]) == "soak")
        return soak(argv[2], argc > 3 ? unsigned(std::atoi(argv[3])) : 300, argc > 4 ? unsigned(std::atoi(argv[4])) : 6,
                    argc > 5 ? unsigned(std::atoi(argv[5])) : 0, argc > 6 ? argv[6] : nullptr)
                   ? 0
                   : 1;
    if (argc == 10 && std::string_view(argv[1]) == "crossing") // crossing <data> <world> x y z x y z
        return crossing(argv[2], argv[3], {float(std::atof(argv[4])), float(std::atof(argv[5])), float(std::atof(argv[6]))},
                        {float(std::atof(argv[7])), float(std::atof(argv[8])), float(std::atof(argv[9]))})
                   ? 0
                   : 1;
    if (argc == 3 && std::string_view(argv[1]) == "door")
        return door(argv[2]) ? 0 : 1;
    if ((argc == 3 || argc == 4) && std::string_view(argv[1]) == "alternate")
        return alternate(argv[2], argc == 4 ? argv[3] : nullptr) ? 0 : 1;
    if (argc == 3 && std::string_view(argv[1]) == "loadouts")
        return loadouts(argv[2]) ? 0 : 1;
    if (argc == 3 && std::string_view(argv[1]) == "accuracy")
        return accuracy(argv[2]) ? 0 : 1;
    if (argc == 3 && std::string_view(argv[1]) == "characters")
        return characters(argv[2]) ? 0 : 1;
    if (argc == 3 && std::string_view(argv[1]) == "host_thread")
        return host_thread(argv[2]) ? 0 : 1;
    if (argc == 3 && std::string_view(argv[1]) == "mines")
        return mines(argv[2]) ? 0 : 1;
    if (argc == 3 && std::string_view(argv[1]) == "items")
        return items(argv[2]) ? 0 : 1;
    if (argc == 3 && std::string_view(argv[1]) == "lift")
        return lift(argv[2]) ? 0 : 1;
    if (argc >= 3 && argc <= 5 && std::string_view(argv[1]) == "ladder") // ladder <data> [world] [index]
        return ladder(argv[2], argc >= 4 ? argv[3] : "bb_cabana", argc == 5 ? std::atoi(argv[4]) : -1) ? 0 : 1;
    if ((argc == 3 || argc == 4) && std::string_view(argv[1]) == "survey") // Diagnostic: movers and volumes per map.
        return survey(argv[2], argc == 4 ? argv[3] : nullptr) ? 0 : 1;
    if (argc == 3 && std::string_view(argv[1]) == "team") // Diagnostic: the Team match alone.
        return team(argv[2]) ? 0 : 1;
    if (argc == 3 && std::string_view(argv[1]) == "match") // Diagnostic: the B3 match alone.
        return match(argv[2]) ? 0 : 1;
    if (argc == 10 && std::string_view(argv[1]) == "probe") // probe <data> <world> x y z hx hy hz
        return probe(argv[2], argv[3], {float(std::atof(argv[4])), float(std::atof(argv[5])), float(std::atof(argv[6]))},
                     {float(std::atof(argv[7])), float(std::atof(argv[8])), float(std::atof(argv[9]))})
                   ? 0
                   : 1;
    if (argc == 2 && std::string_view(argv[1]) == "strings")
        return strings() ? 0 : 1;
    if ((argc == 3 || argc == 4) && std::string_view(argv[1]) == "ctf") // ctf <data> [world]
        return ctf(argv[2], argc == 4 ? argv[3] : "ctf_cabana") ? 0 : 1;
    if ((argc == 2 || argc == 3) && std::string_view(argv[1]) == "brain")
        return brain(argc == 3 ? argv[2] : nullptr) ? 0 : 1;
    return argc == 2 && run(argv[1]) && cache(argv[1]) && match(argv[1]) && rotation(argv[1]) ? 0 : 1;
}
