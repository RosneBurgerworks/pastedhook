#include "bytepatch.hpp"
#include "core/logging.hpp"
#include "core/sigs.hpp"
#include "copypasted/CSignature.h"
#include "core/sharedobj.hpp"
#include "config.h"
#include "nographics.hpp"

#include <cstring>
#include <dlfcn.h>
#include <unistd.h>

#if ENABLE_TEXTMODE
#define CATHOOK_DLOPEN_VISIBILITY "default"
#else
#define CATHOOK_DLOPEN_VISIBILITY "hidden"
#endif

// This is specifically for preload, and removes the source lock from the launcher. The only other way is bytepatching hl2_linux directly...
typedef void *(*dlopen_t)(const char *__file, int __mode);
__attribute__((visibility(CATHOOK_DLOPEN_VISIBILITY))) void *dlopen(const char *__file, int __mode) __THROWNL
{
    static const dlopen_t dlopen_fn = (dlopen_t) dlsym(RTLD_NEXT, "dlopen");

    auto ret = dlopen_fn(__file, __mode);
    if (!__file)
        return ret;

#if ENABLE_TEXTMODE
    if (ret && !(__mode & RTLD_NOLOAD))
    {
        const char *slash = strrchr(__file, '/');
        if (!strcmp(slash ? slash + 1 : __file, "client.so"))
            nographics::OnClientLoaded(ret);
    }
#endif

    if (!strcmp(__file, "bin/launcher.so"))
    {
        logging::Info("Intercepted launcher.so");
        logging::Info("Waiting for cathook to load Launcher symbols...");
        while (sharedobj::launcher().lmap == nullptr)
            usleep(10);
        logging::Info("Loaded Launcher symbols");
        static uintptr_t launcher_sig      = gSignatures.GetLauncherSignature(sigs::launcher_source_lock);
        static BytePatch LauncherBytePatch = BytePatch(launcher_sig, { 0xB8, 0x01, 0x00, 0x00, 0x00, 0xC3 });
        LauncherBytePatch.Patch();
        logging::Info("Removed source lock %d", errno);
    }
    return ret;
}
