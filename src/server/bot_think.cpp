#include "game/game_settings.h"
#include "server/bot_brain.h"
#include "server/bots.h"
#include "server/session.h"
#include <algorithm>
#include <cctype>
#include <cmath>
#include <limits>
#include <string_view>

// Lot B3: the Bloodbath brain. It reads only client-visible values (roster,
// private stats and loadout, the bot replica of the 20 Hz snapshot) and its own
// line-of-sight rays, and writes only the inputs a client sends.
namespace OpenBlood2
{
    namespace
    {
        constexpr float tick_seconds = 1.f / 60;
        float flat(DVector a, DVector b)
        {
            return std::hypot(b.x - a.x, b.z - a.z);
        }
        DVector unit_flat(DVector from, DVector to)
        {
            const float d = flat(from, to);
            return d > .001f ? DVector{(to.x - from.x) / d, 0, (to.z - from.z) / d} : DVector{};
        }
        // Uniform in [-1, 1] from the bot's own generator.
        float signed_draw(std::minstd_rand& random)
        {
            return float(random() % 20001) / 10000.f - 1;
        }
        bool contains(std::string_view text, std::string_view part)
        {
            return std::search(text.begin(), text.end(), part.begin(), part.end(), [](char a, char b)
                               { return std::tolower((unsigned char)a) == std::tolower((unsigned char)b); }) !=
                   text.end();
        }
        // Original FlagObjects models: TeamID 1 is the blue flag, 2 the red one; both
        // stands share flagbase.abc and differ by skin.
        DBYTE flag_team(const ClientObject& object)
        {
            if (!(object.flags & FLAG_VISIBLE))
                return 0;
            return contains(object.filename, "flagblue") ? 1 : contains(object.filename, "flagred") ? 2 : 0;
        }
        DBYTE stand_team(const ClientObject& object)
        {
            if (!(object.flags & FLAG_VISIBLE) || !contains(object.filename, "flagbase"))
                return 0;
            return contains(object.skin, "flagbaseblue") ? 1 : contains(object.skin, "flagbasered") ? 2 : 0;
        }
    } // namespace

    void ServerSession::prepare_bot_bases()
    {
        // Stands are static: found once per graph in the replica (retried each
        // second until both appear), with the nodes of the stand's own region
        // around it that a guard walks between.
        if (bot_bases_ready_ || bot_navigation_.empty() || bot_region_.size() != bot_navigation_.nodes().size() ||
            ticks_ < bot_bases_retry_)
            return;
        bot_bases_retry_ = ticks_ + 60;
        const auto& graph = bot_navigation_;
        for (const auto& object : bot_world_.frame().objects)
        {
            const auto team = stand_team(object);
            if (!team || bot_bases_[team - 1].stand)
                continue;
            auto& base = bot_bases_[team - 1];
            auto lifted = object.pose.position;
            lifted.y += graph.agent().half.y;
            base.node = graph.nearest(lifted);
            if (base.node == UINT32_MAX)
                base.node = graph.nearest(object.pose.position);
            if (base.node == UINT32_MAX)
                continue;
            base.stand = object.id;
            base.at = object.pose.position;
            for (std::uint32_t i = 0; i < graph.nodes().size(); ++i)
            {
                const auto& p = graph.nodes()[i].position;
                if (bot_region_[i] == bot_region_[base.node] && flat(p, base.at) <= 450 &&
                    std::abs(p.y - lifted.y) <= 160)
                    base.guard.push_back(i);
            }
        }
        // Each team's flag, by identity: the stand spawns it beside itself and the
        // original never recreates it, but scenery can reuse the flag models
        // (ctf_jam). The one carried by somebody, else the nearest within 128 units.
        for (int i = 0; i < 2; ++i)
        {
            auto& base = bot_bases_[i];
            if (!base.stand || base.flag)
                continue;
            float best = 128;
            for (const auto& object : bot_world_.frame().objects)
            {
                if (flag_team(object) != i + 1)
                    continue;
                if (object.attached)
                {
                    base.flag = object.id;
                    break;
                }
                const float d = std::hypot(flat(object.pose.position, base.at), object.pose.position.y - base.at.y);
                if (d < best)
                {
                    best = d;
                    base.flag = object.id;
                }
            }
        }
        bot_bases_ready_ = bot_bases_[0].flag && bot_bases_[1].flag;
    }

    ObjectId ServerSession::bot_flag_carrier(DBYTE team) const
    {
        const auto* flag = bot_bases_ready_ && (team == 1 || team == 2) ? bot_world_.get(bot_bases_[team - 1].flag)
                                                                         : nullptr;
        return flag && flag->attached ? flag->parent : ObjectId{};
    }

    BotObjective ServerSession::choose_bot_ball(Bot& bot, DVector& at)
    {
        // Soccer: the goals are static map structure; the ball is what the replica
        // and the bot's own sight show. Get behind the ball on the line from the
        // goal the team attacks (the other team's TeamID), then run through it: a
        // touching player's velocity carries the ball (SoccerBall::OnTouchNotify).
        auto& mind = bot.mind;
        if (!mind.stats || mind.stats->health < .35f * std::max(1.f, mind.stats->max_health))
            return BotObjective::None; // Health first (the item goals).
        const auto self = bot.movement.setup().owner.object;
        const auto& body = bot.movement.movement().body;
        DBYTE team = 0;
        for (const auto& player : mind.roster)
            if (player.object == self)
                team = player.team;
        if ((team != 1 && team != 2) || !soccer_goals_[2 - team])
            return BotObjective::None;
        const auto* ball = bot_world_.get(mind.ball);
        if (!ball || !(ball->flags & FLAG_VISIBLE))
        {
            mind.ball = {};
            for (const auto& object : bot_world_.frame().objects)
                if ((object.flags & FLAG_VISIBLE) && !object.attached &&
                    (contains(object.filename, "headball") || contains(object.filename, "soccerball")))
                    mind.ball = object.id;
        }
        DVector point;
        if (mind.ball && bot_sees(bot, mind.ball, point))
        {
            mind.ball_seen = point;
            mind.ball_seen_tick = ticks_;
        }
        if (!mind.ball_seen_tick || ticks_ > mind.ball_seen_tick + 600)
            return BotObjective::None; // Not seen for ten seconds: roam and fight.
        const auto goal = *soccer_goals_[2 - team];
        DVector away{mind.ball_seen.x - goal.x, 0, mind.ball_seen.z - goal.z};
        const float length = std::hypot(away.x, away.z);
        if (length < 1)
            return BotObjective::None;
        away = {away.x / length, 0, away.z / length};
        // Behind the ball when the bot is on its far side from the goal, within a
        // ball's width of the line: run through it toward the goal.
        const DVector offset{body.position.x - mind.ball_seen.x, 0, body.position.z - mind.ball_seen.z};
        const float along = offset.x * away.x + offset.z * away.z;
        const float across = std::abs(offset.x * away.z - offset.z * away.x);
        const float push = along > 8 && across < 32 ? -64.f : 56.f;
        at = {mind.ball_seen.x + away.x * push, mind.ball_seen.y, mind.ball_seen.z + away.z * push};
        return BotObjective::Grab;
    }

