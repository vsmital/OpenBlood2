#pragma once
#include "engine/camera_types.h"
#include "game/player_messages.h"
#include "net/admission.h"

namespace OpenBlood2::Net
{
    // Pointer-bearing legacy messages are translated while their checked server
    // handles still exist. Receivers use identities only, never legacy objects.
    struct EyeEvent
    {
        ObjectId eye;
        bool active = false;
        float blind_seconds = 0;
    };
    struct OrbEvent
    {
        ObjectId orb;
        bool active = false;
    };
    struct AttachEvent
    {
        ObjectId creature, enemy;
        bool active = true;
    };
    struct FlagEvent
    {
        CTFEventKind kind = CTFEventKind::Team;
        DBYTE team = 0;
        int points = 0;
        ObjectId capturer;
        int capturer_frags = 0;
        std::array<int, 2> team_frags{}; // Capture publications carry absolute combined match scores.
    };
    // SMSG_SOCCERGOAL with the absolute scores the scoreboard needs.
    struct GoalEvent
    {
        ObjectId scorer;
        int frags = 0; // The goal's frag change: negative for an own goal with NegTeamFrags.
        DBYTE team = 0; // The goal's team (TEAM_1/TEAM_2), not the scorer's.
        int scorer_frags = 0;
        std::array<int, 2> team_frags{};
    };
    // Original SMSG_PINGTIMES: every client's ping in milliseconds, every 7.5 s
    // (CLIENT_PING_UPDATE_RATE). In-process clients (bots) are listed with 0.
    struct PlayerPing
    {
        std::uint64_t player = 0;
        std::uint16_t ms = 0;
        bool operator==(const PlayerPing&) const = default;
    };
    struct PingTimes
    {
        std::vector<PlayerPing> pings;
    };
    struct FragEvent
    {
        ObjectId victim, killer;
        int killer_frags = 0;
        std::uint16_t index = 0;
        std::array<int, 2> team_frags{}; // Absolute authoritative totals, including departed members.
    };
    struct RosterPlayer
    {
        std::uint64_t player = 0;
        ObjectId object;
        std::string name;
        DBYTE character = 0;
        int frags = 0;
        DBYTE team = 0;
        // Client-side only (not in the roster message): the last PingTimes value,
        // 0 while unknown, 1 for a reported 0 (CFragInfo::UpdatePlayerPing).
        int ping = 0;
        bool operator==(const RosterPlayer&) const = default;
    };
    struct PlayerRoster
    {
        // Admission order; a complete bounded replacement, independent of rendered ranking.
        std::vector<RosterPlayer> players;
        DBYTE mode = 1;
        std::array<int, 2> team_frags{};
        bool operator==(const PlayerRoster&) const = default;
    };
    struct CameraState
    {
        std::uint64_t force_revision = 0;
        ObjectId scripted, eye, orb;
        CameraSettings settings;
        float eye_level = 0;
        bool alive = false;
        bool operator==(const CameraState&) const = default;
    };
    struct WeaponLoadout
    {
        std::uint64_t force_revision = 0;
        DBYTE character = 0, slot = 0;
        std::array<DBYTE, 2> weapons{}; // Right, left; zero means absent.
        std::array<float, 2> ammunition{}, alternate_ammunition{};
        bool alive = false, input_enabled = false, fire_allowed = false, binoculars = false;
        std::array<std::uint64_t, 2> view_revision{}; // Changes only with that hand's type/character.
        bool operator==(const WeaponLoadout&) const = default;
    };
    // Stable tags are these alternatives plus one. Append only with a protocol
    // revision. Init/physics/force messages are handled by admission/movement.
    struct LevelChanging
    {
    }; // Original SMSG_MP_CHANGING_LEVELS; one reliable event per map.
    using PrivateValue =
        std::variant<BloodbathStart, PlayerRotation, PlayerStats, MissionObjectives, WorldExit, BossHealth,
                     Conversation, InventoryAction, ScreenFade, VoiceEvent, VoiceStop, PlayerDead, MusicCommand,
                     ZoomView, EyeEvent, AttachEvent, OrbEvent, FlagEvent, InventoryItems, PlayerText, CameraState,
                     WeaponLoadout, WonkyVision, FinishHimVoice, FragEvent, PlayerRoster, LevelChanging,
                     GoalEvent, PingTimes>;
    struct PrivateEvent
    {
        Joined owner;
        std::uint64_t sequence = 0, tick = 0;
        PrivateValue value;
    };
    inline constexpr std::size_t private_packet_limit = 2048, private_queue_limit = 256;
    bool valid_private(const PrivateEvent&);
    bool is_private_packet(std::span<const std::uint8_t>);
    bool encode_private(const PrivateEvent&, std::vector<std::uint8_t>&);
    enum class DecodePrivate
    {
        Ok,
        Malformed,
        Protocol
    };
    DecodePrivate decode_private(std::span<const std::uint8_t>, PrivateEvent&);
} // namespace OpenBlood2::Net
