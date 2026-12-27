#include "common.hpp"

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <dlfcn.h>
#include <fstream>
#include <iterator>
#include <link.h>
#include <string>
#include <sys/mman.h>
#include <unistd.h>
#include <vector>

namespace nogl
{
constexpr const char *opt_out_flag            = "-cathook_gl";
constexpr const char *material_system_version = "VMaterialSystem082";
constexpr const char *empty_shader_api        = "shaderapiempty";
constexpr const char *set_shader_api_error    = "Cannot set the shader API twice!";
constexpr size_t set_shader_api_slot          = 6;
constexpr size_t set_shader_api_scan_bytes    = 0x40;
constexpr size_t render_backend_getter_slot   = 133;
constexpr int render_backend_dx9              = 1;

constexpr const char *gl_static_pattern = "0F B6 05 ? ? ? ? 84 C0 0F 84 ? ? ? ? 44 0F B6 25 ? ? ? ? 41 B9 ? 00 00 00 45 84 E4";
constexpr size_t gl_guard_disp_offset   = 3;
constexpr size_t gl_guard_insn_end      = 7;
constexpr size_t gl_value_disp_offset   = 19;
constexpr size_t gl_value_insn_end      = 23;

constexpr const char *vk_static_pattern = "0F B6 05 ? ? ? ? 84 C0 0F 84 ? ? ? ? 80 3D ? ? ? ? 00 41 B9 08 00 00 10 B8 08 00 00 00 44 0F 44 C8";
constexpr size_t vk_guard_disp_offset   = 3;
constexpr size_t vk_guard_insn_end      = 7;
constexpr size_t vk_value_disp_offset   = 17;
constexpr size_t vk_value_insn_end      = 22;

struct Segment
{
    uintptr_t begin;
    uintptr_t end;
    unsigned flags;
};

struct LoadedModule
{
    std::string path;
    std::vector<Segment> loads;
    uintptr_t relro_begin = 0;
    uintptr_t relro_end   = 0;

