/*
 * nographics.cpp
 *
 *  Created on: Aug 1, 2017
 *      Author: nullifiedcat
 */

#include "common.hpp"
#include "DetourHook.hpp"
#include "nographics.hpp"

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <climits>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <dlfcn.h>
#include <link.h>
#include <memory>
#include <mutex>
#include <string>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <typeinfo>
#include <unistd.h>
#include <utlbuffer.h>
#include <vector>

#if !ENABLE_TEXTMODE
static settings::Boolean null_graphics("hack.nullgraphics", "false");
#else
static settings::Boolean null_graphics("hack.nullgraphics", "true");
#endif
typedef ITexture *(*FindTexture_t)(void *, const char *, const char *, bool, int);
typedef IMaterial *(*FindMaterialEx_t)(void *, const char *, const char *, int, bool, const char *);
typedef IMaterial *(*FindMaterial_t)(void *, const char *, const char *, bool, const char *);
FindTexture_t FindTexture_Original;
FindMaterialEx_t FindMaterialEx_Original;
FindMaterial_t FindMaterial_Original;

ITexture *FindTexture_null_hook(void *this_, char const *pTextureName, const char *pTextureGroupName, bool complain, int nAdditionalCreationFlags)
{
    static ITexture *st = FindTexture_Original(this_, pTextureName, pTextureGroupName, complain, nAdditionalCreationFlags);
    return st;
}

IMaterial *FindMaterialEx_null_hook(void *this_, char const *pMaterialName, const char *pTextureGroupName, int nContext, bool complain, const char *pComplainPrefix)
{
    static IMaterial *st = FindMaterialEx_Original(this_, pMaterialName, pTextureGroupName, nContext, complain, pComplainPrefix);
    return st;
}

IMaterial *FindMaterial_null_hook(void *this_, char const *pMaterialName, const char *pTextureGroupName, bool complain, const char *pComplainPrefix)
{
    static IMaterial *st = FindMaterial_Original(this_, pMaterialName, pTextureGroupName, complain, pComplainPrefix);
    return st;
}

void ReloadTextures_null_hook(void *this_)
{
}
void ReloadMaterials_null_hook(void *this_, const char *pSubString)
{
}
void ReloadFilesInList_null_hook(void *this_, IFileList *pFilesToReload)
{
}
void NullHook()
{
    g_IMaterialSystem->SetInStubMode(true);
}
void RemoveNullHook()
{
    g_IMaterialSystem->SetInStubMode(false);
}
static CatCommand ApplyNullhook("debug_material_hook", "Debug", []() { NullHook(); });
static CatCommand RemoveNullhook("debug_material_hook_clear", "Debug", []() { RemoveNullHook(); });
static settings::Boolean debug_framerate("debug.framerate", "false");
static float framerate = 0.0f;
static Timer send_timer{};
static InitRoutine init_nographics(
    []()
    {
#if ENABLE_TEXTMODE
        NullHook();
#endif
        EC::Register(
            EC::Paint,
            []()
            {
                if (!*debug_framerate)
                    return;
                framerate = 0.9 * framerate + (1.0 - 0.9) * g_GlobalVars->absoluteframetime;
                if (send_timer.test_and_set(1000))
                    logging::Info("FPS: %f", 1.0f / framerate);
            },
            "material_cm");
    });
// Particle creation and precaching are already patched out, so the .pcf definitions behind them
// are usually dead weight - but whether blocking them saves anything (or upsets the particle
// manager) depends on the build, so it stays opt-in and off by default. Measure with
// "memory_report" either side of a level load.
static settings::Boolean block_particle_files{ "hack.nullgraphics.block-particle-files", "false" };

static bool blacklist_file(const char *filename)
{
    const static char *blacklist[] = { ".ani", ".wav", ".mp3", ".vvd", ".vtx", ".vtf", ".vfe", ".cache" };
    if (!filename || !std::strncmp(filename, "materials/console/", 18))
        return false;

    std::size_t len = std::strlen(filename);
    if (len <= 3)
        return false;

    auto ext_p = strrchr(filename, '.');
    if (!ext_p)
        return false;

    if (!std::strcmp(ext_p, ".vmt"))
    {
        /* Not loading it causes extreme console spam */
        if (std::strstr(filename, "corner"))
            return false;
        /* minor console spam */
        if (std::strstr(filename, "hud") || std::strstr(filename, "vgui"))
            return false;

        return true;
    }
    if (std::strstr(filename, "sound.cache") || std::strstr(filename, "tf2_sound") || std::strstr(filename, "game_sounds"))
        return false;
    if (!std::strncmp(filename, "sound/player/footsteps", 22))
        return false;
    if (!std::strcmp(ext_p, ".mdl"))
    {
        return false;
    }
    if (!std::strncmp(filename, "/decal", 6))
        return true;

    for (int i = 0; i < sizeof(blacklist) / sizeof(blacklist[0]); ++i)
        if (!std::strcmp(ext_p, blacklist[i]))
            return true;

    if (block_particle_files && !std::strcmp(ext_p, ".pcf"))
        return true;

    return false;
}

static void *(*FSorig_Open)(void *, const char *, const char *, const char *);
static void *FSHook_Open(void *this_, const char *pFileName, const char *pOptions, const char *pathID)
{
    // fprintf(stderr, "Open: %s\n", pFileName);
    if (blacklist_file(pFileName))
        return nullptr;

    return FSorig_Open(this_, pFileName, pOptions, pathID);
}

static bool (*FSorig_ReadFile)(void *, const char *, const char *, void *, int, int, void *);
static bool FSHook_ReadFile(void *this_, const char *pFileName, const char *pPath, void *buf, int nMaxBytes, int nStartingByte, void *pfnAlloc)
{
    // fprintf(stderr, "ReadFile: %s\n", pFileName);
    if (blacklist_file(pFileName))
        return false;

    return FSorig_ReadFile(this_, pFileName, pPath, buf, nMaxBytes, nStartingByte, pfnAlloc);
}

static void *(*FSorig_OpenEx)(void *, const char *, const char *, unsigned, const char *, char **);
static void *FSHook_OpenEx(void *this_, const char *pFileName, const char *pOptions, unsigned flags, const char *pathID, char **ppszResolvedFilename)
{
    // fprintf(stderr, "OpenEx: %s\n", pFileName);
    if (pFileName && blacklist_file(pFileName))
        return nullptr;

    return FSorig_OpenEx(this_, pFileName, pOptions, flags, pathID, ppszResolvedFilename);
}

