#include "config.h"

#if ENABLE_DEBUG_SERVER

#include "common.hpp"
#include "debugserver/memory.hpp"
#include "debugserver/methods.hpp"
#include "debugserver/server.hpp"

#include <cstdio>
#include <deque>
#include <fstream>
#include <pwd.h>
#include <sstream>
#include <cstdlib>
#include <cstring>
#include <algorithm>
#include <unistd.h>

namespace debugserver::methods
{

namespace
{

nlohmann::json error(const std::string &message)
{
    return nlohmann::json{ { "error", message } };
}

nlohmann::json result(nlohmann::json value)
{
    return nlohmann::json{ { "result", std::move(value) } };
}

std::string hex(std::uintptr_t value)
{
    char buffer[32];
    std::snprintf(buffer, sizeof(buffer), "0x%lx", static_cast<unsigned long>(value));
    return buffer;
}

// Accepts "0x..." or decimal.
bool parse_address(const nlohmann::json &params, const char *key, std::uintptr_t &out, std::string &err)
{
    const auto it = params.find(key);
    if (it == params.end())
    {
        err = std::string("missing \"") + key + "\"";
        return false;
    }
    if (it->is_number_unsigned())
    {
        out = it->get<std::uintptr_t>();
        return true;
    }
    if (it->is_string())
    {
        const std::string text = it->get<std::string>();
        try
        {
            out = static_cast<std::uintptr_t>(std::stoull(text, nullptr, 0));
            return true;
        }
        catch (...)
        {
            err = std::string("\"") + key + "\" is not a number";
            return false;
        }
    }
    err = std::string("\"") + key + "\" must be a number or a string";
    return false;
}

const char *type_name(settings::VariableType type)
{
    switch (type)
    {
    case settings::VariableType::BOOL: return "bool";
    case settings::VariableType::INT: return "int";
    case settings::VariableType::FLOAT: return "float";
    case settings::VariableType::STRING: return "string";
    case settings::VariableType::COLOR: return "color";
    case settings::VariableType::KEY: return "key";
    }
    return "unknown";
}

std::string log_path()
{
    const passwd *pw = getpwuid(getuid());
    const std::string user = (pw != nullptr && pw->pw_name != nullptr) ? pw->pw_name : "unknown";
    return "/tmp/cathook-" + user + "-" + std::to_string(getpid()) + ".log";
}

nlohmann::json vector_json(const Vector &v)
{
    return nlohmann::json{ { "x", v.x }, { "y", v.y }, { "z", v.z } };
}

// ------------------------------------------------------------------ methods

nlohmann::json m_ping(const Request &)
{
    nlohmann::json out;
    out["pid"]         = getpid();
    out["map"]         = GetLevelName();
    out["in_game"]     = g_IEngine != nullptr && g_IEngine->IsInGame();
    out["hack_active"] = isHackActive();
    out["socket"]      = default_socket_path();
    return result(out);
}

nlohmann::json m_list_settings(const Request &)
{
    nlohmann::json list = nlohmann::json::array();
    for (auto &entry : settings::Manager::instance().registered)
    {
        nlohmann::json item;
        item["name"]    = entry.first;
        item["type"]    = type_name(entry.second.type);
        item["value"]   = entry.second.variable.toString();
        item["default"] = entry.second.defaults;
        list.push_back(std::move(item));
    }
    return result(nlohmann::json{ { "settings", std::move(list) } });
}

nlohmann::json m_get_setting(const Request &request)
{
    const auto name = request.params.find("name");
    if (name == request.params.end() || !name->is_string())
        return error("missing \"name\"");

    const std::string key = name->get<std::string>();
    auto &registered      = settings::Manager::instance().registered;
    const auto entry      = registered.find(key);
    if (entry == registered.end())
        return error("no such setting: " + key);

    nlohmann::json out;
    out["name"]    = entry->first;
    out["type"]    = type_name(entry->second.type);
    out["value"]   = entry->second.variable.toString();
    out["default"] = entry->second.defaults;
    return result(out);
}

nlohmann::json m_list_commands(const Request &)
{
    nlohmann::json list = nlohmann::json::array();
    for (const CatCommand *command : commandRegistrationArray())
    {
        if (command == nullptr)
            continue;
        list.push_back(nlohmann::json{ { "name", command->name }, { "help", command->help } });
    }
    return result(nlohmann::json{ { "commands", std::move(list) } });
}

struct MapRegion
{
    std::uintptr_t begin{ 0 };
    std::uintptr_t end{ 0 };
    bool executable{ false };
    bool shared{ false };
    std::string path;
};

// One pass over /proc/self/maps. module_info, resolve_address and find_pattern
// all need it, and it is the only honest source for where a module actually is.
std::vector<MapRegion> read_maps()
{
    std::vector<MapRegion> regions;
    std::ifstream maps("/proc/self/maps");
    if (!maps.is_open())
        return regions;

    std::string line;
    while (std::getline(maps, line))
    {
        unsigned long begin = 0, end = 0;
        char perms[8]{};
        if (std::sscanf(line.c_str(), "%lx-%lx %7s", &begin, &end, perms) != 3)
            continue;
        MapRegion region;
        region.begin      = begin;
        region.end        = end;
        region.executable = perms[2] == 'x';
        // CSignature mmaps each module MAP_SHARED to scan it, producing a second
        // mapping of the same path that is often BELOW the real ELF load. Taking
        // the minimum across every mapping would report that scratch copy as the
        // module base and skew every offset.
        region.shared = perms[3] == 's';
        const std::size_t slash = line.find('/');
        if (slash != std::string::npos)
            region.path = line.substr(slash);
        regions.push_back(std::move(region));
    }
    return regions;
}

nlohmann::json m_module_info(const Request &)
{
    const std::vector<MapRegion> regions = read_maps();
    if (regions.empty())
        return error("cannot read /proc/self/maps");

    // Collapse the many mappings of one file into a single base/end pair.
    std::vector<std::string> order;
    std::unordered_map<std::string, std::pair<std::uintptr_t, std::uintptr_t>> ranges;
    for (const MapRegion &region : regions)
    {
        if (region.path.empty() || region.shared)
            continue;
        auto found = ranges.find(region.path);
        if (found == ranges.end())
        {
            ranges.emplace(region.path, std::make_pair(region.begin, region.end));
            order.push_back(region.path);
        }
        else
        {
            found->second.first  = std::min(found->second.first, region.begin);
            found->second.second = std::max(found->second.second, region.end);
        }
    }

    nlohmann::json list = nlohmann::json::array();
    for (const std::string &path : order)
    {
        const auto &range = ranges[path];
        list.push_back(nlohmann::json{ { "path", path },
                                       { "base", hex(range.first) },
                                       { "size", range.second - range.first } });
    }
    return result(nlohmann::json{ { "modules", std::move(list) } });
}

// Which module an absolute address belongs to, and its offset within it. The
// inverse of module_info, and the arithmetic you otherwise do by hand every
// time a backtrace or a vtable slot hands you a raw pointer.
nlohmann::json m_resolve_address(const Request &request)
{
    std::uintptr_t address = 0;
    std::string err;
    if (!parse_address(request.params, "address", address, err))
        return error(err);

    const std::vector<MapRegion> regions = read_maps();
    std::uintptr_t base = 0;
    std::string path;
    for (const MapRegion &region : regions)
    {
        if (region.path.empty())
            continue;
        if (base == 0 || region.path != path)
        {
            // First mapping of each file is its base.
            if (region.path != path)
            {
                path = region.path;
                base = region.begin;
            }
        }
        if (address >= region.begin && address < region.end)
        {
            // Walk back to the lowest mapping of this same file.
            std::uintptr_t lowest = region.begin;
            for (const MapRegion &other : regions)
                if (other.path == region.path && !other.shared)
                    lowest = std::min(lowest, other.begin);
            return result(nlohmann::json{ { "address", hex(address) },
                                          { "module", region.path },
                                          { "base", hex(lowest) },
                                          { "offset", hex(address - lowest) },
                                          { "executable", region.executable } });
        }
    }
    return error("address is not inside any mapped region");
}

nlohmann::json m_log_tail(const Request &request)
{
    int count = 100;
    const auto n = request.params.find("lines");
    if (n != request.params.end() && n->is_number_integer())
        count = n->get<int>();
    if (count <= 0)
        count = 100;
    if (count > 1000)
        count = 1000;

    const std::string path = log_path();
    std::ifstream file(path);
    if (!file.is_open())
        return error("cannot open " + path);

    std::deque<std::string> tail;
    std::string line;
    while (std::getline(file, line))
    {
        tail.push_back(line);
        if (static_cast<int>(tail.size()) > count)
            tail.pop_front();
    }

    nlohmann::json list = nlohmann::json::array();
    for (auto &entry : tail)
        list.push_back(entry);
    return result(nlohmann::json{ { "path", path }, { "lines", std::move(list) } });
}

nlohmann::json m_read_memory(const Request &request)
{
    std::uintptr_t address = 0;
    std::string err;
    if (!parse_address(request.params, "address", address, err))
        return error(err);

    std::size_t length = 64;
    const auto len = request.params.find("length");
    if (len != request.params.end() && len->is_number_unsigned())
        length = len->get<std::size_t>();

    std::vector<std::uint8_t> bytes;
    const ReadResult read = read_memory(address, length, bytes);
    if (!read.ok)
        return error(read.error);

    std::string encoded;
    encoded.reserve(bytes.size() * 2);
    for (const std::uint8_t byte : bytes)
    {
        char pair[3];
        std::snprintf(pair, sizeof(pair), "%02x", byte);
        encoded += pair;
    }

    return result(nlohmann::json{ { "address", hex(address) }, { "length", bytes.size() }, { "hex", encoded } });
}

nlohmann::json m_read_vtable_slot(const Request &request)
{
    std::uintptr_t pointer = 0;
    std::string err;
    if (!parse_address(request.params, "pointer", pointer, err))
        return error(err);

    const auto slot_field = request.params.find("slot");
    if (slot_field == request.params.end() || !slot_field->is_number_integer())
        return error("missing \"slot\"");
    const long slot = slot_field->get<long>();
    if (slot < 0 || slot > 4095)
        return error("slot out of range");

    // Default: treat `pointer` as an object and read its vtable pointer first.
    bool dereference = true;
    const auto deref = request.params.find("dereference");
    if (deref != request.params.end() && deref->is_boolean())
        dereference = deref->get<bool>();

    std::uintptr_t table = pointer;
    std::vector<std::uint8_t> bytes;
    if (dereference)
    {
        const ReadResult read = read_memory(pointer, sizeof(std::uintptr_t), bytes);
        if (!read.ok)
            return error("reading vtable pointer: " + read.error);
        std::memcpy(&table, bytes.data(), sizeof(table));
    }

    const std::uintptr_t entry = table + static_cast<std::uintptr_t>(slot) * sizeof(std::uintptr_t);
    const ReadResult read      = read_memory(entry, sizeof(std::uintptr_t), bytes);
    if (!read.ok)
        return error("reading slot: " + read.error);

    std::uintptr_t value = 0;
    std::memcpy(&value, bytes.data(), sizeof(value));

    return result(nlohmann::json{
        { "vtable", hex(table) }, { "slot", slot }, { "entry", hex(entry) }, { "value", hex(value) } });
}

nlohmann::json m_local_player(const Request &)
{
    if (g_pLocalPlayer == nullptr || !CE_GOOD(LOCAL_E))
        return error("no local player - not in a map?");

    nlohmann::json out;
    out["index"]       = g_pLocalPlayer->entity_idx;
    out["pointer"]     = hex(reinterpret_cast<std::uintptr_t>(RAW_ENT(LOCAL_E)));
    out["class"]       = g_pLocalPlayer->clazz;
    out["team"]        = g_pLocalPlayer->team;
    out["health"]      = g_pLocalPlayer->health;
    out["alive"]       = LOCAL_E->m_bAlivePlayer();
    out["origin"]      = vector_json(g_pLocalPlayer->v_Origin);
    out["zoomed"]      = g_pLocalPlayer->bZoomed;
    out["thirdperson"] = g_IInput != nullptr && g_IInput->CAM_IsThirdPerson();
    return result(out);
}

nlohmann::json m_list_entities(const Request &)
{
    nlohmann::json list = nlohmann::json::array();
    for (CachedEntity *entity : entity_cache::valid_ents)
    {
        if (entity == nullptr)
            continue;
        nlohmann::json item;
        item["index"]    = entity->m_IDX;
        item["pointer"]  = hex(reinterpret_cast<std::uintptr_t>(RAW_ENT(entity)));
        item["class_id"] = entity->m_iClassID();
        item["type"]     = static_cast<int>(entity->m_Type());
        item["alive"]    = entity->m_bAlivePlayer();
        item["origin"]   = vector_json(entity->m_vecOrigin());
        list.push_back(std::move(item));
    }
    return result(nlohmann::json{ { "entities", std::move(list) } });
}


// Masked byte-pattern search, e.g. "48 8B ? ? 48 85 C0".
bool parse_pattern(const std::string &text, std::vector<std::uint8_t> &bytes, std::vector<bool> &mask)
{
    std::istringstream stream(text);
    std::string token;
    while (stream >> token)
    {
        if (token == "?" || token == "??")
        {
            bytes.push_back(0);
            mask.push_back(false);
            continue;
        }
        if (token.size() > 2)
            return false;
        char *end     = nullptr;
        const long by = std::strtol(token.c_str(), &end, 16);
        if (end == nullptr || *end != '\0' || by < 0 || by > 0xFF)
            return false;
        bytes.push_back(static_cast<std::uint8_t>(by));
        mask.push_back(true);
    }
    return !bytes.empty();
}

// Deliberately does NOT go through gSignatures. The existing helper logs
// "THIS IS SERIOUS: Could not locate signature" on every miss, and an assistant
// probing patterns would fill the cathook log with fabricated alarms - the same
// log used to audit signatures after a game update. It also shares a lazily
// initialised mmap cache with the game thread's own lookups. Scanning the
// already-mapped executable pages here avoids both.
nlohmann::json m_find_pattern(const Request &request)
{
    const auto module_field  = request.params.find("module");
    const auto pattern_field = request.params.find("pattern");
    if (module_field == request.params.end() || !module_field->is_string())
        return error("missing \"module\" (substring of the module path, e.g. client.so)");
    if (pattern_field == request.params.end() || !pattern_field->is_string())
        return error("missing \"pattern\"");

    std::vector<std::uint8_t> bytes;
    std::vector<bool> mask;
    if (!parse_pattern(pattern_field->get<std::string>(), bytes, mask))
        return error("pattern must be hex bytes or ?, e.g. \"48 8B ? ? 48 85 C0\"");

    std::size_t limit = 16;
    const auto limit_field = request.params.find("limit");
    if (limit_field != request.params.end() && limit_field->is_number_unsigned())
        limit = std::min<std::size_t>(limit_field->get<std::size_t>(), 256);

    const std::string wanted = module_field->get<std::string>();
    const std::vector<MapRegion> regions = read_maps();

    std::uintptr_t module_base = 0;
    for (const MapRegion &region : regions)
        if (!region.shared && region.path.find(wanted) != std::string::npos)
            module_base = (module_base == 0) ? region.begin : std::min(module_base, region.begin);
    if (module_base == 0)
        return error("no mapped module matching: " + wanted);

    // A module's text arrives as dozens of adjacent mappings with differing
    // protections. Scanning each separately would miss any match straddling a
    // boundary, so merge the contiguous ones first.
    std::vector<std::pair<std::uintptr_t, std::uintptr_t>> spans;
    for (const MapRegion &region : regions)
    {
        if (region.shared || !region.executable || region.path.find(wanted) == std::string::npos)
            continue;
        if (!spans.empty() && spans.back().second == region.begin)
            spans.back().second = region.end;
        else
            spans.emplace_back(region.begin, region.end);
    }

    nlohmann::json matches = nlohmann::json::array();
    const std::size_t length = bytes.size();

    for (const auto &span_range : spans)
    {
        if (matches.size() >= limit)
            break;
        if (span_range.second - span_range.first < length)
            continue;

        const auto *base = reinterpret_cast<const std::uint8_t *>(span_range.first);
        const std::size_t span = (span_range.second - span_range.first) - length;
        for (std::size_t i = 0; i <= span; ++i)
        {
            std::size_t j = 0;
            for (; j < length; ++j)
                if (mask[j] && base[i + j] != bytes[j])
                    break;
            if (j != length)
                continue;
            const std::uintptr_t found = span_range.first + i;
            matches.push_back(nlohmann::json{ { "address", hex(found) }, { "offset", hex(found - module_base) } });
            if (matches.size() >= limit)
                break;
        }
    }

    return result(nlohmann::json{ { "module_base", hex(module_base) },
                                  { "count", matches.size() },
                                  { "matches", std::move(matches) } });
}

nlohmann::json m_get_convar(const Request &request)
{
    const auto name = request.params.find("name");
    if (name == request.params.end() || !name->is_string())
        return error("missing \"name\"");
    if (g_ICvar == nullptr)
        return error("cvar interface unavailable");

    const std::string key = name->get<std::string>();
    ConVar *convar        = g_ICvar->FindVar(key.c_str());
    if (convar == nullptr)
        return error("no such convar: " + key);

    return result(nlohmann::json{ { "name", key },
                                  { "string", convar->GetString() ? convar->GetString() : "" },
                                  { "float", convar->GetFloat() },
                                  { "int", convar->GetInt() } });
}

nlohmann::json m_weapon_info(const Request &)
{
    if (!CE_GOOD(LOCAL_W))
        return error("no active weapon");

    nlohmann::json out;
    out["pointer"]   = hex(reinterpret_cast<std::uintptr_t>(RAW_ENT(LOCAL_W)));
    out["index"]     = LOCAL_W->m_IDX;
    out["class_id"]  = LOCAL_W->m_iClassID();
    out["weapon_id"] = re::C_TFWeaponBase::GetWeaponID(RAW_ENT(LOCAL_W));
    out["can_shoot"] = CanShoot();
    if (netvar.m_iClip1)
        out["clip"] = CE_INT(LOCAL_W, netvar.m_iClip1);
    if (netvar.flNextPrimaryAttack)
        out["next_primary_attack"] = CE_FLOAT(LOCAL_W, netvar.flNextPrimaryAttack);
    if (g_GlobalVars != nullptr)
        out["curtime"] = g_GlobalVars->curtime;
    return result(out);
}

nlohmann::json m_player_list(const Request &)
{
    nlohmann::json list = nlohmann::json::array();
    for (CachedEntity *player : entity_cache::player_cache)
    {
        if (player == nullptr)
            continue;
        nlohmann::json item;
        item["index"]   = player->m_IDX;
        item["pointer"] = hex(reinterpret_cast<std::uintptr_t>(RAW_ENT(player)));
        item["team"]    = player->m_iTeam();
        item["health"]  = player->m_iHealth();
        item["alive"]   = player->m_bAlivePlayer();
        item["enemy"]   = player->m_bEnemy();
        item["origin"]  = vector_json(player->m_vecOrigin());
        if (player->player_info != nullptr)
        {
            item["name"]    = player->player_info->name;
            item["steamid"] = player->player_info->friendsID;
        }
        list.push_back(std::move(item));
    }
    return result(nlohmann::json{ { "players", std::move(list) } });
}

nlohmann::json m_entity_info(const Request &request)
{
    const auto index_field = request.params.find("index");
    if (index_field == request.params.end() || !index_field->is_number_integer())
        return error("missing \"index\"");

    const int index = index_field->get<int>();
    if (index < 0 || index >= MAX_ENTITIES)
        return error("index out of range");

    CachedEntity *entity = entity_cache::Get(index);
    if (!CE_GOOD(entity))
        return error("no valid entity at index " + std::to_string(index));

    nlohmann::json out;
    out["index"]    = entity->m_IDX;
    out["pointer"]  = hex(reinterpret_cast<std::uintptr_t>(RAW_ENT(entity)));
    out["class_id"] = entity->m_iClassID();
    out["type"]     = static_cast<int>(entity->m_Type());
    out["team"]     = entity->m_iTeam();
    out["health"]   = entity->m_iHealth();
    out["alive"]    = entity->m_bAlivePlayer();
    out["origin"]   = vector_json(entity->m_vecOrigin());

    // The vtable pointer, so read_vtable_slot can be aimed at it directly.
    std::vector<std::uint8_t> raw;
    if (read_memory(reinterpret_cast<std::uintptr_t>(RAW_ENT(entity)), sizeof(std::uintptr_t), raw).ok)
    {
        std::uintptr_t vtable = 0;
        std::memcpy(&vtable, raw.data(), sizeof(vtable));
        out["vtable"] = hex(vtable);
    }
    return result(out);
}

} // namespace

nlohmann::json dispatch(const Request &request)
{
    const std::string &method = request.method;

    if (method == "ping")
        return m_ping(request);
    if (method == "list_settings")
        return m_list_settings(request);
    if (method == "get_setting")
        return m_get_setting(request);
    if (method == "list_commands")
        return m_list_commands(request);
    if (method == "module_info")
        return m_module_info(request);
    if (method == "log_tail")
        return m_log_tail(request);
    if (method == "read_memory")
        return m_read_memory(request);
    if (method == "read_vtable_slot")
        return m_read_vtable_slot(request);
    if (method == "local_player")
        return m_local_player(request);
    if (method == "list_entities")
        return m_list_entities(request);
    if (method == "resolve_address")
        return m_resolve_address(request);
    if (method == "find_pattern")
        return m_find_pattern(request);
    if (method == "get_convar")
        return m_get_convar(request);
    if (method == "weapon_info")
        return m_weapon_info(request);
    if (method == "player_list")
        return m_player_list(request);
    if (method == "entity_info")
        return m_entity_info(request);

    // Still absent: get_netvar. netvar_tree::get_offset inserts a null node for
    // an unknown table name, so a read-only query would mutate shared state, and
    // proxy-backed props need the displacement-decoded offset the cheat actually
    // uses rather than m_Offset. find_pattern now covers signature lookups.
    return error("unknown method: " + method);
}

} // namespace debugserver::methods

#endif
