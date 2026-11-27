#pragma once

#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <string>

#include "debugserver/protocol.hpp" // includes json.hpp with the VGUI `null` macro handled

namespace debugserver
{

// Message a timed-out request gets back. It names the likely cause, because in
// a graphics build EC::Paint only runs while isHackActive(), so a disabled hack
// or a loading screen means nothing drains. It must read as a diagnosis rather
// than present as a hang.
inline constexpr const char *kTimeoutMessage = "game thread not servicing requests - hack enabled and in a map?";

// Hands work from the socket thread to the game thread.
//
// submit() blocks the caller until the game thread runs the job or the timeout
// expires. drain() runs on the game thread and never blocks on the client.
class JobQueue
{
public:
    using Job = std::function<nlohmann::json()>;

    // Returns false on timeout or shutdown, with `error` set.
    bool submit(Job job, bool is_scan, std::chrono::milliseconds timeout, nlohmann::json &out, std::string &error);

    // Runs at most `max_jobs` jobs, of which at most `max_scans` may be scans
    // (a signature scan costs tens of milliseconds). Returns how many ran.
    std::size_t drain(std::size_t max_jobs, std::size_t max_scans);

    // Wakes every waiter so the worker thread can be joined.
    void shutdown();

private:
    struct Entry
    {
        Job job;
        bool is_scan{ false };
        bool done{ false };
        bool abandoned{ false };
        nlohmann::json result;
    };

    std::mutex mutex_;
    std::condition_variable waiters_;
    std::deque<std::shared_ptr<Entry>> queue_;
    bool stopping_{ false };
};

} // namespace debugserver