static int (*FSorig_ReadFileEx)(void *, const char *, const char *, void **, bool, bool, int, int, void *);
static int FSHook_ReadFileEx(void *this_, const char *pFileName, const char *pPath, void **ppBuf, bool bNullTerminate, bool bOptimalAlloc, int nMaxBytes, int nStartingByte, void *pfnAlloc)
{
    // fprintf(stderr, "ReadFileEx: %s\n", pFileName);
    if (blacklist_file(pFileName))
        return 0;

    return FSorig_ReadFileEx(this_, pFileName, pPath, ppBuf, bNullTerminate, bOptimalAlloc, nMaxBytes, nStartingByte, pfnAlloc);
}

static void (*FSorig_AddFilesToFileCache)(void *, void *, const char **, int, const char *);
static void FSHook_AddFilesToFileCache(void *this_, void *cacheId, const char **ppFileNames, int nFileNames, const char *pPathID)
{
    if (!ppFileNames || nFileNames <= 0)
    {
        FSorig_AddFilesToFileCache(this_, cacheId, ppFileNames, nFileNames, pPathID);
        return;
    }
    std::vector<const char *> filtered;
    filtered.reserve(nFileNames);
    for (int i = 0; i < nFileNames; ++i)
    {
        if (ppFileNames[i] && blacklist_file(ppFileNames[i]))
            continue;
        filtered.push_back(ppFileNames[i]);
    }
    if (!filtered.empty())
        FSorig_AddFilesToFileCache(this_, cacheId, filtered.data(), (int) filtered.size(), pPathID);
}

static int (*FSorig_AsyncReadMultiple)(void *, const char **, int, void *);
static int FSHook_AsyncReadMultiple(void *this_, const char **pRequests, int nRequests, void *phControls)
{
    // NB: pRequests is really an array of FSAsyncFileRequest_t, not filenames,
    // so filtering here would read garbage pointers; failing the whole batch
    // over one entry would also break legitimate loads. Pass through untouched.
    return FSorig_AsyncReadMultiple(this_, pRequests, nRequests, phControls);
}

static const char *(*FSorig_FindNext)(void *, void *);
static const char *FSHook_FindNext(void *this_, void *handle)
{
    const char *p;
    do
        p = FSorig_FindNext(this_, handle);
    while (p && blacklist_file(p));

    return p;
}

static const char *(*FSorig_FindFirst)(void *, const char *, void **);
static const char *FSHook_FindFirst(void *this_, const char *pWildCard, void **pHandle)
{
    auto p = FSorig_FindFirst(this_, pWildCard, pHandle);
    while (p && blacklist_file(p))
        p = FSorig_FindNext(this_, *pHandle);

    return p;
}

static bool (*FSorig_Precache)(void *, const char *, const char *);
static bool FSHook_Precache(void *this_, const char *pFileName, const char *pPathID)
{
    // Only pretend success for files we deliberately skip; legitimate precaches
    // must really happen or the engine permanently falls back to error assets.
    if (pFileName && blacklist_file(pFileName))
        return true;
    return FSorig_Precache(this_, pFileName, pPathID);
}

static CatCommand debug_invalidate("invalidate_mdl_cache", "Invalidates MDL cache", []() { g_IBaseClient->InvalidateMdlCache(); });

static hooks::VMTHook fs_hook{}, fs_hook2{};
static bool hooked_fs = false;
// BytePatches applied by ReduceRamUsage (registered on first apply so UnHookFs
// can restore the original bytes when null-graphics is toggled off).
static std::vector<BytePatch *> ram_patches;
static void ReduceRamUsage()
{
    // g_IFileSystem only exists once CreateInterfaces() has run, which happens *after* the early
    // init routines. Without this guard the textmode path called in here with a null filesystem:
    // VMTHook::Set reads the vtable pointer straight out of the object, so injection faulted on
    // address 0 - and because the latch below was set first, the later well-timed calls skipped
    // the hooks entirely, leaving the file blacklist off even if it had survived.
    if (!hooked_fs && g_IFileSystem)
    {
        /* This blacklist mostly buys load speed rather than memory: the engine reserves its
         * pools, string tables and model cache up front whether or not the data arrives.
         *
         * The old note here proposed "Plan B: null subsystems (Particle, Material, Model
         * partially, Sound and etc.)". Most of that is now in place, further down this file and
         * in NullHook(): particle creation, precache and effect events are patched to return
         * immediately, the material system runs in stub mode, and textures (.vtf) and model
         * geometry (.vvd/.vtx) never load. Two of the four are deliberately left alone:
         *   - Model: .mdl itself has to load. Bone setup reads the studiohdr, so blocking it
         *     takes the aimbot, backtrack and every vischeck with it.
         *   - Sound: soundcache.cpp polls GetActiveSounds() each tick and navparser/FollowBot
         *     use it to track players the server has stopped updating. Nulling sound blinds the
         *     bot in exactly the mode this file exists for.
         * What is left is engine allocation we do not control from here, so the next step is
         * measurement, not more patches: "memory_report", or debug.memory-report for a periodic
         * line, prints RSS so a change can be judged instead of guessed at. */
        hooked_fs = true;
        fs_hook.Set(reinterpret_cast<void *>(g_IFileSystem));
        fs_hook.HookMethod(FSHook_FindFirst, vtables::filesystem::find_first, &FSorig_FindFirst);
        fs_hook.HookMethod(FSHook_FindNext, vtables::filesystem::find_next, &FSorig_FindNext);
        fs_hook.HookMethod(FSHook_AsyncReadMultiple, vtables::filesystem::async_read_multiple, &FSorig_AsyncReadMultiple);
        fs_hook.HookMethod(FSHook_OpenEx, vtables::filesystem::open_ex, &FSorig_OpenEx);
        fs_hook.HookMethod(FSHook_ReadFileEx, vtables::filesystem::read_file_ex, &FSorig_ReadFileEx);
        fs_hook.HookMethod(FSHook_AddFilesToFileCache, vtables::filesystem::add_files_to_file_cache, &FSorig_AddFilesToFileCache);
        fs_hook.Apply();

        fs_hook2.Set(reinterpret_cast<void *>(g_IFileSystem), vtables::filesystem::ibasefilesystem_vptr_offset);
        fs_hook2.HookMethod(FSHook_Open, vtables::filesystem::open, &FSorig_Open);
        fs_hook2.HookMethod(FSHook_Precache, vtables::filesystem::precache, &FSorig_Precache);
        fs_hook2.HookMethod(FSHook_ReadFile, vtables::filesystem::read_file, &FSorig_ReadFile);
        fs_hook2.Apply();
        /* Might give performance benefit, but mostly fixes annoying console
         * spam related to mdl not being able to play sequence that it
         * cannot play on error.mdl
         */
    }

    if (g_IBaseClient)
    {
        static BytePatch playSequence{ gSignatures.GetClientSignature, sigs::play_sequence, 0x00, { 0xC3 } };
        playSequence.Patch();

        static BytePatch particleCreate{ gSignatures.GetClientSignature, sigs::particle_property_create, 0x00, { 0x31, 0xC0, 0xC3 } };
        static BytePatch particlePrecache{ gSignatures.GetClientSignature, sigs::particle_system_precache, 0x00, { 0x31, 0xC0, 0xC3 } };
        static BytePatch particleCreating{ gSignatures.GetClientSignature, sigs::particle_effect_create_event, 0x00, { 0x31, 0xC0, 0xC3 } };
        particleCreate.Patch();
        particlePrecache.Patch();
        particleCreating.Patch();
        if (ram_patches.empty())
            ram_patches = { &playSequence, &particleCreate, &particlePrecache, &particleCreating };
    }
}

