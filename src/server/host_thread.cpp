#include "server/host_thread.h"
#include <chrono>

namespace OpenBlood2
{
    HostThread::~HostThread()
    {
        std::string error;
        stop(error);
    }
    void HostThread::start()
    {
        if (thread_.joinable())
            return;
        stop_ = false;
        players_ = session_.player_count();
        bots_ = session_.bot_count();
        mode_ = session_.mode();
        thread_ = std::thread([this] { run(); });
    }
    bool HostThread::stop(std::string& error)
    {
        stop_ = true;
        if (thread_.joinable())
            thread_.join();
        return !failed(error);
    }
    bool HostThread::failed(std::string& error) const
    {
        if (!failed_)
            return false;
        std::lock_guard lock(mutex_);
        error = error_;
        return true;
    }
    void HostThread::request_bot_change(bool add)
    {
        std::lock_guard lock(mutex_);
        bot_changes_.push_back(add ? 1 : -1);
    }
    std::vector<std::string> HostThread::take_messages()
    {
        std::lock_guard lock(mutex_);
        return std::exchange(messages_, {});
    }
    void HostThread::take_cost(std::uint64_t& ticks, double& milliseconds)
    {
        std::lock_guard lock(mutex_);
        ticks = std::exchange(cost_ticks_, 0);
        milliseconds = std::exchange(cost_ms_, 0.);
    }
    void HostThread::run()
    {
        using Clock = std::chrono::steady_clock;
        auto previous = Clock::now();
        while (!stop_)
        {
            {
                std::lock_guard lock(mutex_);
                const auto now = Clock::now();
                unsigned ticks = 0;
                std::string error;
                const auto fail = [&](std::string reason)
                {
                    error_ = std::move(reason);
                    failed_ = true;
                };
                if (!clock_.advance(std::chrono::duration<double>(now - previous).count(), ticks))
                {
                    fail("Invalid host clock");
                    return;
                }
                previous = now;
                // Between network pumps, as the inline host did: no step is running.
                for (const int change : std::exchange(bot_changes_, {}))
                    if (!(change > 0 ? session_.add_bot(error) : session_.remove_bot(error)))
                        messages_.push_back("Bot change refused: " + error);
                for (unsigned i = 0; i < ticks; ++i)
                    if (!session_.tick(error))
                    {
                        fail(error);
                        return;
                    }
                if (!network_.pump(now, error))
                {
                    fail(error);
                    return;
                }
                for (auto& warning : session_.take_warnings())
                    messages_.push_back(std::move(warning));
                session_.take_chat(); // The host reads chat in its own client.
                players_ = session_.player_count();
                bots_ = session_.bot_count();
                mode_ = session_.mode();
                cost_ticks_ += ticks;
                cost_ms_ += std::chrono::duration<double, std::milli>(Clock::now() - now).count();
            }
            // As the dedicated server: the clock catches up whatever the sleep took.
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
    }
} // namespace OpenBlood2
