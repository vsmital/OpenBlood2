#include "client/network_world.h"
#include <algorithm>
#include <cmath>

namespace OpenBlood2
{
    NetworkWorldReceiver::StateResult NetworkWorldReceiver::receive(const Net::WorldState& state, std::string& error)
    {
        const auto result = stage(state, error);
        if (result == StateResult::Applied && !commit(error))
            return StateResult::Refused;
        return result;
    }
    NetworkWorldReceiver::StateResult NetworkWorldReceiver::stage(const Net::WorldState& state, std::string& error)
    {
        error.clear();
        if (!Net::valid_state(state))
        {
            error = "Invalid network pose packet";
            return StateResult::Refused;
        }
        if (!membership_sequence_ || state.world != world_.frame().world || state.membership != membership_sequence_ ||
            state.sequence < membership_sequence_ || state.time < membership_time_)
            return StateResult::Ignored;
        std::vector<const Net::ObjectMotion*> accepted;
        for (const auto& motion : state.objects)
        {
            const auto* object = world_.get(motion.id);
            if (!object || object->pose_revision != motion.pose_revision || motion.id.slot >= histories_.size())
                continue;
            // The newest of the committed history and anything already staged.
            const auto& history = histories_[motion.id.slot];
            const auto staged = pending_.find(motion.id.slot);
            const auto sequence = staged != pending_.end() ? staged->second.sequence : history.sequence;
            const bool sampled = staged != pending_.end() || !history.samples.empty();
            const double last = staged != pending_.end() ? staged->second.time
                                : history.samples.empty() ? 0
                                                          : history.samples.back().time;
            if (history.generation != motion.id.generation || sequence >= state.sequence ||
                (sampled && last > state.time))
                continue;
            if ((object->model && motion.animation.animation >= object->model->animations.size()) ||
                (object->sprite && motion.sprite_track.has_frame && !object->sprite->frames.empty() &&
                 motion.sprite_track.frame >= object->sprite->frames.size()))
            {
                error = "Network playback is outside the admitted asset";
                return StateResult::Refused;
            }
            accepted.push_back(&motion);
        }
        if (accepted.empty())
            return StateResult::Ignored;
        // Staged, not applied: a burst of pose packets (seven objects each) becomes
        // one committed frame. Every check above ran against the committed world,
        // which motions do not change (identity, pose revision and assets stay).
        // Interpolation history is staged as well and advances only when the commit
        // succeeds, so a refused frame changes nothing.
        for (const auto* motion : accepted)
        {
            pending_[motion->id.slot] = {*motion, state.sequence, state.time};
            pending_history_.push_back({motion->id.slot, state.sequence, state.time, *motion});
        }
        pending_time_ = std::max(pending_time_, state.time);
        return StateResult::Applied;
    }
    bool NetworkWorldReceiver::commit(std::string& error)
    {
        error.clear();
        if (pending_.empty())
            return true;
        const auto pending = std::move(pending_);
        const auto history_updates = std::move(pending_history_);
        const auto time = pending_time_;
        pending_.clear();
        pending_history_.clear();
        pending_time_ = 0;
        auto frame = world_.frame();
        ++frame.sequence;
        frame.time = std::max(frame.time, time);
        auto object = frame.objects.begin();
        for (const auto& [slot, staged] : pending)
        {
            object = std::lower_bound(object, frame.objects.end(), slot,
                                      [](const auto& o, auto s) { return o.id.slot < s; });
            // Membership only changes through receive(WorldUpdate), which commits
            // first, so every staged object is still present.
            if (object == frame.objects.end() || object->id != staged.motion.id)
            {
                error = "Staged network pose lost its object";
                return false;
            }
            Net::apply_motion(staged.motion, *object);
        }
        auto candidate = world_;
        if (!candidate.apply(std::move(frame), error))
            return false;
        if (collision_.active() && !collision_.receive(candidate, error))
            return false;
        world_ = std::move(candidate);
        // History in arrival order, exactly as each packet used to apply it.
        for (const auto& update : history_updates)
        {
            auto& history = histories_[update.slot];
            history.sequence = update.sequence;
            if (!history.samples.empty() && history.samples.back().time == update.time)
                history.samples.back() = {update.time, update.motion};
            else
            {
                if (history.samples.size() == 8)
                    history.samples.erase(history.samples.begin());
                history.samples.push_back({update.time, update.motion});
            }
        }
        return true;
    }
    namespace
    {
        DVector mix(DVector a, DVector b, float t)
        {
            return {a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t};
        }
        DRotation mix(DRotation a, DRotation b, float t)
        {
            const double dot = double(a.m_Spin) * b.m_Spin + double(a.m_Vec.x) * b.m_Vec.x +
                               double(a.m_Vec.y) * b.m_Vec.y + double(a.m_Vec.z) * b.m_Vec.z;
            if (dot < 0)
            {
                b.m_Vec = {-b.m_Vec.x, -b.m_Vec.y, -b.m_Vec.z};
                b.m_Spin = -b.m_Spin;
            }
            DRotation q{mix(a.m_Vec, b.m_Vec, t), a.m_Spin + (b.m_Spin - a.m_Spin) * t};
            const auto norm = float(std::sqrt(double(q.m_Spin) * q.m_Spin + double(q.m_Vec.x) * q.m_Vec.x +
                                              double(q.m_Vec.y) * q.m_Vec.y + double(q.m_Vec.z) * q.m_Vec.z));
            q.m_Vec = {q.m_Vec.x / norm, q.m_Vec.y / norm, q.m_Vec.z / norm};
            q.m_Spin /= norm;
            return q;
        }
    } // namespace
    bool NetworkWorldReceiver::sample(double time, ObjectId predicted, ClientWorld& out, std::string& error) const
    {
        error.clear();
        if (!membership_sequence_ || !std::isfinite(time) || time < 0 || time > 1e12)
        {
            error = "Invalid interpolation clock/world";
            return false;
        }
        auto frame = world_.frame();
        frame.time = time; // Presentation clock only; authoritative reception time remains untouched.
        for (auto& object : frame.objects)
        {
            if (object.id == predicted || (predicted && object.parent == predicted) ||
                object.id.slot >= histories_.size())
                continue;
            const auto& history = histories_[object.id.slot];
            if (history.generation != object.id.generation || history.samples.empty())
                continue;
            const auto& samples = history.samples;
            const auto upper = std::upper_bound(samples.begin(), samples.end(), time,
                                                [](double t, const Sample& s) { return t < s.time; });
            if (upper == samples.begin())
                Net::apply_motion(samples.front().motion, object);
            else if (upper == samples.end())
                Net::apply_motion(samples.back().motion, object);
            else
            {
                const auto& a = *(upper - 1);
                const auto& b = *upper;
                const auto t = float((time - a.time) / (b.time - a.time));
                auto value = a.motion;
                value.pose.position = mix(a.motion.pose.position, b.motion.pose.position, t);
                value.pose.rotation = mix(a.motion.pose.rotation, b.motion.pose.rotation, t);
                value.scale = mix(a.motion.scale, b.motion.scale, t);
                value.color = mix(a.motion.color, b.motion.color, t);
                value.alpha = a.motion.alpha + (b.motion.alpha - a.motion.alpha) * t;
                if (a.motion.animation.animation == b.motion.animation.animation &&
                    a.motion.animation.revision == b.motion.animation.revision &&
                    b.motion.animation.time >= a.motion.animation.time)
                    value.animation.time += (b.motion.animation.time - a.motion.animation.time) * t;
                Net::apply_motion(value, object);
            }
        }
        ClientWorld sampled;
        if (!sampled.begin(frame.world) || !sampled.apply(std::move(frame), error))
            return false;
        out = std::move(sampled);
        return true;
    }
} // namespace OpenBlood2