static void UnHookFs()
{
    for (BytePatch *patch : ram_patches)
        patch->Shutdown();
    fs_hook.Release();
    fs_hook2.Release();
    hooked_fs = false;
    if (g_IBaseClient)
        g_IBaseClient->InvalidateMdlCache();
}

#if ENABLE_TEXTMODE
#ifndef PR_SET_MEMORY_MERGE
#define PR_SET_MEMORY_MERGE 67
#endif

static uintptr_t relCallTarget(uintptr_t site, size_t offset)
{
    if (!site)
        return 0;
    const auto *insn = reinterpret_cast<const uint8_t *>(site + offset);
    if (insn[0] != 0xE8)
        return 0;
    return site + offset + 5 + *reinterpret_cast<const int32_t *>(insn + 1);
}

static InitRoutineEarly nullify_textmode(
    []()
    {
        if (prctl(PR_SET_MEMORY_MERGE, 1, 0, 0, 0) != 0)
            logging::Info("nographics: kernel same-page merging unavailable: %s", strerror(errno));
        std::vector<unsigned char> nop5 = { 0x90, 0x90, 0x90, 0x90, 0x90 };
        static BytePatch sdl_hidden(gSignatures.GetLauncherSignature, sigs::sdl_create_window_flags, 0x2, { 0x08 });
        static BytePatch sdl_skip_vk(gSignatures.GetLauncherSignature, sigs::sdl_create_window_flags, 0x9, { 0x90, 0x90, 0x90, 0x90, 0x90, 0x90 });
        static BytePatch sdl_show_resize(gSignatures.GetLauncherSignature, sigs::sdl_show_window_resize, 0x4, nop5);
        static BytePatch sdl_show_create(gSignatures.GetLauncherSignature, sigs::sdl_show_window_after_create, 0x4, nop5);
        static BytePatch sdl_show_present(gSignatures.GetLauncherSignature, sigs::sdl_show_window_present, 0x4, nop5);

        static BytePatch patch5(gSignatures.GetEngineSignature(sigs::video_mode_setup_startup_graphic), { 0xC3 });
        static BytePatch patch6(gSignatures.GetMaterialSystemSignature, sigs::material_system_swap_buffers, 0x0, { 0x31, 0xC0, 0x40, 0xC3 });
        static BytePatch patch7(gSignatures.GetEngineSignature, sigs::v_render_view, 0x0, { 0xC3 });
        static BytePatch limiter_spin(gSignatures.GetEngineSignature, sigs::engine_frame_limiter_spin, 0x7, { 0x90, 0x90 });
        const uintptr_t show_window = relCallTarget(gSignatures.GetLauncherSignature(sigs::sdl_show_window_resize), 0x4);
        const bool show_create_matches = show_window && relCallTarget(gSignatures.GetLauncherSignature(sigs::sdl_show_window_after_create), 0x4) == show_window;
        sdl_hidden.Patch();
        sdl_skip_vk.Patch();
        sdl_show_resize.Patch();
        if (show_create_matches)
            sdl_show_create.Patch();
        sdl_show_present.Patch();
        patch5.Patch();
        patch6.Patch();
        patch7.Patch();
        limiter_spin.Patch();
    });

constexpr size_t host_init_parm_lea_offset = 0x0D;
constexpr size_t host_init_gamedll_jz_offset = 0x1F;
static const std::vector<unsigned char> nop6 = { 0x66, 0x0F, 0x1F, 0x44, 0x00, 0x00 };
static const std::vector<unsigned char> chapter_name_stub = { 0x85, 0xD2, 0x7E, 0x03, 0xC6, 0x06, 0x00, 0xC3 };
static bool server_init_skip_applied = false;

static bool CodeMatches(uintptr_t addr, const std::vector<unsigned char> &bytes)
{
    BytePatch::mprotectAddr(addr, int(bytes.size()), PROT_READ | PROT_EXEC);
    return !std::memcmp(reinterpret_cast<const void *>(addr), bytes.data(), bytes.size());
}

static bool SameModule(uintptr_t a, uintptr_t b)
{
    Dl_info info_a{}, info_b{};
    return dladdr(reinterpret_cast<void *>(a), &info_a) && dladdr(reinterpret_cast<void *>(b), &info_b) && info_a.dli_fbase == info_b.dli_fbase;
}

constexpr size_t level_shutdown_lea_offset  = 0x0E;
constexpr size_t level_shutdown_tail_offset = 0x19;
static const std::vector<unsigned char> server_level_shutdown_load = { 0x48, 0x8B, 0x38 };
static const std::vector<unsigned char> return_from_plugin_handler = { 0xC3, 0x90, 0x90 };

