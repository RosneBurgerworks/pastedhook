#include "common.hpp"

#include <atomic>
#include <chrono>
#include <elf.h>
#include <fcntl.h>
#include <mutex>
#include <sys/mman.h>
#include <unistd.h>
#include <cstring>

Elf64_Shdr *getSectionHeader(void *module, const char *sectionName)
{
    auto *ehdr = reinterpret_cast<Elf64_Ehdr *>(module);
    auto *shdr = reinterpret_cast<Elf64_Shdr *>(uintptr_t(module) + ehdr->e_shoff);
    Elf64_Shdr *strhdr = &shdr[ehdr->e_shstrndx];

    char *strtab        = nullptr;
    size_t strtabSize   = 0;
    if (strhdr != nullptr && strhdr->sh_type == SHT_STRTAB)
    {
        strtab     = reinterpret_cast<char *>(uintptr_t(module) + strhdr->sh_offset);
        strtabSize = strhdr->sh_size;
    }
    else
    {
        logging::Info("String table header was corrupted!");
        return nullptr;
    }

    for (int i = 0; i < ehdr->e_shnum; i++)
    {
        Elf64_Shdr *hdr = &shdr[i];
        if (hdr && hdr->sh_name < strtabSize)
        {
            if (!strcmp(strtab + hdr->sh_name, sectionName))
                return hdr;
        }
    }
    return nullptr;
}

bool InRange(char x, char a, char b)
{
    return x >= a && x <= b;
}

int GetBits(char x)
{
    if (InRange((char) (x & (~0x20)), 'A', 'F'))
        return (x & (~0x20)) - 'A' + 0xa;
    if (InRange(x, '0', '9'))
        return x - '0';
    return 0;
}
int GetBytes(const char *x)
{
    return GetBits(x[0]) << 4 | GetBits(x[1]);
}

static bool quiet_scan = false;

uintptr_t CSignature::dwFindPattern(uintptr_t dwAddress, uintptr_t dwLength, const char *szPattern)
{
    const char *pattern  = szPattern;
    uintptr_t firstMatch = 0;

    uintptr_t start = dwAddress;
    uintptr_t end   = dwLength;

    for (uintptr_t pos = start; pos < end; pos++)
    {
        if (*pattern == 0)
            return firstMatch;

        const uint8_t currentPattern = *reinterpret_cast<const uint8_t *>(pattern);
        const uint8_t currentMemory  = *reinterpret_cast<const uint8_t *>(pos);

        if (currentPattern == '\?' || currentMemory == GetBytes(pattern))
        {
            if (firstMatch == 0)
                firstMatch = pos;

            const char *next = pattern + (currentPattern == '\?' ? 1 : 2);
            if (*next == ' ')
                ++next;
            if (*next == 0)
            {
                logging::Info("Found pattern \"%s\" at %p.", szPattern, reinterpret_cast<void *>(firstMatch));
                return firstMatch;
            }
            pattern = next;
        }
        else
        {
            pattern    = szPattern;
            firstMatch = 0;
        }
    }
    if (quiet_scan)
        return 0;
    logging::Info("THIS IS SERIOUS: Could not locate signature: "
                  "\n============\n\"%s\"\n============",
                  szPattern);
    return 0;
}

void *CSignature::GetModuleHandleSafe(const char *pszModuleName)
{
    void *moduleHandle = nullptr;
    do
    {
        moduleHandle = dlopen(pszModuleName, RTLD_NOW);
        usleep(1);
    } while (moduleHandle == nullptr);
    return moduleHandle;
}

static CSignature_space::SharedObjStorage objects[CSignature_space::entry_count];
static std::mutex scan_mutex;
static std::atomic<long long> last_scan_ms{ 0 };
static std::atomic<bool> scan_pages_resident{ false };

