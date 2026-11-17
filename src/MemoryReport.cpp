/*
 * MemoryReport.cpp
 *
 * Reports the game process's memory use. Textmode has no ProcStatus panel, and the
 * memory-reduction work in hooks/nographics.cpp cannot be judged without a number, so this is
 * available in every build as a command and as an optional periodic log line.
 */

#include "common.hpp"

#include <cstdio>
#include <fstream>
#include <string>

namespace memory_report
{
// Seconds between automatic reports; 0 leaves it to the command only
static settings::Int interval{ "debug.memory-report", "0" };

static std::string format_kb(long kb)
{
    char out[32];
    if (kb >= 1024 * 1024)
        std::snprintf(out, sizeof(out), "%.2f GB", double(kb) / (1024.0 * 1024.0));
    else
        std::snprintf(out, sizeof(out), "%.1f MB", double(kb) / 1024.0);
    return out;
}

// /proc/self/status is rebuilt by the kernel on each open, so this is always current
static void Report(const char *reason)
{
    std::ifstream status("/proc/self/status");
    if (!status.is_open())
    {
        logging::Info("memory: cannot open /proc/self/status");
        return;
    }

    long resident = -1, peak_resident = -1, virt = -1, peak_virt = -1;
    int threads = -1;
    std::string line;
    while (std::getline(status, line))
    {
        const auto colon = line.find(':');
        if (colon == std::string::npos)
            continue;
        const std::string key = line.substr(0, colon);
        long value            = 0;
        if (std::sscanf(line.c_str() + colon + 1, "%ld", &value) != 1)
            continue;
        if (key == "VmRSS")
            resident = value;
        else if (key == "VmHWM")
            peak_resident = value;
        else if (key == "VmSize")
            virt = value;
        else if (key == "VmPeak")
            peak_virt = value;
        else if (key == "Threads")
            threads = int(value);
    }

    if (resident < 0)
    {
        logging::Info("memory: no VmRSS in /proc/self/status");
        return;
    }

    // Resident is the number that matters; peak tells you what a level load cost even if it
    // has since been released back.
    logging::Info("memory%s%s: resident %s (peak %s), virtual %s (peak %s), threads %d", reason ? " " : "", reason ? reason : "", format_kb(resident).c_str(), peak_resident >= 0 ? format_kb(peak_resident).c_str() : "?", virt >= 0 ? format_kb(virt).c_str() : "?", peak_virt >= 0 ? format_kb(peak_virt).c_str() : "?", threads);
}

static CatCommand report("memory_report", "Log the process's current memory use", []() { Report(nullptr); });

static InitRoutine init(
    []()
    {
        EC::Register(
            EC::CreateMove,
            []()
            {
                const int seconds = *interval;
                if (seconds <= 0)
                    return;
                static Timer timer{};
                if (timer.test_and_set(unsigned(seconds) * 1000u))
                    Report("(periodic)");
            },
            "memory_report", EC::very_late);
        // A level load is where the allocation actually happens, so mark both sides of it
        EC::Register(
            EC::LevelInit, []() { if (*interval > 0) Report("(level init)"); }, "memory_report_levelinit", EC::very_late);
    });
} // namespace memory_report