static uintptr_t LeaRaxTarget(uintptr_t insn)
{
    const auto *code = reinterpret_cast<const uint8_t *>(insn);
    if (code[0] != 0x48 || code[1] != 0x8D || code[2] != 0x05)
        return 0;
    return insn + 7 + *reinterpret_cast<const int32_t *>(code + 3);
}

static uintptr_t FindLevelShutdownServerCall(uintptr_t server_game_dll)
{
    const uintptr_t site = gSignatures.GetEngineSignature(sigs::engine_plugin_level_shutdown_tail);
    if (!site)
        return 0;
    BytePatch::mprotectAddr(site, int(level_shutdown_tail_offset + return_from_plugin_handler.size()), PROT_READ | PROT_EXEC);
    if (LeaRaxTarget(site + level_shutdown_lea_offset) != server_game_dll || !CodeMatches(site + level_shutdown_tail_offset, server_level_shutdown_load))
        return 0;
    return site + level_shutdown_tail_offset;
}

constexpr size_t send_tables_log_lea_offset   = 0x00;
constexpr size_t send_tables_slot_disp_offset = 0x19;
constexpr size_t send_tables_call_offset      = 0x1D;
constexpr size_t send_tables_array_lea_offset = 0x28;

static uintptr_t server_game_dll_global = 0;
static uintptr_t sv_init_send_tables    = 0;
static int get_all_server_classes_slot  = 0;
static bool send_tables_built           = false;

static uintptr_t RipLeaTarget(uintptr_t insn, uint8_t rex, uint8_t modrm)
{
    const auto *code = reinterpret_cast<const uint8_t *>(insn);
    if (code[0] != rex || code[1] != 0x8D || code[2] != modrm)
        return 0;
    return insn + 7 + *reinterpret_cast<const int32_t *>(code + 3);
}

static bool StringAt(uintptr_t module_addr, uintptr_t text, const char *expected)
{
    return text && SameModule(module_addr, text) && !std::strcmp(reinterpret_cast<const char *>(text), expected);
}

static bool FindSendTablesInit()
{
    const uintptr_t site = gSignatures.GetEngineSignature(sigs::engine_sv_init_send_tables_call);
    if (!site)
        return false;
    BytePatch::mprotectAddr(site, int(send_tables_call_offset + 5), PROT_READ | PROT_EXEC);
    if (!StringAt(site, RipLeaTarget(site + send_tables_log_lea_offset, 0x48, 0x3D), "SV_InitSendTables"))
        return false;
    const auto *call = reinterpret_cast<const uint8_t *>(site + send_tables_call_offset);
    if (call[0] != 0xE8)
        return false;
    const uintptr_t target = site + send_tables_call_offset + 5 + *reinterpret_cast<const int32_t *>(call + 1);
    BytePatch::mprotectAddr(target, int(send_tables_array_lea_offset + 7), PROT_READ | PROT_EXEC);
    if (!SameModule(site, target) || !StringAt(site, RipLeaTarget(target + send_tables_array_lea_offset, 0x4C, 0x2D), "SV_BuildSendTablesArray: too many SendTables!"))
        return false;
    sv_init_send_tables         = target;
    get_all_server_classes_slot = reinterpret_cast<const uint8_t *>(site)[send_tables_slot_disp_offset] / int(sizeof(void *));
    return true;
}

static void BuildClientSendTables()
{
    if (send_tables_built || !server_init_skip_applied)
        return;
    void *server_game_dll = *reinterpret_cast<void **>(server_game_dll_global);
    if (!server_game_dll)
        return;
    send_tables_built = true;
    using GetAllServerClassesFn = void *(*) (void *);
    const auto get_all_server_classes = (*reinterpret_cast<GetAllServerClassesFn **>(server_game_dll))[get_all_server_classes_slot];
    Dl_info info{};
    if (!dladdr(reinterpret_cast<void *>(get_all_server_classes), &info) || !info.dli_fname || !std::strstr(info.dli_fname, "server.so"))
    {
        logging::Info("nographics: IServerGameDLL::GetAllServerClasses is not in server.so, send tables not built");
        return;
    }
    void *server_classes = get_all_server_classes(server_game_dll);
    if (!server_classes)
    {
        logging::Info("nographics: the server game DLL returned no server classes, send tables not built");
        return;
    }
    reinterpret_cast<void (*)(void *)>(sv_init_send_tables)(server_classes);
    logging::Info("nographics: built the send tables for the server class table check");
}

static uintptr_t FindHostInitGameDllBranch()
{
    const uintptr_t site = gSignatures.GetEngineSignature(sigs::engine_host_init_gamedll_check);
    if (!site)
        return 0;
    BytePatch::mprotectAddr(site, int(host_init_gamedll_jz_offset + nop6.size()), PROT_READ | PROT_EXEC);
    const auto *lea = reinterpret_cast<const uint8_t *>(site + host_init_parm_lea_offset);
    const auto *jz  = reinterpret_cast<const uint8_t *>(site + host_init_gamedll_jz_offset);
    if (lea[0] != 0x48 || lea[1] != 0x8D || lea[2] != 0x35 || jz[0] != 0x0F || jz[1] != 0x84)
        return 0;
    const uintptr_t parm = site + host_init_parm_lea_offset + 7 + *reinterpret_cast<const int32_t *>(lea + 3);
    if (!SameModule(site, parm) || std::strcmp(reinterpret_cast<const char *>(parm), "-nogamedll"))
        return 0;
    return site + host_init_gamedll_jz_offset;
}

