/*
 * MemoryReport.cpp
 *
 * Reports the game process's memory use. Textmode has no ProcStatus panel, and the
 * memory-reduction work in hooks/nographics.cpp cannot be judged without a number, so this is
 * available in every build as a command and as an optional periodic log line.
 */

#include "common.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <dirent.h>
#include <dlfcn.h>
#include <fstream>
#include <string>
#include <unistd.h>
#include <unordered_map>
#include <vector>

namespace memory_report
{
// Seconds between automatic reports; 0 leaves it to the command only
static settings::Int interval{ "debug.memory-report", "0" };
static settings::Boolean periodic_breakdown{ "debug.memory-report.breakdown", "false" };

using mi_process_info_t = void (*)(size_t *, size_t *, size_t *, size_t *, size_t *, size_t *, size_t *, size_t *);
using mi_collect_t      = void (*)(bool);

static mi_process_info_t allocator_info()
{
    static auto fn = reinterpret_cast<mi_process_info_t>(dlsym(RTLD_DEFAULT, "mi_process_info"));
    return fn;
}

static mi_collect_t allocator_collect()
{
    static auto fn = reinterpret_cast<mi_collect_t>(dlsym(RTLD_DEFAULT, "mi_collect"));
    return fn;
}

static long resident_kb()
{
    std::ifstream status("/proc/self/status");
    std::string line;
    while (std::getline(status, line))
    {
        long value = 0;
        if (!line.compare(0, 6, "VmRSS:") && std::sscanf(line.c_str() + 6, "%ld", &value) == 1)
            return value;
    }
    return -1;
}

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

    if (auto info = allocator_info())
    {
        size_t commit = 0, peak_commit = 0;
        info(nullptr, nullptr, nullptr, nullptr, nullptr, &commit, &peak_commit, nullptr);
        const auto signed_commit = static_cast<int64_t>(commit);
        logging::Info("memory: allocator committed %s (peak %s)", signed_commit >= 0 ? format_kb(long(signed_commit / 1024)).c_str() : "n/a", format_kb(long(peak_commit / 1024)).c_str());
    }
}

struct MappingUsage
{
    long rss  = 0;
    long anon = 0;
    long swap = 0;
    int regions = 0;
};

struct AnonRegion
{
    unsigned long size_kb = 0;
    long rss              = 0;
    std::string perms;
};

static bool parse_mapping_header(const std::string &line, unsigned long &size_kb, std::string &perms, std::string &name)
{
    const auto space = line.find(' ');
    if (space == std::string::npos || space < 3)
        return false;
    bool dash = false;
    for (std::size_t i = 0; i < space; ++i)
    {
        if (line[i] == '-' && !dash)
            dash = true;
        else if (!std::isxdigit(static_cast<unsigned char>(line[i])))
            return false;
    }
    if (!dash)
        return false;

    unsigned long start = 0, end = 0, offset = 0, inode = 0;
    unsigned major = 0, minor = 0;
    char perm_buf[8]{};
    int consumed = 0;
    if (std::sscanf(line.c_str(), "%lx-%lx %7s %lx %x:%x %lu %n", &start, &end, perm_buf, &offset, &major, &minor, &inode, &consumed) < 7)
        return false;
    size_kb = end > start ? (end - start) / 1024 : 0;
    perms   = perm_buf;

    std::string path = consumed > 0 && std::size_t(consumed) <= line.size() ? line.substr(consumed) : std::string();
    while (!path.empty() && std::isspace(static_cast<unsigned char>(path.back())))
        path.pop_back();
    const std::string deleted = " (deleted)";
    if (path.size() > deleted.size() && !path.compare(path.size() - deleted.size(), deleted.size(), deleted))
        path.erase(path.size() - deleted.size());

    if (path.empty())
        name = "[anon]";
    else if (path[0] == '[')
        name = path;
    else
    {
        const auto slash = path.rfind('/');
        name             = slash == std::string::npos ? path : path.substr(slash + 1);
    }
    return true;
}

