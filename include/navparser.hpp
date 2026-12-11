#pragma once

#include <memory>
#include <string>
#include <unordered_map>
#include <vector>
#include "CNavFile.h"

enum Priority_list
{
    patrol = 5,
    lowprio_health,
    staynear,
    run_reload,
    snipe_sentry,
    followbot,
    ammo,
    capture,
    prio_melee,
    engineer,
    health,
    danger,
};

namespace navparser
{
constexpr float PLAYER_WIDTH       = 49;
constexpr float HALF_PLAYER_WIDTH  = PLAYER_WIDTH / 2.0f;
constexpr float PLAYER_JUMP_HEIGHT = 72.0f;

const char *getPriorityName(int priority);

#define TICKCOUNT_TIMESTAMP(seconds) (g_GlobalVars->tickcount + int((seconds) / g_GlobalVars->interval_per_tick))

enum BlacklistReason_enum
{
    SENTRY,
    STICKY,
    ENEMY_NORMAL,
    ENEMY_DORMANT,
    BAD_BUILDING_SPOT,
    BLACKLIST_LENGTH
};

class BlacklistReason
{
public:
    BlacklistReason_enum value;
    int time = 0;
    void operator=(BlacklistReason_enum const &reason)
    {
        this->value = reason;
    }
    BlacklistReason()
    {
        this->value = (BlacklistReason_enum) -1;
        this->time  = 0;
    }
    BlacklistReason(BlacklistReason_enum reason)
    {
        this->value = reason;
        this->time  = 0;
    }
    BlacklistReason(BlacklistReason_enum reason, int time)
    {
        this->value = reason;
        this->time  = time;
    }
};

enum class CrumbType : uint8_t
{
    Walk,
    Jump,
    Drop
};

struct Crumb
{
    CNavArea *navarea;
    Vector vec;
    CrumbType type = CrumbType::Walk;
    Vector dir{};
};

namespace NavEngine
{

bool isReady();
bool hasNavMesh();
bool isPathing();
CNavFile *getNavFile();
CNavArea *findClosestNavSquare(const Vector origin);
bool isAreaReachable(CNavArea *area);
std::vector<Crumb> *getCrumbs();
bool navTo(const Vector &destination, int priority = 5, bool should_repath = true, bool nav_to_local = true, bool is_repath = true);
float getPathCost(const Vector &start, const Vector &dest);
void abandonPath();
void cancelPath();

std::vector<std::string> getDebugInfoLines();
void drawDebugInfo();

std::unordered_map<CNavArea *, BlacklistReason> *getFreeBlacklist();
std::unordered_map<CNavArea *, BlacklistReason> getFreeBlacklist(BlacklistReason reason);

void clearFreeBlacklist();
void clearFreeBlacklist(BlacklistReason reason);

extern int current_priority;
}
}