static InitRoutineEarly skip_server_game_init(
    []()
    {
        if (CommandLine()->FindParm("-cathook_gamedll"))
        {
            logging::Info("nographics: -cathook_gamedll given, the server game DLL is initialised as usual");
            return;
        }
        std::string client_name = "client.so", client_path;
        if (sharedobj::LocateSharedObject(client_name, client_path))
        {
            logging::Info("nographics: client.so is already loaded, too late to skip the server game DLL init");
            return;
        }
        const uintptr_t chapter_name = gSignatures.GetEngineSignature(sigs::engine_client_get_chapter_name);
        if (!chapter_name)
        {
            logging::Info("nographics: CEngineClient::GetChapterName not found, the server game DLL is initialised as usual");
            return;
        }
        BytePatch::mprotectAddr(chapter_name, 7, PROT_READ | PROT_EXEC);
        const uintptr_t server_game_dll = LeaRaxTarget(chapter_name);
        const uintptr_t level_shutdown  = server_game_dll ? FindLevelShutdownServerCall(server_game_dll) : 0;
        if (!level_shutdown)
        {
            logging::Info("nographics: CServerPlugin::LevelShutdown server call did not validate, the server game DLL is initialised as usual");
            return;
        }
        if (!FindSendTablesInit())
        {
            logging::Info("nographics: SV_InitSendTables did not validate, the server game DLL is initialised as usual");
            return;
        }
        const bool engine_flag = CommandLine()->FindParm("-nogamedll") != 0;
        const uintptr_t branch = engine_flag ? 0 : FindHostInitGameDllBranch();
        if (!engine_flag && !branch)
        {
            logging::Info("nographics: Host_Init -nogamedll check did not validate, the server game DLL is initialised as usual");
            return;
        }
        static BytePatch chapter_patch(chapter_name, chapter_name_stub);
        static BytePatch level_shutdown_patch(level_shutdown, return_from_plugin_handler);
        static BytePatch skip_patch(branch, nop6);
        chapter_patch.Patch();
        level_shutdown_patch.Patch();
        if (branch)
            skip_patch.Patch();
        if (!CodeMatches(chapter_name, chapter_name_stub) || !CodeMatches(level_shutdown, return_from_plugin_handler) || (branch && !CodeMatches(branch, nop6)))
        {
            logging::Info("nographics: a server game DLL patch did not apply, all of them were reverted");
            skip_patch.Shutdown();
            level_shutdown_patch.Shutdown();
            chapter_patch.Shutdown();
            return;
        }
        server_game_dll_global   = server_game_dll;
        server_init_skip_applied = true;
        logging::Info("nographics: server game DLL init will be skipped (%s)", engine_flag ? "-nogamedll on the command line" : "Host_Init patched");
    });

class EventProbe : public IGameEventListener2
{
public:
    void FireGameEvent(IGameEvent *) override
    {
    }
};

static bool EngineKnowsEvent(const char *name)
{
    static EventProbe probe;
    if (!g_IEventManager2->AddListener(&probe, name, false))
        return false;
    g_IEventManager2->RemoveListener(&probe);
    return true;
}

static void LoadServerGameEvents()
{
    static bool settled  = false;
    static bool reported = false;
    if (settled || !server_init_skip_applied || !g_IEventManager2 || !g_IEngine)
        return;
    if (EngineKnowsEvent("player_hurt"))
    {
        settled = true;
        logging::Info("nographics: the engine already knows the game events");
        return;
    }
    const int base = g_IEventManager2->LoadEventsFromFile("resource/gameevents.res");
    const int mod  = g_IEventManager2->LoadEventsFromFile("resource/ModEvents.res");
    settled        = EngineKnowsEvent("player_hurt");
    if (settled || !reported)
        logging::Info("nographics: loaded %d + %d game events from gameevents.res and ModEvents.res, which the skipped server game DLL init loads; player_hurt %s%s", base, mod, settled ? "is known now" : "is still unknown, retrying",
                      settled && g_IEngine->IsInGame() ? ", events reach this client after the next level load" : "");
    reported = true;
}

static void ReportServerInitSkip()
{
    static bool reported = false;
    if (reported || !server_init_skip_applied || !g_ICvar)
        return;
    reported = true;
    if (g_ICvar->FindVar("nb_update_frequency"))
        logging::Info("nographics: the server game DLL registered its cvars, so its init was not skipped");
    else
        logging::Info("nographics: confirmed, the server game DLL was not initialised");
}

struct ServerCvarStandIn
{
    const char *name;
    const char *value;
    int flags;
    const char *help;
};

constexpr int gamemode_cvar_flags = FCVAR_REPLICATED | FCVAR_NOTIFY | FCVAR_DEVELOPMENTONLY;

static const ServerCvarStandIn server_cvar_stand_ins[] = {
    { "tf_gamemode_arena", "0", gamemode_cvar_flags, "" },
    { "tf_gamemode_cp", "0", gamemode_cvar_flags, "" },
    { "tf_gamemode_ctf", "0", gamemode_cvar_flags, "" },
    { "tf_gamemode_sd", "0", gamemode_cvar_flags, "" },
    { "tf_gamemode_rd", "0", gamemode_cvar_flags, "" },
    { "tf_gamemode_pd", "0", gamemode_cvar_flags, "" },
    { "tf_gamemode_tc", "0", gamemode_cvar_flags, "" },
    { "tf_gamemode_payload", "0", gamemode_cvar_flags, "" },
    { "tf_gamemode_mvm", "0", gamemode_cvar_flags, "" },
    { "tf_gamemode_passtime", "0", gamemode_cvar_flags, "" },
    { "tf_gamemode_misc", "0", gamemode_cvar_flags, "" },
    { "tf_caplinear", "1", FCVAR_REPLICATED | FCVAR_DEVELOPMENTONLY, "If set to 1, teams must capture control points linearly." },
    { "tf_powerup_mode", "0", FCVAR_NOTIFY, "" },
    { "tf_bot_offline_practice", "0", 0, "" },
    { "mp_idlemaxtime", "3", FCVAR_GAMEDLL, "Maximum time a player is allowed to be idle (in minutes)" },
    { "sv_maxusrcmdprocessticks", "24", FCVAR_NOTIFY, "" },
    { "sv_usercmd_custom_random_seed", "1", FCVAR_CHEAT, "" },
};

static std::vector<ConVar *> stand_in_cvars;

static void RegisterServerCvarStandIns()
{
    if (!server_init_skip_applied || !g_ICvar || !stand_in_cvars.empty())
        return;
    for (const auto &entry : server_cvar_stand_ins)
    {
        if (g_ICvar->FindVar(entry.name))
            continue;
        auto *var = new ConVar(entry.name, entry.value, entry.flags, entry.help);
        g_ICvar->RegisterConCommand(var);
        stand_in_cvars.push_back(var);
    }
    logging::Info("nographics: registered %zu of %zu server-only cvars the client reads, since the server game DLL is not initialised", stand_in_cvars.size(), sizeof(server_cvar_stand_ins) / sizeof(server_cvar_stand_ins[0]));
}

