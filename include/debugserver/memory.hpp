#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace debugserver
{

// Largest read a single request may ask for.
constexpr std::size_t kMaxReadBytes = 4096;

struct ReadResult
{
    bool ok{ false };
    std::size_t bytes_valid{ 0 };
    std::string error{};
};

// Copies `len` bytes from our own address space at `addr` into `out`.
//
// This goes through process_vm_readv rather than dereferencing the address,
// because an unmapped or protected page then yields EFAULT instead of faulting
// and killing the host process. protection_at() is deliberately NOT used as the
// guard: it caches /proc/self/maps and only re-reads on a total miss, so an
// address in a region that has since been unmapped still reports PROT_READ.
//
// A short read is reported as an error naming how many bytes were valid; `out`
// is never left holding a truncated result that could pass for a success.
ReadResult read_memory(std::uintptr_t addr, std::size_t len, std::vector<std::uint8_t> &out);

} // namespace debugserver
