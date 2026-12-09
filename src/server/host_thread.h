#pragma once
#include "server/clock.h"
#include "server/network.h"
#include "server/session.h"
#include <atomic>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace OpenBlood2
{
    // The playable host's server on its own thread: the same loop as the
    // dedicated server (ServerClock ticks, then one network pump), so the host's
    // frame no longer carries the simulation and its bots. The session and network
    // are touched only by this thread while it runs, except through the members
    // below; its client still joins through ENet like any other.
    class HostThread
    {
      public:
        HostThread(ServerSession& session, ServerNetwork& network) : session_(session), network_(network) {}
        ~HostThread();
        HostThread(const HostThread&) = delete;
        HostThread& operator=(const HostThread&) = delete;
        void start();
        // Stops and joins the thread; afterwards the caller owns the session and
        // network again. False when the loop had failed (error is its reason).
        bool stop(std::string& error);
        // The loop's first failure, if any; the loop has then ended.
        bool failed(std::string& error) const;
        // Published after every loop iteration, for the host's menu.
        struct Status
        {
            std::size_t players = 0, bots = 0;
            unsigned mode = 0;
        };
        Status status() const
        {
            return {players_.load(), bots_.load(), mode_.load()};
        }
        // Applied on the thread before its next ticks; refusals arrive as messages.
        void request_bot_change(bool add);
        // Bot refusals and session warnings, in order, for the host's log.
        std::vector<std::string> take_messages();
        // Ticks run and milliseconds spent in ticks and pumps since the last call.
        void take_cost(std::uint64_t& ticks, double& milliseconds);
        // Runs f with the session and network while the thread is between
        // iterations (diagnostics only: it holds the loop up).
        template <class F> void inspect(F&& f)
        {
            std::lock_guard lock(mutex_);
            f(session_, network_, clock_);
        }
        const ServerClock& clock() const
        {
            return clock_; // Only once stopped.
        }

      private:
        void run();
        ServerSession& session_;
        ServerNetwork& network_;
        ServerClock clock_;
        std::thread thread_;
        // Held for each iteration's ticks and pump.
        mutable std::mutex mutex_;
        std::atomic<bool> stop_{false}, failed_{false};
        std::atomic<std::size_t> players_{0}, bots_{0};
        std::atomic<unsigned> mode_{0};
        // Guarded by mutex_.
        std::string error_;
        std::vector<int> bot_changes_; // +1 add, -1 remove.
        std::vector<std::string> messages_;
        std::uint64_t cost_ticks_ = 0;
        double cost_ms_ = 0;
    };
} // namespace OpenBlood2
