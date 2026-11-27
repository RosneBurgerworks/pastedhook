#include "debugserver/memory.hpp"

#include <cerrno>
#include <cstring>
#include <sys/uio.h>
#include <unistd.h>

namespace debugserver
{

ReadResult read_memory(std::uintptr_t addr, std::size_t len, std::vector<std::uint8_t> &out)
{
    ReadResult result;
    out.clear();

    if (len == 0)
    {
        result.error = "length must be greater than zero";
        return result;
    }
    if (len > kMaxReadBytes)
    {
        result.error = "length " + std::to_string(len) + " exceeds the " + std::to_string(kMaxReadBytes) + " byte cap";
        return result;
    }
    if (addr == 0)
    {
        result.error = "refusing to read from a null address";
        return result;
    }

    std::vector<std::uint8_t> buffer(len);

    struct iovec local
    {
        buffer.data(), len
    };
    struct iovec remote
    {
        reinterpret_cast<void *>(addr), len
    };

    const ssize_t got = process_vm_readv(getpid(), &local, 1, &remote, 1, 0);
    if (got < 0)
    {
        result.error = std::string("unreadable at 0x") + [&] {
            char tmp[32];
            std::snprintf(tmp, sizeof(tmp), "%lx", static_cast<unsigned long>(addr));
            return std::string(tmp);
        }() + ": " + std::strerror(errno);
        return result;
    }

    result.bytes_valid = static_cast<std::size_t>(got);
    if (static_cast<std::size_t>(got) != len)
    {
        // Never hand back a short buffer as a success: a wrong answer must not
        // be able to look like a short one.
        result.error = "short read: only " + std::to_string(got) + " of " + std::to_string(len) + " bytes readable";
        return result;
    }

    out = std::move(buffer);
    result.ok = true;
    return result;
}

} // namespace debugserver