static void ReportServerCvarStandIns()
{
    static bool was_in_game = false;
    const bool in_game      = g_IEngine && g_IEngine->IsInGame();
    if (in_game == was_in_game)
        return;
    was_in_game = in_game;
    if (!in_game || stand_in_cvars.empty())
        return;
    std::string changed;
    for (ConVar *var : stand_in_cvars)
    {
        if (!std::strcmp(var->GetString(), var->GetDefault()))
            continue;
        changed += changed.empty() ? "" : ", ";
        changed += std::string(var->GetName()) + "=" + var->GetString();
    }
    logging::Info("nographics: server-only cvars on this server: %s", changed.empty() ? "all at their defaults" : changed.c_str());
}

constexpr unsigned scan_release_idle_ms           = 10000;
constexpr unsigned missing_asset_report_interval_ms = 600000;
static settings::Boolean hide_missing_assets{ "hack.nullgraphics.hide-missing-assets", "true" };

static const char *const missing_asset_messages[] = {
    "Missing map material: ",
    "CMaterial::PrecacheVars: error loading vmt file for ",
    "MDLCache: Failed load of .VVD data for ",
    "MDLCache: Failed load of .VTX data for ",
    "QueuedLoader:: I/O Error on ",
    "No such variable \"$",
    "Unable to load sprite material ",
    "--- Missing Vgui material ",
    "##### CTexture::LoadTextureBitsFromFile couldn't find ",
};

static std::atomic<SpewOutputFunc_t> forwarded_spew{ nullptr };
static std::atomic<unsigned> hidden_messages{ 0 };

static bool IsMissingAssetMessage(const char *msg)
{
    if (!msg)
        return false;
    while (*msg == ' ' || *msg == '\n')
        ++msg;
    for (const char *prefix : missing_asset_messages)
        if (!std::strncmp(msg, prefix, std::strlen(prefix)))
            return true;
    return !std::strncmp(msg, "Failed to create ", 17) && std::strstr(msg, " particles.");
}

static SpewRetval_t MissingAssetSpewFilter(SpewType_t type, const char *msg)
{
    if ((type == SPEW_MESSAGE || type == SPEW_WARNING) && IsMissingAssetMessage(msg))
    {
        hidden_messages.fetch_add(1, std::memory_order_relaxed);
        return SPEW_CONTINUE;
    }
    const SpewOutputFunc_t next = forwarded_spew.load(std::memory_order_acquire);
    return next ? next(type, msg) : SPEW_CONTINUE;
}

static void RemoveMissingAssetFilter()
{
    const SpewOutputFunc_t next = forwarded_spew.load(std::memory_order_acquire);
    if (next && GetSpewOutputFunc() == MissingAssetSpewFilter)
        SpewOutputFunc(next);
}

static void UpdateMissingAssetFilter()
{
    if (!*hide_missing_assets)
    {
        RemoveMissingAssetFilter();
        return;
    }
    const SpewOutputFunc_t current = GetSpewOutputFunc();
    if (current && current != MissingAssetSpewFilter)
    {
        forwarded_spew.store(current, std::memory_order_release);
        SpewOutputFunc(MissingAssetSpewFilter);
    }
    static Timer report{};
    static unsigned reported = 0;
    if (report.test_and_set(missing_asset_report_interval_ms))
    {
        const unsigned total = hidden_messages.load(std::memory_order_relaxed);
        if (total != reported)
            logging::Info("nographics: hid %u missing-asset console messages so far (%u since the last report)", total, total - reported);
        reported = total;
    }
}

static settings::Boolean tune_cvars{ "hack.nullgraphics.tune-cvars", "true" };

struct TunedCvar
{
    const char *name;
    const char *value;
};

static const TunedCvar tuned_cvars[] = {
    { "r_unloadlightmaps", "1" }, { "r_drawropes", "0" }, { "tf_clientsideeye_lookats", "0" }, { "cl_ragdoll_physics_enable", "0" }, { "cl_ragdoll_forcefade", "1" }, { "cl_phys_props_enable", "0" }, { "props_break_max_pieces", "0" }, { "cl_ejectbrass", "0" }, { "cl_jiggle_bone_framerate_cutoff", "9999" }, { "r_lightcache_zbuffercache", "0" },
};

struct AppliedCvar
{
    ConVar *var;
    int flags;
    std::string value;
};

static std::vector<AppliedCvar> applied_cvars;
static bool cvars_done   = false;
static int cvar_attempts = 0;

static void ApplyTunedCvars()
{
    if (cvars_done || !*tune_cvars || !g_ICvar)
        return;

    bool all_found = true;
    for (const auto &entry : tuned_cvars)
        if (!g_ICvar->FindVar(entry.name))
            all_found = false;
    if (!all_found && ++cvar_attempts < 10)
        return;

    cvars_done = true;
    for (const auto &entry : tuned_cvars)
    {
        ConVar *var = g_ICvar->FindVar(entry.name);
        if (!var)
        {
            logging::Info("nographics: cvar %s not found, left alone", entry.name);
            continue;
        }
        applied_cvars.push_back(AppliedCvar{ var, var->m_nFlags, var->GetString() });
        var->m_nFlags &= ~FCVAR_CHEAT;
        var->SetValue(entry.value);
    }
    logging::Info("nographics: set %zu textmode cvars", applied_cvars.size());
}

static void RevertTunedCvars()
{
    for (auto &entry : applied_cvars)
    {
        entry.var->SetValue(entry.value.c_str());
        entry.var->m_nFlags = entry.flags;
    }
    applied_cvars.clear();
    cvars_done    = false;
    cvar_attempts = 0;
}

constexpr size_t vgui_model_serial_bump_slot = 31;
constexpr size_t vgui_model_serial_read_slot = 32;
static const std::vector<unsigned char> vgui_model_serial_bump = { 0x83, 0x47, 0x5C, 0x01, 0xC3 };
static const std::vector<unsigned char> vgui_model_serial_read = { 0x8B, 0x47, 0x5C, 0xC3 };
static void *model_serial_owner                                = nullptr;
static void (*bump_model_serial)(void *)                       = nullptr;

static void BumpModelSerial()
{
    if (bump_model_serial && model_serial_owner)
        bump_model_serial(model_serial_owner);
}

