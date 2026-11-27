#include "debugserver/jobqueue.hpp"

#include <vector>

namespace debugserver
{

bool JobQueue::submit(Job job, bool is_scan, std::chrono::milliseconds timeout, nlohmann::json &out, std::string &error)
{
    error.clear();

    auto entry     = std::make_shared<Entry>();
    entry->job     = std::move(job);
    entry->is_scan = is_scan;

    std::unique_lock<std::mutex> lock(mutex_);
    if (stopping_)
    {
        error = "debug server is shutting down";
        return false;
    }
    queue_.push_back(entry);

    const bool finished = waiters_.wait_for(lock, timeout, [&] { return entry->done || stopping_; });

    if (entry->done)
    {
        out = std::move(entry->result);
        return true;
    }

    // Mark it abandoned so a drain that reaches it later discards it instead of
    // running it against a game state the caller is no longer waiting on.
    entry->abandoned = true;
    error            = finished ? "debug server is shutting down" : kTimeoutMessage;
    return false;
}

std::size_t JobQueue::drain(std::size_t max_jobs, std::size_t max_scans)
{
    std::vector<std::shared_ptr<Entry>> to_run;
    std::size_t scans = 0;

    {
        std::lock_guard<std::mutex> lock(mutex_);
        for (auto it = queue_.begin(); it != queue_.end() && to_run.size() < max_jobs;)
        {
            auto &entry = *it;
            if (entry->abandoned)
            {
                it = queue_.erase(it);
                continue;
            }
            if (entry->is_scan && scans >= max_scans)
            {
                // Leave it for a later frame rather than blowing the budget.
                ++it;
                continue;
            }
            if (entry->is_scan)
                ++scans;
            to_run.push_back(entry);
            it = queue_.erase(it);
        }
    }

    // Jobs run outside the lock: a signature scan can take tens of
    // milliseconds, and holding the mutex would stall the socket thread.
    for (auto &entry : to_run)
    {
        nlohmann::json result = entry->job();
        std::lock_guard<std::mutex> lock(mutex_);
        entry->result = std::move(result);
        entry->done   = true;
    }

    if (!to_run.empty())
        waiters_.notify_all();

    return to_run.size();
}

void JobQueue::shutdown()
{
    {
        std::lock_guard<std::mutex> lock(mutex_);
        stopping_ = true;
        for (auto &entry : queue_)
            entry->abandoned = true;
        queue_.clear();
    }
    waiters_.notify_all();
}

} // namespace debugserver