    BotObjective ServerSession::choose_bot_objective(Bot& bot, DVector& at, DBYTE& base)
    {
        if (mode_ == GAMETYPE_SOCCER)
            return choose_bot_ball(bot, at);
        // What a client knows: the stands (static), each flag's status (on its
        // stand, carried, dropped: object membership and attachment, which every
        // client's replica holds) and where a flag away from its stand is only
        // once the bot has seen it (or its carrier) itself.
        if (mode_ != GAMETYPE_CTF)
            return BotObjective::None;
        prepare_bot_bases();
        auto& mind = bot.mind;
        if (!bot_bases_ready_ || ticks_ < mind.objective_hold || !mind.stats)
            return BotObjective::None;
        const auto self = bot.movement.setup().owner.object;
        const auto& body = bot.movement.movement().body;
        DBYTE team = 0;
        unsigned rank = 0; // Admission order among the team.
        for (const auto& player : mind.roster)
            if (player.object == self)
                team = player.team;
        for (const auto& player : mind.roster)
        {
            if (player.object == self)
                break;
            rank += team && player.team == team;
        }
        if (team != 1 && team != 2)
            return BotObjective::None;
        const std::array<const ClientObject*, 2> flags{bot_world_.get(bot_bases_[0].flag),
                                                       bot_world_.get(bot_bases_[1].flag)};
        const auto home = [&](int i)
        {
            const auto* flag = flags[i];
            return flag && !flag->attached && flat(flag->pose.position, bot_bases_[i].at) <= 96 &&
                   std::abs(flag->pose.position.y - bot_bases_[i].at.y) <= 128;
        };
        for (int i = 0; i < 2; ++i)
        {
            const auto* flag = flags[i];
            if (!flag || home(i))
                continue;
            DVector point;
            if (flag->attached && flag->parent == self)
                point = body.position;
            else if (!(flag->attached ? bot_sees(bot, flag->parent, point) : bot_sees(bot, flag->id, point)))
                continue;
            mind.flag_seen[i] = point;
            mind.flag_seen_tick[i] = ticks_;
        }
        const auto known = [&](int i)
        { return mind.flag_seen_tick[i] && ticks_ <= mind.flag_seen_tick[i] + 900; };
        const int own = team - 1, enemy = 2 - team;
        const bool own_dropped = flags[own] && !flags[own]->attached && !home(own);
        const bool carrying = flags[enemy] && flags[enemy]->attached && flags[enemy]->parent == self;
        if (own_dropped && known(own) && (carrying || flat(body.position, mind.flag_seen[own]) < 3000))
        {
            at = mind.flag_seen[own];
            return BotObjective::Return; // Touching the own dropped flag sends it home.
        }
        if (carrying)
        {
            // A capture needs the own flag on its stand: wait around it otherwise.
            at = bot_bases_[own].at;
            base = DBYTE(team);
            return !flags[own] || home(own) ? BotObjective::Capture : BotObjective::Guard;
        }
        if (mind.stats->health < .35f * std::max(1.f, mind.stats->max_health))
            return BotObjective::None; // Health first (the item goals).
        const bool own_carried = flags[own] && flags[own]->attached;
        if (rank % 3 == 1)
        {
            // Defender: around the own stand, or around the enemy stand the
            // enemy carrying the own flag must reach.
            base = DBYTE(own_carried ? 3 - team : team);
            at = bot_bases_[base - 1].at;
            return BotObjective::Guard;
        }
        if (!flags[enemy])
            return BotObjective::None;
        if (home(enemy))
        {
            at = flags[enemy]->pose.position;
            return BotObjective::Grab;
        }
        if (!flags[enemy]->attached && known(enemy))
        {
            at = mind.flag_seen[enemy];
            return BotObjective::Grab;
        }
        // Dropped out of sight (it returns to its stand), or carried by a teammate
        // (who brings it to the own stand): wait there.
        base = DBYTE(flags[enemy]->attached ? team : 3 - team);
        at = bot_bases_[base - 1].at;
        return BotObjective::Guard;
    }

    bool ServerSession::bot_sees(const Bot& bot, ObjectId target, DVector& point) const
    {
        const auto* object = bot_world_.get(target);
        if (!object || !(object->flags & FLAG_VISIBLE) || object->attached)
            return false;
        const auto& body = bot.movement.movement().body;
        const auto& setup = bot.movement.setup();
        DVector eye = body.position;
        eye.y += setup.eye_level;
        const ClientObjectId self{setup.owner.world, setup.owner.object};
        const float height = object->collision.motion.dimensions.y;
        // The body center, then the head: a low wall may hide only the legs.
        for (const float lift : {0.f, height * .7f})
        {
            auto to = object->pose.position;
            to.y += lift;
            ClientSegmentHit hit;
            const auto result = bot_collision_.world().intersect(eye, to, self, hit);
            if (result == SegmentResult::Miss || (result == SegmentResult::Hit && hit.object == target))
            {
                point = object->pose.position;
                return true;
            }
        }
        return false;
    }

    ObjectId ServerSession::bot_team_leader(const Bot& bot, DVector& at) const
    {
        // Team games (not CTF, which has flag goals): the first living human
        // teammate in admission order leads, else the first living bot. Bots are
        // told apart by the " (bot" name suffix every roster shows; positions come
        // from the bot replica, like the teammate fire check.
        if (mode_ != GAMETYPE_TEAMPLAY)
            return {};
        const auto self = bot.movement.setup().owner.object;
        DBYTE team = 0;
        for (const auto& player : bot.mind.roster)
            if (player.object == self)
                team = player.team;
        if (!team)
            return {};
        for (const bool human : {true, false})
            for (const auto& player : bot.mind.roster)
            {
                const auto* object = player.object ? bot_world_.get(player.object) : nullptr;
                if (player.team != team || !object || !(object->flags & FLAG_VISIBLE) || object->attached ||
                    (player.name.find(" (bot") == std::string::npos) != human)
                    continue;
                at = object->pose.position;
                return player.object;
            }
        return {};
    }
    bool ServerSession::bot_teammate_in_fire(const Bot& bot, DVector eye, DVector point,
                                             const BotWeapon* weapon) const
    {
        // Team games only: a teammate's body between the eye and the aim point
        // (with room for spread) stops the shot, as does one inside a splash
        // weapon's original damage radius around the target when team damage is on.
        // Teammates come from the roster; their positions from the bot replica.
        if (!team_game_type(mode_))
            return false;
        const auto self = bot.movement.setup().owner.object;
        DBYTE team = 0;
        for (const auto& player : bot.mind.roster)
            if (player.object == self)
                team = player.team;
        if (!team)
            return false;
        const float splash = weapon && weapon->splash && rules_.friendly_fire ? weapon->radius : 0;
        for (const auto& player : bot.mind.roster)
        {
            if (!player.object || player.object == self || player.team != team)
                continue;
            const auto* object = bot_world_.get(player.object);
            if (object && (object->flags & FLAG_VISIBLE) && !object->attached &&
                bot_shot_blocked(eye, point, object->pose.position, object->collision.motion.dimensions, splash))
                return true;
        }
        return false;
    }