static bool LocateModelSerial()
{
    auto &vgui2 = sharedobj::vgui2();
    if (!vgui2.fptr)
        return false;
    void *vgui = vgui2.CreateInterface("VGUI_ivgui008");
    if (!vgui)
        return false;
    const auto *vtable = *reinterpret_cast<uintptr_t *const *>(vgui);
    const uintptr_t bump = vtable[vgui_model_serial_bump_slot];
    const uintptr_t read = vtable[vgui_model_serial_read_slot];
    if (!SameModule(bump, uintptr_t(vgui)) || !SameModule(read, uintptr_t(vgui)) || !CodeMatches(bump, vgui_model_serial_bump) || !CodeMatches(read, vgui_model_serial_read))
        return false;
    model_serial_owner = vgui;
    bump_model_serial  = reinterpret_cast<void (*)(void *)>(bump);
    return true;
}

struct ClientStub
{
    const char *name;
    const char *signature;
    std::vector<unsigned char> original;
    std::vector<unsigned char> patch;
};

static const std::vector<unsigned char> stub_return      = { 0xC3 };
static const std::vector<unsigned char> stub_return_zero = { 0x31, 0xC0, 0xC3 };
static const std::vector<unsigned char> push_rbp         = { 0x55 };
static const std::vector<unsigned char> push_rbp_mov     = { 0x55, 0x48, 0x89 };

static const ClientStub client_stubs[] = {
    { "view_render_render", sigs::view_render_render, push_rbp, { 0x31, 0xC0, 0x40, 0xC3 } },
    { "view_render_perform_screen_space_effects", sigs::view_render_perform_screen_space_effects, push_rbp, stub_return },
    { "view_render_perform_screen_overlay", sigs::view_render_perform_screen_overlay, push_rbp, stub_return },
    { "menu_model_anim_events", sigs::menu_model_anim_events, push_rbp, stub_return },
    { "menu_model_update", sigs::menu_model_update, push_rbp, stub_return },
    { "menu_model_bodygroups", sigs::menu_model_bodygroups, push_rbp, stub_return },
    { "menu_model_apply_sequence", sigs::menu_model_apply_sequence, push_rbp, stub_return },
    { "menu_item_model_set", sigs::menu_item_model_set, push_rbp, stub_return },
    { "mdl_panel_on_tick", sigs::mdl_panel_on_tick, push_rbp, stub_return },
    { "model_panel_on_tick", sigs::model_panel_on_tick, push_rbp, stub_return },
    { "particle_system_client_think", sigs::particle_system_client_think, { 0x80, 0xBF }, stub_return },
    { "particle_config_read", sigs::particle_config_read, push_rbp_mov, stub_return_zero },
    { "particle_system_mgr_precache", sigs::particle_system_mgr_precache, push_rbp, stub_return },
    { "update_id_target", sigs::update_id_target, push_rbp, stub_return },
    { "tf_player_fire_bullet", sigs::tf_player_fire_bullet, push_rbp, stub_return },
    { "break_model_create_single", sigs::break_model_create_single, push_rbp_mov, stub_return_zero },
};

constexpr size_t html_gate_offset = 0x19;
static const std::vector<unsigned char> html_gate_original = { 0x48, 0x85, 0xFF };
static const std::vector<unsigned char> html_gate_patch    = { 0x48, 0x31, 0xFF };

static std::mutex client_patch_mutex;
static bool client_patches_done = false;
static std::vector<std::unique_ptr<BytePatch>> client_patches;
static std::atomic<int> model_ticks_disabled{ 0 };

static bool ApplyCheckedPatch(const char *name, uintptr_t addr, const std::vector<unsigned char> &original, const std::vector<unsigned char> &patch)
{
    if (!addr)
    {
        logging::Info("nographics: %s not found, left alone", name);
        return false;
    }
    if (!CodeMatches(addr, original))
    {
        logging::Info("nographics: %s has unexpected bytes, left alone", name);
        return false;
    }
    client_patches.push_back(std::make_unique<BytePatch>(addr, patch));
    client_patches.back()->Patch();
    return true;
}

static void SetTextmodeFlag()
{
    const uintptr_t store = gSignatures.GetClientSignature(sigs::client_textmode_flag_store);
    if (!store)
        return;
    BytePatch::mprotectAddr(store, 14, PROT_READ | PROT_EXEC);
    auto *flag = reinterpret_cast<bool *>(store + 14 + *reinterpret_cast<int *>(store + 9));
    BytePatch::mprotectAddr(uintptr_t(flag), 1, PROT_READ | PROT_WRITE | PROT_EXEC);
    *flag = true;
}

static settings::Boolean trim_paint_kits{ "hack.nullgraphics.trim-paint-kits", "true" };
static DetourHook proto_parse_detour;
static std::atomic<unsigned> trimmed_paint_kits{ 0 };

static bool IsPaintKitDefinition(void *definition)
{
    const auto *info = static_cast<const std::type_info *>((*reinterpret_cast<void ***>(definition))[-1]);
    if (!info)
        return false;
    const char *name = info->name();
    return !std::strcmp(name, "18CPaintKitOperation") || !std::strcmp(name, "23CPaintKitItemDefinition") || !std::strcmp(name, "19CPaintKitDefinition");
}

static int LeadingHeaderSize(const unsigned char *message, int size)
{
    if (size < 2 || message[0] != 0x0A)
        return 0;
    int length = 0;
    for (int i = 1; i < size && i <= 4; ++i)
    {
        length |= (message[i] & 0x7F) << 7 * (i - 1);
        if (!(message[i] & 0x80))
            return length <= size - i - 1 ? length + i + 1 : 0;
    }
    return 0;
}

static bool ProtoDefinitionParse_hook(void *definition, CUtlBuffer &buffer, void *errors)
{
    using ProtoParseFn = bool (*)(void *, CUtlBuffer &, void *);
    const auto original = reinterpret_cast<ProtoParseFn>(proto_parse_detour.GetOriginalFunc());
    if (!*trim_paint_kits || buffer.IsText() || !IsPaintKitDefinition(definition))
        return original(definition, buffer, errors);
    const int start     = buffer.TellGet();
    const int full_size = buffer.GetInt();
    const auto *message = full_size > 0 ? static_cast<const unsigned char *>(buffer.PeekGet(full_size, 0)) : nullptr;
    const int header    = message ? LeadingHeaderSize(message, full_size) : 0;
    if (header <= 0 || header >= full_size)
    {
        buffer.SeekGet(CUtlBuffer::SEEK_HEAD, start);
        return original(definition, buffer, errors);
    }
    std::vector<unsigned char> trimmed(sizeof(int) + size_t(header));
    std::memcpy(trimmed.data(), &header, sizeof(int));
    std::memcpy(trimmed.data() + sizeof(int), message, size_t(header));
    CUtlBuffer header_only(trimmed.data(), int(trimmed.size()), CUtlBuffer::READ_ONLY);
    const bool result = original(definition, header_only, errors);
    buffer.SeekGet(CUtlBuffer::SEEK_CURRENT, full_size);
    trimmed_paint_kits.fetch_add(1, std::memory_order_relaxed);
    return result;
}

