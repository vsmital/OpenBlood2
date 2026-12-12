#pragma once
#include "client/network_collision.h"
#include "client/world.h"
#include "engine/multiplayer_rules.h"
#include "engine/navigation.h"
#include "game/server_adapter.h"
#include "net/admission.h"
#include "net/audio_events.h"
#include "net/character_files.h"
#include "net/content.h"
#include "net/effect_events.h"
#include "net/movement.h"
#include "net/player_commands.h"
#include "net/player_events.h"
#include "net/weapon_frames.h"
#include "net/world_snapshot.h"
#include "server/bot_brain.h"
#include "server/clock.h"
#include <array>
#include <deque>
#include <future>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace OpenBlood2
{
    struct Bot;
    struct BotIntent;
    struct BotNavigationJob;
    // A lift a bot can ride from its bottom to its top: a self-triggered vertical
    // Door whose trigger stays at the bottom (map knowledge, like item spots: a
    // player learns where lifts go). `top_offset` lifts a door position to its
    // walkable top; the footprint is the posed shell's horizontal extent.
    struct BotLift
    {
        ObjectId door;
        DVector low{}, high{}; // Door positions at the bottom and top stops.
        DVector min{}, max{};  // Footprint (x/z) in world space.
        float top_offset = 0;
        float call_seconds = 0, ride_seconds = 0, wait_seconds = 0;
        std::uint32_t from = 0, to = 0; // Graph nodes beside the bottom and the top.
        bool rests_low = false;         // Waits at the bottom stop (else it is called down).
    };
    // A ladder volume (CC_LADDER, as the bot replica sees it) joining the node by its
    // foot to the node by its top. No gravity inside: jump climbs, crouch descends.
    struct BotLadder
    {
        DVector min{}, max{};              // World-space volume bounds.
        std::uint32_t bottom = 0, top = 0; // Graph nodes by the foot and by the top.
        // Where a body standing at the top level drops into the volume: the middle
        // of the open floor over it (a shaft can be barely wider than the body).
        DVector entry{};
        bool open = false; // False when no open floor was found: walk to the middle.
    };
    // A CTF flag stand as the bot replica shows it (lot B6): static map knowledge.
    struct BotFlagBase
    {
        ObjectId stand;
        DVector at{};                     // Stand position.
        std::uint32_t node = UINT32_MAX;  // Graph node nearest the stand.
        std::vector<std::uint32_t> guard; // Nodes around it in its region, walked while guarding.
        ObjectId flag;                    // The team's flag (scenery can reuse the flag models: ctf_jam).
    };
    struct BotMind;
    enum class BotObjective : std::uint8_t;
    // Dedicated simulation owner. The current shared GameSession storage is
    // transitional until the client replica owns all presentation state.
    class ServerSession
    {
      public:
        ServerSession(); // Out of line: bots_ holds an incomplete type here.
        ~ServerSession();
        ServerSession(const ServerSession&) = delete;
        ServerSession& operator=(const ServerSession&) = delete;
        bool start(const Config&, std::string_view world, unsigned mode, std::string& error,
                   const MultiplayerRules& rules = {});
        bool tick(std::string& error);
        bool changing_level() const
        {
            return ending_tick_.has_value();
        }
        bool rotation_due() const
        {
            return ending_tick_ && ticks_ > *ending_tick_ && ticks_ - *ending_tick_ > 450;
        }
        // Called only by the network owner between ticks, before offering the new epoch.
        bool rotate(std::string& error);
        std::uint64_t rotations = 0;
        std::uint64_t ticks() const
        {
            return ticks_;
        }
        std::uint64_t total_ticks() const
        {
            return total_ticks_;
        }
        // Trusted local call after the endpoint's protocol/content/loading gates.
        bool join(const Net::JoinProfile&, Net::Joined&, std::string& error);
        DBYTE player_team(std::uint64_t player);
        bool snapshot(std::uint64_t player, Net::WorldSnapshot&, std::string& error);
        enum class MoveResult
        {
            Queued,
            Ignored,
            Invalid
        };
        MoveResult queue_movement(std::uint64_t player, const Net::MovementReport&);
        bool movement_setup(std::uint64_t player, Net::MovementSetup&, std::string& error);
        // True until the original first update (InitializeClientState) has
        // teleported the client: a setup published before it is superseded at once.
        bool awaiting_first_update(std::uint64_t player);
        bool movement_ack(std::uint64_t player, std::optional<Net::MovementAck>&) const;
        // Reliable PSTATE_ADDVELOCITY deltas after `after`, for the current force.
        bool movement_impulses(std::uint64_t player, std::uint64_t after, std::vector<Net::MovementImpulse>&,
                               std::string& error);
        // Reports are replayed in order, one resolved CMoveMgr substep at a time.
        // dropped: overflow of the bounded queue; catchups: one sweep to a
        // report's origin after a lost report; leashed: steps or catch-ups
        // refused by the speed limit or movement-time budget; failures: players
        // removed after a movement error (the match keeps running).
        std::uint64_t movement_reports = 0, movement_ignored = 0, movement_dropped = 0;
        std::uint64_t movement_steps = 0, movement_holds = 0, movement_catchups = 0, movement_leashed = 0;
        std::uint64_t movement_failures = 0;
        static constexpr std::size_t movement_queue_limit = 8;
        // Real time a player may still move: refilled 5 % faster than the
        // server clock (client/server clock drift), capped at half a second.
        static constexpr double movement_budget_rate = 1.05, movement_budget_limit = .5;
        bool weapon_loadout(std::uint64_t player, Net::WeaponLoadout&, std::string& error);
        enum class CommandResult
        {
            Queued,
            Ignored,
            Invalid
        };
        CommandResult queue_command(std::uint64_t player, const Net::PlayerCommand&);
        // Original CMSG_PLAYERMESSAGE: broadcast "<name>:<text>" to every player.
        // Lines beyond a burst of four, then four a second, are dropped and counted.
        CommandResult chat(std::uint64_t player, const Net::ChatMessage&);
        // Chat lines for the server console (SendBlood2ServConsoleMessage).
        std::vector<std::string> take_chat()
        {
            return std::exchange(game_.server_shell.chat_lines, {});
        }
        std::uint64_t chat_messages = 0, chat_drops = 0, chat_failures = 0;
        CommandResult queue_weapon_frame(std::uint64_t player, const Net::WeaponFrame&);
        bool weapon_frame_ack(std::uint64_t player, std::optional<Net::WeaponFrameAck>&) const;
        bool take_command_acks(std::uint64_t player, std::vector<Net::CommandAck>&);
        std::uint64_t commands_applied = 0, commands_blocked = 0, commands_ignored = 0;
        // Players removed after a command or weapon-frame error.
        std::uint64_t control_failures = 0;
        // Weapon frames: banked credit (half a second) and catch-up rate per tick.
        static constexpr unsigned weapon_credit_limit = 30, weapon_frames_per_tick = 2;
        std::uint64_t weapon_sounds_blocked = 0;
        bool begin_audio(std::uint64_t player, std::string& error);
        bool begin_effects(std::uint64_t player);
        bool take_effect_events(std::uint64_t player, std::vector<Net::EffectEvent>&, std::string& error);
        std::uint64_t effect_events = 0, effect_drops = 0; // Drops: full recipient queues.
        bool take_audio_events(std::uint64_t player, std::vector<Net::AudioEvent>&, std::string& error);
        bool take_private_events(std::uint64_t player, std::vector<Net::PrivateEvent>&, std::string& error);
        std::uint64_t private_events = 0, subsumed_events = 0;
        bool leave(std::uint64_t player);
        bool clear_players();
        // Bots: in-process headless clients admitted through join() and driven
        // through the same queues as peers, once per tick before the simulation.
        // They follow every player rule, survive rotation (rejoining the new
        // world) and are isolated like a failing player. Only network games.
        bool add_bot(std::string& error, std::uint64_t* player = nullptr);
        // Removes the newest bot, e.g. to make room for an admitted human.
        // An explicit removal (host menu) also lowers the kept bot count.
        bool remove_bot(std::string& error);
        // Network admission: frees a slot for a human but keeps the bot count, so the
        // bot returns when a slot is free again.
        bool evict_bot(std::string& error);
        // Bots never fill beyond the listener's player capacity (16 until set).
        void set_bot_capacity(unsigned capacity)
        {
            bot_capacity_ = capacity;
        }
        std::size_t bot_target() const
        {
            return bot_target_;
        }
        std::uint64_t bot_refills = 0;
        std::size_t bot_count() const
        {
            return bots_.size();
        }
        bool is_bot(std::uint64_t player) const;
        std::vector<std::uint64_t> bot_players() const;
        std::vector<std::string> bot_names() const; // Profile names, admission order.
        bool set_bot_intent(std::uint64_t player, const BotIntent&);
        // Ordered like a client command; sent once the bot's movement is ready.
        bool queue_bot_command(std::uint64_t player, const Net::CommandAction&);
        std::uint64_t bot_reports = 0, bot_weapon_frames = 0, bot_commands = 0, bot_respawn_requests = 0;
        std::uint64_t bot_respawns = 0, bot_failures = 0, bot_collision_frames = 0, bot_prediction_holds = 0;
        // Navigation (lot B2): one graph per world and agent, generated from the
        // bot collision replica's primary world once a bot's movement is ready.
        const NavigationGraph& bot_navigation() const
        {
            return bot_navigation_;
        }
        // The graph's obstacle scene: primary world plus the static world models (diagnostics).
        const ClientCollisionWorld& bot_static_scene() const
        {
            return bot_static_scene_;
        }
        // Rideable lifts of the current graph (diagnostics).
        const std::vector<BotLift>& bot_lifts() const
        {
            return bot_lifts_;
        }
        const std::vector<BotLadder>& bot_ladders() const
        {
            return bot_ladders_;
        }
        // Strongly connected regions of the graph (node lists; diagnostics).
        const std::vector<std::vector<std::uint32_t>>& bot_regions() const
        {
            return bot_components_;
        }
        // Route a bot to the node nearest `goal`; false when it is unreachable or
        // the graph is not ready. Roaming bots pick their own reachable goals.
        bool set_bot_destination(std::uint64_t player, DVector goal);
        bool set_bot_roaming(std::uint64_t player, bool roam);
        // The bot's predicted body center, if its movement is ready.
        std::optional<DVector> bot_position(std::uint64_t player) const;
        std::optional<ClientMotionState> bot_body(std::uint64_t player) const;
        bool bot_routing(std::uint64_t player) const;
        // The brain's memory (B3), for diagnostics and tests.
        const BotMind* bot_mind(std::uint64_t player) const;
        const std::array<BotFlagBase, 2>& bot_bases() const
        {
            return bot_bases_;
        }
        bool bot_bases_ready() const
        {
            return bot_bases_ready_;
        }
        // The bot's current route (graph nodes) and the index it steers to.
        bool bot_route(std::uint64_t player, std::vector<std::uint32_t>& nodes, std::size_t& next) const;
        std::uint64_t bot_navigation_builds = 0, bot_navigation_failures = 0, bot_routes = 0, bot_arrivals = 0;
        std::uint64_t bot_replans = 0, bot_route_failures = 0, bot_jumps = 0, bot_blocked_edges = 0;
        std::uint64_t bot_edge_probes = 0, bot_edge_rejections = 0, bot_navigation_obstacles = 0;
        // Navigation cache (user directory cache/navigation): graphs loaded, written,
        // and cache files refused or not written (the graph is then generated).
        std::uint64_t bot_navigation_cache_loads = 0, bot_navigation_cache_writes = 0;
        std::uint64_t bot_navigation_cache_failures = 0;
        // On by default; off generates every graph and leaves the directory untouched.
        void set_bot_navigation_cache(bool enabled)
        {
            bot_navigation_cache_ = enabled;
        }
        // Brain (lot B3).
        std::uint64_t bot_sightings = 0, bot_shots = 0, bot_weapon_switches = 0, bot_item_goals = 0, bot_chases = 0;
        std::uint64_t bot_alternate_shots = 0;    // Ticks firing the alternate (part of bot_shots).
        std::uint64_t weapon_alternate_fires = 0; // Authoritative alternate fires, every player.
        std::uint64_t weapon_fires = 0;           // Authoritative fires (both modes), every player.
        std::uint64_t bot_escapes = 0, bot_item_approaches = 0, bot_items_abandoned = 0;
        // Hearing (B5): enemy sounds a bot perceived, and goals it took from them.
        std::uint64_t bot_sounds_heard = 0, bot_hearings = 0;
        std::uint64_t bot_chases_dropped = 0; // Chases whose goal no route reached.
        std::uint64_t bot_friendly_holds = 0; // Ticks a ready shot waited for a teammate in the way.
        // Lifts: links added to the graph, rides that reached the top, rides given up.
        std::uint64_t bot_lift_links = 0, bot_lift_rides = 0, bot_lift_failures = 0;
        // Ladders: links added (one per direction), climbs and descents completed, given up.
        std::uint64_t bot_ladder_links = 0, bot_ladder_climbs = 0, bot_ladder_failures = 0;
        // CTF (B6): flag goals taken (grab, capture, return) and guard walks planned.
        std::uint64_t bot_flag_goals = 0, bot_guard_walks = 0;
        std::uint64_t bot_ball_goals = 0; // Soccer: ball objectives started.
        // Team regrouping: routes planned to the team leader, and walks around it.
        std::uint64_t bot_regroups = 0, bot_escort_walks = 0;
        // Item use: medkit activations, thrown remote charges, laid proximity
        // bombs, detonations, and item selections the server refused.
        // Fight movement (agility): ticks in a fight, moving, strafing, running.
        std::uint64_t bot_fight_ticks = 0, bot_fight_moves = 0, bot_fight_strafes = 0, bot_fight_runs = 0;
        // Mine avoidance: bombs first seen by a bot, ticks steered away from one.
        // Passes: the guard held a bot in place, so it walked past carefully.
        std::uint64_t bot_mines_seen = 0, bot_mine_dodges = 0, bot_mine_passes = 0;
        std::uint64_t bot_medkit_uses = 0, bot_bomb_throws = 0, bot_mines_laid = 0, bot_detonations = 0,
                      bot_item_refusals = 0;
        // Doors: usable doors on this graph and uses a bot sent at one blocking its route.
        std::uint64_t bot_doors = 0, bot_door_uses = 0;
        bool bot_skills_file = false; // A user bots_customization.cfg was found and applied.
        const std::vector<std::uint8_t>& bot_characters() const
        {
            return bot_characters_;
        }
        const std::array<std::optional<Net::CharacterLoadout>, 8>& bot_loadouts() const
        {
            return bot_loadouts_;
        }
        const BotSkillTable& bot_skills() const
        {
            return bot_skills_;
        }
        // Diagnostic wall time: the bot pump and the simulation step of every tick.
        double bot_seconds = 0, step_seconds = 0, bot_think_seconds = 0, player_seconds = 0;
        // Dead bots request USE after this many ticks, then once per second.
        static constexpr unsigned bot_respawn_ticks = 60;
        std::size_t player_count() const
        {
            return players_.size();
        }
        std::uint64_t world_id() const
        {
            return world_id_;
        }
        unsigned mode() const
        {
            return mode_;
        }
        const GameSession& game() const
        {
            return game_;
        }
        // NPC runtime failures suspend that actor, as in solo; they are reported
        // once per object and never stop the match for every player.
        std::vector<std::string> take_warnings()
        {
            return std::exchange(warnings_, {});
        }
        const Sha256Digest& fingerprint() const
        {
            return fingerprint_;
        }
        // The edition a joining client must report: that of the mounted data.
        Net::Edition edition() const
        {
            return game_.resources.nightmares() ? Net::Edition::Nightmares : Net::Edition::Retail;
        }

      private:
        GameSession game_;
        Sha256Digest fingerprint_{};
        bool started_ = false;
        std::vector<std::string> warnings_;
        std::vector<ObjectId> reported_npcs_;
        struct Player
        {
            std::uint64_t id;
            HCLIENT client;
            ObjectId object;
            std::uint64_t chat_at = 0; // Flood bound: when the line allowance is whole again.
            Net::MovementSetup setup;
            std::vector<Net::PrivateEvent> events;
            std::uint64_t next_event = 1;
            bool roster_failed = false;
            bool audio_started = false, audio_failed = false;
            bool effects_started = false;
            std::uint64_t next_effect = 1, effects_dropped = 0;
            std::vector<Net::EffectEvent> effects;
            std::size_t effect_bytes = 0;
            std::uint64_t next_audio = 1;
            std::vector<Net::AudioEvent> audio_events;
            std::set<SoundId> audio_voices;
            ObjectId camera_eye, camera_orb;
            std::optional<Net::CameraState> camera;
            std::optional<Net::WeaponLoadout> weapons;
            std::deque<std::variant<Net::PlayerCommand, Net::WeaponFrame>> pending_controls;
            std::size_t queued_commands = 0, queued_weapon_frames = 0;
            std::vector<Net::CommandAck> command_acks;
            std::uint64_t command_sequence = 0;
            struct WeaponState
            {
                std::uint64_t sequence = 0;
                Net::WeaponLoadout value;
            };
            std::deque<WeaponState> weapon_states;
            std::array<CViewWeapon, 2> weapon_timeline;
            std::array<std::uint64_t, 2> weapon_view_revision{}, fired{};
            std::uint64_t weapon_received = 0, weapon_received_state = 0, weapon_processed = 0, weapon_blocked = 0;
            std::uint64_t weapon_applied_state = 0;
            std::uint64_t weapon_sound_life_sequence = 0; // Last issued dead loadout; positional forces are separate.
            double weapon_time = 0;
            unsigned weapon_credit = 0;
            bool weapon_clock_started = false;
            std::deque<Net::MovementReport> pending;
            std::optional<Net::MovementAck> ack;
            // Sent but not yet acknowledged by a report: replayed steps of older
            // reports add these deltas (the client integrated them without).
            std::deque<Net::MovementImpulse> impulses;
            std::uint64_t impulse_sequence = 0, impulse_received = 0;
            PlayerControls controls;
            PlayerRotation aim;
            std::uint64_t source_revision = 0, pose_revision = 0;
            std::uint64_t received_sequence = 0, received_tick = 0, applied_sequence = 0;
            // Starts full: network jitter and the first reports may arrive in a burst.
            double movement_budget = movement_budget_limit;
            // Set once a movement error isolates this player; the endpoint then
            // removes the peer instead of stopping the server.
            std::string failure;
        };
        std::vector<Player> players_;
        struct StreamEmitter
        {
            ObjectId owner;
            ParticleStreamSettings settings;
        };
        struct ParticleEmitter
        {
            ObjectId owner;
            ObjectParticleRecipe recipe;
        };
        std::vector<ParticleEmitter> particle_emitters_;
        std::uint64_t next_particle_ = 1;
        void prune_particles();
        std::uint64_t capture_particle(ObjectId, std::string_view, unsigned, float, DVector, std::string&);
        std::vector<StreamEmitter> stream_emitters_;
        std::uint64_t next_stream_ = 1;
        void prune_streams();
        std::uint64_t capture_stream(ObjectId, const ParticleStreamSettings&, std::string&);
        struct PolyGridEmitter
        {
            ObjectId owner;
            PolyGridSettings settings;
        };
        std::vector<PolyGridEmitter> polygrid_emitters_;
        std::uint64_t next_polygrid_ = 1;
        void prune_polygrids();
        std::uint64_t capture_polygrid(ObjectId, const PolyGridSettings&, std::string&);
        struct AudioSource
        {
            ObjectId owner, speaker;
            bool private_player = false;
        };
        std::map<SoundId, AudioSource> audio_sources_;
        std::uint64_t world_id_ = 0, next_player_ = 1, next_snapshot_ = 1;
        std::uint64_t ticks_ = 0, total_ticks_ = 0;
        unsigned mode_ = 0;
        MultiplayerRules rules_;
        BotSkillTable bot_skills_ = default_bot_skills(); // Defaults or bots_customization.cfg.
        // Each character's retail Players file, read at start; absent: the original fallback.
        std::array<std::optional<Net::CharacterLoadout>, 8> bot_loadouts_{};
        // bots_customization.cfg `characters=` (only those this edition can play); empty: the four Chosen.
        std::vector<std::uint8_t> bot_characters_;
        std::vector<std::string> rotation_;
        std::size_t map_index_ = 0;
        std::optional<std::uint64_t> ending_tick_;
        bool load_map(std::size_t index, std::string& error);
        void update_match();
        void capture_audio(const AudioVoice&, bool started);
        std::uint64_t capture_effect(ObjectId, std::string_view, const InstantEffectRecipe&, std::string&);
        bool queue_audio(Player&, const AudioVoice&, bool started);
        DRESULT capture_event(HCLIENT, const PlayerEvent&);
        DRESULT queue_private(Player&, ObjectId, const Net::PrivateValue&);
        void publish_roster(std::uint64_t excluded = 0);

      public:
        // Original UpdateClientPingTimes: every player's ping to every player.
        // `measured` holds the endpoint's round trips; other players (bots) get 0.
        void publish_pings(const std::vector<Net::PlayerPing>& measured);

      private:
        bool refresh_camera(Player&, Net::CameraState&, std::string& error);
        bool refresh_movement(Player&, std::string& error);
        bool collect_impulses(Player&, std::string& error);
        bool advance_players(double seconds, std::string& error);
        bool apply_controls(std::string& error);
        bool apply_command(Player&, const Net::PlayerCommand&, std::string& error);
        bool apply_weapon_frame(Player&, const Net::WeaponFrame&, std::string& error);
        bool advance_player(Player&, double seconds, std::string& error);
        bool replay_movement(Player&, const Net::MovementReport&, std::string& error);
        // Shared bot collision replica, refreshed at the 20 Hz snapshot rate
        // from the same capture remote clients receive. Declared before bots_:
        // each bot's prediction refers to it.
        ClientWorld bot_world_;
        NetworkCollisionReceiver bot_collision_;
        std::uint64_t bot_collision_world_ = 0, bot_collision_sequence_ = 0, bot_collision_tick_ = 0;
        NavigationGraph bot_navigation_;
        // Primary world plus the static solid world models the graph was built against.
        ClientCollisionWorld bot_static_scene_;
        std::future<std::shared_ptr<BotNavigationJob>> bot_navigation_job_; // Generation in flight.
        std::uint64_t bot_navigation_revision_ = 0;                         // Primary revision last attempted.
        bool bot_navigation_cache_ = true;
        std::unordered_set<std::uint32_t> bot_blocked_edges_;    // Edges a bot failed, per graph.
        std::vector<std::vector<std::uint32_t>> bot_components_; // Node lists per strongly connected region.
        std::vector<std::uint32_t> bot_region_;                  // Each node's region.
        std::size_t bot_large_component_ = 0; // Components at least this big are roamed, not escaped.
        std::unordered_map<std::uint32_t, bool> bot_edge_checks_;         // Real-movement probe results.
        std::vector<BotLift> bot_lifts_;                                  // Rideable lifts of this graph.
        std::unordered_map<std::uint32_t, std::size_t> bot_lift_edges_;   // Lift edge index to bot_lifts_.
        std::vector<BotLadder> bot_ladders_;                              // Climbable ladders of this graph.
        std::unordered_map<std::uint32_t, std::size_t> bot_ladder_edges_; // Ladder edge index to bot_ladders_.
        std::vector<ObjectId> bot_doors_;      // Doors a body opens by use or touch (not lifts), left out of the graph.
        std::array<BotFlagBase, 2> bot_bases_; // CTF stands per team (index team - 1) of this graph.
        bool bot_bases_ready_ = false;
        std::uint64_t bot_bases_retry_ = 0; // Earliest tick of the next stand search.
        // Soccer: each team's goal center (index TeamID - 1), static map knowledge read at map load.
        std::array<std::optional<DVector>, 2> soccer_goals_;
        BotObjective choose_bot_ball(Bot&, DVector& at);
        std::vector<std::unique_ptr<Bot>> bots_;
        std::size_t bot_target_ = 0;
        unsigned bot_capacity_ = 16;
        std::uint64_t bot_refill_tick_ = 0;
        bool spawn_bot(std::string& error, std::uint64_t* player = nullptr);
        void refill_bots();
        bool refresh_bot_navigation();
        void add_bot_lifts();                           // Lift links for a newly arrived graph (before its regions).
        std::vector<ObjectId> bot_usable_doors() const; // Doors a body opens where it stands.
        bool plan_bot_route(Bot&, std::uint32_t goal);
        std::uint32_t bot_start_node(const Bot&) const; // Nearest node a body sweep reaches.
        bool probe_bot_edge(const Bot&, std::uint32_t from, const NavigationEdge&);
        void steer_bot(Bot&, MovementInput&);
        void steer_bot_lift(Bot&, std::uint32_t edge, MovementInput&);
        void steer_bot_ladder(Bot&, std::uint32_t edge, MovementInput&);
        void add_bot_ladders(std::vector<NavigationLinkSpec>&, std::vector<BotLadder>&) const;
        void think_bot(Bot&, MovementInput&, bool& primary, bool& alternate);
        void sense_bot(Bot&);
        void hear_bot(Bot&, const std::vector<Net::AudioEvent>&);
        void choose_bot_weapon(Bot&, float distance);
        void prepare_bot_bases();
        BotObjective choose_bot_objective(Bot&, DVector& at, DBYTE& base);
        ObjectId bot_flag_carrier(DBYTE team) const;
        ObjectId bot_team_leader(const Bot&, DVector& at) const;
        void use_bot_items(Bot&, MovementInput&, bool& primary, bool& alternate);
        void guard_bot_mines(Bot&, MovementInput&);
        bool bot_sees(const Bot&, ObjectId target, DVector& point) const;
        bool bot_teammate_in_fire(const Bot&, DVector eye, DVector point, const BotWeapon*) const;
        void drive_bot(Bot&, DVector direction, MovementInput&);
        bool join_bot(Bot&, std::string& error);
        bool rejoin_bots();
        bool refresh_bot_collision(std::string& error);
        bool run_bots(std::string& error);
        bool run_bot(Bot&, std::string& error);
    };
} // namespace OpenBlood2