    void ServerSession::sense_bot(Bot& bot)
    {
        auto& mind = bot.mind;
        if (ticks_ < mind.next_sight)
            return;
        mind.next_sight = ticks_ + 6; // 10 Hz sight checks.
        const auto skill = bot_skill(rules_.bot_skill, bot_skills_);
        const auto& body = bot.movement.movement().body;
        const auto self = bot.movement.setup().owner.object;
        const bool teams = team_game_type(mode_);
        DBYTE team = 0;
        for (const auto& player : mind.roster)
            if (player.object == self)
                team = player.team;
        // CTF: the enemy carrying the own flag is the first target in view.
        const auto carrier = mode_ == GAMETYPE_CTF && team ? bot_flag_carrier(team) : ObjectId{};
        ObjectId best;
        DVector best_point{};
        float best_score = std::numeric_limits<float>::max();
        for (const auto& player : mind.roster)
        {
            if (!player.object || player.object == self || (teams && team && player.team == team))
                continue;
            DVector point;
            if (!bot_sees(bot, player.object, point))
                continue;
            const float distance = flat(body.position, point);
            if (distance > skill.vision)
                continue;
            // A 160-degree view; the enemy already fought stays tracked all round.
            const float bearing = std::atan2(point.x - body.position.x, point.z - body.position.z);
            if (player.object != mind.target && std::abs(bot_angle(bearing, bot.yaw)) > 1.4f)
                continue;
            const float score = distance * (player.object == mind.target ? .6f : 1.f) * (player.object == carrier ? .3f : 1.f);
            if (score < best_score)
            {
                best_score = score;
                best = player.object;
                best_point = point;
            }
        }
        if (!best)
        {
            mind.visible = false;
            return;
        }
        const bool same = best == mind.target && mind.visible;
        if (!same && (best != mind.target || ticks_ > mind.seen_tick + 60))
        {
            mind.acquired_tick = ticks_; // The reaction delay starts over.
            ++bot_sightings;
        }
        if (same && ticks_ > mind.seen_tick)
        {
            const float seconds = float(ticks_ - mind.seen_tick) * tick_seconds;
            mind.seen_velocity = vector_scale(vector_subtract(best_point, mind.seen), 1 / seconds);
        }
        else if (!same)
            mind.seen_velocity = {};
        mind.target = best;
        mind.seen = best_point;
        mind.seen_tick = ticks_;
        mind.visible = true;
        mind.chasing = false;
    }

    void ServerSession::hear_bot(Bot& bot, const std::vector<Net::AudioEvent>& audio)
    {
        // The sounds a network client plays, judged as its mixer would at the
        // bot's eye (AudioMixer: full inside the inner radius, silent past the
        // outer one, linear between, times the volume). Only noises an enemy
        // player emits count; who made them comes from the event's emitter, the
        // same identity the client receives. Walls do not muffle client audio
        // either, so a bot hears what a human in its place would hear.
        if (!bot.movement.ready())
            return;
        auto& mind = bot.mind;
        const auto skill = bot_skill(rules_.bot_skill, bot_skills_);
        const auto& setup = bot.movement.setup();
        auto ear = bot.movement.movement().body.position;
        ear.y += setup.eye_level;
        const auto self = setup.owner.object;
        const bool teams = team_game_type(mode_);
        DBYTE team = 0;
        for (const auto& player : mind.roster)
            if (player.object == self)
                team = player.team;
        float loudest = 0;
        for (const auto& event : audio)
        {
            const auto* sound = std::get_if<Net::SoundStart>(&event.value);
            if (!sound || sound->parameters.space == SoundSpace::Local || !sound->owner || sound->owner == self)
                continue;
            const auto enemy = std::find_if(mind.roster.begin(), mind.roster.end(), [&](const auto& player)
                                            { return player.object == sound->owner; });
            if (enemy == mind.roster.end() || (teams && team && enemy->team == team))
                continue;
            const auto& r = sound->parameters;
            const auto offset = vector_subtract(sound->position, ear);
            const float distance = std::sqrt(vector_dot(offset, offset));
            const float gain = distance <= r.inner_radius   ? 1.f
                               : distance >= r.outer_radius ? 0.f
                                                            : (r.outer_radius - distance) / (r.outer_radius - r.inner_radius);
            const float loudness = gain * r.volume;
            if (!std::isfinite(loudness) || loudness < skill.hearing || loudness <= loudest)
                continue;
            loudest = loudness;
            mind.heard = sound->owner;
            mind.heard_at = sound->position;
            mind.heard_tick = ticks_;
        }
        if (loudest > 0)
            ++bot_sounds_heard;
    }

    void ServerSession::choose_bot_weapon(Bot& bot, float distance)
    {
        auto& mind = bot.mind;
        if (!mind.stats || !bot.loadout || !bot.loadout->alive)
            return;
        const auto slot = bot.loadout->slot;
        const auto* current = bot_weapon(bot.loadout->weapons[0]);
        // A client sees only the ammunition of the hands it holds: an empty one is
        // remembered for a minute (or until an item is collected), then tried again.
        if (slot < mind.empty_until.size() && current && !current->melee && bot.loadout->ammunition[0] <= 0)
            mind.empty_until[slot] = ticks_ + 3600;
        float current_score = current && (slot >= mind.empty_until.size() || mind.empty_until[slot] <= ticks_)
                                  ? bot_weapon_score(*current, distance)
                                  : 0;
        int best = -1;
        float best_score = current_score * 1.15f;
        for (std::size_t i = 0; i < mind.stats->weapon_slots.size(); ++i)
        {
            const auto* weapon = bot_weapon(mind.stats->weapon_slots[i]);
            if (!weapon || i == slot || mind.empty_until[i] > ticks_)
                continue;
            const float score = bot_weapon_score(*weapon, distance);
            if (score > best_score)
            {
                best_score = score;
                best = int(i);
            }
        }
        if (best < 0 || ticks_ < mind.switch_tick || bot.commands.size() >= Net::command_queue_limit)
            return;
        bot.commands.push_back({Net::CommandKind::WeaponSlot, DBYTE(best), {}});
        mind.switch_tick = ticks_ + 90;
        ++bot_weapon_switches;
    }

