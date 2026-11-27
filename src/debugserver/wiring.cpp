#include "config.h"

#if ENABLE_DEBUG_SERVER

#include "common.hpp"
#include "debugserver/methods.hpp"
#include "debugserver/server.hpp"
#include "hooks/HookTools.hpp"

namespace debugserver
{

static Server server;

void Init()
{
    if (!server.start(methods::dispatch))
    {
        logging::Info("debugserver: not started (%s)", server.last_error().c_str());
        return;
    }
    logging::Info("debugserver: listening on %s", server.socket_path().c_str());

    // Drained on the game thread. In a graphics build EC::Paint only runs while
    // isHackActive(), so with the hack disabled requests time out with the
    // diagnostic in kTimeoutMessage rather than hanging.
    EC::Register(EC::Paint, [] { server.drain(); }, "debugserver_drain", EC::very_late);
    EC::Register(EC::Shutdown, [] { server.stop(); }, "debugserver_stop", EC::very_late);
}

} // namespace debugserver

#endif
