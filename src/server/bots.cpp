#include "server/bots.h"
#include "client/network_input.h"
#include "engine/atomic_file.h"
#include "engine/container_types.h"
#include "engine/user_directory.h"
#include "game/client_replication.h"
#include "game/game_settings.h"
#include "game/original/DestructableModel.h"
#include "game/original/Door.h"
#include "game/original/RotatingDoor.h"
#include "game/original/Trigger.h"
#include "net/transport.h"
#include "server/session.h"
#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cmath>
#include <future>
#include <limits>

namespace OpenBlood2
{
    Net::JoinProfile bot_profile(std::uint64_t index, std::span<const std::uint8_t> characters)
    {
        static constexpr std::array<const char*, 8> names{"Caleb",          "Ophelia",     "Ishmael", "Gabriella",
                                                          "Male Cultist",   "Female Cultist", "Soul Drudge", "Prophet"};
        static constexpr std::array<std::uint8_t, 4> chosen{0, 1, 2, 3};
        if (characters.empty())
            characters = chosen;
        const auto pick = [&](std::uint64_t i) { return characters[i % characters.size()] % names.size(); };
        Net::JoinProfile profile;
        profile.character = std::uint8_t(pick(index));
        // Numbered among the earlier bots playing the same character.
        unsigned same = 0;
        for (std::uint64_t i = 0; i < index; ++i)
            same += pick(i) == profile.character;
        profile.name = std::string(names[profile.character]) + " (bot";
        if (same)
            profile.name += " " + std::to_string(same + 1);
        profile.name += ")";
        return profile; // Absent-B2C attributes/weapons (spawn_bot applies the file), automatic team.
    }
    bool ServerSession::is_bot(std::uint64_t player) const
    {
        return player &&
               std::any_of(bots_.begin(), bots_.end(), [&](const auto& b) { return b->joined.player == player; });
    }
    std::vector<std::uint64_t> ServerSession::bot_players() const
    {
        std::vector<std::uint64_t> out;
        for (const auto& bot : bots_)
            if (bot->joined.player)
                out.push_back(bot->joined.player);
        return out;
    }
    std::vector<std::string> ServerSession::bot_names() const
    {
        std::vector<std::string> out;
        for (const auto& bot : bots_)
            out.push_back(bot->profile.name);
        return out;
    }
    bool ServerSession::set_bot_intent(std::uint64_t player, const BotIntent& intent)
    {
        const auto found = std::find_if(bots_.begin(), bots_.end(),
                                        [&](const auto& b) { return player && b->joined.player == player; });
        const auto finite = [](float v) { return std::isfinite(v) && std::abs(v) <= 1e6f; };
        if (found == bots_.end() || !finite(intent.input.mouse_forward) || !finite(intent.input.mouse_strafe) ||
            (intent.aim && (!finite(intent.aim->pitch) || !finite(intent.aim->yaw))))
            return false;
        (*found)->intent = intent;
        return true;
    }
    bool ServerSession::queue_bot_command(std::uint64_t player, const Net::CommandAction& action)
    {
        const auto found = std::find_if(bots_.begin(), bots_.end(),
                                        [&](const auto& b) { return player && b->joined.player == player; });
        if (found == bots_.end() || (*found)->commands.size() >= Net::command_queue_limit)
            return false;
        (*found)->commands.push_back(action);
        return true;
    }
    std::optional<DVector> ServerSession::bot_position(std::uint64_t player) const
    {
        for (const auto& bot : bots_)
            if (player && bot->joined.player == player && bot->movement.ready())
                return bot->movement.movement().body.position;
        return std::nullopt;
    }
    std::optional<ClientMotionState> ServerSession::bot_body(std::uint64_t player) const
    {
        for (const auto& bot : bots_)
            if (player && bot->joined.player == player && bot->movement.ready())
                return bot->movement.movement().body;
        return std::nullopt;
    }
    const BotMind* ServerSession::bot_mind(std::uint64_t player) const
    {
        for (const auto& bot : bots_)
            if (player && bot->joined.player == player)
                return &bot->mind;
        return nullptr;
    }
    bool ServerSession::bot_routing(std::uint64_t player) const
    {
        return std::any_of(bots_.begin(), bots_.end(), [&](const auto& b)
                           { return player && b->joined.player == player && b->next < b->route.size(); });
    }
    bool ServerSession::bot_route(std::uint64_t player, std::vector<std::uint32_t>& nodes, std::size_t& next) const
    {
        for (const auto& bot : bots_)
            if (player && bot->joined.player == player)
            {
                nodes = bot->route;
                next = bot->next;
                return true;
            }
        return false;
    }
    bool ServerSession::set_bot_roaming(std::uint64_t player, bool roam)
    {
        for (auto& bot : bots_)
            if (player && bot->joined.player == player)
            {
                bot->roam = roam;
                if (!roam)
                    bot->clear_route();
                return true;
            }
        return false;
    }
    namespace
    {
        // In a ladder volume as the environment query counts it: the body box overlaps
        // it, within `slack` units.
        bool bot_inside_ladder(const BotLadder& ladder, DVector position, DVector half, float slack = 0)
        {
            return position.x + half.x > ladder.min.x - slack && position.x - half.x < ladder.max.x + slack &&
                   position.y + half.y > ladder.min.y - slack && position.y - half.y < ladder.max.y + slack &&
                   position.z + half.z > ladder.min.z - slack && position.z - half.z < ladder.max.z + slack;
        }
    } // namespace
    bool ServerSession::set_bot_destination(std::uint64_t player, DVector goal)
    {
        for (auto& bot : bots_)
            if (player && bot->joined.player == player)
            {
                const auto node = bot_navigation_.nearest(goal);
                bot->clear_route();
                return node != UINT32_MAX && plan_bot_route(*bot, node);
            }
        return false;
    }
    namespace
    {
        // A door a body walks through once open: sliding sideways, or rotating about
        // the vertical axis only (yaw). Vertical movers are lifts; a pitch or roll
        // rotation is a hatch (bb_bridge's lid01), a floor a route must not drop through.
        bool bot_swinging_door(const Door& door)
        {
            if (const auto* rotating = dynamic_cast<const RotatingDoor*>(&door))
                return std::abs(rotating->rotation_angles.x) < 1 && std::abs(rotating->rotation_angles.z) < 1 &&
                       std::abs(rotating->rotation_angles.y) >= 1;
            // A sliding door must open at least a body's width (32 units): a wall
            // button sliding 4 units (bb_midgard's switch1..4) is no doorway.
            return door.move_dist >= 32 && std::abs(door.move_dir.y) < .9f;
        }
        // Strongly connected regions of the graph's directed edges (iterative
        // Tarjan): `region[node]` and the node list of each region.
        void strong_bot_regions(const NavigationGraph& graph, std::vector<std::uint32_t>& region,
                                std::vector<std::vector<std::uint32_t>>& regions)
        {
            const auto& nodes = graph.nodes();
            const auto& edges = graph.edges();
            const auto n = std::uint32_t(nodes.size());
            constexpr auto unseen = UINT32_MAX;
            std::vector<std::uint32_t> index(n, unseen), low(n, 0), stack, cursor(n, 0);
            std::vector<bool> on_stack(n, false);
            std::vector<std::uint32_t> calls;
            region.assign(n, unseen);
            regions.clear();
            std::uint32_t counter = 0;
            for (std::uint32_t root = 0; root < n; ++root)
            {
                if (index[root] != unseen)
                    continue;
                calls.push_back(root);
                while (!calls.empty())
                {
                    const auto v = calls.back();
                    if (index[v] == unseen)
                    {
                        index[v] = low[v] = counter++;
                        stack.push_back(v);
                        on_stack[v] = true;
                        cursor[v] = nodes[v].first;
                    }
                    bool descended = false;
                    while (cursor[v] < nodes[v].first + nodes[v].count)
                    {
                        const auto w = edges[cursor[v]++].to;
                        if (index[w] == unseen)
                        {
                            calls.push_back(w);
                            descended = true;
                            break;
                        }
                        if (on_stack[w])
                            low[v] = std::min(low[v], index[w]);
                    }
                    if (descended)
                        continue;
                    if (low[v] == index[v])
                    {
                        regions.emplace_back();
                        std::uint32_t w;
                        do
                        {
                            w = stack.back();
                            stack.pop_back();
                            on_stack[w] = false;
                            region[w] = std::uint32_t(regions.size() - 1);
                            regions.back().push_back(w);
                        } while (w != v);
                        std::sort(regions.back().begin(), regions.back().end());
                    }
                    calls.pop_back();
                    if (!calls.empty())
                        low[calls.back()] = std::min(low[calls.back()], low[v]);
                }
            }
        }
        // Runs on a worker thread over copies only: the primary geometry, the
        // static obstacle scene and the agent. Nothing here touches the session.
        std::shared_ptr<BotNavigationJob> build_bot_navigation(std::shared_ptr<BotNavigationJob> job,
                                                               ClientCollisionFrame statics)
        {
            if (!job->scene.begin(statics.world) || !job->scene.apply(std::move(statics), job->error))
            {
                if (job->error.empty())
                    job->error = "obstacle scene refused";
                return job;
            }
            const ClientObjectId nobody{job->scene.frame().world, {}};
            const auto sweep = [&](DVector from, DVector to, DVector half, CollisionHit& hit)
            {
                ClientCollisionHit found;
                const auto query =
                    job->scene.sweep(nobody, from, to, half, found, ObjectId{}, .01, StartOverlap::Leave);
                hit = {};
                hit.fraction = found.fraction;
                hit.normal = found.normal;
                hit.point = found.point;
                hit.polygon = found.polygon;
                hit.start_solid = found.start_solid;
                hit.allowed_overlap = found.allowed_overlap;
                hit.penetration = found.penetration;
                hit.texture_flags = found.texture_flags;
                hit.departed = found.departed;
                return query;
            };
            const auto& floors = job->floors;
            if (job->cache.empty())
            {
                job->built = job->graph.build(*job->primary, job->agent, job->error, {}, sweep, floors);
                return job;
            }
            // The cache key covers every input the generator reads: the primary
            // triangles, the agent, the limits and the obstacle scene's geometry
            // and filtering fields (not its object ids, which do not change sweeps).
            auto hash = navigation_key(*job->primary, job->agent);
            navigation_hash(hash, std::uint64_t(job->scene.frame().objects.size()));
            for (const auto& o : job->scene.frame().objects)
            {
                navigation_hash(hash, o.position);
                navigation_hash(hash, o.dimensions);
                navigation_hash(hash, (std::uint64_t(o.flags) << 32) | o.user_flags);
                navigation_hash(hash, std::uint64_t(o.type) | std::uint64_t(o.priority) << 16 |
                                          std::uint64_t(o.attached) << 24 | std::uint64_t(o.world_model) << 25 |
                                          std::uint64_t(o.container) << 26 | std::uint64_t(o.dynamic) << 27 |
                                          std::uint64_t(o.pushable) << 28 | std::uint64_t(o.volume_brush) << 29);
                if (!o.shape)
                {
                    navigation_hash(hash, std::uint64_t(UINT64_MAX));
                    continue;
                }
                const auto& s = *o.shape;
                navigation_hash(hash, s.min);
                navigation_hash(hash, s.max);
                navigation_hash(hash, s.origin);
                navigation_hash(hash, std::uint64_t(s.convex) | std::uint64_t(s.boundary_only) << 1);
                navigation_hash(hash, std::uint64_t(s.triangles.size()));
                for (const auto& t : s.triangles)
                    for (const auto& p : t)
                        navigation_hash(hash, p);
            }
            // Which obstacles are floors depends on server facts (doors, sky objects).
            navigation_hash(hash, std::uint64_t(floors.size()));
            for (const auto& t : floors)
                for (const auto& p : t)
                    navigation_hash(hash, p);
            const auto key = hash.finish();
            const auto path = job->cache / (digest_text(key) + ".b2nav");
            std::error_code ec;
            if (std::filesystem::is_regular_file(path, ec))
            {
                std::vector<std::uint8_t> image;
                std::string error;
                if (read_file_bounded(path, NavigationGraph::image_limit(), image, error) &&
                    job->graph.deserialize(image, key, job->primary->revision(), error))
                {
                    job->built = job->cache_loaded = true;
                    return job;
                }
                job->cache_error = "refused " + path_text(path) + ": " + error; // Regenerated and replaced.
            }
            job->built = job->graph.build(*job->primary, job->agent, job->error, {}, sweep, floors);
            if (job->built)
            {
                std::string error;
                const auto image = job->graph.serialize(key);
                if (write_file_atomic(path, image, "navigation cache", error, {.remove_stale_temporaries = true}))
                    job->cache_written = true;
                else
                    job->cache_error = error;
            }
            return job;
        }
    } // namespace
    std::vector<ObjectId> ServerSession::bot_usable_doors() const
    {
        // Doors a body opens where it stands: unlocked, swinging or sliding, and
        // triggered by use or touch either through their own SelfTrigger or through
        // a map Trigger sending them TRIGGER whose box lies on the door (within 8
        // units). A remote switch (bb_midgard, bb_chosenarena) is not such a door.
        const auto same = [](std::string_view a, std::string_view b)
        {
            return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](char x, char y)
                                                      { return std::tolower(static_cast<unsigned char>(x)) ==
                                                               std::tolower(static_cast<unsigned char>(y)); });
        };
        struct Area
        {
            DVector min, max;
            const Trigger* trigger;
        };
        std::vector<Area> triggers;
        const auto ids = game_.objects.snapshot();
        for (const auto id : ids)
        {
            const auto* record = game_.objects.get(id);
            const auto* trigger = record ? dynamic_cast<const Trigger*>(record->game.get()) : nullptr;
            if (trigger && !trigger->owner_door && !trigger->locked &&
                (trigger->player_activate || trigger->touch_activate))
                triggers.push_back({vector_subtract(record->state.m_Pos, record->dimensions),
                                    vector_add(record->state.m_Pos, record->dimensions), trigger});
        }
        std::vector<ObjectId> doors;
        for (const auto id : ids)
        {
            const auto* record = game_.objects.get(id);
            const auto* door = record ? dynamic_cast<const Door*>(record->game.get()) : nullptr;
            if (!door || !record->world_model || door->locked || !bot_swinging_door(*door))
                continue;
            bool usable = door->trigger && door->self_trigger && (door->player_activate || door->touch_activate);
            const auto offset = vector_subtract(record->state.m_Pos, record->world_model->origin);
            const auto low = vector_add(record->world_model->min, offset);
            const auto high = vector_add(record->world_model->max, offset);
            for (const auto& area : triggers)
            {
                if (usable)
                    break;
                const bool near = area.min.x <= high.x + 8 && area.max.x >= low.x - 8 && area.min.y <= high.y + 8 &&
                                  area.max.y >= low.y - 8 && area.min.z <= high.z + 8 && area.max.z >= low.z - 8;
                if (near)
                    for (const auto& slot : area.trigger->slots)
                        if (same(slot.target, record->state.m_Name) && same(slot.message, "TRIGGER"))
                            usable = true;
            }
            if (usable)
                doors.push_back(id);
        }
        return doors;
    }
    void ServerSession::add_bot_lifts()
    {
        bot_lifts_.clear();
        bot_lift_edges_.clear();
        bot_ladders_.clear();
        bot_ladder_edges_.clear();
        bot_doors_.clear();
        bot_bases_ = {};
        bot_bases_ready_ = false;
        bot_bases_retry_ = 0;
        auto& graph = bot_navigation_;
        if (graph.empty())
            return;
        // Usable doors were left out of the graph's obstacles: a bot opens them.
        bot_doors_ = bot_usable_doors();
        bot_doors += bot_doors_.size();
        const auto& agent = graph.agent();
        const float spacing = graph.spacing();
        // The node beside a footprint whose body stands at `top` (a lift stop's
        // walkable height): outside the footprint, within three cells of it (nodes
        // stop about a body short of a ledge edge, so a shaft rim can be bare).
        const auto beside = [&](const BotLift& lift, float top)
        {
            std::uint32_t best = UINT32_MAX;
            float best_distance = std::numeric_limits<float>::max();
            for (std::uint32_t i = 0; i < graph.nodes().size(); ++i)
            {
                const auto& p = graph.nodes()[i].position;
                if (std::abs(p.y - (top + agent.half.y)) > agent.step + 2)
                    continue;
                const float dx = std::max({lift.min.x - p.x, 0.f, p.x - lift.max.x});
                const float dz = std::max({lift.min.z - p.z, 0.f, p.z - lift.max.z});
                const float d = std::hypot(dx, dz);
                if (d > 0 && d <= spacing * 3 && d < best_distance)
                {
                    best_distance = d;
                    best = i;
                }
            }
            return best;
        };
        std::vector<BotLift> lifts;
        std::vector<NavigationLinkSpec> links;
        std::vector<std::uint32_t> path;
        for (const auto id : game_.objects.snapshot())
        {
            const auto* record = game_.objects.get(id);
            const auto* door = record ? dynamic_cast<const Door*>(record->game.get()) : nullptr;
            // Self-triggered by touch, unlocked, vertical, with its spawned trigger.
            const auto* trigger = door && door->trigger ? game_.objects.get(door->trigger) : nullptr;
            if (!door || !trigger || !record->world_model || !door->self_trigger || !door->touch_activate ||
                door->locked || std::abs(door->move_dir.y) < .9f || door->move_dist <= 0 || door->speed <= 0)
                continue;
            BotLift lift;
            lift.door = id;
            const bool rests_low = lift.rests_low = door->closed_pos.y < door->open_pos.y;
            lift.low = rests_low ? door->closed_pos : door->open_pos;
            lift.high = rests_low ? door->open_pos : door->closed_pos;
            // Shell points are in its authored frame: world = point + (position -
            // origin), as sweep_shape does. A vertical lift keeps its x/z offset.
            const auto& shape = *record->world_model;
            const auto offset = vector_subtract(record->state.m_Pos, shape.origin);
            lift.min = vector_add(shape.min, offset);
            lift.max = vector_add(shape.max, offset);
            lift.top_offset = shape.max.y - shape.origin.y;
            // The trigger box (Trigger: position +- dimensions) stays where the door
            // was authored. A rider standing on the lowered lift must touch it to be
            // carried up; a lift resting at the top must also come down for a body
            // touching its side at the bottom (a trigger reaching that height).
            const auto t_min = vector_subtract(trigger->state.m_Pos, trigger->dimensions);
            const auto t_max = vector_add(trigger->state.m_Pos, trigger->dimensions);
            const float low_top = lift.low.y + lift.top_offset;
            const DVector rider{(lift.min.x + lift.max.x) * .5f, low_top + agent.half.y, (lift.min.z + lift.max.z) * .5f};
            const auto touches = [&](DVector c)
            {
                return c.x + agent.half.x >= t_min.x && c.x - agent.half.x <= t_max.x && c.y + agent.half.y >= t_min.y &&
                       c.y - agent.half.y <= t_max.y && c.z + agent.half.z >= t_min.z && c.z - agent.half.z <= t_max.z;
            };
            const bool side = t_min.y <= low_top + 2 * agent.half.y && t_max.y >= low_top &&
                              (t_min.x < lift.min.x || t_max.x > lift.max.x || t_min.z < lift.min.z ||
                               t_max.z > lift.max.z);
            if (!touches(rider) || (!rests_low && !side))
                continue;
            // Opening uses speed, closing closing_speed (zero: speed). The ride up
            // opens a lift that rests low; calling one that rests high opens it down.
            const float closing = door->closing_speed > 0 ? door->closing_speed : door->speed;
            lift.ride_seconds = door->move_dist / (rests_low ? door->speed : closing);
            lift.call_seconds = door->move_dist / (rests_low ? closing : door->speed);
            lift.wait_seconds = door->wait_time;
            lift.from = beside(lift, low_top);
            lift.to = beside(lift, lift.high.y + lift.top_offset);
            // A top with no way back down would strand bots: no link then.
            if (lift.from == UINT32_MAX || lift.to == UINT32_MAX || !graph.route(lift.to, lift.from, path))
                continue;
            const auto& a = graph.nodes()[lift.from].position;
            const auto& b = graph.nodes()[lift.to].position;
            const float seconds = lift.call_seconds + lift.wait_seconds + lift.ride_seconds + 1;
            links.push_back({lift.from, lift.to, NavigationLink::Lift,
                             std::max(std::hypot(b.x - a.x, b.z - a.z) + 1, seconds * agent.run)});
            lifts.push_back(lift);
        }
        std::vector<BotLadder> ladders;
        const auto lift_links = links.size();
        add_bot_ladders(links, ladders);
        std::string error;
        if (!graph.add_links(links, error))
        {
            warnings_.push_back("Bot lifts and ladders unavailable: " + error);
            return;
        }
        for (std::size_t i = 0; i < lifts.size(); ++i)
            if (const auto* edge = graph.edge(lifts[i].from, lifts[i].to))
                bot_lift_edges_[std::uint32_t(edge - graph.edges().data())] = i;
        bot_lifts_ = std::move(lifts);
        bot_lift_links += bot_lifts_.size();
        // Ladder links join nodes no generated edge joins, so edge() finds them.
        for (std::size_t i = 0; i < ladders.size(); ++i)
            for (const auto& [from, to] : {std::pair{ladders[i].bottom, ladders[i].top},
                                            std::pair{ladders[i].top, ladders[i].bottom}})
                if (const auto* edge = graph.edge(from, to); edge && edge->kind == NavigationLink::Ladder)
                    bot_ladder_edges_[std::uint32_t(edge - graph.edges().data())] = i;
        bot_ladders_ = std::move(ladders);
        bot_ladder_links += links.size() - lift_links;
    }
    void ServerSession::add_bot_ladders(std::vector<NavigationLinkSpec>& links, std::vector<BotLadder>& ladders) const
    {
        // Ladders as a client sees them: the bot replica's visible CC_LADDER volumes,
        // posed in world space. The foot node is the lowest node by the volume (its body
        // centre within two cells of the footprint, its feet no lower than a step under
        // the volume), the top node the highest one (feet no higher than a step above
        // the volume). A ladder adds an up link, and a down link unless the top already
        // drops to the foot; none where the generated graph already climbs it.
        const auto& graph = bot_navigation_;
        const auto& agent = graph.agent();
        const float spacing = graph.spacing();
        const auto& nodes = graph.nodes();
        for (const auto& volume : bot_collision_.world().frame().objects)
        {
            if (!volume.environment || !volume.shape || volume.environment->code != CC_LADDER ||
                volume.environment->hidden)
                continue;
            const auto& shape = *volume.shape;
            BotLadder ladder{shape.min, shape.max};
            std::uint32_t bottom = UINT32_MAX, top = UINT32_MAX;
            float bottom_y = std::numeric_limits<float>::max(), top_y = std::numeric_limits<float>::lowest();
            float bottom_d = 0, top_d = 0;
            for (std::uint32_t i = 0; i < nodes.size(); ++i)
            {
                const auto& p = nodes[i].position;
                const float feet = p.y - agent.half.y;
                // A volume can start above the floor at its foot (ctf_deadcities: 27
                // units): a body whose centre is no lower than the volume still enters it.
                if (feet < shape.min.y - std::max(agent.step, agent.half.y) - 2 || feet > shape.max.y + agent.step + 2)
                    continue;
                const float dx = std::max({shape.min.x - p.x, 0.f, p.x - shape.max.x});
                const float dz = std::max({shape.min.z - p.z, 0.f, p.z - shape.max.z});
                const float d = std::hypot(dx, dz);
                if (d > spacing * 2)
                    continue;
                // Within two units of height, the nearer node wins.
                if (p.y < bottom_y - 2 || (p.y <= bottom_y + 2 && d < bottom_d))
                {
                    bottom = i;
                    bottom_y = p.y;
                    bottom_d = d;
                }
                if (p.y > top_y + 2 || (p.y >= top_y - 2 && d < top_d))
                {
                    top = i;
                    top_y = p.y;
                    top_d = d;
                }
            }
            // Two volumes of one ladder (bb_bloodarena splits some) give one link pair.
            if (bottom == UINT32_MAX || top == UINT32_MAX || top_y - bottom_y <= agent.step * 2 ||
                graph.edge(bottom, top) ||
                std::any_of(ladders.begin(), ladders.end(),
                            [&](const BotLadder& l) { return l.bottom == bottom && l.top == top; }))
                continue;
            // Running climb speed 400 (CMoveMgr m_fLadderVel), plus a second to get on and off.
            const auto& a = nodes[bottom].position;
            const auto& b = nodes[top].position;
            const float across = std::hypot(b.x - a.x, b.z - a.z);
            const float cost = std::max(across + 1, ((top_y - bottom_y) / 400 + 1) * agent.run + across);
            ladder.bottom = bottom;
            ladder.top = top;
            // The open floor over the volume: footprint samples (4 units apart, the
            // body centre close enough for its box to overlap the volume) where a body
            // standing at the top level can sink 10 units. Their centroid when it is
            // open too, else the open sample nearest the top node.
            {
                const float high = shape.max.y + agent.half.y + 2;
                const auto open = [&](float x, float z)
                {
                    ClientCollisionHit hit;
                    const ClientObjectId none{bot_collision_.world().frame().world, {}};
                    return bot_collision_.world().sweep(none, {x, high, z}, {x, high - 10, z}, agent.half, hit,
                                                        ObjectId{}, .01, StartOverlap::Leave) == CollisionQuery::Miss;
                };
                DVector sum{};
                float count = 0, nearest = std::numeric_limits<float>::max();
                for (float x = shape.min.x - agent.half.x + 1; x < shape.max.x + agent.half.x; x += 4)
                    for (float z = shape.min.z - agent.half.z + 1; z < shape.max.z + agent.half.z; z += 4)
                        if (open(x, z))
                        {
                            sum.x += x;
                            sum.z += z;
                            ++count;
                            if (const float d = std::hypot(x - b.x, z - b.z); d < nearest)
                            {
                                nearest = d;
                                ladder.entry = {x, high, z};
                            }
                        }
                ladder.open = count > 0;
                if (ladder.open && open(sum.x / count, sum.z / count))
                    ladder.entry = {sum.x / count, high, sum.z / count};
            }
            links.push_back({bottom, top, NavigationLink::Ladder, cost});
            if (!graph.edge(top, bottom))
                links.push_back({top, bottom, NavigationLink::Ladder, cost});
            ladders.push_back(ladder);
        }
    }
    bool ServerSession::refresh_bot_navigation()
    {
        // Generated once per collision revision, from the first ready standing
        // bot's setup (its body, the stair rule's step, its jump), on a worker
        // thread so a map start never stalls the 60 Hz tick. Bots stand until
        // the graph arrives; a failed build is reported once.
        const auto& primary = bot_collision_.world().frame().primary;
        if (!primary)
            return false;
        if (bot_navigation_job_.valid())
        {
            if (bot_navigation_job_.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
                return false;
            const auto job = bot_navigation_job_.get();
            bot_navigation_cache_loads += job->cache_loaded;
            bot_navigation_cache_writes += job->cache_written;
            if (!job->cache_error.empty())
            {
                ++bot_navigation_cache_failures;
                warnings_.push_back("Bot navigation cache: " + job->cache_error);
            }
            if (job->primary->revision() != primary->revision())
                bot_navigation_revision_ = 0; // A stale world: generate again below.
            else if (!job->built)
            {
                ++bot_navigation_failures;
                warnings_.push_back("Bot navigation unavailable: " + job->error);
                return false;
            }
            else
            {
                bot_navigation_ = std::move(job->graph);
                bot_static_scene_ = std::move(job->scene);
                bot_navigation_obstacles = bot_static_scene_.frame().objects.size();
                bot_blocked_edges_.clear();
                add_bot_lifts(); // Before the regions: a lift joins its bottom to its top.
                // Roam goals come from the bot's own strongly connected region (nodes
                // it can reach and come back from: drops are one-way); regions under
                // an eighth of the largest (or 64 nodes) are pits and islands a bot
                // walks out of.
                strong_bot_regions(bot_navigation_, bot_region_, bot_components_);
                std::size_t largest = 0;
                for (const auto& region : bot_components_)
                    largest = std::max(largest, region.size());
                bot_large_component_ = std::max<std::size_t>(std::min<std::size_t>(64, largest), largest / 8);
                bot_edge_checks_.clear();
                for (auto& bot : bots_)
                    bot->clear_route();
                ++bot_navigation_builds;
                return true;
            }
        }
        if (bot_navigation_revision_ == primary->revision())
            return !bot_navigation_.empty() && bot_navigation_.revision() == primary->revision();
        const Bot* source = nullptr;
        for (const auto& bot : bots_)
            if (bot->movement.ready() && !bot->movement.setup().crouched)
            {
                source = bot.get();
                break;
            }
        if (!source)
            return false;
        const auto& setup = source->movement.setup();
        auto job = std::make_shared<BotNavigationJob>();
        auto& agent = job->agent;
        // The larger of the setup, the predicted body and its replicated collider
        // (the server can grow it), plus half a unit, so graph clearances are never
        // tighter than the body that follows them. The stair rule uses the body.
        DVector body = source->movement.movement().body.dimensions;
        if (const auto* collider = bot_collision_.world().get(setup.owner.object))
            body = {std::max(body.x, collider->dimensions.x), std::max(body.y, collider->dimensions.y),
                    std::max(body.z, collider->dimensions.z)};
        agent.half = {std::max(setup.dimensions.x, body.x) + .5f, std::max(setup.dimensions.y, body.y) + .5f,
                      std::max(setup.dimensions.z, body.z) + .5f};
        agent.step = std::max(setup.dimensions.y, body.y) * .5f;
        // Jump and drop edges are flown with the CMoveMgr values: gravity, jump
        // impulse and the running land speed (move_speed * 1.5).
        const float gravity = std::abs(setup.gravity.y);
        agent.gravity = gravity;
        agent.jump_speed = setup.jump_speed;
        agent.run = setup.move_speed * 1.5f;
        agent.jump = gravity > 1 ? setup.jump_speed * setup.jump_speed / (2 * gravity) : 0;
        // Static obstacles: solid world models that are not containers, attached or
        // dynamic (fences, grates, detail brushes), in their pose at generation.
        // Usable doors are left out (a bot opens them on its way); other doors and
        // lifts count in their current pose; movers are left to runtime replans.
        job->primary = std::make_shared<CollisionWorld>(*primary);
        const auto& shared = bot_collision_.world();
        ClientCollisionFrame statics;
        statics.world = shared.frame().world;
        statics.sequence = 1;
        statics.primary = job->primary;
        const auto usable = bot_usable_doors();
        // Solid model props (CDestructableModel crates, barrels, gravestones) are
        // model bodies, dynamic in the replica: in a network game they only settle
        // or get destroyed, so non-pushable ones count in their pose at generation
        // (a destroyed one leaves a needless detour, cheaper than walking into a
        // live one). Their box top is a floor when a body fits on it.
        const float body_width = 2 * std::max(agent.half.x, agent.half.z);
        for (const auto& object : shared.frame().objects)
            if (object.type == OT_MODEL && !object.world_model && !object.container && !object.attached &&
                !object.pushable && (object.flags & FLAG_SOLID) && !object.shape)
                if (const auto* record = game_.objects.get(object.id);
                    record && dynamic_cast<const CDestructableModel*>(record->game.get()))
                {
                    statics.objects.push_back(object);
                    const auto& c = object.position;
                    const auto& d = object.dimensions;
                    if (2 * d.x < body_width || 2 * d.z < body_width)
                        continue;
                    const float y = c.y + d.y;
                    const DVector a{c.x - d.x, y, c.z - d.z}, b{c.x - d.x, y, c.z + d.z}, e{c.x + d.x, y, c.z + d.z},
                        f{c.x + d.x, y, c.z - d.z};
                    job->floors.push_back({a, b, e});
                    job->floors.push_back({a, e, f});
                }
        for (const auto& object : shared.frame().objects)
            if (object.world_model && !object.container && !object.volume_brush && !object.attached &&
                !object.dynamic && (object.flags & FLAG_SOLID))
            {
                if (std::find(usable.begin(), usable.end(), object.id) != usable.end())
                    continue;
                const auto* record = game_.objects.get(object.id);
                const auto* door = record ? dynamic_cast<const Door*>(record->game.get()) : nullptr;
                statics.objects.push_back(object);
                // Floors too (generator 2), except doors that move and sky objects
                // (cloud layers): the shape's triangles offset into world space as
                // sweep_shape does. The cache key covers their geometry and pose.
                // A floor must also be at least a body wide both ways: a box body can
                // rest on a fence or sign edge, but routes along one are not play.
                const auto& sky = game_.server.sky.registered;
                const float body = 2 * std::max(agent.half.x, agent.half.z);
                const bool moving_door =
                    door && (door->move_dist > 0 || dynamic_cast<const RotatingDoor*>(door) != nullptr);
                if (!object.shape || !record || moving_door ||
                    std::find(sky.begin(), sky.end(), object.id) != sky.end() ||
                    object.shape->max.x - object.shape->min.x < body ||
                    object.shape->max.z - object.shape->min.z < body)
                    continue;
                const auto offset = vector_subtract(object.position, object.shape->origin);
                for (const auto& t : object.shape->triangles)
                    job->floors.push_back(
                        {vector_add(t[0], offset), vector_add(t[1], offset), vector_add(t[2], offset)});
            }
        // The scene takes colliders in slot order (props were gathered first).
        std::sort(statics.objects.begin(), statics.objects.end(),
                  [](const ClientCollider& a, const ClientCollider& b) { return a.id.slot < b.id.slot; });
        if (bot_navigation_cache_)
        {
            std::filesystem::path user;
            std::string error;
            if (user_directory(user, error))
                job->cache = user / "cache" / "navigation";
            else
            {
                ++bot_navigation_cache_failures;
                warnings_.push_back("Bot navigation cache unavailable: " + error);
            }
        }
        bot_navigation_revision_ = primary->revision();
        bot_navigation_ = {};
        for (auto& bot : bots_)
            bot->clear_route();
        bot_navigation_job_ = std::async(std::launch::async, build_bot_navigation, std::move(job), std::move(statics));
        return false;
    }
    bool ServerSession::probe_bot_edge(const Bot& bot, std::uint32_t from, const NavigationEdge& edge)
    {
        // The real client movement flies the edge: a scratch scene holding the
        // primary world and a copy of the bot's own collider, and a NetworkMovement
        // fed the bot's setup at the start node. Its reports go nowhere.
        const auto& setup = bot.movement.setup();
        const auto& shared = bot_collision_.world();
        const auto* collider = shared.get(setup.owner.object);
        if (!collider || !shared.frame().primary)
            return true; // Not yet replicated: trust the generator.
        const auto& nodes = bot_navigation_.nodes();
        // Nodes are body centers of the graph agent; the probe body keeps their feet.
        const float lift = collider->dimensions.y - bot_navigation_.agent().half.y;
        auto a = nodes[from].position, b = nodes[edge.to].position;
        a.y += lift + .01f;
        b.y += lift;
        ClientCollisionWorld scene;
        ClientCollisionFrame frame;
        frame.world = setup.owner.world;
        frame.sequence = 1;
        frame.primary = shared.frame().primary;
        auto body = *collider;
        body.position = a;
        body.velocity = body.acceleration = {};
        // Colliders stay in ascending slot order, as ClientCollisionWorld requires.
        frame.objects = bot_static_scene_.frame().objects;
        frame.objects.insert(std::lower_bound(frame.objects.begin(), frame.objects.end(), body,
                                              [](const ClientCollider& x, const ClientCollider& y)
                                              { return x.id.slot < y.id.slot; }),
                             body);
        std::string error;
        if (!scene.begin(frame.world) || !scene.apply(std::move(frame), error))
            return false;
        NetworkMovement probe(scene);
        auto start = setup;
        start.position = a;
        // A body the real movement cannot even place there cannot use the edge.
        if (!probe.begin(bot.joined) || probe.receive(start, error) != NetworkMovement::Reception::Applied ||
            !probe.ready())
            return false;
        ++bot_edge_probes;
        const auto& agent = bot_navigation_.agent();
        const float near = std::max(12.f, agent.half.x);
        bool airborne = false;
        for (int frame_index = 0; frame_index < 150; ++frame_index)
        {
            const auto& now = probe.movement().body;
            MovementInput input;
            input.forward = input.run = std::hypot(b.x - now.position.x, b.z - now.position.z) > 2;
            input.jump = edge.kind == NavigationLink::Jump && !airborne && frame_index < 6;
            std::optional<Net::MovementReport> report;
            if (!probe.update(input, std::atan2(b.x - now.position.x, b.z - now.position.z), 0, NetworkInput::step,
                              true, false, false, report, error))
                return false;
            const auto& after = probe.movement().body;
            if (!after.standing)
            {
                airborne = true;
                continue;
            }
            if (airborne && after.position.y < b.y - agent.step - 2)
                return false;
            if (std::abs(after.position.y - b.y) <= agent.step + 2 && (airborne || edge.kind == NavigationLink::Walk) &&
                std::hypot(b.x - after.position.x, b.z - after.position.z) <= near * 2)
                return true;
        }
        return false;
    }
    std::uint32_t ServerSession::bot_start_node(const Bot& bot) const
    {
        // The closest node a body can walk to straight from where it stands: the
        // plain nearest one can stand behind a thin wall (bb_bridge's poster panel,
        // whose near side has no node within the window), and a route starting
        // there pushes into the wall for ever. Swept a step up so stairs are not
        // walls; at most eight candidates; none reachable keeps the nearest.
        const auto& graph = bot_navigation_;
        const auto& body = bot.movement.movement().body;
        // Held in a ladder volume (no node within a body height of a body halfway
        // up): the ladder's foot, which crouching reaches straight down.
        if (!body.standing)
            for (const auto& ladder : bot_ladders_)
                if (bot_inside_ladder(ladder, body.position, body.dimensions, 1))
                    return ladder.bottom;
        std::vector<std::uint32_t> candidates;
        graph.near(body.position, candidates);
        const auto& setup = bot.movement.setup();
        const ClientObjectId self{setup.owner.world, setup.owner.object};
        const DVector lift{0, graph.agent().step, 0};
        for (std::size_t i = 0; i < candidates.size() && i < 8; ++i)
        {
            ClientCollisionHit hit;
            if (bot_collision_.world().sweep(self, vector_add(body.position, lift),
                                             vector_add(graph.nodes()[candidates[i]].position, lift),
                                             body.dimensions, hit, ObjectId{}, .01,
                                             StartOverlap::Leave) == CollisionQuery::Miss)
                return candidates[i];
        }
        return graph.nearest(body.position);
    }
    void ServerSession::guard_bot_mines(Bot& bot, MovementInput& input)
    {
        // After every kind of steering (routes, direct walks, fights): within 280
        // units (3D) of a bomb the bot knows of (it detects within 225; a running bot
        // needs the margin to turn), movement toward it is turned away from it,
        // keeping the sideways part.
        const auto& body = bot.movement.movement().body;
        // CMoveMgr's frame: front (sin yaw, cos yaw), right (cos yaw, -sin yaw).
        const float f = float(input.forward) - float(input.backward), r = float(input.right) - float(input.left);
        DVector move{f * std::sin(bot.yaw) + r * std::cos(bot.yaw), 0, f * std::cos(bot.yaw) - r * std::sin(bot.yaw)};
        if (move.x == 0 && move.z == 0)
            return;
        bool turned = false;
        const bool careful = ticks_ < bot.mind.careful_until;
        const float reach = careful ? 235 : 280;
        bot.mind.each_mine(
            [&](DVector mine)
            {
                DVector toward{mine.x - body.position.x, 0, mine.z - body.position.z};
                const float apart = std::hypot(toward.x, toward.z), dy = mine.y - body.position.y;
                if (apart * apart + dy * dy >= reach * reach || apart < .001f)
                    return;
                toward = vector_scale(toward, 1 / apart);
                const float into = vector_dot(move, toward);
                if (into <= 0)
                    return;
                move = vector_subtract(move, vector_scale(toward, into + 1));
                turned = true;
            });
        if (careful)
            input.run = false;
        if (!turned)
        {
            bot.mind.guard_since = 0;
            return;
        }
        // Turned away for 45 ticks without getting 24 units further: the route or
        // goal leads past the bomb. For two seconds the bot walks, turning away
        // only just outside the detection radius, to slip past.
        if (!bot.mind.guard_since ||
            std::hypot(body.position.x - bot.mind.guard_from.x, body.position.z - bot.mind.guard_from.z) > 24)
        {
            bot.mind.guard_since = ticks_;
            bot.mind.guard_from = body.position;
        }
        else if (ticks_ > bot.mind.guard_since + 45)
        {
            bot.mind.careful_until = ticks_ + 120;
            bot.mind.guard_since = 0;
            ++bot_mine_passes;
        }
        const float length = std::hypot(move.x, move.z);
        if (length < .001f)
            return;
        const bool run = input.run;
        drive_bot(bot, vector_scale(move, 1 / length), input);
        input.run = run;
        ++bot_mine_dodges;
    }
    bool ServerSession::plan_bot_route(Bot& bot, std::uint32_t goal)
    {
        const auto& body = bot.movement.movement().body;
        const auto start = bot_start_node(bot);
        std::vector<std::uint32_t> path;
        // Bombs the bot knows of (its own and those it saw; detection radius 225):
        // edges into a node within 300 units of one are left out of this bot's
        // routes. A bot already that close avoids only nodes closer than itself,
        // so a route can still lead away.
        std::vector<std::uint32_t> mined;
        if (!bot.mind.mines.empty() || !bot.mind.seen_mines.empty())
        {
            const auto& nodes = bot_navigation_.nodes();
            std::vector<char> near(nodes.size());
            bool any = false;
            bot.mind.each_mine(
                [&](DVector at)
                {
                    const auto away = vector_subtract(body.position, at);
                    const float radius = std::min(300.f * 300.f, vector_dot(away, away));
                    for (std::size_t i = 0; i < nodes.size(); ++i)
                    {
                        const auto offset = vector_subtract(nodes[i].position, at);
                        if (vector_dot(offset, offset) < radius)
                            any = near[i] = 1;
                    }
                });
            const auto& edges = bot_navigation_.edges();
            for (std::uint32_t e = 0; any && e < edges.size(); ++e)
                if (near[edges[e].to])
                    mined.push_back(e);
        }
        // Jump and drop edges are proven once with the real movement before a
        // bot relies on them; a failed one is blocked and the route replanned.
        for (int attempt = 0;; ++attempt)
        {
            auto blocked = &bot_blocked_edges_;
            std::unordered_set<std::uint32_t> avoided;
            if (!mined.empty())
            {
                avoided = bot_blocked_edges_;
                avoided.insert(mined.begin(), mined.end());
                blocked = &avoided;
            }
            if (start == UINT32_MAX || attempt > 16 || !bot_navigation_.route(start, goal, path, blocked))
                return false;
            bool proven = true;
            for (std::size_t i = 1; i < path.size() && proven; ++i)
            {
                const auto* edge = bot_navigation_.edge(path[i - 1], path[i]);
                if (!edge || edge->kind == NavigationLink::Walk || edge->kind == NavigationLink::Lift ||
                    edge->kind == NavigationLink::Ladder)
                    continue;
                const auto index = std::uint32_t(edge - bot_navigation_.edges().data());
                auto checked = bot_edge_checks_.find(index);
                if (checked == bot_edge_checks_.end())
                    checked = bot_edge_checks_.emplace(index, probe_bot_edge(bot, path[i - 1], *edge)).first;
                if (!checked->second)
                {
                    proven = false;
                    ++bot_edge_rejections;
                    if (bot_blocked_edges_.insert(index).second)
                        ++bot_blocked_edges;
                }
            }
            if (proven)
                break;
        }
        // The start node is only the nearest one: a rail or a step can stand
        // between it and the body. Within a cell of it, a walk route steers
        // straight to the second node (the soak's unreachable-first-node stalls).
        const auto& first = bot_navigation_.nodes()[path[0]].position;
        const auto* leaving = path.size() > 1 ? bot_navigation_.edge(path[0], path[1]) : nullptr;
        const bool skip = leaving && leaving->kind == NavigationLink::Walk &&
                          std::hypot(first.x - body.position.x, first.z - body.position.z) <=
                              bot_navigation_.spacing() &&
                          std::abs(first.y - body.position.y) <= bot_navigation_.agent().step + 2;
        bot.route = std::move(path);
        bot.next = skip ? 1 : 0;
        bot.goal = goal;
        bot.progress_ticks = 0;
        bot.progress = std::numeric_limits<float>::max();
        ++bot_routes;
        return true;
    }
    void ServerSession::steer_bot(Bot& bot, MovementInput& input)
    {
        const auto& graph = bot_navigation_;
        if (graph.empty())
            return;
        const auto& body = bot.movement.movement().body;
        const auto& agent = graph.agent();
        // Off the graph: straight at a point by ordinary inputs, jumping when it
        // is higher than a step or when the body stops gaining on it.
        const auto walk_toward = [&](DVector target, std::uint64_t& stalled_since, float& best)
        {
            const float distance = std::hypot(target.x - body.position.x, target.z - body.position.z);
            bot.yaw = std::atan2(target.x - body.position.x, target.z - body.position.z);
            bot.pitch = 0;
            input.forward = input.run = true;
            if (distance < best - 4)
            {
                best = distance;
                stalled_since = ticks_;
            }
            if (body.standing && (target.y - body.position.y > agent.step || ticks_ - stalled_since > 30) &&
                ticks_ % 20 == 0)
            {
                input.jump = true;
                ++bot_jumps;
            }
        };
        if (bot.next >= bot.route.size())
        {
            bot.clear_route();
            // Collecting: the route ends at the node nearest the pickup, which can
            // stand short of it (a raised stand, a niche): walk the rest directly.
            if ((bot.mind.item || bot.mind.objective != BotObjective::None) && bot.mind.approach_until > ticks_)
            {
                std::uint64_t since = ticks_;
                float best = std::numeric_limits<float>::max();
                walk_toward(bot.mind.goal, since, best);
                return;
            }
            // Leaving an island or an off-graph spot, until on a large component.
            if (bot.escape != UINT32_MAX)
            {
                const auto here = graph.nearest(body.position);
                if (bot.mind.target || bot.mind.item || bot.mind.objective != BotObjective::None ||
                    ticks_ > bot.escape_since + 300 ||
                    (here != UINT32_MAX && bot_region_[here] == bot_region_[bot.escape]))
                    bot.escape = UINT32_MAX;
                else
                {
                    walk_toward(graph.nodes()[bot.escape].position, bot.escape_since, bot.escape_progress);
                    return;
                }
            }
            // Roam: a random node of the bot's own component, after a short pause.
            // The brain's own goals (an enemy, an item) come first.
            if (!bot.roam || bot.mind.target || bot.mind.item || bot.mind.objective != BotObjective::None ||
                ++bot.idle_ticks < 30)
                return;
            bot.idle_ticks = 0;
            const auto start = graph.nearest(body.position);
            const auto* own = start == UINT32_MAX ? nullptr : &bot_components_[bot_region_[start]];
            if (own && own->size() >= bot_large_component_)
            {
                for (int attempt = 0; attempt < 8; ++attempt)
                {
                    const auto goal = (*own)[bot.random() % own->size()];
                    if (goal != start && plan_bot_route(bot, goal))
                        break;
                }
                if (bot.next >= bot.route.size())
                    return;
            }
            else
            {
                // A pit or island: first a real route into a large region (a pit
                // can still drain through further drops).
                if (start != UINT32_MAX)
                    for (int attempt = 0; attempt < 4; ++attempt)
                    {
                        const auto goal = std::uint32_t(bot.random() % graph.nodes().size());
                        if (bot_components_[bot_region_[goal]].size() >= bot_large_component_ &&
                            plan_bot_route(bot, goal))
                            break;
                    }
                // Otherwise roam what can be reached from here (a bounded search
                // over the directed edges): a bot in a pit keeps moving and fighting.
                if (bot.next >= bot.route.size() && start != UINT32_MAX)
                {
                    std::vector<std::uint32_t> reachable{start};
                    std::unordered_set<std::uint32_t> seen{start};
                    for (std::size_t i = 0; i < reachable.size() && reachable.size() < 4096; ++i)
                    {
                        const auto& n = graph.nodes()[reachable[i]];
                        for (auto e = n.first; e < n.first + n.count; ++e)
                            if (!bot_blocked_edges_.contains(e) && seen.insert(graph.edges()[e].to).second)
                                reachable.push_back(graph.edges()[e].to);
                    }
                    for (int attempt = 0; attempt < 4 && reachable.size() > 1; ++attempt)
                        if (plan_bot_route(bot, reachable[1 + bot.random() % (reachable.size() - 1)]))
                            break;
                }
                if (bot.next >= bot.route.size())
                {
                    // No node at all, or a dead end (a mover or a ladder the generator
                    // has no edge for): walk toward one of the three nearest nodes of
                    // another region no higher than a jump, for at most five seconds
                    // without progress.
                    std::array<std::pair<float, std::uint32_t>, 3> best;
                    best.fill({std::numeric_limits<float>::max(), UINT32_MAX});
                    for (std::uint32_t i = 0; i < graph.nodes().size(); ++i)
                    {
                        const auto& n = graph.nodes()[i];
                        if ((start != UINT32_MAX && bot_region_[i] == bot_region_[start]) ||
                            n.position.y - body.position.y > agent.jump + agent.step)
                            continue;
                        const float score = std::hypot(n.position.x - body.position.x, n.position.z - body.position.z) +
                                            2 * std::abs(n.position.y - body.position.y);
                        if (score < best.back().first)
                        {
                            best.back() = {score, i};
                            std::sort(best.begin(), best.end());
                        }
                    }
                    const auto found = std::count_if(best.begin(), best.end(),
                                                     [](const auto& b) { return b.second != UINT32_MAX; });
                    if (!found)
                        return;
                    bot.escape = best[bot.random() % found].second;
                    bot.escape_since = ticks_;
                    bot.escape_progress = std::numeric_limits<float>::max();
                    ++bot_escapes;
                    return;
                }
            }
        }
        const auto& nodes = graph.nodes();
        const float reach = std::max(12.f, agent.half.x);
        // A node is reached at its own height: a body that fell below a ledge
        // node has not reached it, however close it is horizontally.
        while (bot.next < bot.route.size())
        {
            const auto& p = nodes[bot.route[bot.next]].position;
            if (std::hypot(p.x - body.position.x, p.z - body.position.z) > reach ||
                std::abs(p.y - body.position.y) > agent.step + 2)
                break;
            // The end of a ladder edge is reached standing: a body still held in the
            // volume (no gravity there) has not stepped off yet.
            if (bot.next)
                if (const auto* done = graph.edge(bot.route[bot.next - 1], bot.route[bot.next]);
                    done && done->kind == NavigationLink::Ladder)
                {
                    if (!body.standing)
                        break;
                    ++bot_ladder_climbs;
                }
            ++bot.next;
            bot.progress = std::numeric_limits<float>::max();
            bot.progress_ticks = 0;
        }
        if (bot.next >= bot.route.size())
        {
            ++bot_arrivals;
            bot.clear_route();
            return;
        }
        const auto target = nodes[bot.route[bot.next]].position;
        const float distance = std::hypot(target.x - body.position.x, target.z - body.position.z) +
                               std::abs(target.y - body.position.y);
        const auto* steered = bot.next ? graph.edge(bot.route[bot.next - 1], bot.route[bot.next]) : nullptr;
        if (steered && steered->kind == NavigationLink::Lift)
        {
            steer_bot_lift(bot, std::uint32_t(steered - graph.edges().data()), input);
            return;
        }
        bot.lift_since = 0;
        if (steered && steered->kind == NavigationLink::Ladder)
        {
            steer_bot_ladder(bot, std::uint32_t(steered - graph.edges().data()), input);
            return;
        }
        bot.ladder_since = 0;
        // A usable door across the way (routes pass doorways): after a third of a
        // second without progress, if the eye ray toward the node meets one within
        // the original 82-unit USE reach, send USE aimed along it, as a player
        // would; the original branch relays it through the door's own trigger. At
        // most four uses per route, three quarters of a second apart, each one
        // restarting the progress clock; a door that stays shut is then blocked
        // like any edge.
        if (!bot_doors_.empty() && bot.progress_ticks >= 20 && body.standing && bot.door_uses < 4 &&
            ticks_ >= bot.door_next && !bot.changing_level)
        {
            const auto& setup = bot.movement.setup();
            DVector eye = body.position;
            eye.y += setup.eye_level;
            const float dx = target.x - body.position.x, dz = target.z - body.position.z;
            const float length = std::hypot(dx, dz);
            ClientSegmentHit hit;
            const ClientObjectId self{setup.owner.world, setup.owner.object};
            if (length > .001f &&
                bot_collision_.world().intersect(eye, {eye.x + dx / length * 80, eye.y, eye.z + dz / length * 80},
                                                 self, hit) == SegmentResult::Hit &&
                std::find(bot_doors_.begin(), bot_doors_.end(), hit.object) != bot_doors_.end())
            {
                bot.commands.push_back({Net::CommandKind::Use, 0, {0, std::atan2(dx, dz)}});
                ++bot.door_uses;
                bot.door_next = ticks_ + 45;
                bot.progress_ticks = 0;
                ++bot_door_uses;
            }
        }
        // Stuck: no 4-unit gain toward the steered node in 1.5 s. The edge that
        // defeated the bot is blocked for every later plan in this world, then
        // the bot replans from where it stands; the third failure drops the goal.
        if (distance < bot.progress - 4)
        {
            bot.progress = distance;
            bot.progress_ticks = 0;
        }
        else if (++bot.progress_ticks > 90 && body.standing)
        {
            if (steered && bot_blocked_edges_.insert(std::uint32_t(steered - graph.edges().data())).second)
                ++bot_blocked_edges;
            const auto goal = bot.goal;
            const auto replans = bot.replans + 1;
            ++bot_replans;
            bot.clear_route();
            if (replans > 3 || !plan_bot_route(bot, goal))
            {
                ++bot_route_failures;
                return;
            }
            bot.replans = replans;
            return;
        }
        if (bot.mind.aiming || bot.intent.aim)
        {
            // The view follows an enemy: move along the route relative to it.
            const float length = std::hypot(target.x - body.position.x, target.z - body.position.z);
            if (length > .001f)
                drive_bot(bot, {(target.x - body.position.x) / length, 0, (target.z - body.position.z) / length},
                          input);
        }
        else
        {
            bot.yaw = std::atan2(target.x - body.position.x, target.z - body.position.z);
            bot.pitch = 0;
            input.forward = true;
            input.run = true;
        }
        // Held in a ladder volume off a ladder edge (a drop or walk edge passing
        // through one: no gravity there): descend with crouch or climb with jump
        // toward the node's height, as a player would.
        if (!body.standing)
            for (const auto& ladder : bot_ladders_)
                if (bot_inside_ladder(ladder, body.position, body.dimensions, 1))
                {
                    if (target.y < body.position.y - agent.step)
                    {
                        // Straight down: moving sideways in a shaft meets its rim,
                        // and the stair rule lifts the body back onto the floor.
                        input.crouch = true;
                        input.forward = input.backward = input.left = input.right = false;
                        input.mouse_forward = input.mouse_strafe = 0;
                    }
                    else if (target.y > body.position.y + agent.step)
                        input.jump = true;
                    break;
                }
        // A jump edge starts at the previous node: jump while grounded at its height.
        if (steered && steered->kind == NavigationLink::Jump && body.standing &&
            body.position.y >= nodes[bot.route[bot.next - 1]].position.y - agent.step - 2)
        {
            input.jump = true;
            ++bot_jumps;
        }
    }
    void ServerSession::steer_bot_lift(Bot& bot, std::uint32_t edge, MovementInput& input)
    {
        // A lift edge, by inputs only, from what a client sees of the lift (its
        // replicated pose): walk into it at the bottom (touching its trigger calls
        // it down), board it once it stands at the bottom stop, stand while it rises,
        // and step off toward the top node once it stands at the top stop. The
        // generic 1.5 s progress rule cannot apply while waiting; the edge is given
        // up after the lift's whole cycle plus six seconds instead.
        const auto& graph = bot_navigation_;
        const auto& agent = graph.agent();
        const auto& body = bot.movement.movement().body;
        const auto found = bot_lift_edges_.find(edge);
        const auto* object = found == bot_lift_edges_.end() ? nullptr : bot_world_.get(bot_lifts_[found->second].door);
        if (!bot.lift_since)
        {
            bot.lift_since = ticks_;
            bot.lift_rode = false;
        }
        const auto give_up = [&]
        {
            ++bot_lift_failures;
            if (bot_blocked_edges_.insert(edge).second)
                ++bot_blocked_edges;
            const auto goal = bot.goal;
            const auto replans = bot.replans + 1;
            ++bot_replans;
            bot.clear_route();
            if (replans > 3 || !plan_bot_route(bot, goal))
            {
                ++bot_route_failures;
                return;
            }
            bot.replans = replans;
        };
        if (!object)
        {
            give_up();
            return;
        }
        const auto& lift = bot_lifts_[found->second];
        const float cycle = lift.call_seconds + lift.wait_seconds + lift.ride_seconds;
        if (ticks_ - bot.lift_since > std::uint64_t((2 * cycle + 6) * 60))
        {
            give_up();
            return;
        }
        const auto head = [&](DVector target, bool move)
        {
            const float dx = target.x - body.position.x, dz = target.z - body.position.z;
            const float length = std::hypot(dx, dz);
            if (bot.mind.aiming || bot.intent.aim)
            {
                if (move && length > .001f)
                    drive_bot(bot, {dx / length, 0, dz / length}, input);
                return;
            }
            if (length > .001f)
                bot.yaw = std::atan2(dx, dz);
            bot.pitch = 0;
            input.forward = input.run = move;
        };
        const float y = object->pose.position.y;
        const bool at_high = std::abs(y - lift.high.y) < 1;
        const float top = y + lift.top_offset;
        const DVector center{(lift.min.x + lift.max.x) * .5f, top + agent.half.y, (lift.min.z + lift.max.z) * .5f};
        const auto& exit = graph.nodes()[lift.to].position;
        const bool over = body.position.x > lift.min.x + 1 && body.position.x < lift.max.x - 1 &&
                          body.position.z > lift.min.z + 1 && body.position.z < lift.max.z - 1;
        // Riding: over the footprint at the lift's top height. A body carried by a
        // moving lift is not reported standing, so standing is not required.
        const bool on = over && std::abs(body.position.y - center.y) <= agent.step + 2;
        if (on)
        {
            if (at_high && !bot.lift_rode)
            {
                bot.lift_rode = true;
                ++bot_lift_rides;
            }
            // Ride until the top stop, then walk off to the top node.
            head(at_high ? exit : center, at_high);
            return;
        }
        // Off the lift at the top level already: on to the top node.
        if (body.position.y > lift.high.y + lift.top_offset + agent.half.y - agent.step - 2)
        {
            head(exit, true);
            return;
        }
        // At the bottom: onto the lift once it stands at the bottom stop. A lift
        // resting at the top is called down by walking into its side (touching its
        // trigger); one resting at the bottom is away with another rider, so wait
        // beside it: its shaft is open until it returns.
        // Boardable while its top is within half a step above the bottom stop: a
        // trigger spanning the shaft starts the lift the moment a body comes near,
        // and a walker steps onto it as it begins to rise, as a player does.
        const bool at_low = y - lift.low.y > -1 && y - lift.low.y < agent.step * .5f;
        if (at_low || !lift.rests_low)
            head(center, true);
        else
            head(graph.nodes()[lift.from].position,
                 std::hypot(graph.nodes()[lift.from].position.x - body.position.x,
                            graph.nodes()[lift.from].position.z - body.position.z) > 8);
    }
    void ServerSession::steer_bot_ladder(Bot& bot, std::uint32_t edge, MovementInput& input)
    {
        // A ladder edge by inputs only (CMoveMgr: no gravity in the volume, jump
        // climbs, crouch descends when not on the ground). Up: walk into the volume
        // toward its middle, hold jump until the body stands within half a step of the
        // top node's height, then walk to the top node, still holding jump while in
        // the volume, so it steps onto the ledge. Down: walk into the volume from the
        // top and hold crouch while off the ground until the body is within a step of
        // the foot node's height, then walk to it. The generic progress rule cannot
        // follow a climb; the edge is given up after its rise at 200 units a second
        // (half the running ladder speed) plus three seconds instead.
        const auto& graph = bot_navigation_;
        const auto& agent = graph.agent();
        const auto& body = bot.movement.movement().body;
        if (!bot.ladder_since)
            bot.ladder_since = ticks_;
        const auto found = bot_ladder_edges_.find(edge);
        const auto* ladder = found == bot_ladder_edges_.end() ? nullptr : &bot_ladders_[found->second];
        const auto& goal = graph.nodes()[graph.edges()[edge].to].position;
        const float rise = ladder ? std::abs(graph.nodes()[ladder->top].position.y -
                                             graph.nodes()[ladder->bottom].position.y)
                                  : 0;
        if (!ladder || ticks_ - bot.ladder_since > std::uint64_t((rise / 200 + 3) * 60))
        {
            ++bot_ladder_failures;
            if (bot_blocked_edges_.insert(edge).second)
                ++bot_blocked_edges;
            const auto target = bot.goal;
            const auto replans = bot.replans + 1;
            ++bot_replans;
            bot.clear_route();
            if (replans > 3 || !plan_bot_route(bot, target))
            {
                ++bot_route_failures;
                return;
            }
            bot.replans = replans;
            return;
        }
        const auto head = [&](DVector target)
        {
            const float dx = target.x - body.position.x, dz = target.z - body.position.z;
            const float length = std::hypot(dx, dz);
            if (bot.mind.aiming || bot.intent.aim)
            {
                if (length > .001f)
                    drive_bot(bot, {dx / length, 0, dz / length}, input);
                return;
            }
            if (length > .001f)
                bot.yaw = std::atan2(dx, dz);
            bot.pitch = 0;
            input.forward = input.run = length > .001f;
        };
        const bool inside = bot_inside_ladder(*ladder, body.position, body.dimensions);
        const DVector middle{(ladder->min.x + ladder->max.x) * .5f, body.position.y,
                             (ladder->min.z + ladder->max.z) * .5f};
        if (graph.edges()[edge].to == ladder->top)
        {
            const bool high = body.position.y >= goal.y - agent.step * .5f;
            head(high ? goal : middle);
            input.jump = inside;
            return;
        }
        if (body.position.y <= goal.y + agent.step)
        {
            head(goal);
            return;
        }
        // Still on the top floor: to the open floor over the volume, walking the
        // last 24 units so the body settles over a shaft barely wider than itself.
        if (body.standing && ladder->open && !inside)
        {
            head(ladder->entry);
            if (std::hypot(ladder->entry.x - body.position.x, ladder->entry.z - body.position.z) < 24)
                input.run = false;
            return;
        }
        // Held in the volume (with a unit of slack: a body whose feet hover a fraction
        // above its top, as in bb_dustbowl's shaft, is held there without gravity):
        // straight down with crouch. Moving sideways in a shaft meets its rim, and
        // the stair rule lifts the body back onto the floor.
        if (!body.standing && bot_inside_ladder(*ladder, body.position, body.dimensions, 1))
        {
            input.crouch = true;
            return;
        }
        head(middle);
    }
    bool ServerSession::join_bot(Bot& bot, std::string& error)
    {
        bot.reset();
        Net::Joined joined;
        if (!join(bot.profile, joined, error))
            return false;
        if (!bot.movement.begin(joined))
        {
            leave(joined.player);
            error = "Bot movement cannot bind its admitted player";
            return false;
        }
        // Like a peer entering its baseline: currently playing voices, then
        // every later sound start and end.
        if (!begin_audio(joined.player, error))
        {
            leave(joined.player);
            return false;
        }
        bot.joined = joined;
        return true;
    }
    bool ServerSession::spawn_bot(std::string& error, std::uint64_t* player)
    {
        error.clear();
        const auto capacity = std::min<std::size_t>(bot_capacity_, Net::max_players);
        if (!started_ || !network_game_type(mode_) || players_.size() >= capacity)
        {
            error = "No multiplayer slot is available for a bot";
            return false;
        }
        // The lowest free profile, so a bot that returns after an eviction keeps
        // its name (and its own draw sequence).
        std::uint64_t index = 0;
        while (index < Net::max_players &&
               std::any_of(bots_.begin(), bots_.end(),
                           [&](const auto& b)
                           { return b->profile.name == bot_profile(index, bot_characters_).name; }))
            ++index;
        auto bot = std::make_unique<Bot>(bot_collision_.world());
        bot->random.seed(std::uint32_t(index + 1));
        bot->profile = bot_profile(index, bot_characters_);
        if (const auto& loadout = bot_loadouts_[bot->profile.character])
            Net::apply_loadout(bot->profile, *loadout);
        if (!join_bot(*bot, error))
            return false;
        if (player)
            *player = bot->joined.player;
        bots_.push_back(std::move(bot));
        return true;
    }
    bool ServerSession::add_bot(std::string& error, std::uint64_t* player)
    {
        if (!spawn_bot(error, player))
            return false;
        bot_target_ = std::min<std::size_t>(std::max(bot_target_, bots_.size()), MultiplayerRules::bot_limit);
        return true;
    }
    bool ServerSession::remove_bot(std::string& error)
    {
        if (!evict_bot(error))
            return false;
        bot_target_ = bots_.size(); // An explicit removal lowers the kept count.
        return true;
    }
    bool ServerSession::evict_bot(std::string& error)
    {
        error.clear();
        if (bots_.empty())
        {
            error = "No bot to remove";
            return false;
        }
        const auto player = bots_.back()->joined.player;
        if (player && !leave(player))
        {
            error = "Bot departure failed";
            return false;
        }
        bots_.pop_back();
        return true;
    }
    void ServerSession::refill_bots()
    {
        // Bots evicted for a joining human return once a slot is free again, at
        // most one per second, up to the kept count.
        if (bots_.size() >= bot_target_ || ticks_ < bot_refill_tick_ ||
            players_.size() >= std::min<std::size_t>(bot_capacity_, Net::max_players) || changing_level())
            return;
        bot_refill_tick_ = ticks_ + 60;
        std::string error;
        if (spawn_bot(error))
            ++bot_refills;
        else
            warnings_.push_back("Bot could not return: " + error);
    }
    bool ServerSession::rejoin_bots()
    {
        // Rotation removed every player with the old world. Bots return at once;
        // one that cannot is dropped with a warning, like a peer that times out.
        for (std::size_t i = 0; i < bots_.size();)
        {
            std::string error;
            if (players_.size() < Net::max_players && join_bot(*bots_[i], error))
            {
                ++i;
                continue;
            }
            warnings_.push_back("Bot " + bots_[i]->profile.name + " could not rejoin: " + error);
            ++bot_failures;
            bots_.erase(bots_.begin() + std::ptrdiff_t(i));
        }
        return true;
    }
    bool ServerSession::refresh_bot_collision(std::string& error)
    {
        bool fresh = false;
        if (bot_collision_world_ != world_id_)
        {
            if (!bot_world_.begin(world_id_) || !bot_collision_.begin(world_id_, game_.world, error))
            {
                if (error.empty())
                    error = "Bot collision replica cannot begin the server world";
                return false;
            }
            bot_collision_world_ = world_id_;
            fresh = true;
        }
        // Remote clients receive snapshots every third tick; bots see the
        // same cadence (a newly spawned body is at most three ticks late).
        if (!fresh && ticks_ < bot_collision_tick_ + 3)
            return true;
        ClientWorldFrame frame;
        frame.world = world_id_;
        frame.sequence = ++bot_collision_sequence_;
        if (!capture_client_objects(game_, frame, error, true) || !bot_world_.apply(std::move(frame), error) ||
            !bot_collision_.receive(bot_world_, error))
        {
            if (error.empty())
                error = "Bot collision replica capture failed";
            return false;
        }
        bot_collision_tick_ = ticks_;
        ++bot_collision_frames;
        return true;
    }
    bool ServerSession::run_bots(std::string& error)
    {
        error.clear();
        if (!game_.objects.busy())
            refill_bots();
        if (bots_.empty())
            return true;
        if (game_.objects.busy())
        {
            error = "Bots run only at a simulation boundary";
            return false;
        }
        if (!refresh_bot_collision(error))
            return false;
        refresh_bot_navigation();
        for (std::size_t i = 0; i < bots_.size();)
        {
            auto& bot = *bots_[i];
            std::string failure;
            if (run_bot(bot, failure))
            {
                ++i;
                continue;
            }
            // Isolate the failing bot, as the endpoint removes a failing peer.
            ++bot_failures;
            std::string where;
            if (bot.movement.ready())
            {
                const auto& body = bot.movement.movement().body;
                where = " at " + std::to_string(body.position.x) + ',' + std::to_string(body.position.y) + ',' +
                        std::to_string(body.position.z) + " size " + std::to_string(body.dimensions.x) + 'x' +
                        std::to_string(body.dimensions.y) + (body.standing ? " standing" : " air") + " velocity " +
                        std::to_string(body.velocity.x) + ',' + std::to_string(body.velocity.y) + ',' +
                        std::to_string(body.velocity.z) + " holds " + std::to_string(bot.movement.prediction_holds);
                if (const auto* server = game_.objects.get(bot.movement.setup().owner.object))
                    where += "; server at " + std::to_string(server->state.m_Pos.x) + ',' +
                             std::to_string(server->state.m_Pos.y) + ',' + std::to_string(server->state.m_Pos.z) +
                             " size " + std::to_string(server->dimensions.x) + 'x' +
                             std::to_string(server->dimensions.y);
            }
            warnings_.push_back("Bot " + bot.profile.name + " removed: " +
                                (failure.empty() ? std::string("client failure") : failure) + where);
            if (bot.joined.player && !leave(bot.joined.player))
            {
                error = "Failed bot departure failed";
                return false;
            }
            bots_.erase(bots_.begin() + std::ptrdiff_t(i));
        }
        return true;
    }
    bool ServerSession::run_bot(Bot& bot, std::string& error)
    {
        const auto id = bot.joined.player;
        // ServerNetwork order: private state waits for the original first update.
        if (awaiting_first_update(id))
            return true;
        Net::MovementSetup setup;
        if (!movement_setup(id, setup, error))
            return false;
        if (setup.sequence != bot.setup_seen)
        {
            bot.setup = setup;
            bot.setup_seen = setup.sequence;
        }
        if (bot.impulse_force != setup.owner.force_revision)
        {
            bot.impulse_force = setup.owner.force_revision;
            bot.impulse_cursor = 0;
        }
        std::vector<Net::MovementImpulse> impulses;
        if (!movement_impulses(id, bot.impulse_cursor, impulses, error))
            return false;
        for (const auto& impulse : impulses)
        {
            if (bot.impulses.size() >= Net::movement_impulse_limit)
            {
                error = "Bot impulse backlog is full";
                return false;
            }
            bot.impulses.push_back(impulse);
            bot.impulse_cursor = impulse.sequence;
        }
        Net::WeaponLoadout current;
        std::vector<Net::PrivateEvent> events;
        std::vector<Net::CommandAck> acks;
        if (!weapon_loadout(id, current, error) || !take_private_events(id, events, error) ||
            !take_command_acks(id, acks))
        {
            if (error.empty())
                error = "Bot private state is unavailable";
            return false;
        }
        for (const auto& event : events)
        {
            if (const auto* loadout = std::get_if<Net::WeaponLoadout>(&event.value))
            {
                bot.loadout = *loadout;
                bot.loadout_sequence = event.sequence;
            }
            else if (const auto* aim = std::get_if<PlayerRotation>(&event.value))
            {
                bot.pitch = aim->pitch;
                bot.yaw = aim->yaw;
            }
            else if (const auto* roster = std::get_if<Net::PlayerRoster>(&event.value))
            {
                bot.mind.roster = roster->players;
                bot.mind.mode = roster->mode;
            }
            else if (const auto* stats = std::get_if<PlayerStats>(&event.value))
                bot.mind.stats = *stats;
            else if (const auto* items = std::get_if<InventoryItems>(&event.value))
            {
                // SMSG_ITEMCHANGED shows the items around the cursor: the bot
                // keeps the charges each shown type last had.
                for (const auto* view : {&items->current, &items->previous, &items->next})
                    if (*view && (*view)->type < bot.mind.items.size())
                        bot.mind.items[(*view)->type] = (*view)->charges;
            }
            else if (std::holds_alternative<Net::LevelChanging>(event.value))
                bot.changing_level = true;
        }
        // The audio stream a network client plays: every sound start the
        // server broadcasts, with its emitter and position (hearing, B5).
        std::vector<Net::AudioEvent> audio;
        if (!take_audio_events(id, audio, error))
            return false;
        hear_bot(bot, audio);
        for (const auto& ack : acks)
        {
            bot.command_acknowledged = std::max(bot.command_acknowledged, ack.sequence);
            // A refused item selection: the bot does not hold it (or ran).
            if (ack.sequence == bot.item_command && !ack.applied && bot.item_type < bot.mind.items.size())
            {
                bot.mind.items[bot.item_type] = 0;
                if (bot.mind.toss == bot.item_type)
                    bot.mind.toss = 0;
                ++bot_item_refusals;
            }
        }
        // The receiving order of a NetworkClient pump: ACK, setup, impulses.
        std::optional<Net::MovementAck> ack;
        if (!movement_ack(id, ack))
        {
            error = "Bot movement acknowledgement is unavailable";
            return false;
        }
        if (ack && ack->sequence != bot.ack_seen)
        {
            if (bot.movement.receive(*ack, error) == NetworkMovement::Reception::Refused)
                return false;
            bot.ack_seen = ack->sequence;
        }
        if (bot.setup)
        {
            const auto result = bot.movement.receive(*bot.setup, error);
            if (result == NetworkMovement::Reception::Refused)
                return false;
            if (result != NetworkMovement::Reception::Deferred)
                bot.setup.reset();
        }
        while (!bot.impulses.empty())
        {
            const auto result = bot.movement.receive(bot.impulses.front(), error);
            if (result == NetworkMovement::Reception::Refused)
                return false;
            if (result == NetworkMovement::Reception::Deferred)
                break;
            bot.impulses.pop_front();
        }
        if (!bot.movement.ready())
            return true;
        const auto& owner = bot.movement.setup().owner;
        const bool commands = !bot.changing_level && !changing_level();
        // Respawn: the client's USE on a dead player (original multiplayer).
        if (bot.loadout && !bot.loadout->alive)
            ++bot.dead_ticks;
        else if (bot.loadout)
        {
            if (bot.dead_ticks)
                ++bot_respawns;
            bot.dead_ticks = 0;
        }
        if (commands && bot.dead_ticks >= bot_respawn_ticks && bot.dead_ticks % 60 == 0 && bot.commands.empty())
        {
            bot.commands.push_back({Net::CommandKind::Use, 0, {bot.pitch, bot.yaw}});
            ++bot_respawn_requests;
        }
        if (bot.intent.aim)
        {
            bot.pitch = bot.intent.aim->pitch;
            bot.yaw = bot.intent.aim->yaw;
        }
        auto input = commands ? bot.intent.input : MovementInput{};
        bool primary = commands && bot.intent.primary, alternate = commands && bot.intent.alternate;
        if (commands && bot.loadout && bot.loadout->alive)
        {
            // Autonomous bots think (B3) before following their route (B2).
            if (bot.roam && !bot_navigation_.empty())
            {
                const auto started = std::chrono::steady_clock::now();
                think_bot(bot, input, primary, alternate);
                bot_think_seconds += std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();
            }
            steer_bot(bot, input);
            guard_bot_mines(bot, input);
            if (ticks_ <= bot.mind.walk_until)
                input.run = false; // Walking for an item command (use_bot_items).
        }
        else
        {
            bot.clear_route();
            bot.mind.target = bot.mind.item = {};
            bot.mind.objective = BotObjective::None;
            bot.mind.approach_until = 0;
            bot.escape = UINT32_MAX;
            bot.mind.visible = bot.mind.chasing = bot.mind.aiming = false;
            bot.mind.empty_until.fill(0); // A respawn restores the inventory.
            // Death removes the items (original DoDeath) and Respawn the remote
            // charges; laid proximity bombs stay in the world.
            bot.mind.items.fill(0);
            bot.mind.toss = 0;
            bot.mind.toss_release = bot.mind.heal_at = 0;
            bot.mind.charges.clear();
        }
        const auto holds = bot.movement.prediction_holds;
        std::optional<Net::MovementReport> report;
        if (!bot.movement.update(input, bot.yaw, bot.pitch, NetworkInput::step, commands, primary || alternate, false,
                                 report, error))
            return false;
        bot_prediction_holds += bot.movement.prediction_holds - holds;
        // NetworkClient order: weapon frame, then the movement report. Frames
        // run only for a loadout of the current force, inside the ACK window.
        if (!bot.changing_level && bot.loadout && bot.loadout->force_revision == owner.force_revision)
        {
            std::optional<Net::WeaponFrameAck> fired;
            if (!weapon_frame_ack(id, fired))
            {
                error = "Bot weapon acknowledgement is unavailable";
                return false;
            }
            const auto acknowledged = fired ? fired->sequence : 0;
            if (bot.weapon_frames == UINT64_MAX)
            {
                error = "Bot weapon frame sequence exhausted";
                return false;
            }
            if (bot.weapon_frames - acknowledged < Net::weapon_frame_queue_limit)
            {
                const Net::WeaponFrame frame{owner, bot.weapon_frames + 1, bot.loadout_sequence,
                                             {bot.pitch, bot.yaw}, primary, alternate};
                if (queue_weapon_frame(id, frame) != CommandResult::Queued)
                {
                    error = "Bot weapon frame refused";
                    return false;
                }
                ++bot.weapon_frames;
                ++bot_weapon_frames;
            }
        }
        if (report)
        {
            const auto result = queue_movement(id, *report);
            if (result == MoveResult::Invalid)
            {
                error = "Bot movement report refused";
                return false;
            }
            if (result == MoveResult::Queued)
                ++bot_reports;
        }
        while (commands && !bot.commands.empty() && bot.command_sequence != UINT64_MAX &&
               bot.command_sequence - bot.command_acknowledged < Net::command_queue_limit)
        {
            const Net::PlayerCommand command{owner, bot.command_sequence + 1, bot.commands.front()};
            const auto result = queue_command(id, command);
            if (result == CommandResult::Invalid)
            {
                error = "Bot player command refused";
                return false;
            }
            ++bot.command_sequence;
            if (command.action.kind == Net::CommandKind::Item)
            {
                bot.item_command = command.sequence;
                bot.item_type = command.action.argument;
            }
            bot.commands.pop_front();
            ++bot_commands;
        }
        return true;
    }
} // namespace OpenBlood2