    void ServerSession::drive_bot(Bot& bot, DVector direction, MovementInput& input)
    {
        // CMoveMgr's own frame: front (sin yaw, cos yaw), right (cos yaw, -sin yaw).
        const float f = direction.x * std::sin(bot.yaw) + direction.z * std::cos(bot.yaw);
        const float r = direction.x * std::cos(bot.yaw) - direction.z * std::sin(bot.yaw);
        input.forward = f > .38f;
        input.backward = f < -.38f;
        input.right = r > .38f;
        input.left = r < -.38f;
        input.run = true;
    }

    void ServerSession::think_bot(Bot& bot, MovementInput& input, bool& primary, bool& alternate)
    {
        auto& mind = bot.mind;
        mind.aiming = false;
        primary = alternate = false;
        sense_bot(bot);
        const auto skill = bot_skill(rules_.bot_skill, bot_skills_);
        const auto& body = bot.movement.movement().body;
        auto eye = body.position;
        eye.y += bot.movement.setup().eye_level;
        // A pickup's position is its model origin near the floor, while graph nodes
        // are standing body centres about a half-height above it; nearest() refuses
        // nodes more than a step above the query, so look a pickup up at body height
        // (then at its own position, for one hanging in the air).
        const auto item_node = [&](DVector at)
        {
            auto lifted = at;
            lifted.y += bot_navigation_.agent().half.y;
            const auto node = bot_navigation_.nearest(lifted);
            return node != UINT32_MAX ? node : bot_navigation_.nearest(at);
        };
        // Mines: four times a second, proximity and time bombs within sight range
        // that a sight ray reaches are remembered; gone ones are forgotten.
        // Routes (plan_bot_route), item choices and fight movement avoid them.
        std::erase_if(mind.seen_mines, [&](const auto& mine) { return !bot_world_.get(mine.first); });
        if (ticks_ >= mind.next_mine_look)
        {
            mind.next_mine_look = ticks_ + 15;
            for (const auto& object : bot_world_.frame().objects)
            {
                if (mind.seen_mines.size() >= 16)
                    break;
                std::string skin = object.skin;
                std::transform(skin.begin(), skin.end(), skin.begin(),
                               [](unsigned char c) { return char(std::tolower(c)); });
                if ((skin.find("c4_prox") == std::string::npos && skin.find("c4_time") == std::string::npos) ||
                    flat(eye, object.pose.position) > std::min(skill.vision, 1500.f) ||
                    std::any_of(mind.seen_mines.begin(), mind.seen_mines.end(),
                                [&](const auto& mine) { return mine.first == object.id; }) ||
                    std::any_of(mind.mines.begin(), mind.mines.end(),
                                [&](const auto& mine) { return flat(mine.first, object.pose.position) < 80; }))
                    continue;
                // A bomb lies on the floor: aim a little above it, so small floor
                // steps do not hide it (a player sees its top).
                auto top = object.pose.position;
                top.y += 6;
                ClientSegmentHit hit;
                const auto result = bot_collision_.world().intersect(
                    eye, top, ClientObjectId{bot.movement.setup().owner.world, bot.movement.setup().owner.object}, hit);
                const DVector at = object.pose.position;
                if ((object.flags & FLAG_VISIBLE) &&
                    (result == SegmentResult::Miss || (result == SegmentResult::Hit && hit.object == object.id)))
                {
                    mind.seen_mines.emplace_back(object.id, at);
                    ++bot_mines_seen;
                }
            }
        }
        const auto mined = [&](DVector at)
        {
            bool near = false;
            mind.each_mine([&](DVector mine) { near = near || flat(mine, at) < 250; });
            return near;
        };
        if (mind.target && !mind.visible && ticks_ > mind.seen_tick + 360)
        {
            mind.target = {}; // Forgotten after six unseen seconds.
            mind.chasing = false;
        }
        // Hearing: an enemy heard this tick while none is in view turns the bot
        // toward the noise and sends it there (the chase below); sight then
        // takes over. It never fires on hearing alone. A new noise replaces a
        // target unseen for two seconds; the same enemy's noise refreshes where
        // it is chased. A bot under 35 % health keeps going for health instead.
        if (mind.heard && mind.heard_tick == ticks_ && ticks_ >= mind.deaf_until && !mind.visible && mind.stats &&
            mind.stats->health >= .35f * std::max(1.f, mind.stats->max_health))
        {
            if (mind.target == mind.heard)
            {
                if (flat(mind.goal, mind.heard_at) > 256)
                    mind.chasing = false; // Replan toward the new noise.
                mind.seen = mind.heard_at;
                mind.seen_tick = ticks_;
            }
            else if (!mind.target || ticks_ > mind.seen_tick + 120)
            {
                mind.target = mind.heard;
                mind.seen = mind.heard_at;
                mind.seen_tick = ticks_;
                mind.seen_velocity = {};
                mind.chasing = false;
                mind.item = {};
                mind.approach_until = 0;
                ++bot_hearings;
            }
        }
        const float distance = mind.target ? flat(eye, mind.seen) : 0;
        const auto* weapon = bot.loadout ? bot_weapon(bot.loadout->weapons[0]) : nullptr;
        // Team regrouping: the leader's place and how far this bot strayed from it.
        // A bot leading waits for a teammate left far behind (`lagging`).
        DVector leader_at{};
        auto leader = ticks_ >= mind.regroup_hold ? bot_team_leader(bot, leader_at) : ObjectId{};
        bool lagging = false;
        if (leader && leader == bot.movement.setup().owner.object)
        {
            leader = {};
            DBYTE team = 0;
            for (const auto& player : mind.roster)
                if (player.object == bot.movement.setup().owner.object)
                    team = player.team;
            for (const auto& player : mind.roster)
                if (const auto* object = player.team == team && player.object != bot.movement.setup().owner.object
                                             ? bot_world_.get(player.object)
                                             : nullptr;
                    object && (object->flags & FLAG_VISIBLE) && !object->attached &&
                    flat(body.position, object->pose.position) > 800)
                    lagging = true;
        }
        const float apart = leader ? flat(body.position, leader_at) : 0;
        const bool strayed = leader && (apart > 600 || std::abs(leader_at.y - body.position.y) > 300);
        if (!leader)
            mind.regrouping = false;
        // Along the graph to the leader, planning again once it moved 300 units
        // from the goal; a leader no route reaches turns regrouping off for 5 s.
        const auto regroup = [&]
        {
            if (mind.regrouping && bot.next < bot.route.size() && flat(mind.goal, leader_at) < 300)
                return;
            const auto node = bot_navigation_.nearest(leader_at);
            if (node != UINT32_MAX && plan_bot_route(bot, node))
            {
                if (!mind.regrouping)
                    ++bot_regroups;
                mind.regrouping = true;
                mind.goal = leader_at;
            }
            else
            {
                mind.regrouping = false;
                mind.regroup_hold = ticks_ + 300;
            }
        };

        // Decisions four times a second: weapon, then goal.
        if (ticks_ >= mind.next_think)
        {
            mind.next_think = ticks_ + 15;
            if (!mind.toss) // A bomb in hand stays selected until it is used.
                choose_bot_weapon(bot, mind.visible ? distance : 800);
            if (mind.item)
            {
                const auto* item = bot_world_.get(mind.item);
                if (!item || !(item->flags & FLAG_VISIBLE))
                {
                    // Collected (or taken by someone else): new ammunition may have arrived.
                    mind.empty_until.fill(0);
                    mind.item = {};
                    mind.approach_until = 0;
                    bot.clear_route();
                }
                else if (bot.next >= bot.route.size())
                {
                    // The route ended short of the pickup: two seconds of direct
                    // approach (steer_bot), then it is left alone for 30 s.
                    if (!mind.approach_until)
                    {
                        mind.approach_until = ticks_ + 120;
                        mind.goal = item->pose.position;
                        ++bot_item_approaches;
                    }
                    else if (ticks_ >= mind.approach_until)
                    {
                        mind.ignored.emplace_back(mind.item, ticks_ + 1800);
                        mind.item = {};
                        mind.approach_until = 0;
                        ++bot_items_abandoned;
                    }
                }
            }
            const float far = weapon ? weapon->far : 1000;
            // CTF goals (lot B6). Attackers, the carrier and a bot returning its own
            // flag close by keep their route while fighting; flag goals outrank chases.
            DVector objective_at{};
            DBYTE objective_base = 0;
            const auto objective = choose_bot_objective(bot, objective_at, objective_base);
            if (objective == BotObjective::None)
                mind.objective = BotObjective::None;
            const bool running = objective == BotObjective::Capture || objective == BotObjective::Grab ||
                                 (objective == BotObjective::Return && flat(body.position, objective_at) < 800);
            const bool urgent = objective == BotObjective::Grab || objective == BotObjective::Capture ||
                                objective == BotObjective::Return;
            if (mind.target || mind.item || objective != BotObjective::None)
                mind.regrouping = false; // Fighting, chasing or collecting comes first.
            if (mind.visible && !running)
            {
                mind.item = {};
                mind.approach_until = 0;
                // Out of reach: approach along the graph while aiming; inside the
                // band the fight moves directly (below).
                if (distance > far * .9f &&
                    (bot.next >= bot.route.size() || flat(mind.goal, mind.seen) > 128))
                {
                    const auto node = bot_navigation_.nearest(mind.seen);
                    bot.clear_route();
                    if (node != UINT32_MAX && plan_bot_route(bot, node))
                        mind.goal = mind.seen;
                }
                else if (distance <= far * .9f)
                    bot.clear_route();
            }
            else if (mind.target && !urgent)
            {
                // Chase the last place the enemy was seen.
                if (!mind.chasing || (bot.next >= bot.route.size() && flat(body.position, mind.seen) > 48))
                {
                    const auto node = bot_navigation_.nearest(mind.seen);
                    bot.clear_route();
                    if (node != UINT32_MAX && plan_bot_route(bot, node))
                    {
                        if (!mind.chasing)
                            ++bot_chases;
                        mind.goal = mind.seen;
                        mind.chasing = true;
                    }
                    else
                    {
                        // Unreachable from here (another region, or off the graph):
                        // let it go so the bot roams or escapes instead of standing
                        // until it forgets, and ignore noises for three seconds so
                        // the next one does not grab it straight back.
                        mind.target = {};
                        mind.chasing = false;
                        mind.deaf_until = ticks_ + 180;
                        ++bot_chases_dropped;
                    }
                }
                if (mind.chasing && bot.next >= bot.route.size() && flat(body.position, mind.seen) <= 48)
                {
                    mind.target = {}; // Arrived and nobody here.
                    mind.chasing = false;
                }
            }
            else if (objective != BotObjective::None)
            {
                mind.item = {};
                const bool changed = objective != mind.objective || objective_base != mind.objective_base ||
                                     flat(objective_at, mind.objective_at) > 96;
                if (changed)
                {
                    mind.approach_until = 0;
                    if (objective != BotObjective::Guard)
                        ++(mode_ == GAMETYPE_SOCCER ? bot_ball_goals : bot_flag_goals);
                }
                mind.objective = objective;
                mind.objective_at = objective_at;
                mind.objective_base = objective_base;
                const float d = flat(body.position, objective_at);
                // Direct approach only on about the same level (stands can sit right
                // above one another: ctf_deadcities).
                const bool level = std::abs(objective_at.y - body.position.y) < 96;
                if (objective == BotObjective::Guard)
                {
                    // Walk between random nodes around the stand (its own node when
                    // none), so a guard keeps looking around instead of standing.
                    const auto& base = bot_bases_[objective_base - 1];
                    if (changed)
                        bot.clear_route();
                    if (bot.next >= bot.route.size())
                    {
                        const auto goal = base.guard.empty() ? base.node : base.guard[bot.random() % base.guard.size()];
                        if (plan_bot_route(bot, goal))
                        {
                            mind.goal = bot_navigation_.nodes()[goal].position;
                            ++bot_guard_walks;
                        }
                        else if (d > 450 || !level)
                        {
                            mind.objective = BotObjective::None; // Not reachable from here: goals off 5 s.
                            mind.objective_hold = ticks_ + 300;
                        }
                    }
                }
                else
                {
                    // Along the graph to the node nearest the flag or stand, then the
                    // rest directly (a stand can sit off the nodes), planning again
                    // whenever two seconds of direct approach did not touch it.
                    bool plan = changed;
                    if (!changed && bot.next >= bot.route.size() && d > 24)
                    {
                        if (!mind.approach_until && d < 200 && level)
                        {
                            mind.approach_until = ticks_ + 120;
                            mind.goal = objective_at;
                        }
                        else if (ticks_ >= mind.approach_until)
                            plan = true;
                    }
                    if (plan)
                    {
                        mind.approach_until = 0;
                        const auto node = item_node(objective_at);
                        bot.clear_route();
                        if (node != UINT32_MAX && plan_bot_route(bot, node))
                            mind.goal = objective_at;
                        else if (d < 200 && level)
                        {
                            mind.approach_until = ticks_ + 120;
                            mind.goal = objective_at;
                        }
                        else
                        {
                            mind.objective = BotObjective::None;
                            mind.objective_hold = ticks_ + 300;
                        }
                    }
                }
            }
            else if (!mind.item && mind.stats && !bot_navigation_.empty())
            {
                // Items: the most valuable reachable pickup the snapshot shows.
                const float health = mind.stats->health, armor = mind.stats->armor;
                const float max_health = std::max(1.f, mind.stats->max_health);
                ObjectId pick;
                DVector at{};
                float best = .25f * (1.3f - skill.awareness);
                // Away from the leader only needed items are worth the detour.
                if (strayed)
                    best = std::max(best, 1.f);
                std::erase_if(mind.ignored, [&](const auto& entry) { return entry.second <= ticks_; });
                const auto start = bot_navigation_.nearest(body.position);
                for (const auto& object : bot_world_.frame().objects)
                {
                    if (!(object.flags & FLAG_VISIBLE) || object.attached || mined(object.pose.position))
                        continue;
                    const auto kind = bot_item(object.filename);
                    float value = 0;
                    switch (kind.item)
                    {
                        case BotItem::Health:
                            value = health < max_health ? 3 * (max_health - health) / max_health : 0;
                            break;
                        case BotItem::MegaHealth:
                            value = health < max_health * 1.5f ? 2.5f : 0;
                            break;
                        case BotItem::Armor:
                            value = armor < 100 ? 2.2f * (100 - armor) / 100 : 0;
                            break;
                        case BotItem::Powerup:
                            value = 2 * skill.awareness;
                            break;
                        case BotItem::Weapon:
                        {
                            // Slots list every weapon carried, loaded or not: only one
                            // seen loaded is worth little; an empty or missing one is wanted.
                            const auto& slots = mind.stats->weapon_slots;
                            const auto found = std::find(slots.begin(), slots.end(), kind.weapon);
                            const auto slot = std::size_t(found - slots.begin());
                            const bool loaded = found != slots.end() && mind.empty_until[slot] <= ticks_ &&
                                                bot.loadout && bot.loadout->slot == slot;
                            const auto* offered = bot_weapon(kind.weapon);
                            value = loaded ? .3f : offered ? offered->preference / 3 : .5f;
                            break;
                        }
                        case BotItem::Ammo:
                            value = .35f;
                            break;
                        case BotItem::None:
                            break;
                    }
                    const float d = flat(body.position, object.pose.position);
                    if (value <= 0 || d > 3000 || std::abs(object.pose.position.y - body.position.y) > 600 ||
                        std::any_of(mind.ignored.begin(), mind.ignored.end(),
                                    [&](const auto& entry) { return entry.first == object.id; }))
                        continue;
                    // Another graph component is never reachable: skip it without a route search.
                    if (start != UINT32_MAX)
                    {
                        const auto node = item_node(object.pose.position);
                        if (node == UINT32_MAX || bot_navigation_.nodes()[node].component !=
                                                      bot_navigation_.nodes()[start].component)
                            continue;
                    }
                    value *= .5f + skill.awareness * .5f;
                    const float score = value / (1 + d / 700);
                    if (score > best)
                    {
                        best = score;
                        pick = object.id;
                        at = object.pose.position;
                    }
                }
                if (pick)
                {
                    // A failed plan keeps the current route (plan_bot_route replaces
                    // it only on success): clearing it first let two unreachable
                    // pickups wipe every roaming route four times a second.
                    const auto node = item_node(at);
                    if (node != UINT32_MAX && plan_bot_route(bot, node))
                    {
                        mind.item = pick;
                        mind.approach_until = 0;
                        mind.goal = at;
                        ++bot_item_goals;
                    }
                    else
                        mind.ignored.emplace_back(pick, ticks_ + 600); // Unreachable from here: 10 s.
                }
                else if (leader && apart > 400)
                    regroup(); // Nothing wanted: back to the leader.
                else if ((leader || lagging) && bot.next >= bot.route.size())
                {
                    // Beside the leader: walk to a random node within 500 units of
                    // it, so a group moves together instead of standing in a pile.
                    // A leader waiting for its team walks around its own place.
                    if (lagging)
                        leader_at = body.position;
                    mind.regrouping = false;
                    std::vector<std::uint32_t> near;
                    const auto here = bot_navigation_.nearest(body.position);
                    const auto& nodes = bot_navigation_.nodes();
                    for (std::uint32_t i = 0; i < nodes.size(); ++i)
                        if (flat(nodes[i].position, leader_at) < 500 &&
                            std::abs(nodes[i].position.y - leader_at.y) < 160 &&
                            (here == UINT32_MAX || nodes[i].component == nodes[here].component))
                            near.push_back(i);
                    if (!near.empty() && plan_bot_route(bot, near[bot.random() % near.size()]))
                    {
                        mind.goal = nodes[bot.route.back()].position;
                        ++bot_escort_walks;
                    }
                }
                else if (bot.next >= bot.route.size() && bot.random() % 2)
                {
                    // Idle: half the time roam toward some pickup, where players meet;
                    // otherwise the route follower picks a random node.
                    std::vector<DVector> spots;
                    for (const auto& object : bot_world_.frame().objects)
                        if ((object.flags & FLAG_VISIBLE) && !object.attached &&
                            bot_item(object.filename).item != BotItem::None && !mined(object.pose.position))
                            spots.push_back(object.pose.position);
                    if (!spots.empty())
                    {
                        const auto spot = spots[bot.random() % spots.size()];
                        const auto node = item_node(spot);
                        if (node != UINT32_MAX && flat(body.position, spot) > 256)
                            plan_bot_route(bot, node);
                    }
                }
            }
        }

        // Aim every tick while the enemy is in view or just left it.
        if (mind.target && ticks_ <= mind.seen_tick + 30)
        {
            // Alternate fire: in its band with its reserve of alternate ammunition,
            // chosen once a second (more often with skill), so a bot does not flip
            // between the two mid-animation.
            const auto* other = weapon ? bot_alternate(weapon->type) : nullptr;
            const bool alternate_fits = other && mind.visible && distance >= other->near &&
                                        distance <= other->far &&
                                        bot.loadout->alternate_ammunition[0] >= other->use * other->reserve;
            if (!alternate_fits)
                mind.alternate = false;
            else if (ticks_ >= mind.alternate_until)
            {
                mind.alternate = float(bot.random() % 1000) < (350 + 500 * skill.awareness);
                mind.alternate_until = ticks_ + 60;
            }
            const bool use_alternate = alternate_fits && mind.alternate;
            auto point = mind.seen;
            point.y += 8; // Chest rather than the body center.
            if (const float speed = use_alternate ? other->speed : weapon ? weapon->speed : 0; speed > 0)
            {
                // Lead a projectile by the target's measured motion (more with skill).
                const float flight = flat(eye, point) / speed;
                point = vector_add(point, vector_scale(mind.seen_velocity, flight * skill.awareness));
                // A grenade falls over its flight: aim above the target by that drop
                // (the gravity the bot's own movement uses).
                if (use_alternate && other->lob)
                    point.y += .5f * bot_navigation_.agent().gravity * flight * flight;
            }
            const float yaw = std::atan2(point.x - eye.x, point.z - eye.z);
            const float pitch = -std::atan2(point.y - eye.y, flat(eye, point));
            if (ticks_ >= mind.next_error)
            {
                const float moving = std::hypot(mind.seen_velocity.x, mind.seen_velocity.z);
                const float spread = skill.aim_error * (1 + moving / 400);
                mind.error_yaw = signed_draw(bot.random) * spread;
                mind.error_pitch = signed_draw(bot.random) * spread * .5f;
                mind.next_error = ticks_ + 18 + bot.random() % 18;
            }
            const float step = skill.turn_rate * tick_seconds;
            bot.yaw = bot_turn(bot.yaw, yaw + mind.error_yaw, step);
            bot.pitch = std::clamp(bot_turn(bot.pitch, pitch + mind.error_pitch, step), -1.4f, 1.4f);
            mind.aiming = true;
            const float cone = std::atan2(18.f, std::max(distance, 1.f)) + skill.fire_cone;
            const bool ready = ticks_ >= mind.acquired_tick + std::uint64_t(skill.reaction * 60);
            const bool in_range = use_alternate || !weapon || distance <= weapon->far * 1.3f;
            const bool loaded = use_alternate || (weapon && (weapon->melee || bot.loadout->ammunition[0] > 0));
            // The cone is measured to where the bot means to aim (target plus its aim
            // error), so aim error makes misses; measured to the true target it only
            // held fire until a small error was drawn (2026-12-12).
            bool fire = mind.visible && ready && in_range && loaded &&
                        std::abs(bot_angle(bot.yaw, yaw + mind.error_yaw)) < cone &&
                        std::abs(bot.pitch - (pitch + mind.error_pitch)) < cone * 1.5f;
            // Team safety with the alternate's own splash radius.
            BotWeapon checked = weapon ? *weapon : BotWeapon{};
            if (use_alternate)
            {
                checked.splash = other->radius > 0;
                checked.radius = other->radius;
            }
            if (fire && bot_teammate_in_fire(bot, eye, point, weapon ? &checked : nullptr))
            {
                fire = false;
                ++bot_friendly_holds;
            }
            if (fire)
            {
                ++bot_shots;
                if (use_alternate)
                    ++bot_alternate_shots;
            }
            primary = fire && !use_alternate;
            alternate = fire && use_alternate;
        }

        // In the weapon's band the fight moves directly: strafe, keep the range.
        if (mind.visible && bot.next >= bot.route.size() && mind.objective != BotObjective::Capture &&
            mind.objective != BotObjective::Grab &&
            mind.objective != BotObjective::Return)
        {
            // Agility: the share of intervals a bot strafes (otherwise it only
            // keeps its range) and runs, and how long it keeps a direction.
            if (ticks_ >= mind.strafe_until)
            {
                const bool strafing = float(bot.random() % 1000) < 1000 * skill.agility;
                mind.strafe = !strafing ? 0 : bot.random() % 2 ? 1 : -1;
                mind.fight_run = float(bot.random() % 1000) < 1000 * (.2f + .8f * skill.agility);
                mind.strafe_until = ticks_ + std::uint64_t(float(36 + bot.random() % 60) * (2 - skill.agility));
            }
            const auto toward = unit_flat(body.position, mind.seen);
            DVector move{toward.z * float(mind.strafe), 0, -toward.x * float(mind.strafe)};
            const float near = weapon ? weapon->near : 0, far = weapon ? weapon->far : 1000;
            if (distance > far * .7f || (weapon && weapon->melee))
                move = vector_add(move, vector_scale(toward, 1.5f));
            else if (distance < near)
                move = vector_subtract(move, vector_scale(toward, 1.5f));
            // Away from a known bomb within 400 units, harder the closer it is
            // (stronger than closing in on the enemy from 160 units on).
            bool dodging = false;
            mind.each_mine(
                [&](DVector mine)
                {
                    const float apart = flat(body.position, mine);
                    if (apart >= 400)
                        return;
                    move = vector_add(move, vector_scale(unit_flat(mine, body.position), 4 * (400 - apart) / 400));
                    dodging = true;
                });
            bot_mine_dodges += dodging;
            const float length = std::hypot(move.x, move.z);
            if (length > .001f)
            {
                drive_bot(bot, vector_scale(move, 1 / length), input);
                input.run = mind.fight_run;
                ++bot_fight_moves;
                bot_fight_strafes += mind.strafe != 0;
                bot_fight_runs += mind.fight_run;
            }
            ++bot_fight_ticks;
            if (body.standing && bot.random() % 1000 < unsigned(6 * skill.agility))
                input.jump = true;
        }
        use_bot_items(bot, input, primary, alternate);
    }

