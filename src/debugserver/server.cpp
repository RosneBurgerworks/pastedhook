#include "debugserver/server.hpp"

#include <cerrno>
#include <csignal>
#include <cstdlib>
#include <cstring>
#include <poll.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

namespace debugserver
{

namespace
{
constexpr int kPollIntervalMs = 200;

bool send_all(int fd, const std::string &data)
{
    std::size_t sent = 0;
    while (sent < data.size())
    {
        // MSG_NOSIGNAL: a client that vanishes mid-reply must not raise
        // SIGPIPE, whose default action would terminate the game.
        const ssize_t n = ::send(fd, data.data() + sent, data.size() - sent, MSG_NOSIGNAL);
        if (n <= 0)
            return false;
        sent += static_cast<std::size_t>(n);
    }
    return true;
}

// A path left behind by a crashed process refuses connections; a live one
// accepts. That distinguishes stale from in-use without a lock file.
bool socket_is_stale(const std::string &path)
{
    const int fd = ::socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0)
        return false;
    sockaddr_un addr{};
    addr.sun_family = AF_UNIX;
    std::strncpy(addr.sun_path, path.c_str(), sizeof(addr.sun_path) - 1);
    const bool connected = ::connect(fd, reinterpret_cast<sockaddr *>(&addr), sizeof(addr)) == 0;
    ::close(fd);
    return !connected;
}
} // namespace

std::string default_socket_path()
{
    // Always /tmp, deliberately, even though $XDG_RUNTIME_DIR is the
    // conventional home for a socket like this.
    //
    // The game runs inside the Steam Linux Runtime container. Its
    // $XDG_RUNTIME_DIR is the same path string as the host's, /run/user/<uid>,
    // but a different mount: a socket created there is invisible outside the
    // container, which makes it useless to the tooling this exists to serve.
    // /tmp is bind-mounted from the host (same inode in both namespaces), which
    // is also why the cathook log in /tmp is readable from outside.
    return "/tmp/pastedhook-debug-" + std::to_string(::getuid()) + "-" + std::to_string(::getpid()) + ".sock";
}

Server::~Server()
{
    stop();
}

bool Server::start(Dispatch dispatch)
{
    if (running_.load())
        return true;

    // Belt and braces alongside MSG_NOSIGNAL: nothing about a disconnecting
    // debug client should be able to kill the host process.
    std::signal(SIGPIPE, SIG_IGN);

    dispatch_    = std::move(dispatch);
    socket_path_ = default_socket_path();

    if (::access(socket_path_.c_str(), F_OK) == 0)
    {
        if (!socket_is_stale(socket_path_))
        {
            last_error_ = "another process is already serving " + socket_path_;
            return false;
        }
        ::unlink(socket_path_.c_str());
    }

    listen_fd_ = ::socket(AF_UNIX, SOCK_STREAM, 0);
    if (listen_fd_ < 0)
    {
        last_error_ = std::string("socket(): ") + std::strerror(errno);
        return false;
    }

    sockaddr_un addr{};
    addr.sun_family = AF_UNIX;
    std::strncpy(addr.sun_path, socket_path_.c_str(), sizeof(addr.sun_path) - 1);

    const mode_t previous = ::umask(0177); // results in 0600
    const bool bound      = ::bind(listen_fd_, reinterpret_cast<sockaddr *>(&addr), sizeof(addr)) == 0;
    ::umask(previous);

    if (!bound)
    {
        last_error_ = std::string("bind(): ") + std::strerror(errno);
        ::close(listen_fd_);
        listen_fd_ = -1;
        return false;
    }
    ::chmod(socket_path_.c_str(), S_IRUSR | S_IWUSR);

    if (::listen(listen_fd_, 1) != 0)
    {
        last_error_ = std::string("listen(): ") + std::strerror(errno);
        ::close(listen_fd_);
        listen_fd_ = -1;
        ::unlink(socket_path_.c_str());
        return false;
    }

    running_.store(true);
    thread_ = std::thread(&Server::worker, this);
    return true;
}

std::size_t Server::drain()
{
    return queue_.drain(kJobsPerFrame, kScansPerFrame);
}

void Server::stop()
{
    if (!running_.exchange(false))
        return;

    queue_.shutdown();
    if (thread_.joinable())
        thread_.join();

    if (listen_fd_ >= 0)
    {
        ::close(listen_fd_);
        listen_fd_ = -1;
    }
    if (!socket_path_.empty())
        ::unlink(socket_path_.c_str());
}

void Server::worker()
{
    while (running_.load())
    {
        pollfd pfd{ listen_fd_, POLLIN, 0 };
        const int ready = ::poll(&pfd, 1, kPollIntervalMs);
        if (ready <= 0)
            continue;

        const int client = ::accept(listen_fd_, nullptr, nullptr);
        if (client < 0)
            continue;
        serve(client);
        ::close(client);
    }
}

void Server::serve(int client_fd)
{
    std::string buffer;

    while (running_.load())
    {
        pollfd pfd{ client_fd, POLLIN, 0 };
        const int ready = ::poll(&pfd, 1, kPollIntervalMs);
        if (ready < 0)
            return;
        if (ready == 0)
            continue;

        char chunk[4096];
        const ssize_t n = ::recv(client_fd, chunk, sizeof(chunk), 0);
        if (n <= 0)
            return; // peer closed, or an error we treat the same way

        buffer.append(chunk, static_cast<std::size_t>(n));

        if (buffer.size() > kMaxLineBytes)
        {
            // A peer that never sends a newline must not grow this unbounded.
            send_all(client_fd, reply_error(0, "request line exceeds " + std::to_string(kMaxLineBytes) + " bytes"));
            return;
        }

        std::size_t newline;
        while ((newline = buffer.find('\n')) != std::string::npos)
        {
            const std::string line = buffer.substr(0, newline);
            buffer.erase(0, newline + 1);
            if (line.empty())
                continue;

            Request request;
            std::string error;
            if (!parse_request(line, request, error))
            {
                if (!send_all(client_fd, reply_error(0, error)))
                    return;
                continue;
            }

            // Pattern scans are metered separately: a full sweep of client.so's
            // executable pages costs tens of milliseconds.
            const bool is_scan = request.method == "find_pattern";

            nlohmann::json result;
            std::string job_error;
            const bool ok = queue_.submit([this, request] { return dispatch_(request); }, is_scan,
                                          std::chrono::milliseconds(kRequestTimeoutMs), result, job_error);

            // dispatch returns an envelope: {"result": ...} on success or
            // {"error": ...} on failure. Unwrap it rather than nesting a second
            // "result" inside the reply, and surface a method-level failure as
            // ok:false so a client can detect it from the protocol alone.
            std::string reply;
            if (!ok)
                reply = reply_error(request.id, job_error);
            else if (result.contains("error"))
                reply = reply_error(request.id, result["error"].get<std::string>());
            else if (result.contains("result"))
                reply = reply_ok(request.id, result["result"]);
            else
                reply = reply_ok(request.id, result);
            if (!send_all(client_fd, reply))
                return;
        }
    }
}

} // namespace debugserver
