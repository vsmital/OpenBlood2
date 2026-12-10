#pragma once
#include "client/hud_values.h"
#include "client/network_movement.h"
#include "engine/navigation.h"
#include "net/admission.h"
#include "net/player_commands.h"
#include "net/player_events.h"
#include <array>
#include <deque>
#include <filesystem>
#include <memory>
#include <optional>
#include <random>
#include <span>
#include <string>
#include <vector>

namespace OpenBlood2
{
    // What a bot wants this tick: the same inputs a human client samples. The
    // brain (a later lot) writes it; B1 keeps the default idle intent. An absent
    // aim keeps the current view, which server rotation events also update.
    struct BotIntent
    {
        MovementInput input;
        std::optional<PlayerRotation> aim;
        bool primary = false, alternate = false;
    };

    // CTF goals (lot B6): take the enemy flag, carry it to the own stand, touch the
    // own dropped flag to return it, stay around a stand.
    enum class BotObjective : std::uint8_t
    {
        None,
        Grab,
        Capture,
        Return,
        Guard,
    };

    // Lot B3 memory: only what a client receives (roster, private stats and
    // loadout, the 20 Hz snapshot) plus its own line-of-sight queries.
    struct BotMind
    {
        std::vector<Net::RosterPlayer> roster;
        DBYTE mode = 1;
        std::optional<PlayerStats> stats;
        ObjectId target;            // The enemy fought or chased.
        DVector seen{}, seen_velocity{};
        std::uint64_t seen_tick = 0, acquired_tick = 0;
        bool visible = false, chasing = false, aiming = false;
        float error_yaw = 0, error_pitch = 0;
        int strafe = 1;          // Fight movement: -1/1 strafing, 0 standing (agility),
        bool fight_run = true;   // and running or walking.
        std::uint64_t next_sight = 0, next_think = 0, next_error = 0, strafe_until = 0, switch_tick = 0;
        std::array<std::uint64_t, 16> empty_until{}; // Weapon slots seen without ammunition.
        // Alternate fire: whether it is used, decided again from this tick on.
        bool alternate = false;
        std::uint64_t alternate_until = 0;
        ObjectId item;              // Pickup being collected.
        // Pickups no route reached, each skipped until its tick (expired entries
        // are dropped on the next item choice, so the list stays within the pickups).
        std::vector<std::pair<ObjectId, std::uint64_t>> ignored;
        DVector goal{};             // Chase or item route goal.
        std::uint64_t approach_until = 0; // Direct approach to the item once its route ends.
        // Hearing: the loudest enemy noise of the last tick that passed the
        // skill threshold, and when it was heard.
        ObjectId heard;
        DVector heard_at{};
        std::uint64_t heard_tick = 0;
        std::uint64_t deaf_until = 0; // Noises ignored until then (after an unreachable chase).
        // CTF (lot B6): the flag goal followed, where it is, and until when goals
        // are off after one no route reached. Where each team's flag was last
        // seen away from its stand (index team - 1).
        BotObjective objective = BotObjective::None;
        DVector objective_at{};
        DBYTE objective_base = 0; // Guard: the team whose stand is kept.
        std::uint64_t objective_hold = 0;
        std::array<DVector, 2> flag_seen{};
        std::array<std::uint64_t, 2> flag_seen_tick{};
        // Soccer: the ball followed and where the bot last saw it.
        ObjectId ball;
        DVector ball_seen{};
        std::uint64_t ball_seen_tick = 0;
        // Team regrouping: following the leader, and until when regrouping is off
        // after a leader no route reached.
        bool regrouping = false;
        std::uint64_t regroup_hold = 0;
        // Item use: the charges each inventory item type last showed (1 medkit,
        // 7-9 proximity, remote and time bombs; SMSG_ITEMCHANGED), and when a
        // wanted medkit is used (after walking: COMMAND_INVITEM_1 is refused
        // while running).
        std::array<DBYTE, 10> items{};
        std::uint64_t heal_at = 0, next_heal = 0, walk_until = 0;
        // A bomb being used: its item type, when it was selected, until when its
        // fire button is held, and when the next one may be considered.
        DBYTE toss = 0, toss_charges = 0; // Charges when selected: a drop means it left the hand.
        std::uint64_t toss_tick = 0, toss_held = 0, toss_release = 0, next_toss = 0, next_detonation = 0;
        float toss_speed = 0;
        // Own remote charges in the replica, and until when new charges near the
        // bot are taken as its own (a client sees where it threw).
        std::vector<ObjectId> charges;
        std::uint64_t charge_watch = 0;
        // Own proximity bombs: where, and until when one not yet in the replica is
        // still expected there (routes avoid them).
        std::vector<std::pair<DVector, std::uint64_t>> mines;
        // Other proximity and time bombs the bot has seen (its own sight rays),
        // forgotten once gone from the replica; when it looks again.
        std::vector<std::pair<ObjectId, DVector>> seen_mines;
        std::uint64_t next_mine_look = 0;
        std::uint64_t guard_since = 0;   // Steered away from a bomb since, from guard_from.
        std::uint64_t careful_until = 0; // Walking past a bomb (guard_bot_mines).
        DVector guard_from{};
        // Every bomb the bot knows of (own and seen), in this order.
        template <class F> void each_mine(F&& f) const
        {
            for (const auto& mine : mines)
                f(mine.first);
            for (const auto& mine : seen_mines)
                f(mine.second);
        }
    };