static long long SteadyMs()
{
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

struct ScanStamp
{
    ScanStamp()
    {
        Touch();
    }
    ~ScanStamp()
    {
        Touch();
    }
    static void Touch()
    {
        scan_pages_resident = true;
        last_scan_ms        = SteadyMs();
    }
};

void CSignature::ReleaseScanPages(unsigned idle_ms)
{
    if (!scan_pages_resident || SteadyMs() - last_scan_ms < static_cast<long long>(idle_ms))
        return;
    std::lock_guard<std::mutex> lock(scan_mutex);
    scan_pages_resident  = false;
    const long page_size = sysconf(_SC_PAGESIZE) > 0 ? sysconf(_SC_PAGESIZE) : 4096;
    for (const auto &object : objects)
    {
        if (!object.inited || !object.module || object.textSize <= 0)
            continue;
        const uintptr_t first = uintptr_t(object.module) + uintptr_t(object.textOffset);
        const uintptr_t begin = first & ~uintptr_t(page_size - 1);
        const uintptr_t end   = first + uintptr_t(object.textSize);
        madvise(reinterpret_cast<void *>(begin), end - begin, MADV_DONTNEED);
    }
}

uintptr_t CSignature::GetSignature(const char *chPattern, sharedobj::SharedObject &obj, int idx)
{
    return GetSignatureOccurrence(chPattern, obj, idx, 0);
}

uintptr_t CSignature::GetSignatureOccurrence(const char *chPattern, sharedobj::SharedObject &obj, int idx, int occurrence)
{
    std::lock_guard<std::mutex> lock(scan_mutex);
    auto &object = objects[idx];
    if (!object.inited)
    {
        int fd       = open(obj.path.c_str(), O_RDONLY);
        if (fd < 0)
            return 0;
        off_t size = lseek(fd, 0, SEEK_END);
        void *module = mmap(nullptr, size, PROT_READ, MAP_SHARED, fd, 0);
        close(fd);
        if (module == MAP_FAILED)
            return 0;
        link_map *moduleMap = obj.lmap;

        Elf64_Shdr *textHeader = getSectionHeader(module, ".text");
        if (!textHeader)
            return 0;

        int textOffset = int(textHeader->sh_offset);
        int textSize   = int(textHeader->sh_size);

        object        = CSignature_space::SharedObjStorage(module, moduleMap, textOffset, textSize);
        object.inited = true;
    }

    const uintptr_t begin = uintptr_t(object.module) + object.textOffset;
    const uintptr_t end   = begin + object.textSize;
    ScanStamp stamp;

    uintptr_t patr = 0;
    uintptr_t from = begin;
    for (int i = 0; i <= occurrence; ++i)
    {
        patr = dwFindPattern(from, end, chPattern);
        if (!patr)
            return 0;
        from = patr + 1;
    }
    return patr - uintptr_t(object.module) + object.moduleMap->l_addr;
}

uintptr_t CSignature::GetClientSignature(const char *chPattern)
{
    return GetSignature(chPattern, sharedobj::client(), CSignature_space::client);
}
uintptr_t CSignature::GetClientSignatureOccurrence(const char *chPattern, int occurrence)
{
    return GetSignatureOccurrence(chPattern, sharedobj::client(), CSignature_space::client, occurrence);
}
uintptr_t CSignature::GetEngineSignature(const char *chPattern)
{
    return GetSignature(chPattern, sharedobj::engine(), CSignature_space::engine);
}
uintptr_t CSignature::GetLauncherSignature(const char *chaPattern)
{
    return GetSignature(chaPattern, sharedobj::launcher(), CSignature_space::launcher);
}
uintptr_t CSignature::GetSteamAPISignature(const char *chPattern)
{
    return GetSignature(chPattern, sharedobj::steamapi(), CSignature_space::steamapi);
}
uintptr_t CSignature::GetVstdSignature(const char *chPattern)
{
    return GetSignature(chPattern, sharedobj::vstdlib(), CSignature_space::vstd);
}
uintptr_t CSignature::GetServerSignature(const char *chPattern)
{
    return GetSignature(chPattern, sharedobj::server(), CSignature_space::server);
}
uintptr_t CSignature::GetMaterialSystemSignature(const char *chPattern)
{
    return GetSignature(chPattern, sharedobj::materialsystem(), CSignature_space::materialsystem);
}
uintptr_t CSignature::GetSteamClientSignature(const char *chPattern)
{
    return GetSignature(chPattern, sharedobj::steamclient(), CSignature_space::steamclient);
}
uintptr_t CSignature::GetSteamClientSignatureQuiet(const char *chPattern)
{
    quiet_scan            = true;
    const uintptr_t found = GetSteamClientSignature(chPattern);
    quiet_scan            = false;
    return found;
}

CSignature gSignatures;