static void Breakdown()
{
    std::ifstream smaps("/proc/self/smaps");
    if (!smaps.is_open())
    {
        logging::Info("memory breakdown: cannot open /proc/self/smaps");
        return;
    }

    std::unordered_map<std::string, MappingUsage> usage;
    std::vector<AnonRegion> anon_regions;
    MappingUsage *current = nullptr;
    AnonRegion *current_anon = nullptr;
    long total_rss = 0, total_anon = 0, total_swap = 0, file_rss = 0;
    bool current_is_file = false;

    std::string line;
    while (std::getline(smaps, line))
    {
        unsigned long size_kb = 0;
        std::string perms, name;
        if (parse_mapping_header(line, size_kb, perms, name))
        {
            current = &usage[name];
            current->regions++;
            current_is_file = name[0] != '[';
            current_anon    = nullptr;
            if (name == "[anon]" || name == "[heap]")
            {
                anon_regions.push_back(AnonRegion{ size_kb, 0, perms });
                current_anon = &anon_regions.back();
            }
            continue;
        }
        if (!current)
            continue;

        long value = 0;
        if (!line.compare(0, 4, "Rss:") && std::sscanf(line.c_str() + 4, "%ld", &value) == 1)
        {
            current->rss += value;
            total_rss += value;
            if (current_is_file)
                file_rss += value;
            if (current_anon)
                current_anon->rss = value;
        }
        else if (!line.compare(0, 10, "Anonymous:") && std::sscanf(line.c_str() + 10, "%ld", &value) == 1)
        {
            current->anon += value;
            total_anon += value;
        }
        else if (!line.compare(0, 5, "Swap:") && std::sscanf(line.c_str() + 5, "%ld", &value) == 1)
        {
            current->swap += value;
            total_swap += value;
        }
    }

    logging::Info("memory breakdown: resident %s, anonymous %s, file-backed resident %s, swapped %s", format_kb(total_rss).c_str(), format_kb(total_anon).c_str(), format_kb(file_rss).c_str(), format_kb(total_swap).c_str());

    std::vector<std::pair<std::string, MappingUsage>> sorted(usage.begin(), usage.end());
    std::sort(sorted.begin(), sorted.end(), [](const auto &a, const auto &b) { return a.second.rss > b.second.rss; });
    const std::size_t shown = std::min<std::size_t>(sorted.size(), 30);
    for (std::size_t i = 0; i < shown; ++i)
    {
        const auto &entry = sorted[i];
        if (entry.second.rss < 1024)
            break;
        logging::Info("memory breakdown: %2zu. %-40s resident %10s, anonymous %10s, swapped %10s, %d regions", i + 1, entry.first.c_str(), format_kb(entry.second.rss).c_str(), format_kb(entry.second.anon).c_str(), format_kb(entry.second.swap).c_str(), entry.second.regions);
    }

    std::sort(anon_regions.begin(), anon_regions.end(), [](const AnonRegion &a, const AnonRegion &b) { return a.rss > b.rss; });
    const std::size_t shown_anon = std::min<std::size_t>(anon_regions.size(), 12);
    for (std::size_t i = 0; i < shown_anon; ++i)
    {
        if (anon_regions[i].rss < 1024)
            break;
        logging::Info("memory breakdown: anonymous region %2zu: size %10s, resident %10s, %s", i + 1, format_kb(long(anon_regions[i].size_kb)).c_str(), format_kb(anon_regions[i].rss).c_str(), anon_regions[i].perms.c_str());
    }
}

struct ThreadSample
{
    int tid = 0;
    std::string name;
    unsigned long long ticks = 0;
    unsigned long long delta = 0;
};

static bool read_thread(int tid, ThreadSample &out)
{
    char path[64];
    std::snprintf(path, sizeof(path), "/proc/self/task/%d/stat", tid);
    std::ifstream stat(path);
    std::string content;
    if (!stat.is_open() || !std::getline(stat, content))
        return false;

    const auto open  = content.find('(');
    const auto close = content.rfind(')');
    if (open == std::string::npos || close == std::string::npos || close < open)
        return false;

    unsigned long long utime = 0, stime = 0;
    const char *fields = content.c_str() + close + 1;
    if (std::sscanf(fields, " %*c %*d %*d %*d %*d %*d %*u %*u %*u %*u %*u %llu %llu", &utime, &stime) != 2)
        return false;

    out.tid   = tid;
    out.name  = content.substr(open + 1, close - open - 1);
    out.ticks = utime + stime;
    return true;
}