    bool Contains(uintptr_t addr, size_t size, unsigned flag) const
    {
        for (const auto &seg : loads)
            if ((seg.flags & flag) && addr >= seg.begin && addr + size <= seg.end)
                return true;
        return false;
    }
};

struct LauncherStatics
{
    uint8_t *gl_guard = nullptr;
    uint8_t *gl_value = nullptr;
    uint8_t *vk_guard = nullptr;
    uint8_t *vk_value = nullptr;
};

using SetShaderAPIFn = void (*)(void *, const char *);
using CreateInterfaceFn = void *(*) (const char *, int *);
using SDLInitFn = int (*)(uint32_t);

static SetShaderAPIFn original_set_shader_api = nullptr;
static const char *outcome                     = "SDL_Init was not called";

static void SetShaderAPIHook(void *self, const char *)
{
    original_set_shader_api(self, empty_shader_api);
}

static bool FindModule(const char *file_name, LoadedModule &out)
{
    struct Query
    {
        const char *name;
        LoadedModule *out;
        bool found;
    } query{ file_name, &out, false };

    dl_iterate_phdr(
        [](dl_phdr_info *info, size_t, void *data) -> int
        {
            auto *q          = static_cast<Query *>(data);
            const char *name = info->dlpi_name;
            if (!name || !*name)
                return 0;
            const char *slash = std::strrchr(name, '/');
            if (std::strcmp(slash ? slash + 1 : name, q->name))
                return 0;
            q->out->path = name;
            q->out->loads.clear();
            for (int i = 0; i < info->dlpi_phnum; ++i)
            {
                const auto &ph        = info->dlpi_phdr[i];
                const uintptr_t begin = info->dlpi_addr + ph.p_vaddr;
                if (ph.p_type == PT_LOAD)
                    q->out->loads.push_back(Segment{ begin, begin + ph.p_memsz, ph.p_flags });
                else if (ph.p_type == PT_GNU_RELRO)
                {
                    q->out->relro_begin = begin;
                    q->out->relro_end   = begin + ph.p_memsz;
                }
            }
            q->found = true;
            return 1;
        },
        &query);
    return query.found;
}

static std::vector<int> ParsePattern(const char *pattern)
{
    std::vector<int> bytes;
    for (const char *p = pattern; *p;)
    {
        if (*p == ' ')
        {
            ++p;
            continue;
        }
        if (*p == '?')
        {
            bytes.push_back(-1);
            ++p;
            continue;
        }
        bytes.push_back(int(std::strtoul(p, nullptr, 16)));
        p += 2;
    }
    return bytes;
}

static uintptr_t FindUnique(const LoadedModule &module, const char *pattern)
{
    const std::vector<int> bytes = ParsePattern(pattern);
    uintptr_t found              = 0;
    for (const auto &seg : module.loads)
    {
        if (!(seg.flags & PF_X) || seg.end - seg.begin < bytes.size())
            continue;
        for (uintptr_t at = seg.begin; at + bytes.size() <= seg.end; ++at)
        {
            const auto *code = reinterpret_cast<const uint8_t *>(at);
            size_t i         = 0;
            while (i < bytes.size() && (bytes[i] < 0 || code[i] == bytes[i]))
                ++i;
            if (i != bytes.size())
                continue;
            if (found)
                return 0;
            found = at;
        }
    }
    return found;
}

static uintptr_t RipTarget(uintptr_t insn, size_t disp_offset, size_t insn_end)
{
    int32_t disp;
    std::memcpy(&disp, reinterpret_cast<const void *>(insn + disp_offset), sizeof(disp));
    return insn + insn_end + intptr_t(disp);
}

static bool LocateLauncherStatics(const LoadedModule &launcher, LauncherStatics &out)
{
    const uintptr_t gl = FindUnique(launcher, gl_static_pattern);
    const uintptr_t vk = FindUnique(launcher, vk_static_pattern);
    if (!gl || !vk)
        return false;
    const uintptr_t addrs[] = { RipTarget(gl, gl_guard_disp_offset, gl_guard_insn_end), RipTarget(gl, gl_value_disp_offset, gl_value_insn_end), RipTarget(vk, vk_guard_disp_offset, vk_guard_insn_end), RipTarget(vk, vk_value_disp_offset, vk_value_insn_end) };
    for (uintptr_t addr : addrs)
        if (!launcher.Contains(addr, 1, PF_W) || (addr >= launcher.relro_begin && addr < launcher.relro_end) || *reinterpret_cast<const uint8_t *>(addr) != 0)
            return false;
    out.gl_guard = reinterpret_cast<uint8_t *>(addrs[0]);
    out.gl_value = reinterpret_cast<uint8_t *>(addrs[1]);
    out.vk_guard = reinterpret_cast<uint8_t *>(addrs[2]);
    out.vk_value = reinterpret_cast<uint8_t *>(addrs[3]);
    return true;
}

static bool LooksLikeSetShaderAPI(const LoadedModule &material_system, uintptr_t fn)
{
    if (!material_system.Contains(fn, set_shader_api_scan_bytes, PF_X))
        return false;
    const auto *code = reinterpret_cast<const uint8_t *>(fn);
    for (size_t i = 0; i + 7 <= set_shader_api_scan_bytes; ++i)
    {
        if (code[i] != 0x48 || code[i + 1] != 0x8D || code[i + 2] != 0x3D)
            continue;
        const uintptr_t text = RipTarget(fn + i, 3, 7);
        const size_t length  = std::strlen(set_shader_api_error);
        if (material_system.Contains(text, length, PF_R) && !std::memcmp(reinterpret_cast<const void *>(text), set_shader_api_error, length))
            return true;
    }
    return false;
}

static bool HasLaunchOption(const char *option)
{
    std::ifstream cmdline("/proc/self/cmdline", std::ios::binary);
    const std::string all((std::istreambuf_iterator<char>(cmdline)), std::istreambuf_iterator<char>());
    for (size_t pos = 0; pos < all.size();)
    {
        const size_t end = all.find('\0', pos);
        if (all.compare(pos, (end == std::string::npos ? all.size() : end) - pos, option) == 0)
            return true;
        if (end == std::string::npos)
            break;
        pos = end + 1;
    }
    return false;
}

struct MaterialSystemTarget
{
    void **set_shader_api_slot = nullptr;
    int *render_backend        = nullptr;
};

static bool BackendFieldOffset(const LoadedModule &material_system, uintptr_t getter, int32_t &offset)
{
    if (!material_system.Contains(getter, 7, PF_X))
        return false;
    const auto *code = reinterpret_cast<const uint8_t *>(getter);
    if (code[0] != 0x8B || code[1] != 0x87 || code[6] != 0xC3)
        return false;
    std::memcpy(&offset, code + 2, sizeof(offset));
    return offset > 0 && offset < 0x100000 && offset % 4 == 0;
}

static bool LocateMaterialSystem(const LoadedModule &launcher, LoadedModule &material_system, MaterialSystemTarget &out)
{
    const std::string dir  = launcher.path.substr(0, launcher.path.rfind('/') + 1);
    const std::string path = dir + "materialsystem.so";
    void *handle           = dlopen(path.c_str(), RTLD_NOW | RTLD_LOCAL);
    if (!handle || !FindModule("materialsystem.so", material_system))
        return false;
    auto factory = reinterpret_cast<CreateInterfaceFn>(dlsym(handle, "CreateInterface"));
    if (!factory)
        return false;
    void *instance = factory(material_system_version, nullptr);
    if (!instance)
        return false;
    auto **vtable = *reinterpret_cast<void ***>(instance);
    if (!material_system.Contains(uintptr_t(vtable), (render_backend_getter_slot + 1) * sizeof(void *), PF_R))
        return false;
    void **slot = vtable + set_shader_api_slot;
    int32_t backend_offset;
    if (!LooksLikeSetShaderAPI(material_system, uintptr_t(*slot)) || !BackendFieldOffset(material_system, uintptr_t(vtable[render_backend_getter_slot]), backend_offset))
        return false;
    out.set_shader_api_slot = slot;
    out.render_backend      = reinterpret_cast<int *>(static_cast<char *>(instance) + backend_offset);
    return true;
}

static bool WriteSlot(const LoadedModule &module, void **slot, void *value)
{
    const long page_size  = sysconf(_SC_PAGESIZE) > 0 ? sysconf(_SC_PAGESIZE) : 4096;
    void *page            = reinterpret_cast<void *>(uintptr_t(slot) & ~uintptr_t(page_size - 1));
    const bool relro      = uintptr_t(slot) >= module.relro_begin && uintptr_t(slot) < module.relro_end;
    const int restore_prot = relro ? PROT_READ : PROT_READ | PROT_WRITE;
    if (mprotect(page, size_t(page_size), PROT_READ | PROT_WRITE))
        return false;
    *slot = value;
    mprotect(page, size_t(page_size), restore_prot);
    return *slot == value;
}

static void Prepare()
{
    if (HasLaunchOption(opt_out_flag))
    {
        outcome = "-cathook_gl given, GL and the shader API are left alone";
        return;
    }
    LoadedModule launcher;
    if (!FindModule("launcher.so", launcher))
    {
        outcome = "launcher.so is not loaded at SDL_Init, GL left on";
        return;
    }
    LauncherStatics statics;
    if (!LocateLauncherStatics(launcher, statics))
    {
        outcome = "launcher GL/Vulkan mode statics did not validate, GL left on";
        return;
    }
    LoadedModule material_system;
    MaterialSystemTarget target;
    if (!LocateMaterialSystem(launcher, material_system, target))
    {
        outcome = "CMaterialSystem SetShaderAPI/GetRenderBackend did not validate, GL left on";
        return;
    }
    original_set_shader_api = reinterpret_cast<SetShaderAPIFn>(*target.set_shader_api_slot);
    if (!WriteSlot(material_system, target.set_shader_api_slot, reinterpret_cast<void *>(&SetShaderAPIHook)))
    {
        outcome = "could not hook CMaterialSystem::SetShaderAPI, GL left on";
        return;
    }
    *target.render_backend = render_backend_dx9;
    *statics.gl_value      = 0;
    *statics.vk_value      = 0;
    *statics.gl_guard      = 1;
    *statics.vk_guard      = 1;
    outcome = "GL and Vulkan off, material system set to shaderapiempty";
}

static SDLInitFn ResolveRealSDLInit()
{
    if (auto fn = reinterpret_cast<SDLInitFn>(dlsym(RTLD_NEXT, "SDL_Init")))
        return fn;
    for (const char *name : { "libSDL2-2.0.so.0", "libSDL2.so" })
        if (void *handle = dlopen(name, RTLD_NOW | RTLD_NOLOAD))
            if (auto fn = reinterpret_cast<SDLInitFn>(dlsym(handle, "SDL_Init")))
                return fn;
    std::string sdl_path;
    dl_iterate_phdr(
        [](dl_phdr_info *info, size_t, void *data) -> int
        {
            const char *name = info->dlpi_name;
            const char *base = name ? std::strrchr(name, '/') : nullptr;
            base             = base ? base + 1 : name;
            if (!base || std::strncmp(base, "libSDL2", 7))
                return 0;
            *static_cast<std::string *>(data) = name;
            return 1;
        },
        &sdl_path);
    if (!sdl_path.empty())
        if (void *handle = dlopen(sdl_path.c_str(), RTLD_NOW | RTLD_NOLOAD))
            return reinterpret_cast<SDLInitFn>(dlsym(handle, "SDL_Init"));
    return nullptr;
}

static InitRoutine report([]() { logging::Info("nogl: %s", outcome); });
} // namespace nogl

extern "C" __attribute__((visibility("default"))) int SDL_Init(uint32_t flags)
{
    static bool prepared = false;
    if (!prepared)
    {
        prepared = true;
        nogl::Prepare();
        std::fprintf(stderr, "cathook nogl: %s\n", nogl::outcome);
    }
    static const nogl::SDLInitFn real = nogl::ResolveRealSDLInit();
    if (!real)
    {
        std::fprintf(stderr, "cathook nogl: the real SDL_Init was not found\n");
        return -1;
    }
    return real(flags);
}
