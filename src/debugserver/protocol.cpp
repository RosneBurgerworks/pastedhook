#include "debugserver/protocol.hpp"

namespace debugserver
{

bool parse_request(const std::string &line, Request &out, std::string &error)
{
    error.clear();

    if (line.size() > kMaxLineBytes)
    {
        error = "request line exceeds " + std::to_string(kMaxLineBytes) + " bytes";
        return false;
    }

    // allow_exceptions = false: binary or malformed input yields a discarded
    // value instead of unwinding out of the worker thread, where an escaping
    // exception would call std::terminate and take the game with it.
    const nlohmann::json parsed = nlohmann::json::parse(line, nullptr, false);
    if (parsed.is_discarded() || !parsed.is_object())
    {
        error = "not a JSON object";
        return false;
    }

    const auto method = parsed.find("method");
    if (method == parsed.end() || !method->is_string())
    {
        error = "missing or non-string \"method\"";
        return false;
    }

    out = Request{};
    out.method = method->get<std::string>();

    const auto id = parsed.find("id");
    if (id != parsed.end() && id->is_number_integer())
        out.id = id->get<long>();

    const auto params = parsed.find("params");
    if (params != parsed.end() && params->is_object())
        out.params = *params;
    else
        out.params = nlohmann::json::object();

    return true;
}

std::string reply_ok(long id, const nlohmann::json &result)
{
    nlohmann::json reply;
    reply["id"]     = id;
    reply["ok"]     = true;
    reply["result"] = result;
    return reply.dump() + "\n";
}

std::string reply_error(long id, const std::string &message)
{
    nlohmann::json reply;
    reply["id"]    = id;
    reply["ok"]    = false;
    reply["error"] = message;
    return reply.dump() + "\n";
}

} // namespace debugserver
