#pragma once

#include "debugserver/protocol.hpp"

namespace debugserver::methods
{

// Executes a request. Always runs on the game thread, never on the socket
// thread. Returns either {"result": ...} or {"error": "..."}.
nlohmann::json dispatch(const Request &request);

} // namespace debugserver::methods