static void CpuReport()
{
    static std::unordered_map<int, unsigned long long> last_ticks;
    static std::chrono::steady_clock::time_point last_time{};
    static bool have_last = false;

    DIR *dir = opendir("/proc/self/task");
    if (!dir)
    {
        logging::Info("cpu: cannot open /proc/self/task");
        return;
    }
    std::vector<ThreadSample> samples;
    while (dirent *entry = readdir(dir))
    {
        char *end     = nullptr;
        const long id = std::strtol(entry->d_name, &end, 10);
        if (!end || *end || id <= 0)
            continue;
        ThreadSample sample;
        if (read_thread(int(id), sample))
            samples.push_back(sample);
    }
    closedir(dir);

    const auto now            = std::chrono::steady_clock::now();
    const double elapsed      = have_last ? std::chrono::duration<double>(now - last_time).count() : 0.0;
    const long ticks_per_sec  = sysconf(_SC_CLK_TCK) > 0 ? sysconf(_SC_CLK_TCK) : 100;
    unsigned long long total  = 0, total_delta = 0;
    for (auto &sample : samples)
    {
        total += sample.ticks;
        if (have_last)
        {
            const auto prev = last_ticks.find(sample.tid);
            sample.delta    = prev != last_ticks.end() && sample.ticks >= prev->second ? sample.ticks - prev->second : sample.ticks;
            total_delta += sample.delta;
        }
    }

    std::sort(samples.begin(), samples.end(), [&](const ThreadSample &a, const ThreadSample &b) { return have_last ? a.delta > b.delta : a.ticks > b.ticks; });

    if (have_last && elapsed > 0.0)
        logging::Info("cpu: %zu threads, %.1f%% of one core over the last %.1f s, %.1f s total", samples.size(), 100.0 * double(total_delta) / double(ticks_per_sec) / elapsed, elapsed, double(total) / double(ticks_per_sec));
    else
        logging::Info("cpu: %zu threads, %.1f s total since start; run cpu_report again later for per-interval usage", samples.size(), double(total) / double(ticks_per_sec));

    const std::size_t shown = std::min<std::size_t>(samples.size(), 25);
    for (std::size_t i = 0; i < shown; ++i)
    {
        const auto &sample = samples[i];
        if (have_last && elapsed > 0.0)
            logging::Info("cpu: %2zu. %-16s tid %-7d %6.1f%% of one core, %8.1f s total", i + 1, sample.name.c_str(), sample.tid, 100.0 * double(sample.delta) / double(ticks_per_sec) / elapsed, double(sample.ticks) / double(ticks_per_sec));
        else
            logging::Info("cpu: %2zu. %-16s tid %-7d %8.1f s total", i + 1, sample.name.c_str(), sample.tid, double(sample.ticks) / double(ticks_per_sec));
    }

    last_ticks.clear();
    for (const auto &sample : samples)
        last_ticks[sample.tid] = sample.ticks;
    last_time = now;
    have_last = true;
}

static void Trim()
{
    auto collect = allocator_collect();
    if (!collect)
    {
        logging::Info("memory trim: mi_collect is not exported in this process");
        return;
    }
    const long before = resident_kb();
    collect(true);
    const long after = resident_kb();
    logging::Info("memory trim: resident %s before, %s after mi_collect(true) on the game thread", format_kb(before).c_str(), format_kb(after).c_str());
}

static CatCommand report("memory_report", "Log the process's current memory use", []() { Report(nullptr); });
static CatCommand breakdown("memory_breakdown", "Log resident memory per mapping from /proc/self/smaps", []() { Breakdown(); });
static CatCommand cpu_report("cpu_report", "Log CPU time per thread; run twice to get usage over the interval", []() { CpuReport(); });
static CatCommand trim("memory_trim", "Ask the game's allocator to return free memory and log the resident size change", []() { Trim(); });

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
                {
                    Report("(periodic)");
                    if (*periodic_breakdown)
                    {
                        Breakdown();
                        CpuReport();
                    }
                }
            },
            "memory_report", EC::very_late);
        // A level load is where the allocation actually happens, so mark both sides of it
        EC::Register(
            EC::LevelInit, []() { if (*interval > 0) Report("(level init)"); }, "memory_report_levelinit", EC::very_late);
    });
} // namespace memory_report