static void ReportTrimmedPaintKits()
{
    static unsigned reported = 0;
    static int quiet_ticks   = 0;
    const unsigned total     = trimmed_paint_kits.load(std::memory_order_relaxed);
    if (total == reported)
    {
        if (quiet_ticks >= 0 && ++quiet_ticks == 5 && total)
        {
            logging::Info("nographics: trimmed %u paint kit definitions to their headers", total);
            quiet_ticks = -1;
        }
        return;
    }
    reported    = total;
    quiet_ticks = 0;
}

static void ApplyClientTextmodePatches(const char *when)
{
    std::lock_guard<std::mutex> lock(client_patch_mutex);
    if (client_patches_done)
        return;
    int applied = 0, ticks = 0;
    const int total = int(sizeof(client_stubs) / sizeof(client_stubs[0])) + 2;
    for (const auto &stub : client_stubs)
    {
        if (!ApplyCheckedPatch(stub.name, gSignatures.GetClientSignature(stub.signature), stub.original, stub.patch))
            continue;
        ++applied;
        if (!std::strcmp(stub.name, "mdl_panel_on_tick") || !std::strcmp(stub.name, "model_panel_on_tick"))
            ++ticks;
    }
    for (int occurrence = 0; occurrence < 2; ++occurrence)
        if (ApplyCheckedPatch(occurrence ? "html_createbrowser_gate_b" : "html_createbrowser_gate_a", SigAdd(CSignature::GetClientSignatureOccurrence(sigs::html_createbrowser_gate, occurrence), html_gate_offset), html_gate_original, html_gate_patch))
            ++applied;
    if (!applied)
    {
        logging::Info("nographics: no client textmode patch resolved %s, retrying later", when);
        return;
    }
    client_patches_done  = true;
    model_ticks_disabled = ticks;
    SetTextmodeFlag();
    const uintptr_t parse = gSignatures.GetClientSignature(sigs::proto_definition_parse);
    if (parse && CodeMatches(parse, push_rbp_mov))
        proto_parse_detour.Init(parse, reinterpret_cast<void *>(ProtoDefinitionParse_hook));
    logging::Info("nographics: %d/%d client textmode patches applied %s, paint kit trimming %s", applied, total, when, proto_parse_detour.GetOriginalFunc() ? "on" : "unavailable");
}

void nographics::OnClientLoaded(void *handle)
{
    auto *map = static_cast<link_map *>(handle);
    if (!map || !map->l_name || !*map->l_name)
        return;
    char resolved[PATH_MAX];
    sharedobj::SharedObject module{ "client.so", false };
    module.path = realpath(map->l_name, resolved) ? resolved : map->l_name;
    module.lmap = map;
    if (access(module.path.c_str(), R_OK) != 0)
    {
        logging::Info("nographics: client.so at %s is not readable, client patches wait for cathook init", module.path.c_str());
        return;
    }
    gSignatures.GetSignature(sigs::client_textmode_flag_store, module, CSignature_space::client);
    ApplyClientTextmodePatches("at client.so load");
}

static void GuardModelPanels()
{
    const bool serial = LocateModelSerial();
    if (serial)
    {
        EC::Register(EC::LevelShutdown, BumpModelSerial, "nographics_model_serial_shutdown");
        EC::Register(EC::LevelInit, BumpModelSerial, "nographics_model_serial_init");
    }
    logging::Info("nographics: model panel ticks disabled %d/2, model serial refresh on level change %s", model_ticks_disabled.load(), serial ? "on" : "unavailable");
}

static InitRoutine textmode_tuning(
    []()
    {
        RegisterServerCvarStandIns();
        tune_cvars.installChangeCallback(
            [](settings::VariableBase<bool> &, bool after)
            {
                if (!after)
                    RevertTunedCvars();
            });
        EC::Register(
            EC::Paint,
            []()
            {
                static Timer timer{};
                if (!timer.test_and_set(1000))
                    return;
                LoadServerGameEvents();
                BuildClientSendTables();
                UpdateMissingAssetFilter();
                ApplyTunedCvars();
                ReportServerInitSkip();
                ReportServerCvarStandIns();
                ReportTrimmedPaintKits();
                CSignature::ReleaseScanPages(scan_release_idle_ms);
            },
            "nographics_textmode_tuning");
        EC::Register(EC::Shutdown, RemoveMissingAssetFilter, "nographics_spew_filter_shutdown");
    });
#endif

static Timer signon_timer;
static InitRoutine nullifiy_textmode2(
    []()
    {
        null_graphics.installChangeCallback(
            [](settings::VariableBase<bool> &, bool after)
            {
                if (after)
                    ReduceRamUsage();
                else
                    UnHookFs();
            });
#if ENABLE_TEXTMODE
        ReduceRamUsage();
        ApplyClientTextmodePatches("at cathook init");
        SetTextmodeFlag();
        static BytePatch patch_vox(gSignatures.GetEngineSignature, sigs::vox_shutdown_bad_vcall, 0x22, { 0x90, 0x90, 0x90 });
        static BytePatch patch_scene(gSignatures.GetServerSignature, sigs::server_scene_entity_should_transmit, 0x0, { 0xB8, 0x00, 0x00, 0x00, 0x00, 0xC3 });
        static BytePatch patch_base(gSignatures.GetServerSignature, sigs::server_base_entity_should_transmit, 0x0, { 0xB8, 0x00, 0x00, 0x00, 0x00, 0xC3 });
        patch_vox.Patch();
        patch_scene.Patch();
        patch_base.Patch();
        GuardModelPanels();
#endif
    });