    // One in-process headless client. It owns only client-side state: CMoveMgr
    // prediction over the shared collision replica, the private loadout it was
    // sent and its input sequences. It never reads or writes server objects;
    // ServerSession exchanges the same values a NetworkClient exchanges with an
    // admitted peer, without encoding them.
    struct Bot
    {
        explicit Bot(const ClientCollisionWorld& collision) : movement(collision) {}
        Net::JoinProfile profile;
        Net::Joined joined;
        NetworkMovement movement;
        BotIntent intent;
        float yaw = 0, pitch = 0;
        // Server values already handed to the prediction.
        std::optional<Net::MovementSetup> setup;
        std::uint64_t setup_seen = 0, ack_seen = 0;
        std::uint64_t impulse_force = 0, impulse_cursor = 0;
        std::deque<Net::MovementImpulse> impulses;
        // Latest private loadout and the event sequence that issued it; weapon
        // frames name that sequence like NetworkWeapons::state_sequence.
        std::optional<Net::WeaponLoadout> loadout;
        std::uint64_t loadout_sequence = 0, weapon_frames = 0;
        std::uint64_t command_sequence = 0, command_acknowledged = 0;
        // The last item selection sent, so a refused one clears what the bot
        // believed it held.
        std::uint64_t item_command = 0;
        DBYTE item_type = 0;
        std::deque<Net::CommandAction> commands;
        bool changing_level = false;
        unsigned dead_ticks = 0;
        // Navigation (B2). Roaming is the idle behaviour until the brain (B3);
        // its draws use the bot's own generator, never a game or FX sequence.
        bool roam = true;
        std::minstd_rand random;
        std::vector<std::uint32_t> route; // Graph nodes; `next` is the one steered to.
        std::size_t next = 0;
        std::uint32_t goal = UINT32_MAX;
        unsigned replans = 0, progress_ticks = 0, idle_ticks = 0;
        // Leaving a graph island or an off-graph spot: the node walked to directly.
        std::uint32_t escape = UINT32_MAX;
        std::uint64_t escape_since = 0; // Last gain toward it; five seconds without one ends it.
        float escape_progress = 0;
        float progress = 0; // Best horizontal distance to the steered node.
        std::uint64_t lift_since = 0; // Tick the current lift edge started (0: none).
        bool lift_rode = false;       // That ride reached the top.
        std::uint64_t ladder_since = 0; // Tick the current ladder edge started (0: none).
        std::uint64_t door_next = 0;  // Earliest tick for the next use at a blocking door.
        unsigned door_uses = 0;       // Uses sent along the current route.
        BotMind mind;
        void clear_route()
        {
            route.clear();
            next = 0;
            goal = UINT32_MAX;
            replans = progress_ticks = 0;
            progress = 0;
            lift_since = 0;
            lift_rode = false;
            ladder_since = 0;
            door_next = 0;
            door_uses = 0;
        }
        // Clears every per-world value; the profile and intent survive rotation.
        void reset()
        {
            joined = {};
            yaw = pitch = 0;
            setup.reset();
            setup_seen = ack_seen = impulse_force = impulse_cursor = 0;
            impulses.clear();
            loadout.reset();
            loadout_sequence = weapon_frames = command_sequence = command_acknowledged = item_command = 0;
            commands.clear();
            changing_level = false;
            dead_ticks = 0;
            clear_route();
            idle_ticks = 0;
            escape = UINT32_MAX;
            escape_since = 0;
            mind = {};
        }
    };

    // One navigation generation, owned by its worker thread until collected: a
    // copy of the primary geometry, the static obstacle scene and the result.
    struct BotNavigationJob
    {
        std::shared_ptr<const CollisionWorld> primary;
        NavigationAgent agent;
        ClientCollisionWorld scene;
        NavigationGraph graph;
        std::string error;
        bool built = false;
        // Cache directory (empty: no cache) and what the worker did with it.
        std::filesystem::path cache;
        bool cache_loaded = false, cache_written = false;
        std::string cache_error; // A refused or unwritable cache file; the graph is still built.
        // Fixed world-model floors in world space (generator 2): solid, not dynamic,
        // attached, a container, a sky object or a moving Door.
        std::vector<std::array<DVector, 3>> floors;
    };

    // Original Chosen names in character order; the bot suffix keeps roster
    // entries distinguishable without a protocol change.
    // Bot `index` plays characters[index mod size] (the four Chosen when empty) and is
    // named after it, numbered among earlier bots of the same character.
    Net::JoinProfile bot_profile(std::uint64_t index, std::span<const std::uint8_t> characters = {});
} // namespace OpenBlood2