    void ServerSession::use_bot_items(Bot& bot, MovementInput& input, bool& primary, bool& alternate)
    {
        auto& mind = bot.mind;
        if (!mind.stats || !bot.loadout)
            return;
        const auto skill = bot_skill(rules_.bot_skill, bot_skills_);
        const auto& body = bot.movement.movement().body;
        auto eye = body.position;
        eye.y += bot.movement.setup().eye_level;
        const auto distance3 = [](DVector a, DVector b)
        {
            const auto d = vector_subtract(a, b);
            return std::sqrt(vector_dot(d, d));
        };
        const auto skinned = [](const auto& object, std::string_view part)
        {
            std::string skin = object.skin;
            std::transform(skin.begin(), skin.end(), skin.begin(), [](unsigned char c) { return char(std::tolower(c)); });
            return skin.find(part) != std::string::npos;
        };
        const auto& objects = bot_world_.frame().objects;

        // What the replica shows of the bot's own charges: remote charges near
        // the bot just after its throw are its own; laid proximity bombs are
        // found where they were dropped, and forgotten once gone.
        if (ticks_ <= mind.charge_watch)
            for (const auto& object : objects)
                if (skinned(object, "c4_remote") && distance3(object.pose.position, eye) < 500 &&
                    std::find(mind.charges.begin(), mind.charges.end(), object.id) == mind.charges.end())
                    mind.charges.push_back(object.id);
        std::erase_if(mind.charges, [&](ObjectId id) { return !bot_world_.get(id); });
        for (auto& [at, expected] : mind.mines)
            for (const auto& object : objects)
                if (skinned(object, "c4_prox") && distance3(object.pose.position, at) < 80)
                {
                    at = object.pose.position;
                    expected = ticks_;
                    break;
                }
        std::erase_if(mind.mines, [&](const auto& mine) { return ticks_ > mine.second + 30; });

        // Medkit (COMMAND_INVITEM_1) below half health: walk for 0.4 s, since
        // the original refuses the command while running, then use it.
        const float max_health = std::max(1.f, mind.stats->max_health);
        if (!mind.toss && mind.items[1] > 0 && mind.stats->health < .5f * max_health && ticks_ >= mind.next_heal)
        {
            if (!mind.heal_at)
                mind.heal_at = ticks_ + 24;
            mind.walk_until = ticks_ + 1; // Applied after steering (steer_bot runs).
            if (ticks_ >= mind.heal_at && bot.commands.size() < Net::command_queue_limit)
            {
                bot.commands.push_back({Net::CommandKind::Item, 1, {}});
                mind.heal_at = 0;
                mind.next_heal = ticks_ + 90;
                ++bot_medkit_uses;
            }
        }
        else
            mind.heal_at = 0;

        // Remote charges are detonated (B) when the enemy last seen is within
        // 230 units of one, the bot is out of the 250-unit blast and, in team
        // games, no teammate is in it.
        const bool teams = team_game_type(mode_);
        const auto self = bot.movement.setup().owner.object;
        DBYTE team = 0;
        for (const auto& player : mind.roster)
            if (player.object == self)
                team = player.team;
        const auto teammate_near = [&](DVector at)
        {
            if (!teams || !team)
                return false;
            for (const auto& player : mind.roster)
                if (player.team == team && player.object != self)
                    if (const auto* object = bot_world_.get(player.object);
                        object && (object->flags & FLAG_VISIBLE) && distance3(object->pose.position, at) < 280)
                        return true;
            return false;
        };
        if (!mind.charges.empty() && mind.target && ticks_ <= mind.seen_tick + 20 && ticks_ >= mind.next_detonation &&
            bot.commands.size() < Net::command_queue_limit)
            for (const auto id : mind.charges)
                if (const auto* charge = bot_world_.get(id); charge &&
                    distance3(charge->pose.position, mind.seen) < 230 &&
                    distance3(charge->pose.position, body.position) > 260 && !teammate_near(charge->pose.position))
                {
                    bot.commands.push_back({Net::CommandKind::Detonate, 0, {}});
                    mind.next_detonation = ticks_ + 30;
                    ++bot_detonations;
                    break;
                }

        // Choosing a bomb, twice a second: a remote charge thrown at a visible
        // enemy 300-1000 units away (at most two out), or a proximity bomb dropped
        // beside a pickup on the way elsewhere, with no enemy about (at most three
        // laid, 500 units apart). Then the bomb is selected (item 7/8).
        const float flat_distance = mind.target ? std::hypot(mind.seen.x - eye.x, mind.seen.z - eye.z) : 0;
        if (!mind.toss && !mind.heal_at && ticks_ >= mind.next_toss && bot.commands.size() < Net::command_queue_limit)
        {
            mind.next_toss = ticks_ + 30;
            const bool chance = float(bot.random() % 1000) < 500 * skill.awareness;
            if (mind.items[8] > 0 && mind.visible && mind.charges.size() < 2 && flat_distance > 300 &&
                flat_distance < 1000 && std::abs(mind.seen.y - eye.y) < 250 && chance)
                mind.toss = 8;
            else if (mind.items[7] > 0 && !mind.visible && (!mind.target || ticks_ > mind.seen_tick + 180) &&
                     mind.mines.size() < 3 && bot.next + 2 < bot.route.size() && chance &&
                     std::hypot(body.velocity.x, body.velocity.z) > 150 &&
                     std::none_of(mind.mines.begin(), mind.mines.end(),
                                  [&](const auto& mine) { return distance3(mine.first, body.position) < 500; }) &&
                     std::any_of(objects.begin(), objects.end(),
                                 [&](const auto& object)
                                 {
                                     return (object.flags & FLAG_VISIBLE) && !object.attached &&
                                            bot_item(object.filename).item != BotItem::None &&
                                            std::hypot(object.pose.position.x - body.position.x,
                                                       object.pose.position.z - body.position.z) < 160;
                                 }))
                mind.toss = 7;
            if (mind.toss)
            {
                mind.toss_charges = mind.items[mind.toss];
                bot.commands.push_back({Net::CommandKind::Item, mind.toss, {}});
                mind.toss_tick = ticks_;
                mind.toss_held = mind.toss_release = 0;
            }
        }
        if (!mind.toss)
            return;

        // The bomb in hand: once it is the held weapon, the remote's primary is
        // held for the throw speed the distance needs (250 + 1500 per .75 s,
        // the original charge) while aiming above the enemy by the fall, and
        // the proximity bomb's secondary is pressed briefly (a drop at the body
        // centre). Then the hands are left alone until the bomb has left them
        // (its charges dropped; a switch before the release animation's
        // FIRE_KEY would cancel the throw), for at most two seconds.
        primary = alternate = false;
        const DBYTE weapon = mind.toss == 7 ? WEAP_PROXIMITYBOMB : WEAP_REMOTEBOMB;
        const bool held = bot.loadout->alive && bot.loadout->weapons[0] == weapon;
        if (!mind.toss_release)
        {
            if (!held)
            {
                if (ticks_ > mind.toss_tick + 90)
                    mind.toss = 0; // Never became the held weapon.
                mind.toss_held = 0;
                return;
            }
            // Input during the draw animation is ignored: wait a second from
            // when the loadout first showed the bomb in hand.
            if (!mind.toss_held)
                mind.toss_held = ticks_;
            if (ticks_ < mind.toss_held + 60)
            {
                if (mind.toss == 8 && (!mind.target || ticks_ > mind.seen_tick + 60))
                    mind.toss = 0; // The enemy got away.
                return;
            }
            if (mind.toss == 8)
            {
                if (!mind.target || ticks_ > mind.seen_tick + 60)
                {
                    mind.toss = 0;
                    return;
                }
                mind.toss_speed = std::clamp(250 + flat_distance * 1.1f, 600.f, 1750.f);
                mind.toss_release = ticks_ + std::uint64_t(std::ceil((mind.toss_speed - 250) / 1500 * 45));
            }
            else
                mind.toss_release = ticks_ + 3;
        }
        if (ticks_ < mind.toss_release)
        {
            if (mind.toss == 7)
            {
                alternate = true;
                if (ticks_ + 1 == mind.toss_release)
                {
                    mind.mines.emplace_back(body.position, ticks_ + 120);
                    ++bot_mines_laid;
                }
                return;
            }
            primary = true;
            auto point = mind.seen;
            const float flight = flat_distance / std::max(mind.toss_speed, 1.f);
            point.y += .5f * std::abs(bot_navigation_.agent().gravity) * flight * flight;
            const float yaw = std::atan2(point.x - eye.x, point.z - eye.z);
            const float pitch = -std::atan2(point.y - eye.y, flat_distance);
            const float step = skill.turn_rate * tick_seconds;
            bot.yaw = bot_turn(bot.yaw, yaw + mind.error_yaw, step);
            bot.pitch = std::clamp(bot_turn(bot.pitch, pitch + mind.error_pitch, step), -1.4f, 1.4f);
            mind.aiming = true;
            if (ticks_ + 1 == mind.toss_release)
                ++bot_bomb_throws;
            return;
        }
        if (mind.toss == 8 && mind.items[8] < mind.toss_charges)
            mind.charge_watch = std::max(mind.charge_watch, ticks_ + 30); // It just left the hand.
        if (mind.items[mind.toss] < mind.toss_charges || ticks_ >= mind.toss_release + 120 || !held)
        {
            mind.toss = 0;
            mind.toss_release = 0;
            mind.switch_tick = 0; // Back to the best weapon.
        }
    }
} // namespace OpenBlood2
