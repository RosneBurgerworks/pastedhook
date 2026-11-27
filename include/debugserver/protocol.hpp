#pragma once

#include <cstddef>
#include <string>

// vgui/VGUI.h (reached through common.hpp) does `#define null 0L`, which
// collides with nlohmann::value_t::null. Hide it across this include and put it
// back afterwards, so translation units that rely on the macro are unaffected.
#ifdef null
#pragma push_macro("null")
#undef null
#define DEBUGSERVER_RESTORED_NULL 1
#endif

#include "json.hpp"

#ifdef DEBUGSERVER_RESTORED_NULL
#pragma pop_macro("null")
#undef DEBUGSERVER_RESTORED_NULL
#endif

namespace debugserver
{

// A single request line larger than this is refused and the client dropped,
// so a peer that never sends a newline cannot grow our buffer without bound.
constexpr std::size_t kMaxLineBytes = 65536;

struct Request
{
    long id{ 0 };
    std::string method{};
    nlohmann::json params = nlohmann::json::object();
};

// Parses one line into `out`. Returns false and fills `error` on malformed
// input. Never throws: an exception escaping the worker thread would call
// std::terminate and take the game with it, so parsing uses the non-throwing
// form rather than relying on a catch block.
bool parse_request(const std::string &line, Request &out, std::string &error);

// Both builders return exactly one line, terminated with '\n'.
std::string reply_ok(long id, const nlohmann::json &result);
std::string reply_error(long id, const std::string &message);

} // namespace debugserver
