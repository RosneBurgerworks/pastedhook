#pragma once

#include <atomic>
#include <cstddef>
#include <functional>
#include <string>
#include <thread>

#include "debugserver/jobqueue.hpp"
#include "debugserver/protocol.hpp"

namespace debugserver
{

constexpr std::size_t kJobsPerFrame  = 8;
constexpr std::size_t kScansPerFrame = 1;
constexpr int kRequestTimeoutMs      = 2000;

// Owns the unix socket and the worker thread.
//
// The dispatch callback is injected rather than hard-wired so the transport can
// be built and tested with no game attached.
class Server
{
public:
    using Dispatch = std::function<nlohmann::json(const Request &)>;

    ~Server();

    bool start(Dispatch dispatch);
    // Called from the game thread once per frame.
    std::size_t drain();
    void stop();

    const std::string &socket_path() const
    {
        return socket_path_;
    }
    bool running() const
    {
        return running_.load();
    }
    const std::string &last_error() const
    {
        return last_error_;
    }

private:
    void worker();
    void serve(int client_fd);

    Dispatch dispatch_{};
    JobQueue queue_{};
    std::thread thread_{};
    std::atomic<bool> running_{ false };
    int listen_fd_{ -1 };
    std::string socket_path_{};
    std::string last_error_{};
};

// Path this process would use. Exposed so tooling can predict it.
std::string default_socket_path();

} // namespace debugserver
