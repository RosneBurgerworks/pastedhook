/*
    This file is part of Cathook.
    Cathook is free software: you can redistribute it and/or modify
    it under the terms of the GNU General Public License as published by
    the Free Software Foundation, either version 3 of the License, or
    (at your option) any later version.
    Cathook is distributed in the hope that it will be useful,
    but WITHOUT ANY WARRANTY; without even the implied warranty of
    MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
    GNU General Public License for more details.
    You should have received a copy of the GNU General Public License
    along with Cathook. If not, see <https://www.gnu.org/licenses/>.
*/

#include "common.hpp"
#include "CNavFile.h"
#include "Aimbot.hpp"
#include "MiscAimbot.hpp"
#include "NavBot.hpp"
#include "navparser.hpp"
#if ENABLE_VISUALS
#include "drawing.hpp"
#endif

#include <algorithm>
#include <array>
#include <climits>
#include <cmath>
#include <functional>
#include <memory>
#include <mutex>
#include <utility>

extern settings::Boolean roll_speedhack;
extern settings::Boolean roll_speedhack_navbot;

namespace navparser
{
static settings::Boolean enabled("nav.enabled", "false");
static settings::Boolean draw("nav.draw", "false");
static settings::Boolean look{ "nav.look-at-path", "false" };
static settings::Boolean look_legit{ "nav.look-at-path-legit", "false" };
static settings::Boolean look_silent{ "nav.look-at-path-silent", "false" };
static settings::Boolean draw_debug_areas("nav.draw.debug-areas", "false");
#if ENABLE_VISUALS
static settings::Boolean draw_corridor{ "nav.draw.corridor", "false" };
static settings::Boolean draw_labels{ "nav.draw.labels", "false" };
static settings::Rgba draw_color{ "nav.draw.color", "40c8ffff" };
#endif
static settings::Boolean log_pathing{ "nav.log", "false" };
static settings::Int aim_speed{ "nav.smooth-speed", "7" };
static settings::Boolean path_during_setup{ "nav.path-during-setup", "false" };
static settings::Int sticky_ignore_time{ "nav.ignore.sticky-time", "15" };
static settings::Boolean smooth_path{ "nav.smooth-path", "true" };
static settings::Int lookahead{ "nav.lookahead", "3" };
static settings::Boolean vischeck_runtime{ "nav.vischeck-runtime.enabled", "true" };
static settings::Int vischeck_time{ "nav.vischeck-runtime.delay", "500" };
static settings::Int vischeck_cache_time{ "nav.vischeck-cache.time", "240" };
static settings::Int stuck_time{ "nav.stuck-time", "400" };
static settings::Int stuck_detect_time{ "nav.anti-stuck.detection-time", "3" };
static settings::Int stuck_expire_time{ "nav.anti-stuck.expire-time", "10" };
static settings::Int stuck_blacklist_time{ "nav.anti-stuck.blacklist-time", "120" };

constexpr float STEP_HEIGHT = 18.0f;
constexpr float JUMP_COST_MULT = 2.0f;
constexpr float SAFE_DROP_HEIGHT = 250.0f;
constexpr float DROP_COST_PER_HU = 1.5f;
constexpr float AVOID_COST_MULT  = 4.0f;
constexpr float CROUCH_COST_MULT = 1.5f;
constexpr float DANGER_COST_MULT = 12.0f;
constexpr float STUCK_PENALTY = 4.0f;
constexpr float WALK_REACH = 24.0f;
constexpr float GOAL_REACH = 20.0f;
constexpr float GRID_CELL = 128.0f;
constexpr size_t VALIDATE_LINKS = 6;
constexpr int MAX_SOLVE_ATTEMPTS = 5;
constexpr int SMOOTH_RAY_BUDGET = 24;
constexpr float SAME_DESTINATION = 32.0f;
constexpr float TELEPORT_DISTANCE = 256.0f;
constexpr float FALL_HULL_HALF = 24.0f;
constexpr float FALL_HULL_HEIGHT = 18.0f;
constexpr float DROP_SEARCH = 96.0f;
constexpr float DROP_SEARCH_STEP = 4.0f;
constexpr float DROP_FLOOR_PROBE = 36.0f;
constexpr float DROP_MARGIN = 12.0f;
constexpr float DROP_FAN[] = { 0.0f, 30.0f, -30.0f, 60.0f, -60.0f, 90.0f, -90.0f };

constexpr uint32_t NO_LINK = UINT32_MAX;
constexpr uint8_t DANGER_ENEMY = 1;
constexpr uint8_t DANGER_HARD  = 2;
constexpr uint32_t NO_NODE = UINT32_MAX;

static struct
{
    std::string ready_reason = "never ran";
    std::string navto_reason;
    std::string nav_path;
    std::string level_name;
    std::string last_repath_reason;
    Vector navto_dest;
    size_t areas = 0, links = 0, jump_links = 0, drop_links = 0, cut_links = 0, isolated_areas = 0, repaired_links = 0, repaired_areas = 0;
    long long last_solve_us = 0;
    size_t last_solve_expanded = 0, last_path_links = 0, last_path_crumbs = 0;
    int last_solve_attempts = 0;
    unsigned int navto_ok = 0, navto_fail = 0, navto_same = 0, repaths = 0, abandons = 0, cancels = 0, link_check_fail = 0, stuck_blocks = 0, give_ups = 0;
    unsigned long long cm_calls = 0;
} navdebug;

const char *getPriorityName(int priority)
{
    switch (priority)
    {
    case 0:
        return "none";
    case patrol:
        return "patrol";
    case lowprio_health:
        return "lowprio_health";
    case staynear:
        return "staynear";
    case run_reload:
        return "run_reload";
    case snipe_sentry:
        return "snipe_sentry";
    case followbot:
        return "followbot";
    case ammo:
        return "ammo";
    case capture:
        return "capture";
    case prio_melee:
        return "melee";
    case engineer:
        return "engineer";
    case health:
        return "health";
    case danger:
        return "danger";
    default:
        return "?";
    }
}

static inline float dist2D(const Vector &a, const Vector &b)
{
    const float dx = a.x - b.x, dy = a.y - b.y;
    return std::sqrt(dx * dx + dy * dy);
}

static inline float cross2D(const Vector &o, const Vector &a, const Vector &b)
{
    return (a.x - o.x) * (b.y - o.y) - (a.y - o.y) * (b.x - o.x);
}

static inline bool samePoint2D(const Vector &a, const Vector &b)
{
    return std::fabs(a.x - b.x) < 0.01f && std::fabs(a.y - b.y) < 0.01f;
}

static bool PassableSide(const Vector &origin, const Vector &target, const Vector &offset, unsigned int mask)
{
    trace_t trace;
    Ray_t ray;
    ray.Init(origin - offset, target - offset);
    {
        PROF_SECTION(IEVV_TraceRay);
        g_ITrace->TraceRay(ray, mask, &trace::filter_navigation, &trace);
    }
    if (!trace.DidHit())
        return true;
    if (!trace.startsolid && !trace.allsolid)
        return false;
    ray.Init(origin - offset * 0.5f, target - offset * 0.5f);
    {
        PROF_SECTION(IEVV_TraceRay);
        g_ITrace->TraceRay(ray, mask, &trace::filter_navigation, &trace);
    }
    return !trace.DidHit();
}

static bool IsPlayerPassableNavigation(const Vector &origin, Vector target, unsigned int mask = MASK_PLAYERSOLID)
{
    Vector delta = target - origin;
    delta.z      = 0.0f;
    if (delta.Length() < 16.0f)
        return true;

    if (std::fabs(target.z - origin.z) <= PLAYER_JUMP_HEIGHT)
        target.z = origin.z;

    Vector right(-delta.y, delta.x, 0.0f);
    right.NormalizeInPlace();
    const Vector offset = right * HALF_PLAYER_WIDTH;

    return PassableSide(origin, target, offset, mask) && PassableSide(origin, target, -offset, mask);
}

static bool FallLands(const Vector &top, float bottom_z, Vector &landing)
{
    trace_t trace;
    Ray_t ray;
    ray.Init(top, Vector(top.x, top.y, bottom_z - DROP_FLOOR_PROBE), Vector(-FALL_HULL_HALF, -FALL_HULL_HALF, 0.0f), Vector(FALL_HULL_HALF, FALL_HULL_HALF, FALL_HULL_HEIGHT));
    {
        PROF_SECTION(IEVV_TraceRay);
        g_ITrace->TraceRay(ray, MASK_PLAYERSOLID, &trace::filter_navigation, &trace);
    }
    if (trace.startsolid || trace.fraction >= 1.0f || trace.endpos.z > bottom_z + STEP_HEIGHT)
        return false;
    landing = trace.endpos;
    return true;
}

static inline Vector lifted(const Vector &ground)
{
    return { ground.x, ground.y, ground.z + PLAYER_JUMP_HEIGHT };
}

enum class LinkType : uint8_t
{
    Walk,
    Jump,
    Drop
};

struct NavLink
{
    uint32_t from;
    uint32_t to;
    Vector a, b, mid;
    float z_from, z_to;
    float length;
    Vector dir;
    LinkType type;
    bool repaired;
};

struct NavNode
{
    CNavArea *area;
    uint32_t first_link;
    uint32_t link_count;
};

struct PathPoint
{
    Vector pos;
    uint32_t node;
    uint32_t link;
    CrumbType type;
    Vector dir;
};

struct FunnelPortal
{
    Vector left, right;
    uint32_t node;
    uint32_t link;
};

enum class DangerMode : uint8_t
{
    Block,
    Soft,
    Ignore
};

struct SearchContext
{
    DangerMode danger    = DangerMode::Block;
    bool ignore_stuck    = false;
    bool soft_enemy      = false;
    int enemy_spawn_flag = 0;
    int now              = 0;
};

static inline bool dangerBlocks(uint8_t danger, const SearchContext &ctx)
{
    return danger && ctx.danger == DangerMode::Block && ((danger & DANGER_HARD) || !ctx.soft_enemy);
}

static void computePortal(const CNavArea &from, const CNavArea &to, Vector &a, Vector &b)
{
    const float x_lo = std::max(from.m_nwCorner.x, to.m_nwCorner.x), x_hi = std::min(from.m_seCorner.x, to.m_seCorner.x);
    const float y_lo = std::max(from.m_nwCorner.y, to.m_nwCorner.y), y_hi = std::min(from.m_seCorner.y, to.m_seCorner.y);
    const float lx = x_hi - x_lo, ly = y_hi - y_lo;
    float ax, ay, bx, by;
    if (lx >= 0.0f && (ly < 0.0f || lx >= ly))
    {
        const float y = (y_lo + y_hi) * 0.5f;
        ax = x_lo, bx = x_hi, ay = by = y;
    }
    else if (ly >= 0.0f)
    {
        const float x = (x_lo + x_hi) * 0.5f;
        ay = y_lo, by = y_hi, ax = bx = x;
    }
    else
    {
        const Vector p = from.getNearestPoint(to.m_center.AsVector2D());
        const Vector q = to.getNearestPoint(from.m_center.AsVector2D());
        ax = bx = (p.x + q.x) * 0.5f;
        ay = by = (p.y + q.y) * 0.5f;
    }
    const float dx = bx - ax, dy = by - ay;
    const float len = std::sqrt(dx * dx + dy * dy);
    if (len > PLAYER_WIDTH)
    {
        const float k = HALF_PLAYER_WIDTH / len;
        ax += dx * k, ay += dy * k;
        bx -= dx * k, by -= dy * k;
    }
    else
    {
        ax = bx = (ax + bx) * 0.5f;
        ay = by = (ay + by) * 0.5f;
    }
    a = Vector(ax, ay, std::max(from.GetZ(ax, ay), to.GetZ(ax, ay)));
    b = Vector(bx, by, std::max(from.GetZ(bx, by), to.GetZ(bx, by)));
}

static bool edgePortal(const CNavArea &from, const CNavArea &to, const CNavArea &upper, const Vector &toward, Vector &a, Vector &b, Vector &upper_outward)
{
    const float x_lo = std::max(from.m_nwCorner.x, to.m_nwCorner.x), x_hi = std::min(from.m_seCorner.x, to.m_seCorner.x);
    const float y_lo = std::max(from.m_nwCorner.y, to.m_nwCorner.y), y_hi = std::min(from.m_seCorner.y, to.m_seCorner.y);
    if (x_hi - x_lo <= 1.0f || y_hi - y_lo <= 1.0f)
        return false;
    struct Edge
    {
        float ax, ay, bx, by;
        float nx, ny;
    };
    Edge edges[4];
    int count = 0;
    if (std::fabs(x_lo - upper.m_nwCorner.x) < 0.5f)
        edges[count++] = { x_lo, y_lo, x_lo, y_hi, -1.0f, 0.0f };
    if (std::fabs(x_hi - upper.m_seCorner.x) < 0.5f)
        edges[count++] = { x_hi, y_lo, x_hi, y_hi, 1.0f, 0.0f };
    if (std::fabs(y_lo - upper.m_nwCorner.y) < 0.5f)
        edges[count++] = { x_lo, y_lo, x_hi, y_lo, 0.0f, -1.0f };
    if (std::fabs(y_hi - upper.m_seCorner.y) < 0.5f)
        edges[count++] = { x_lo, y_hi, x_hi, y_hi, 0.0f, 1.0f };
    if (!count)
        return false;
    int best         = 0;
    float best_dist  = FLT_MAX;
    for (int e = 0; e < count; ++e)
    {
        const float mx = (edges[e].ax + edges[e].bx) * 0.5f - toward.x, my = (edges[e].ay + edges[e].by) * 0.5f - toward.y;
        if (mx * mx + my * my < best_dist)
        {
            best_dist = mx * mx + my * my;
            best      = e;
        }
    }
    upper_outward = Vector(edges[best].nx, edges[best].ny, 0.0f);
    float ax = edges[best].ax, ay = edges[best].ay, bx = edges[best].bx, by = edges[best].by;
    const float dx = bx - ax, dy = by - ay;
    const float len = std::sqrt(dx * dx + dy * dy);
    if (len > PLAYER_WIDTH)
    {
        const float k = HALF_PLAYER_WIDTH / len;
        ax += dx * k, ay += dy * k;
        bx -= dx * k, by -= dy * k;
    }
    else
    {
        ax = bx = (ax + bx) * 0.5f;
        ay = by = (ay + by) * 0.5f;
    }
    a = Vector(ax, ay, std::max(from.GetZ(ax, ay), to.GetZ(ax, ay)));
    b = Vector(bx, by, std::max(from.GetZ(bx, by), to.GetZ(bx, by)));
    return true;
}

static Vector crossingDirection(const CNavArea &from, const CNavArea &to, const NavLink &link)
{
    Vector dir;
    const float dx = link.b.x - link.a.x, dy = link.b.y - link.a.y;
    if (dx * dx + dy * dy > 1.0f)
    {
        dir             = Vector(-dy, dx, 0.0f);
        const float vote = dir.x * (link.mid.x - from.m_center.x) + dir.y * (link.mid.y - from.m_center.y) + dir.x * (to.m_center.x - link.mid.x) + dir.y * (to.m_center.y - link.mid.y);
        if (vote < 0.0f)
            dir = -dir;
    }
    else
        dir = Vector(to.m_center.x - from.m_center.x, to.m_center.y - from.m_center.y, 0.0f);
    if (dir.NormalizeInPlace() < 0.001f)
    {
        dir = Vector(link.mid.x - from.m_center.x, link.mid.y - from.m_center.y, 0.0f);
        if (dir.NormalizeInPlace() < 0.001f)
            dir = Vector(1.0f, 0.0f, 0.0f);
    }
    return dir;
}

class NavGraph
{
public:
    CNavFile navfile;
    std::string mapname;
    bool ok = false;

    std::vector<NavNode> nodes;
    std::vector<NavLink> links;
    struct NodeHot
    {
        Vector center;
        int32_t attributes;
        int32_t tf_attributes;
    };
    std::vector<NodeHot> hot;
    std::unordered_map<const CNavArea *, uint32_t> index_of;
    std::vector<uint8_t> reachable;
    size_t reachable_count = 0;

    std::unordered_map<CNavArea *, BlacklistReason> free_blacklist;
    std::vector<uint8_t> area_danger;

    std::vector<int> link_check_until;
    std::vector<uint8_t> link_check_pass;
    std::vector<int> link_blocked_until;
    std::vector<int> link_penalty_until;
    std::vector<int> area_blocked_until;
    mutable std::vector<Vector> drop_spot;
    mutable std::vector<Vector> drop_dir;
    mutable std::vector<uint8_t> drop_state;

    size_t last_expanded = 0;

    int closed_gate_flag     = 0;
    int captured_point       = -1;
    bool capture_state_known = false;
    bool round_changed       = false;

    NavGraph(const std::string &nav_path, std::string level_name) : navfile(nav_path.c_str()), mapname(std::move(level_name))
    {
        if (!navfile.m_isOK || navfile.m_areas.empty())
            return;
        buildLinks();
        computeReachable();
        buildGrid();
        query_mark.assign(nodes.size(), 0);
        repairGaps();
        hot.reserve(nodes.size());
        for (const NavNode &node : nodes)
            hot.push_back({ node.area->m_center, node.area->m_attributeFlags, node.area->m_TFattributeFlags });
        const size_t n = nodes.size(), l = links.size();
        area_danger.assign(n, 0);
        area_blocked_until.assign(n, 0);
        link_check_until.assign(l, 0);
        link_check_pass.assign(l, 1);
        link_blocked_until.assign(l, 0);
        link_penalty_until.assign(l, 0);
        drop_spot.assign(l, Vector{});
        drop_dir.assign(l, Vector{});
        drop_state.assign(l, 0);
        g.assign(n, 0.0f);
        via_link.assign(n, NO_LINK);
        seen.assign(n, 0);
        done.assign(n, 0);
        query_mark.assign(n, 0);
        corridor_mark.assign(n, 0);
        ok = true;
    }

    void resetDynamic()
    {
        free_blacklist.clear();
        std::fill(area_danger.begin(), area_danger.end(), 0);
        std::fill(area_blocked_until.begin(), area_blocked_until.end(), 0);
        std::fill(link_check_until.begin(), link_check_until.end(), 0);
        std::fill(link_check_pass.begin(), link_check_pass.end(), 1);
        std::fill(link_blocked_until.begin(), link_blocked_until.end(), 0);
        std::fill(link_penalty_until.begin(), link_penalty_until.end(), 0);
        std::fill(drop_state.begin(), drop_state.end(), 0);
        capture_state_known = false;
        captured_point      = -1;
        closed_gate_flag    = 0;
    }

    uint32_t nodeOf(const CNavArea *area) const
    {
        auto it = index_of.find(area);
        return it == index_of.end() ? NO_NODE : it->second;
    }

    void onRoundStart()
    {
        captured_point      = -1;
        capture_state_known = true;
        round_changed       = true;
    }

    void onPointCaptured(int point)
    {
        if (point <= captured_point)
            return;
        captured_point = point;
        round_changed  = true;
    }

    bool updateRoundState()
    {
        const int round_state = g_pGameRules->RoundMode();
        if (!capture_state_known && (g_pGameRules->InSetup() || (round_state >= CGameRules::GR_STATE_PREGAME && round_state <= CGameRules::GR_STATE_PREROUND)))
            onRoundStart();

        int flag = 0;
        if (g_pGameRules->InSetup())
            flag = g_pLocalPlayer->team == TEAM_BLU ? TF_NAV_BLUE_SETUP_GATE : g_pLocalPlayer->team == TEAM_RED ? TF_NAV_RED_SETUP_GATE : 0;
        if (flag == closed_gate_flag)
            return false;
        closed_gate_flag = flag;
        return true;
    }

    bool isAreaClosed(const CNavArea *area, int enemy_spawn_flag) const
    {
        return isClosedFlags(area->m_TFattributeFlags, enemy_spawn_flag);
    }

    bool isClosedFlags(int flags, int enemy_spawn_flag) const
    {
        if (closed_gate_flag && (flags & closed_gate_flag))
            return true;
        if (enemy_spawn_flag && (flags & enemy_spawn_flag) && !g_pGameRules->RoundHasBeenWon())
            return true;
        if (!capture_state_known || !(flags & (TF_NAV_BLOCKED_UNTIL_POINT_CAPTURE | TF_NAV_BLOCKED_AFTER_POINT_CAPTURE)))
            return false;
        const int point     = (flags & TF_NAV_WITH_SECOND_POINT) ? 1 : (flags & TF_NAV_WITH_THIRD_POINT) ? 2 : (flags & TF_NAV_WITH_FOURTH_POINT) ? 3 : (flags & TF_NAV_WITH_FIFTH_POINT) ? 4 : 0;
        const bool captured = captured_point >= point;
        return (flags & TF_NAV_BLOCKED_UNTIL_POINT_CAPTURE) ? !captured : captured;
    }

    void syncDanger()
    {
        const int now = g_GlobalVars->tickcount;
        std::erase_if(free_blacklist, [now](const auto &entry) { return entry.second.time && entry.second.time < now; });
        std::fill(area_danger.begin(), area_danger.end(), 0);
        for (const auto &[area, reason] : free_blacklist)
        {
            if (reason.value == BAD_BUILDING_SPOT)
                continue;
            const uint32_t i = nodeOf(area);
            if (i != NO_NODE)
                area_danger[i] |= (reason.value == SENTRY || reason.value == STICKY) ? DANGER_HARD : DANGER_ENEMY;
        }
    }

    void updateIgnores()
    {
        if (!ignore_timer.test_and_set(1000))
            return;

        std::erase_if(free_blacklist, [](const auto &entry) { return entry.second.value == SENTRY; });
        for (int i = g_IEngine->GetMaxClients() + 1; i < MAX_ENTITIES; i++)
        {
            CachedEntity *ent = ENTITY(i);
            if (CE_INVALID(ent) || !ent->m_bAlivePlayer() || ent->m_iTeam() == g_pLocalPlayer->team)
                continue;
            const bool is_sentry = ent->m_iClassID() == CL_CLASS(CObjectSentrygun);
            const bool is_sticky = ent->m_iClassID() == CL_CLASS(CTFGrenadePipebombProjectile) && CE_INT(ent, netvar.iPipeType) == 1 && CE_VECTOR(ent, netvar.vVelocity).IsZero(1.0f);
            if (!is_sentry && (!is_sticky || CE_BAD(ent)))
                continue;
            if (is_sentry)
            {
                if (CE_INT(ent, netvar.m_iSentryState) == 0)
                    continue;
                const bool is_strong_class = g_pLocalPlayer->clazz == tf_soldier || g_pLocalPlayer->clazz == tf_heavy;
                const int bullet           = CE_INT(ent, netvar.m_iAmmoShells);
                const int rocket           = CE_INT(ent, netvar.m_iAmmoRockets);
                if ((is_strong_class && (CE_BYTE(ent, netvar.m_bMiniBuilding) || CE_INT(ent, netvar.iUpgradeLevel) == 1)) || (bullet == 0 && (CE_INT(ent, netvar.iUpgradeLevel) != 3 || rocket == 0)))
                    continue;
                if ((!CE_BYTE(ent, netvar.m_bCarryDeploy) && CE_BYTE(ent, netvar.m_bBuilding)) || CE_BYTE(ent, netvar.m_bPlacing) || CE_BYTE(ent, netvar.m_bHasSapper))
                    continue;

                Vector building_origin = GetBuildingPosition(ent);
                if (CE_BAD(ent))
                    building_origin.z += PLAYER_JUMP_HEIGHT;
                const float range = 1100.0f + HALF_PLAYER_WIDTH;
                forEachNodeNear(building_origin, range,
                                [&](uint32_t idx)
                                {
                                    Vector area = nodes[idx].area->m_center;
                                    area.z += PLAYER_JUMP_HEIGHT;
                                    if (building_origin.DistToSqr(area) > range * range || !IsVectorVisibleNavigation(building_origin, area))
                                        return;
                                    free_blacklist[nodes[idx].area] = SENTRY;
                                });
            }
            else
            {
                Vector sticky_origin = ent->m_vecOrigin();
                sticky_origin.z += PLAYER_JUMP_HEIGHT / 2.0f;
                const float range = 130.0f + HALF_PLAYER_WIDTH;
                forEachNodeNear(sticky_origin, range,
                                [&](uint32_t idx)
                                {
                                    Vector area = nodes[idx].area->m_center;
                                    area.z += PLAYER_JUMP_HEIGHT;
                                    if (sticky_origin.DistToSqr(area) > range * range || !IsVectorVisibleNavigation(sticky_origin, area))
                                        return;
                                    free_blacklist[nodes[idx].area] = { STICKY, TICKCOUNT_TIMESTAMP(*sticky_ignore_time) };
                                });
            }
        }
    }

    uint32_t nodeAt(const Vector &pos) const
    {
        if (grid.empty())
            return NO_NODE;
        const int cx = cellX(pos.x), cy = cellY(pos.y);
        uint32_t best = NO_NODE;
        float best_dz = FLT_MAX;
        for (uint32_t i : grid[size_t(cy) * grid_w + cx])
        {
            const CNavArea *area = nodes[i].area;
            if (!area->IsOverlapping(pos, 1.0f))
                continue;
            const float dz = pos.z - area->GetZ(pos.x, pos.y);
            if (dz > PLAYER_JUMP_HEIGHT + STEP_HEIGHT || dz < -2.0f * STEP_HEIGHT)
                continue;
            if (std::fabs(dz) < best_dz)
            {
                best_dz = std::fabs(dz);
                best    = i;
            }
        }
        return best;
    }

    float distanceTo(uint32_t i, const Vector &pos) const
    {
        return nodes[i].area->getNearestPoint(pos.AsVector2D()).DistTo(pos);
    }

    uint32_t nearestNode(const Vector &pos, bool require_reachable, bool require_los, float max_dist = 4096.0f) const
    {
        if (grid.empty())
            return NO_NODE;
        nextQuery();
        std::vector<std::pair<float, uint32_t>> cands;
        const int cx = cellX(pos.x), cy = cellY(pos.y);
        const int max_ring = int(max_dist / grid_cell) + 1;
        float best = FLT_MAX;
        for (int ring = 0; ring <= max_ring; ++ring)
        {
            for (int y = cy - ring; y <= cy + ring; ++y)
            {
                if (y < 0 || y >= grid_h)
                    continue;
                for (int x = cx - ring; x <= cx + ring; ++x)
                {
                    if (x < 0 || x >= grid_w || (std::abs(x - cx) != ring && std::abs(y - cy) != ring))
                        continue;
                    for (uint32_t i : grid[size_t(y) * grid_w + x])
                    {
                        if (query_mark[i] == query_stamp)
                            continue;
                        query_mark[i] = query_stamp;
                        if (require_reachable && !reachable[i])
                            continue;
                        if (nodes[i].link_count == 0)
                            continue;
                        const float d = distanceTo(i, pos);
                        if (d > max_dist)
                            continue;
                        cands.emplace_back(d, i);
                        best = std::min(best, d);
                    }
                }
            }
            if (!require_los && best <= ring * grid_cell)
                break;
            if (require_los && cands.size() >= 8 && best <= ring * grid_cell)
                break;
        }
        if (cands.empty())
            return NO_NODE;
        std::sort(cands.begin(), cands.end());
        if (!require_los)
            return cands.front().second;
        const Vector eye{ pos.x, pos.y, pos.z + PLAYER_JUMP_HEIGHT / 2.0f };
        for (size_t k = 0; k < cands.size() && k < 6; ++k)
        {
            Vector target = nodes[cands[k].second].area->getNearestPoint(pos.AsVector2D());
            target.z += PLAYER_JUMP_HEIGHT / 2.0f;
            if (IsVectorVisibleNavigation(eye, target))
                return cands[k].second;
        }
        return NO_NODE;
    }

    template <typename F> void forEachNodeNear(const Vector &pos, float radius, F &&fn) const
    {
        if (grid.empty())
            return;
        nextQuery();
        const int x0 = cellX(pos.x - radius), x1 = cellX(pos.x + radius);
        const int y0 = cellY(pos.y - radius), y1 = cellY(pos.y + radius);
        for (int y = y0; y <= y1; ++y)
            for (int x = x0; x <= x1; ++x)
                for (uint32_t i : grid[size_t(y) * grid_w + x])
                {
                    if (query_mark[i] == query_stamp)
                        continue;
                    query_mark[i] = query_stamp;
                    fn(i);
                }
    }

    float linkCost(uint32_t li, const SearchContext &ctx) const
    {
        const NavLink &link = links[li];
        if (link_blocked_until[li] > ctx.now && !ctx.ignore_stuck)
            return -1.0f;
        if (link_check_until[li] > ctx.now && !link_check_pass[li])
            return -1.0f;
        if (area_blocked_until[link.to] > ctx.now && !ctx.ignore_stuck)
            return -1.0f;
        const NodeHot &to = hot[link.to];
        if (isClosedFlags(to.tf_attributes, ctx.enemy_spawn_flag))
            return -1.0f;

        float cost = link.length;
        if (const uint8_t danger = area_danger[link.to]; danger && ctx.danger != DangerMode::Ignore)
        {
            if (dangerBlocks(danger, ctx))
                return -1.0f;
            cost *= DANGER_COST_MULT;
        }
        if (link.type == LinkType::Jump)
            cost *= JUMP_COST_MULT;
        else if (link.type == LinkType::Drop)
        {
            const float drop = link.z_from - link.z_to;
            if (drop > SAFE_DROP_HEIGHT)
                cost += (drop - SAFE_DROP_HEIGHT) * DROP_COST_PER_HU;
        }
        if (to.attributes & NAV_MESH_AVOID)
            cost *= AVOID_COST_MULT;
        if (to.attributes & NAV_MESH_CROUCH)
            cost *= CROUCH_COST_MULT;
        if (link_penalty_until[li] > ctx.now && !ctx.ignore_stuck)
            cost *= 1.0f + STUCK_PENALTY;
        return cost;
    }

    float search(uint32_t start, uint32_t goal, std::vector<uint32_t> *out_links, const SearchContext &ctx)
    {
        if (out_links)
            out_links->clear();
        if (start == goal)
            return 0.0f;
        if (++stamp == 0)
        {
            std::fill(seen.begin(), seen.end(), 0);
            std::fill(done.begin(), done.end(), 0);
            stamp = 1;
        }
        const Vector goal_center = hot[goal].center;
        auto heuristic           = [&](uint32_t i) { return hot[i].center.DistTo(goal_center); };
        auto cmp                  = [](const std::pair<float, uint32_t> &x, const std::pair<float, uint32_t> &y) { return x.first > y.first; };

        heap.clear();
        seen[start]     = stamp;
        g[start]        = 0.0f;
        via_link[start] = NO_LINK;
        heap.emplace_back(heuristic(start), start);
        size_t expanded = 0;

        while (!heap.empty())
        {
            std::pop_heap(heap.begin(), heap.end(), cmp);
            const uint32_t v = heap.back().second;
            heap.pop_back();
            if (done[v] == stamp)
                continue;
            done[v] = stamp;
            ++expanded;
            if (v == goal)
            {
                navdebug.last_solve_expanded = expanded;
                last_expanded                = expanded;
                if (out_links)
                {
                    for (uint32_t at = goal; at != start; at = links[via_link[at]].from)
                        out_links->push_back(via_link[at]);
                    std::reverse(out_links->begin(), out_links->end());
                }
                return g[goal];
            }
            const NavNode &node = nodes[v];
            for (uint32_t li = node.first_link; li < node.first_link + node.link_count; ++li)
            {
                const uint32_t w = links[li].to;
                if (done[w] == stamp)
                    continue;
                const float cost = linkCost(li, ctx);
                if (cost < 0.0f)
                    continue;
                const float ng = g[v] + cost;
                if (seen[w] != stamp || ng < g[w])
                {
                    seen[w]     = stamp;
                    g[w]        = ng;
                    via_link[w] = li;
                    heap.emplace_back(ng + heuristic(w), w);
                    std::push_heap(heap.begin(), heap.end(), cmp);
                }
            }
        }
        navdebug.last_solve_expanded = expanded;
        last_expanded                = expanded;
        return -1.0f;
    }

    bool dropSpot(uint32_t li, Vector &out, Vector *dir_out = nullptr) const
    {
        if (drop_state[li] == 0)
        {
            drop_state[li]      = 2;
            const NavLink &link = links[li];
            const Vector start  = Vector(link.mid.x, link.mid.y, link.z_from);
            const float base    = std::atan2(link.dir.y, link.dir.x);
            for (float along = 0.0f; along <= DROP_SEARCH && drop_state[li] == 2; along += DROP_SEARCH_STEP)
            {
                for (const float turn : DROP_FAN)
                {
                    if (along == 0.0f && turn != 0.0f)
                        break;
                    const float angle = base + DEG2RAD(turn);
                    const Vector way  = Vector(std::cos(angle), std::sin(angle), 0.0f);
                    const Vector p    = start + way * along;
                    Vector landing;
                    if (!FallLands(Vector(p.x, p.y, link.z_from + STEP_HEIGHT), link.z_to, landing))
                        continue;
                    if (along > 0.0f && !IsPlayerPassableNavigation(lifted(start), lifted(p)))
                        continue;
                    const Vector toward_area = nodes[link.to].area->getNearestPoint(landing.AsVector2D());
                    if (dist2D(landing, toward_area) > DROP_SEARCH || !IsPlayerPassableNavigation(lifted(landing), lifted(toward_area)))
                        continue;
                    const Vector deeper = p + way * DROP_MARGIN;
                    Vector deeper_landing;
                    if (FallLands(Vector(deeper.x, deeper.y, link.z_from + STEP_HEIGHT), link.z_to, deeper_landing) && IsPlayerPassableNavigation(lifted(start), lifted(deeper)))
                        landing = deeper_landing;
                    drop_spot[li]  = landing;
                    drop_dir[li]   = along > 0.0f ? way : link.dir;
                    drop_state[li] = 1;
                    break;
                }
            }
        }
        if (drop_state[li] != 1)
            return false;
        out = drop_spot[li];
        if (dir_out)
            *dir_out = drop_dir[li];
        return true;
    }

    bool validateLink(uint32_t li)
    {
        const int now = g_GlobalVars->tickcount;
        if (link_check_until[li] > now)
            return link_check_pass[li];
        const NavLink &link = links[li];
        const Vector from   = lifted(nodes[link.from].area->m_center);
        const Vector mid    = lifted(Vector(link.mid.x, link.mid.y, link.z_from));
        const Vector to     = lifted(nodes[link.to].area->m_center);
        Vector spot;
        const bool pass     = IsPlayerPassableNavigation(from, mid) && ((link.type == LinkType::Drop && dropSpot(li, spot)) || IsPlayerPassableNavigation(mid, to));
        link_check_until[li] = TICKCOUNT_TIMESTAMP(std::max(10, *vischeck_cache_time));
        link_check_pass[li]  = pass;
        if (!pass)
            ++navdebug.link_check_fail;
        return pass;
    }

    void failLink(uint32_t li)
    {
        link_check_until[li] = TICKCOUNT_TIMESTAMP(std::max(10, *vischeck_cache_time));
        link_check_pass[li]  = 0;
        ++navdebug.link_check_fail;
    }

    bool clearFailedLinkChecks()
    {
        bool any = false;
        const int now = g_GlobalVars->tickcount;
        for (size_t li = 0; li < links.size(); ++li)
            if (link_check_until[li] > now && !link_check_pass[li])
            {
                link_check_until[li] = 0;
                link_check_pass[li]  = 1;
                any                  = true;
            }
        return any;
    }

    void markCorridor(uint32_t start, const std::vector<uint32_t> &path_links)
    {
        if (++corridor_stamp == 0)
        {
            std::fill(corridor_mark.begin(), corridor_mark.end(), 0);
            corridor_stamp = 1;
        }
        corridor_mark[start] = corridor_stamp;
        for (uint32_t li : path_links)
            corridor_mark[links[li].to] = corridor_stamp;
    }

    bool corridorGround(const Vector &p, float near_z, float max_dz, float &out_z) const
    {
        if (grid.empty())
            return false;
        float best = FLT_MAX;
        for (uint32_t i : grid[size_t(cellY(p.y)) * grid_w + cellX(p.x)])
        {
            if (corridor_mark[i] != corridor_stamp)
                continue;
            const CNavArea *area = nodes[i].area;
            if (!area->IsOverlapping(p, 1.0f))
                continue;
            const float z = area->GetZ(p.x, p.y);
            if (std::fabs(z - near_z) < best)
            {
                best  = std::fabs(z - near_z);
                out_z = z;
            }
        }
        return best <= max_dz;
    }

    bool segmentOnCorridor(const Vector &a, const Vector &b) const
    {
        float ground = a.z;
        if (!corridorGround(a, a.z, PLAYER_JUMP_HEIGHT / 2.0f, ground))
            return false;
        const float len = dist2D(a, b);
        const int steps = std::max(1, int(std::ceil(len / HALF_PLAYER_WIDTH)));
        for (int s = 1; s <= steps; ++s)
        {
            const float t = float(s) / float(steps);
            const Vector p{ a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, 0.0f };
            float z = ground;
            if (!corridorGround(p, ground, STEP_HEIGHT + 2.0f, z))
                return false;
            ground = z;
        }
        return true;
    }

    Vector portalNormal(const NavLink &link) const
    {
        return link.dir;
    }

    FunnelPortal orientedPortal(uint32_t li) const
    {
        const NavLink &link = links[li];
        const float side_a  = link.dir.x * (link.a.y - link.mid.y) - link.dir.y * (link.a.x - link.mid.x);
        if (side_a >= 0.0f)
            return { link.a, link.b, link.to, li };
        return { link.b, link.a, link.to, li };
    }

    static void stringPull(const std::vector<FunnelPortal> &portals, std::vector<PathPoint> &out)
    {
        const size_t n = portals.size();
        if (n < 2)
            return;
        auto emit = [&](const Vector &pos, const FunnelPortal &from)
        {
            if (!out.empty() && samePoint2D(out.back().pos, pos) && std::fabs(out.back().pos.z - pos.z) < 1.0f)
                return;
            out.push_back({ pos, from.node, from.link, CrumbType::Walk, Vector{} });
        };
        Vector apex = portals[0].left, left = portals[0].left, right = portals[0].right;
        size_t apex_i = 0, left_i = 0, right_i = 0;
        for (size_t i = 1; i < n; ++i)
        {
            const Vector &l = portals[i].left;
            const Vector &r = portals[i].right;
            if (cross2D(apex, right, r) >= 0.0f)
            {
                if (samePoint2D(apex, right) || cross2D(apex, left, r) < 0.0f)
                {
                    right   = r;
                    right_i = i;
                }
                else
                {
                    emit(left, portals[left_i]);
                    apex   = left;
                    apex_i = left_i;
                    left = right = apex;
                    left_i = right_i = apex_i;
                    i                = apex_i;
                    continue;
                }
            }
            if (cross2D(apex, left, l) <= 0.0f)
            {
                if (samePoint2D(apex, left) || cross2D(apex, right, l) > 0.0f)
                {
                    left   = l;
                    left_i = i;
                }
                else
                {
                    emit(right, portals[right_i]);
                    apex   = right;
                    apex_i = right_i;
                    left = right = apex;
                    left_i = right_i = apex_i;
                    i                = apex_i;
                    continue;
                }
            }
        }
        emit(portals[n - 1].left, portals[n - 1]);
    }

    void buildPoints(const Vector &start_pos, uint32_t start_node, const std::vector<uint32_t> &path_links, uint32_t goal_node, const Vector &dest_point, std::vector<PathPoint> &out) const
    {
        out.clear();
        std::vector<FunnelPortal> portals;
        portals.push_back({ start_pos, start_pos, start_node, NO_LINK });
        for (uint32_t li : path_links)
        {
            const NavLink &link = links[li];
            portals.push_back(orientedPortal(li));
            if (link.type == LinkType::Walk)
                continue;
            Vector dir           = portalNormal(link);
            const CNavArea *to   = nodes[link.to].area;
            const Vector beyond  = link.mid + dir * (HALF_PLAYER_WIDTH + 8.0f);
            Vector landing       = to->getNearestPoint(beyond.AsVector2D());
            Vector spot;
            if (link.type == LinkType::Drop && dropSpot(li, spot, &dir))
                landing = spot;
            portals.push_back({ landing, landing, link.to, li });
            stringPull(portals, out);
            if (out.empty() || !samePoint2D(out.back().pos, landing))
                out.push_back({ landing, link.to, li, CrumbType::Walk, Vector{} });
            out.back().type = link.type == LinkType::Jump ? CrumbType::Jump : CrumbType::Drop;
            out.back().dir  = dir;
            portals.clear();
            portals.push_back({ landing, landing, link.to, li });
        }
        const uint32_t last_link = path_links.empty() ? NO_LINK : path_links.back();
        portals.push_back({ dest_point, dest_point, goal_node, last_link });
        stringPull(portals, out);
        if (out.empty() || !samePoint2D(out.back().pos, dest_point))
            out.push_back({ dest_point, goal_node, last_link, CrumbType::Walk, Vector{} });
        out.back().node = goal_node;
    }

    void smoothPoints(const Vector &start_pos, std::vector<PathPoint> &pts) const
    {
        if (pts.size() < 2)
            return;
        std::vector<PathPoint> result;
        result.reserve(pts.size());
        Vector anchor = start_pos;
        int budget    = SMOOTH_RAY_BUDGET;
        size_t i      = 0;
        while (i < pts.size())
        {
            size_t best = i;
            if (pts[i].type == CrumbType::Walk && budget > 0)
            {
                size_t walk_run = i;
                while (walk_run + 1 < pts.size() && walk_run < i + 6 && pts[walk_run].type == CrumbType::Walk)
                    ++walk_run;
                for (size_t j = walk_run; j > i && budget > 0; --j)
                {
                    if (std::fabs(pts[j].pos.z - anchor.z) > PLAYER_JUMP_HEIGHT)
                        continue;
                    --budget;
                    if (segmentOnCorridor(anchor, pts[j].pos) && IsPlayerPassableNavigation(lifted(anchor), lifted(pts[j].pos)))
                    {
                        best = j;
                        break;
                    }
                }
            }
            result.push_back(pts[best]);
            anchor = pts[best].pos;
            i      = best + 1;
        }
        pts.swap(result);
    }

private:
    Timer ignore_timer{};

    std::vector<float> g;
    std::vector<uint32_t> via_link;
    std::vector<uint32_t> seen;
    std::vector<uint32_t> done;
    std::vector<std::pair<float, uint32_t>> heap;
    uint32_t stamp = 0;

    mutable std::vector<uint32_t> query_mark;
    mutable uint32_t query_stamp = 0;

    std::vector<uint32_t> corridor_mark;
    uint32_t corridor_stamp = 0;

    float grid_min_x = 0.0f, grid_min_y = 0.0f, grid_cell = GRID_CELL;
    int grid_w = 0, grid_h = 0;
    std::vector<std::vector<uint32_t>> grid;

    void nextQuery() const
    {
        if (++query_stamp == 0)
        {
            std::fill(query_mark.begin(), query_mark.end(), 0);
            query_stamp = 1;
        }
    }

    int cellX(float x) const
    {
        return std::clamp(int((x - grid_min_x) / grid_cell), 0, grid_w - 1);
    }
    int cellY(float y) const
    {
        return std::clamp(int((y - grid_min_y) / grid_cell), 0, grid_h - 1);
    }

    void buildLinks()
    {
        auto &areas = navfile.m_areas;
        nodes.reserve(areas.size());
        index_of.reserve(areas.size());
        for (uint32_t i = 0; i < areas.size(); ++i)
        {
            nodes.push_back({ &areas[i], 0, 0 });
            index_of[&areas[i]] = i;
        }
        for (uint32_t i = 0; i < areas.size(); ++i)
        {
            const CNavArea &from = areas[i];
            nodes[i].first_link  = uint32_t(links.size());
            for (const NavConnect &connection : from.m_connections)
            {
                if (!connection.area || connection.area == &from)
                    continue;
                const uint32_t to_i = index_of[connection.area];
                bool duplicate = false;
                for (uint32_t li = nodes[i].first_link; li < links.size(); ++li)
                    if (links[li].to == to_i)
                        duplicate = true;
                if (duplicate)
                    continue;
                NavLink link{};
                if (!makeLink(i, to_i, link))
                {
                    ++navdebug.cut_links;
                    continue;
                }
                if (link.type == LinkType::Jump)
                    ++navdebug.jump_links;
                else if (link.type == LinkType::Drop)
                    ++navdebug.drop_links;
                links.push_back(link);
            }
            nodes[i].link_count = uint32_t(links.size()) - nodes[i].first_link;
            if (!nodes[i].link_count)
                ++navdebug.isolated_areas;
        }
    }

    bool makeLink(uint32_t from_i, uint32_t to_i, NavLink &link) const
    {
        const CNavArea &from = *nodes[from_i].area;
        const CNavArea &to   = *nodes[to_i].area;
        link.from            = from_i;
        link.to              = to_i;
        computePortal(from, to, link.a, link.b);
        auto set_mid = [&]()
        {
            const float mx = (link.a.x + link.b.x) * 0.5f, my = (link.a.y + link.b.y) * 0.5f;
            link.z_from    = from.GetZ(mx, my);
            link.z_to      = to.GetZ(mx, my);
            link.mid       = Vector(mx, my, std::max(link.z_from, link.z_to));
        };
        set_mid();
        float dz      = link.z_to - link.z_from;
        bool have_dir = false;
        if (std::fabs(dz) > STEP_HEIGHT)
        {
            const bool up = dz > 0.0f;
            Vector outward;
            if (edgePortal(from, to, up ? to : from, up ? from.m_center : to.m_center, link.a, link.b, outward))
            {
                set_mid();
                dz       = link.z_to - link.z_from;
                link.dir = up ? -outward : outward;
                have_dir = true;
            }
        }
        if (!have_dir)
            link.dir = crossingDirection(from, to, link);
        if (dz > PLAYER_JUMP_HEIGHT)
            return false;
        link.type   = dz > STEP_HEIGHT ? LinkType::Jump : dz < -PLAYER_JUMP_HEIGHT ? LinkType::Drop : LinkType::Walk;
        link.length = from.m_center.DistTo(link.mid) + link.mid.DistTo(to.m_center);
        return true;
    }

    static float rectGap(const CNavArea &a, const CNavArea &b)
    {
        const float dx = std::max({ a.m_nwCorner.x - b.m_seCorner.x, b.m_nwCorner.x - a.m_seCorner.x, 0.0f });
        const float dy = std::max({ a.m_nwCorner.y - b.m_seCorner.y, b.m_nwCorner.y - a.m_seCorner.y, 0.0f });
        return std::sqrt(dx * dx + dy * dy);
    }

    bool linked(uint32_t from_i, uint32_t to_i) const
    {
        for (uint32_t li = nodes[from_i].first_link; li < nodes[from_i].first_link + nodes[from_i].link_count; ++li)
            if (links[li].to == to_i)
                return true;
        return false;
    }

    void repairGaps()
    {
        const size_t before = reachable_count;
        for (int pass = 0; pass < 4 && reachable_count < nodes.size(); ++pass)
        {
            std::vector<std::vector<NavLink>> extra(nodes.size());
            size_t added = 0;
            for (uint32_t u = 0; u < nodes.size(); ++u)
            {
                if (reachable[u])
                    continue;
                const CNavArea &target = *nodes[u].area;
                const Vector center    = target.m_center;
                const float radius     = std::max(target.m_seCorner.x - target.m_nwCorner.x, target.m_seCorner.y - target.m_nwCorner.y) * 0.5f + HALF_PLAYER_WIDTH;
                forEachNodeNear(center, radius,
                                [&](uint32_t f)
                                {
                                    if (!reachable[f] || f == u || linked(f, u))
                                        return;
                                    if (rectGap(*nodes[f].area, target) > HALF_PLAYER_WIDTH)
                                        return;
                                    NavLink link{};
                                    if (!makeLink(f, u, link) || link.type == LinkType::Drop)
                                        return;
                                    link.repaired = true;
                                    extra[f].push_back(link);
                                    ++added;
                                });
            }
            if (!added)
                break;
            std::vector<NavLink> rebuilt;
            rebuilt.reserve(links.size() + added);
            for (uint32_t i = 0; i < nodes.size(); ++i)
            {
                const uint32_t first = uint32_t(rebuilt.size());
                for (uint32_t li = nodes[i].first_link; li < nodes[i].first_link + nodes[i].link_count; ++li)
                    rebuilt.push_back(links[li]);
                for (const NavLink &link : extra[i])
                    rebuilt.push_back(link);
                nodes[i].first_link = first;
                nodes[i].link_count = uint32_t(rebuilt.size()) - first;
            }
            links.swap(rebuilt);
            navdebug.repaired_links += added;
            computeReachable();
        }
        navdebug.repaired_areas = reachable_count - before;
    }

    void computeReachable()
    {
        const uint32_t n = uint32_t(nodes.size());
        std::vector<int> index(n, -1), low(n, 0);
        std::vector<uint8_t> on_stack(n, 0);
        std::vector<uint32_t> comp(n, NO_NODE), stack, comp_size;
        struct Frame
        {
            uint32_t v;
            uint32_t next;
        };
        std::vector<Frame> call;
        int counter = 0;
        for (uint32_t s = 0; s < n; ++s)
        {
            if (index[s] != -1)
                continue;
            index[s] = low[s] = counter++;
            stack.push_back(s);
            on_stack[s] = 1;
            call.push_back({ s, 0 });
            while (!call.empty())
            {
                const uint32_t v = call.back().v;
                if (call.back().next < nodes[v].link_count)
                {
                    const uint32_t w = links[nodes[v].first_link + call.back().next].to;
                    ++call.back().next;
                    if (index[w] == -1)
                    {
                        index[w] = low[w] = counter++;
                        stack.push_back(w);
                        on_stack[w] = 1;
                        call.push_back({ w, 0 });
                    }
                    else if (on_stack[w])
                        low[v] = std::min(low[v], index[w]);
                    continue;
                }
                call.pop_back();
                if (!call.empty())
                    low[call.back().v] = std::min(low[call.back().v], low[v]);
                if (low[v] == index[v])
                {
                    uint32_t size = 0, w;
                    do
                    {
                        w = stack.back();
                        stack.pop_back();
                        on_stack[w] = 0;
                        comp[w]     = uint32_t(comp_size.size());
                        ++size;
                    } while (w != v);
                    comp_size.push_back(size);
                }
            }
        }
        reachable.assign(n, 0);
        if (comp_size.empty())
            return;
        const uint32_t main = uint32_t(std::max_element(comp_size.begin(), comp_size.end()) - comp_size.begin());
        std::vector<uint32_t> open;
        for (uint32_t v = 0; v < n; ++v)
            if (comp[v] == main)
            {
                reachable[v] = 1;
                open.push_back(v);
            }
        while (!open.empty())
        {
            const uint32_t v = open.back();
            open.pop_back();
            for (uint32_t li = nodes[v].first_link; li < nodes[v].first_link + nodes[v].link_count; ++li)
                if (!reachable[links[li].to])
                {
                    reachable[links[li].to] = 1;
                    open.push_back(links[li].to);
                }
        }
        reachable_count = size_t(std::count(reachable.begin(), reachable.end(), 1));
    }

    void buildGrid()
    {
        float min_x = FLT_MAX, min_y = FLT_MAX, max_x = -FLT_MAX, max_y = -FLT_MAX;
        for (const NavNode &node : nodes)
        {
            min_x = std::min(min_x, node.area->m_nwCorner.x);
            min_y = std::min(min_y, node.area->m_nwCorner.y);
            max_x = std::max(max_x, node.area->m_seCorner.x);
            max_y = std::max(max_y, node.area->m_seCorner.y);
        }
        grid_cell = GRID_CELL;
        while ((max_x - min_x) / grid_cell > 511.0f || (max_y - min_y) / grid_cell > 511.0f)
            grid_cell *= 2.0f;
        grid_min_x = min_x;
        grid_min_y = min_y;
        grid_w     = int((max_x - min_x) / grid_cell) + 1;
        grid_h     = int((max_y - min_y) / grid_cell) + 1;
        grid.assign(size_t(grid_w) * grid_h, {});
        for (uint32_t i = 0; i < nodes.size(); ++i)
        {
            const CNavArea *area = nodes[i].area;
            for (int y = cellY(area->m_nwCorner.y); y <= cellY(area->m_seCorner.y); ++y)
                for (int x = cellX(area->m_nwCorner.x); x <= cellX(area->m_seCorner.x); ++x)
                    grid[size_t(y) * grid_w + x].push_back(i);
        }
    }
};

namespace NavEngine
{
std::unique_ptr<NavGraph> map;
std::vector<Crumb> crumbs;
int current_priority = 0;

static std::vector<PathPoint> path;
static std::vector<uint32_t> path_route;
static std::vector<float> crumb_suffix;
static Vector path_destination{};
static uint32_t path_goal_node     = NO_NODE;
static bool path_soft_danger       = false;
static bool path_soft_enemy        = false;
static bool repath_on_fail         = false;
static bool map_dirty              = true;
static CNavFile empty_navfile{ nullptr };
static std::unordered_map<CNavArea *, BlacklistReason> empty_blacklist;

#if ENABLE_VISUALS
using AreaQuad = std::array<Vector, 4>;
static std::mutex navdraw_mutex;
static std::vector<std::string> debug_lines_snapshot;
static struct
{
    bool ready = false;
    std::vector<Crumb> crumbs;
    Vector steer_point{};
    Vector feet{};
    float remaining  = 0.0f;
    int stuck_stage  = 0;
    bool escaping    = false;
    bool area_valid  = false;
    AreaQuad area{};
    std::vector<AreaQuad> corridor;
} draw_state;
#endif

static Vector last_failed_dest{};
static bool have_failed_dest = false;
static Timer navto_fail_cooldown{};

static size_t steer_index = 0;
static Vector steer_point{};
static Timer steer_recheck{};
static bool steer_dirty = true;
static Timer runtime_check_timer{};
static Timer danger_check_timer{};

static int jump_state = 0;
static int jump_ticks = 0;
static Timer jump_cooldown{};

static bool wrote_movement  = false;
static float written_fwd    = 0.0f;
static float written_side   = 0.0f;
static bool movement_owned  = true;

static struct
{
    float best_remaining = FLT_MAX;
    Vector progress_anchor{};
    Timer last_progress{};
    int stage = 0;
    Timer last_nudge{};
    Timer strafe_until{};
    bool strafing      = false;
    float strafe_sign  = 1.0f;
    int repaths        = 0;
} recovery;

static std::unordered_map<uint32_t, std::pair<int, int>> area_strikes;

static Timer repath_timer{};
static bool repath_pending = false;
static std::string repath_pending_reason;

static Vector last_origin{};
static bool have_last_origin = false;
static bool respawned        = false;

static void cancelPathInternal();

static std::string resolveNavPath(const std::string &level_name)
{
    std::vector<std::string> candidates;
    const char *game_dir = g_IEngine->GetGameDirectory();
    if (game_dir)
    {
        candidates.emplace_back(std::string(game_dir) + "/maps/" + level_name + ".nav");
        candidates.emplace_back(std::string(game_dir) + "/download/maps/" + level_name + ".nav");
    }
    char cwd[PATH_MAX + 1];
    if (getcwd(cwd, sizeof(cwd)))
        candidates.emplace_back(std::string(cwd) + "/tf/maps/" + level_name + ".nav");

    for (auto &candidate : candidates)
    {
        std::ifstream fs(candidate, std::ios::binary);
        if (fs.is_open())
            return candidate;
    }
    return candidates.empty() ? "" : candidates.front();
}

static void resetFollower()
{
    steer_index             = 0;
    steer_dirty             = true;
    recovery.best_remaining = FLT_MAX;
    recovery.stage          = 0;
    recovery.strafing       = false;
    recovery.repaths        = 0;
    recovery.last_progress.update();
}

static void ensureMapLoaded()
{
    if (!map_dirty && map)
        return;
    if (!g_IEngine->IsInGame())
        return;
    std::string level_name = GetLevelName();
    navdebug.level_name    = level_name;
    if (level_name.empty())
        return;
    if (map && map->mapname == level_name)
    {
        map->resetDynamic();
        area_strikes.clear();
        map_dirty = false;
        return;
    }

    cancelPathInternal();
    area_strikes.clear();
    navdebug.jump_links = navdebug.drop_links = navdebug.cut_links = navdebug.isolated_areas = navdebug.repaired_links = navdebug.repaired_areas = 0;

    std::string nav_path = resolveNavPath(level_name);
    logging::Info("Pathing: Nav File location: %s", nav_path.c_str());
    map       = std::make_unique<NavGraph>(nav_path, level_name);
    map_dirty = false;

    navdebug.nav_path = nav_path;
    navdebug.areas    = map->nodes.size();
    navdebug.links    = map->links.size();
    if (map->ok)
        logging::Info("Pathing: %zu areas, %zu links (%zu jump, %zu drop, %zu too high), %zu in main region, %zu isolated, %zu gap links reconnected %zu areas", navdebug.areas, navdebug.links, navdebug.jump_links, navdebug.drop_links, navdebug.cut_links, map->reachable_count, navdebug.isolated_areas, navdebug.repaired_links, navdebug.repaired_areas);
    else
        logging::Info("Pathing: nav file missing or invalid");
}

bool isReady()
{
    ensureMapLoaded();
    auto fail = [](const char *reason)
    {
        navdebug.ready_reason = reason;
        return false;
    };
    if (!enabled && !hacks::tf2::NavBot::isEnabled())
        return fail("nav.enabled and navbot.enabled both off");
    if (!g_IEngine->IsInGame())
        return fail("not in game");
    if (!map)
        return fail("map object not loaded");
    if (!map->ok)
        return fail("nav file unavailable/invalid");
    if (path_during_setup)
    {
        navdebug.ready_reason.clear();
        return true;
    }
    if (g_pGameRules->InWaitingForPlayers())
        return fail("waiting for players");
    if (GetLevelName() == "plr_pipeline" || (g_pGameRules->RoundMode() > CGameRules::GR_STATE_PREROUND && !g_pGameRules->InSetup()))
    {
        navdebug.ready_reason.clear();
        return true;
    }
    return fail("waiting for round start (preround/setup)");
}

bool hasNavMesh()
{
    ensureMapLoaded();
    return map && map->ok;
}

bool isPathing()
{
    return !crumbs.empty();
}

CNavFile *getNavFile()
{
    return map ? &map->navfile : &empty_navfile;
}

static uint32_t localNode()
{
    if (!map || !map->ok)
        return NO_NODE;
    static int cached_tick       = -1;
    static Vector cached_origin  = {};
    static uint32_t cached_node  = NO_NODE;
    static const NavGraph *owner = nullptr;
    const Vector &origin         = g_pLocalPlayer->v_Origin;
    if (cached_tick == g_GlobalVars->tickcount && cached_origin == origin && owner == map.get())
        return cached_node;
    cached_tick   = g_GlobalVars->tickcount;
    cached_origin = origin;
    owner         = map.get();
    cached_node   = map->nodeAt(origin);
    if (cached_node == NO_NODE)
        cached_node = map->nearestNode(origin, false, true, 512.0f);
    return cached_node;
}

CNavArea *findClosestNavSquare(const Vector origin)
{
    if (!map || !map->ok)
        return nullptr;
    uint32_t i;
    if (CE_GOOD(LOCAL_E) && origin == g_pLocalPlayer->v_Origin)
        i = localNode();
    else
    {
        i = map->nodeAt(origin);
        if (i == NO_NODE)
            i = map->nearestNode(origin, false, true);
    }
    if (i == NO_NODE)
        i = map->nearestNode(origin, false, false);
    return i == NO_NODE ? nullptr : map->nodes[i].area;
}

bool isAreaReachable(CNavArea *area)
{
    if (!map || !map->ok || !area)
        return false;
    const uint32_t i = map->nodeOf(area);
    return i != NO_NODE && map->reachable[i];
}

std::vector<Crumb> *getCrumbs()
{
    return &crumbs;
}

static bool softEnemyPriority(int priority)
{
    return priority == capture || priority == prio_melee || priority == engineer;
}

static SearchContext makeContext(uint32_t start, int priority = 0)
{
    SearchContext ctx;
    ctx.now        = g_GlobalVars->tickcount;
    ctx.soft_enemy = softEnemyPriority(priority);
    if (CE_GOOD(LOCAL_E) && IsPlayerInvulnerable(LOCAL_E))
        ctx.danger = DangerMode::Ignore;
    else if (start != NO_NODE && map->area_danger[start])
        ctx.danger = DangerMode::Soft;
    ctx.enemy_spawn_flag = g_pLocalPlayer->team == TEAM_RED ? TF_NAV_SPAWN_ROOM_BLUE : g_pLocalPlayer->team == TEAM_BLU ? TF_NAV_SPAWN_ROOM_RED : 0;
    return ctx;
}

static uint32_t resolveGoal(const Vector &destination, bool *stranded = nullptr)
{
    uint32_t i = map->nodeAt(destination);
    if (i != NO_NODE && map->reachable[i])
        return i;
    uint32_t j = map->nearestNode(destination, true, true);
    if (j == NO_NODE)
        j = map->nearestNode(destination, true, false);
    if (j != NO_NODE)
    {
        if (stranded && i != NO_NODE && destination.z - map->nodes[j].area->getNearestPoint(destination.AsVector2D()).z > PLAYER_JUMP_HEIGHT)
            *stranded = true;
        return j;
    }
    return i != NO_NODE ? i : map->nearestNode(destination, false, false);
}

static std::vector<uint32_t> alternateStarts(const Vector &feet, uint32_t primary)
{
    std::vector<std::pair<float, uint32_t>> found;
    map->forEachNodeNear(feet, PLAYER_WIDTH,
                         [&](uint32_t i)
                         {
                             if (i == primary || !map->nodes[i].link_count)
                                 return;
                             const CNavArea *area = map->nodes[i].area;
                             if (!area->IsOverlapping(feet, HALF_PLAYER_WIDTH))
                                 return;
                             const float dz = feet.z - area->GetZ(feet.x, feet.y);
                             if (dz > PLAYER_JUMP_HEIGHT + STEP_HEIGHT || dz < -PLAYER_JUMP_HEIGHT)
                                 return;
                             found.emplace_back(map->distanceTo(i, feet), i);
                         });
    std::sort(found.begin(), found.end());
    std::vector<uint32_t> out;
    for (size_t k = 0; k < found.size() && k < 4; ++k)
        out.push_back(found[k].second);
    return out;
}

static void publishCrumbs()
{
    crumbs.clear();
    crumbs.reserve(path.size() + 1);
    for (const PathPoint &p : path)
        crumbs.push_back({ map->nodes[p.node].area, p.pos, p.type, p.dir });
    crumbs.push_back({ nullptr, path_destination, CrumbType::Walk, Vector{} });
    crumb_suffix.assign(crumbs.size(), 0.0f);
    for (size_t i = crumbs.size() - 1; i-- > 0;)
        crumb_suffix[i] = crumb_suffix[i + 1] + dist2D(crumbs[i].vec, crumbs[i + 1].vec);
}

static void popCrumbs(size_t count)
{
    const size_t from_path = std::min(count, path.size());
    path.erase(path.begin(), path.begin() + from_path);
    const size_t from_crumbs = std::min(count, crumbs.size());
    crumbs.erase(crumbs.begin(), crumbs.begin() + from_crumbs);
    crumb_suffix.erase(crumb_suffix.begin(), crumb_suffix.begin() + from_crumbs);
    steer_dirty = true;
}

static float remainingDistance(const Vector &feet)
{
    float best         = FLT_MAX;
    const size_t limit = std::min(crumbs.size(), size_t(std::clamp(*lookahead, 0, 8)) + 2);
    for (size_t j = 0; j < limit; ++j)
        best = std::min(best, dist2D(feet, crumbs[j].vec) + crumb_suffix[j]);
    return best;
}

enum class Ladder
{
    Keep,
    Auto,
    Reset
};

static void onNewPath(Ladder ladder)
{
    const Vector feet = g_pLocalPlayer->v_Origin;
    steer_index       = 0;
    steer_dirty       = true;
    recovery.strafing = false;
    const bool keep   = ladder == Ladder::Keep || (ladder == Ladder::Auto && recovery.stage > 0 && dist2D(feet, recovery.progress_anchor) < 64.0f);
    if (!keep)
    {
        recovery.stage   = 0;
        recovery.repaths = 0;
        recovery.last_progress.update();
        recovery.progress_anchor = feet;
    }
    recovery.best_remaining = crumbs.empty() ? FLT_MAX : remainingDistance(feet);
}

static bool planPath(const Vector &destination, int priority, std::string &why)
{
    using namespace std::chrono;
    const auto begin = steady_clock::now();
    const Vector feet = g_pLocalPlayer->v_Origin;

    uint32_t start = localNode();
    if (start == NO_NODE)
    {
        why = "no start area";
        return false;
    }
    bool stranded       = false;
    const uint32_t goal = resolveGoal(destination, &stranded);
    if (goal == NO_NODE)
    {
        why = "no destination area";
        return false;
    }
    if (stranded)
    {
        why = ::format("destination is on unreachable area #", map->nodes[map->nodeAt(destination)].area->m_id, ", more than a jump above the nearest reachable ground");
        return false;
    }

    SearchContext ctx = makeContext(start, priority);
    if (goal != start)
    {
        if (map->isAreaClosed(map->nodes[goal].area, ctx.enemy_spawn_flag))
        {
            why = "destination area closed (gate, capture or enemy spawn)";
            return false;
        }
        if (dangerBlocks(map->area_danger[goal], ctx))
        {
            why = "destination area blacklisted";
            return false;
        }
    }
    std::vector<uint32_t> route;
    bool found   = false;
    int attempts = 0;
    bool retried_checks = false;

    auto try_from = [&](uint32_t s, const SearchContext &c) -> bool
    {
        for (int attempt = 0; attempt < MAX_SOLVE_ATTEMPTS; ++attempt)
        {
            ++attempts;
            if (map->search(s, goal, &route, c) < 0.0f)
                return false;
            bool route_ok = true;
            for (size_t k = 0; k < route.size(); ++k)
            {
                if (k >= VALIDATE_LINKS && !map->links[route[k]].repaired)
                    continue;
                if (!map->validateLink(route[k]))
                {
                    route_ok = false;
                    break;
                }
            }
            if (route_ok)
                return true;
        }
        return false;
    };

    found = try_from(start, ctx);
    if (!found && map->last_expanded <= 2)
        for (uint32_t alt : alternateStarts(feet, start))
            if (try_from(alt, makeContext(alt, priority)))
            {
                start = alt;
                ctx   = makeContext(alt, priority);
                found = true;
                break;
            }
    if (!found && map->clearFailedLinkChecks())
    {
        retried_checks = true;
        found          = try_from(start, ctx);
    }
    if (!found)
    {
        SearchContext loose = ctx;
        loose.ignore_stuck  = true;
        if (try_from(start, loose))
        {
            ctx   = loose;
            found = true;
        }
    }

    navdebug.last_solve_attempts = attempts;
    navdebug.last_solve_us       = duration_cast<microseconds>(steady_clock::now() - begin).count();
    if (!found)
    {
        why = ::format("no route (start #", map->nodes[start].area->m_id, " goal #", map->nodes[goal].area->m_id, ", ", attempts, " searches", retried_checks ? ", traces reset" : "", ")");
        return false;
    }

    const CNavArea *goal_area = map->nodes[goal].area;
    Vector dest_point         = goal_area->getNearestPoint(destination.AsVector2D());

    map->markCorridor(start, route);
    map->buildPoints(feet, start, route, goal, dest_point, path);
    if (smooth_path)
        map->smoothPoints(feet, path);

    path_route       = route;
    path_destination = destination;
    path_goal_node   = goal;
    path_soft_danger = ctx.danger == DangerMode::Soft;
    path_soft_enemy  = ctx.soft_enemy;
    publishCrumbs();
    steer_dirty = true;
    navdebug.last_path_links  = route.size();
    navdebug.last_path_crumbs = crumbs.size();
    navdebug.last_solve_us    = duration_cast<microseconds>(steady_clock::now() - begin).count();
    if (log_pathing)
        logging::Info("Pathing: planned %zu links -> %zu crumbs in %lld us (%d searches)", route.size(), crumbs.size(), navdebug.last_solve_us, attempts);
    return true;
}

bool navTo(const Vector &destination, int priority, bool should_repath, bool, bool)
{
    auto fail = [&](std::string reason)
    {
        if (log_pathing && reason != navdebug.navto_reason)
            logging::Info("Pathing: navTo failed: %s (dest %.0f,%.0f,%.0f prio %d)", reason.c_str(), destination.x, destination.y, destination.z, priority);
        navdebug.navto_reason = std::move(reason);
        ++navdebug.navto_fail;
        last_failed_dest = destination;
        have_failed_dest = true;
        navto_fail_cooldown.update();
        return false;
    };
    if (!isReady())
        return fail("not ready: " + navdebug.ready_reason);
    if (CE_BAD(LOCAL_E) || !LOCAL_E->m_bAlivePlayer())
        return fail("local player dead");
    if (priority < current_priority)
        return fail(::format("priority ", priority, " < current ", current_priority));
    if (isPathing() && destination.DistTo(path_destination) < SAME_DESTINATION)
    {
        current_priority = priority;
        repath_on_fail   = should_repath;
        ++navdebug.navto_same;
        return true;
    }
    if (have_failed_dest && destination.DistTo(last_failed_dest) < SAME_DESTINATION && !navto_fail_cooldown.check(500))
    {
        ++navdebug.navto_fail;
        return false;
    }

    std::string why;
    if (!planPath(destination, priority, why))
        return fail(why);

    onNewPath(Ladder::Auto);
    current_priority = priority;
    repath_on_fail   = should_repath;
    have_failed_dest = false;
    ++navdebug.navto_ok;
    navdebug.navto_reason.clear();
    navdebug.navto_dest = destination;
    if (log_pathing)
        logging::Info("Pathing: navTo ok prio %d dest (%.0f,%.0f,%.0f) crumbs %zu", priority, destination.x, destination.y, destination.z, crumbs.size());
    return true;
}

float getPathCost(const Vector &start, const Vector &dest)
{
    if (!isReady() || !map)
        return FLT_MAX;
    uint32_t s = map->nodeAt(start);
    if (s == NO_NODE)
        s = map->nearestNode(start, false, false);
    bool stranded    = false;
    const uint32_t d = resolveGoal(dest, &stranded);
    if (s == NO_NODE || d == NO_NODE || stranded)
        return FLT_MAX;
    if (s == d)
        return start.DistTo(dest);
    const float cost = map->search(s, d, nullptr, makeContext(s));
    return cost < 0.0f ? FLT_MAX : cost;
}

static void cancelPathInternal()
{
    crumbs.clear();
    path.clear();
    path_route.clear();
    crumb_suffix.clear();
    path_goal_node   = NO_NODE;
    current_priority = 0;
    repath_on_fail   = false;
    repath_pending   = false;
    resetFollower();
}

void cancelPath()
{
    ++navdebug.cancels;
    cancelPathInternal();
}

static void repath(const char *reason, Ladder ladder)
{
    navdebug.last_repath_reason = reason;
    if (!repath_on_fail)
    {
        if (log_pathing)
            logging::Info("Pathing: %s, no repath allowed, cancelling", reason);
        cancelPath();
        return;
    }
    if (!repath_timer.check(200))
    {
        repath_pending        = true;
        repath_pending_reason = reason;
        return;
    }
    repath_timer.update();
    repath_pending = false;
    ++navdebug.repaths;
    std::string why;
    if (!planPath(path_destination, current_priority, why))
    {
        if (log_pathing)
            logging::Info("Pathing: %s, repath failed: %s", reason, why.c_str());
        last_failed_dest = path_destination;
        have_failed_dest = true;
        navto_fail_cooldown.update();
        cancelPath();
        return;
    }
    if (log_pathing)
        logging::Info("Pathing: %s, repathed (%zu crumbs)", reason, crumbs.size());
    onNewPath(ladder);
    if (ladder == Ladder::Keep)
        ++recovery.repaths;
}

void abandonPath()
{
    if (!map)
        return;
    ++navdebug.abandons;
    if (log_pathing)
        logging::Info("Pathing: abandonPath (repath=%d)", repath_on_fail);
    repath("abandoned", Ladder::Auto);
}

static bool crumbReached(const Crumb &crumb, bool is_last, const Vector &feet)
{
    const float d2 = dist2D(feet, crumb.vec);
    const float dz = feet.z - crumb.vec.z;
    switch (crumb.type)
    {
    case CrumbType::Jump:
        return d2 <= WALK_REACH * 2.0f && dz >= -STEP_HEIGHT;
    case CrumbType::Drop:
        return d2 <= WALK_REACH * 4.0f && dz <= STEP_HEIGHT;
    default:
        if (is_last)
            return d2 <= GOAL_REACH && std::fabs(dz) <= PLAYER_JUMP_HEIGHT;
        return d2 <= WALK_REACH && std::fabs(dz) <= PLAYER_JUMP_HEIGHT;
    }
}

static void markProgress(const Vector &feet)
{
    recovery.last_progress.update();
    recovery.progress_anchor = feet;
    recovery.stage     = 0;
    recovery.repaths   = 0;
    recovery.strafing  = false;
    recovery.best_remaining = crumbs.empty() ? FLT_MAX : remainingDistance(feet);
}

static bool ledgeAhead(const Vector &feet, const Vector &dir)
{
    const float reach = HALF_PLAYER_WIDTH + 12.0f;
    const Vector low{ feet.x, feet.y, feet.z + STEP_HEIGHT + 2.0f };
    const Vector high{ feet.x, feet.y, feet.z + PLAYER_JUMP_HEIGHT + 2.0f };
    trace_t trace;
    Ray_t ray;
    ray.Init(low, low + dir * reach);
    g_ITrace->TraceRay(ray, MASK_PLAYERSOLID, &trace::filter_navigation, &trace);
    if (!trace.DidHit() || trace.plane.normal.z > 0.7f)
        return false;
    ray.Init(high, high + dir * reach);
    g_ITrace->TraceRay(ray, MASK_PLAYERSOLID, &trace::filter_navigation, &trace);
    return !trace.DidHit();
}

static bool canJump()
{
    if (g_pLocalPlayer->holding_sniper_rifle && g_pLocalPlayer->bZoomed)
        return false;
    if (g_pLocalPlayer->bRevved || g_pLocalPlayer->bRevving)
        return false;
    const uint32_t here = localNode();
    return here == NO_NODE || !(map->nodes[here].area->m_attributeFlags & NAV_MESH_NO_JUMP);
}

static void requestJump()
{
    if (jump_state == 0 && jump_cooldown.check(300) && canJump() && (CE_INT(LOCAL_E, netvar.iFlags) & FL_ONGROUND))
    {
        jump_state = 1;
        jump_ticks = 0;
    }
}

static void runJump()
{
    const bool on_ground = CE_INT(LOCAL_E, netvar.iFlags) & FL_ONGROUND;
    switch (jump_state)
    {
    case 1:
        current_user_cmd->buttons |= IN_JUMP;
        if (!on_ground)
        {
            jump_state = 2;
            jump_ticks = 0;
        }
        else if (++jump_ticks > 3)
        {
            jump_state = 0;
            jump_cooldown.update();
        }
        break;
    case 2:
        current_user_cmd->buttons |= IN_DUCK;
        if (on_ground || ++jump_ticks > 132)
        {
            jump_state = 0;
            jump_cooldown.update();
        }
        break;
    default:
        break;
    }
}

static void lookAtPath(const Vector &target)
{
    if (hacks::shared::aimbot::isAiming())
        return;
    if (look_silent)
    {
        static Vector silent_angles{};
        static int last_tick = 0;
        if (g_GlobalVars->tickcount - last_tick > 2)
            silent_angles = current_user_cmd->viewangles;
        last_tick = g_GlobalVars->tickcount;

        const Vector aim = GetAimAtAngles(g_pLocalPlayer->v_Eye, { target.x, target.y, g_pLocalPlayer->v_Eye.z });
        Vector delta     = aim - silent_angles;
        while (delta.y > 180.0f)
            delta.y -= 360.0f;
        while (delta.y < -180.0f)
            delta.y += 360.0f;
        silent_angles += delta / float(std::max(1, *aim_speed));
        fClampAngle(silent_angles);

        current_user_cmd->viewangles     = silent_angles;
        g_pLocalPlayer->bUseSilentAngles = true;
    }
    else if (look)
    {
        Vector next = GetAimAtAngles(g_pLocalPlayer->v_Eye, { target.x, target.y, g_pLocalPlayer->v_Eye.z });
        hacks::tf2::misc_aimbot::DoSlowAim(next, *aim_speed);
        current_user_cmd->viewangles = next;
    }

    if (!look_legit)
        return;
    float best_dist                = FLT_MAX;
    std::optional<Vector> look_vec = std::nullopt;
    for (int i = 1; i <= g_IEngine->GetMaxClients(); i++)
    {
        CachedEntity *ent = ENTITY(i);
        if (i == g_pLocalPlayer->entity_idx || CE_INVALID(ent) || !ent->m_bEnemy())
            continue;
        auto sound = soundcache::GetSoundLocation(i);
        if (!sound)
            continue;
        sound->z += PLAYER_JUMP_HEIGHT;
        const float dist = sound->DistTo(g_pLocalPlayer->v_Eye);
        if (dist < best_dist && (dist <= 400.0f || IsVectorVisible(g_pLocalPlayer->v_Eye, *sound, true)))
        {
            best_dist = dist;
            look_vec  = sound;
        }
    }
    if (look_vec)
    {
        Vector aim_ang = GetAimAtAngles(g_pLocalPlayer->v_Eye, *look_vec);
        hacks::tf2::misc_aimbot::DoSlowAim(aim_ang, 20);
        current_user_cmd->viewangles = aim_ang;
        return;
    }
    static Vector next{};
    static bool looked_at_point = true;
    static Timer choose_new_point;
    static int wait_time = 1000;
    static int speed     = 10;

    if (looked_at_point && choose_new_point.test_and_set(wait_time))
    {
        next = GetAimAtAngles(g_pLocalPlayer->v_Eye, { target.x, target.y, g_pLocalPlayer->v_Eye.z });
        next.x += UniformRandomInt(-1, 1);
        next.y += UniformRandomInt(-45, 45);
        fClampAngle(next);
        looked_at_point = false;
    }
    if ((current_user_cmd->viewangles - next).IsZero(10.0f))
    {
        if (!looked_at_point)
            choose_new_point.update();
        looked_at_point = true;
        wait_time       = 750 + UniformRandomInt(0, 4000);
        speed           = 10 + UniformRandomInt(0, 2);
    }
    Vector next_slow = next;
    hacks::tf2::misc_aimbot::DoSlowAim(next_slow, speed);
    current_user_cmd->viewangles = next_slow;
}

static void onPathComplete()
{
    if (log_pathing)
        logging::Info("Pathing: destination reached");
    cancelPathInternal();
}

static void followPath()
{
    if (crumbs.empty())
    {
        current_priority = 0;
        repath_on_fail   = false;
        return;
    }
    const Vector feet = g_pLocalPlayer->v_Origin;

    const size_t scan = size_t(std::clamp(*lookahead, 0, 8)) + 1;
    for (int guard = 0; guard < 4 && !crumbs.empty(); ++guard)
    {
        if (crumbs.size() > 1 && crumbs[0].type == CrumbType::Walk && crumbs[1].type == CrumbType::Drop && feet.z < crumbs[0].vec.z - PLAYER_JUMP_HEIGHT && dist2D(feet, crumbs[1].vec) <= dist2D(crumbs[0].vec, crumbs[1].vec) + WALK_REACH * 4.0f)
        {
            popCrumbs(1);
            markProgress(feet);
            continue;
        }
        size_t reached = SIZE_MAX;
        for (size_t k = 0; k < crumbs.size() && k < std::max<size_t>(3, scan); ++k)
        {
            if (k > 0 && crumbs[k - 1].type != CrumbType::Walk)
                break;
            if (crumbReached(crumbs[k], k + 1 == crumbs.size(), feet))
                reached = k;
        }
        if (reached == SIZE_MAX)
            break;
        popCrumbs(reached + 1);
        markProgress(feet);
    }
    if (crumbs.empty())
    {
        onPathComplete();
        return;
    }

    if (steer_dirty || steer_recheck.check(100))
    {
        steer_recheck.update();
        steer_dirty = false;
        steer_index = 0;
        const int max_k = std::min<int>(std::clamp(*lookahead, 0, 8), int(crumbs.size()) - 1);
        for (int k = max_k; k >= 1; --k)
        {
            bool walk_between = true;
            for (int m = 0; m < k; ++m)
                if (crumbs[m].type != CrumbType::Walk)
                    walk_between = false;
            if (!walk_between || std::fabs(crumbs[k].vec.z - feet.z) > PLAYER_JUMP_HEIGHT)
                continue;
            if (map->segmentOnCorridor(feet, crumbs[k].vec) && IsPlayerPassableNavigation(lifted(feet), lifted(crumbs[k].vec)))
            {
                steer_index = size_t(k);
                break;
            }
        }
    }
    steer_index = std::min(steer_index, crumbs.size() - 1);
    Vector target = crumbs[steer_index].vec;

    const Crumb &next = crumbs[0];
    if (next.type == CrumbType::Drop && dist2D(feet, next.vec) <= WALK_REACH * 2.0f && feet.z > next.vec.z + STEP_HEIGHT)
        target = next.vec + next.dir * 64.0f;

    if (recovery.strafing)
    {
        if (recovery.strafe_until.check(300))
            recovery.strafing = false;
        else
        {
            Vector to_target{ target.x - feet.x, target.y - feet.y, 0.0f };
            if (to_target.NormalizeInPlace() > 0.001f)
                target += Vector(-to_target.y, to_target.x, 0.0f) * (64.0f * recovery.strafe_sign);
        }
    }
    steer_point = target;

    lookAtPath(target);
    WalkTo(target);
    wrote_movement = true;
    written_fwd    = current_user_cmd->forwardmove;
    written_side   = current_user_cmd->sidemove;

    Vector move_dir{ target.x - feet.x, target.y - feet.y, 0.0f };
    move_dir.NormalizeInPlace();
    const Crumb &jump_crumb = crumbs[0].type == CrumbType::Jump ? crumbs[0] : crumbs[steer_index];
    if (jump_crumb.type == CrumbType::Jump && dist2D(feet, jump_crumb.vec) <= HALF_PLAYER_WIDTH + 48.0f && feet.z < jump_crumb.vec.z - STEP_HEIGHT)
        requestJump();
    else if (jump_state == 0 && target.z > feet.z - STEP_HEIGHT)
    {
        Vector vel;
        velocity::EstimateAbsVelocity(RAW_ENT(LOCAL_E), vel);
        const uint32_t here = localNode();
        const bool on_stairs = here != NO_NODE && (map->nodes[here].area->m_attributeFlags & NAV_MESH_STAIRS);
        if (!on_stairs && vel.AsVector2D().Length() < 100.0f && ledgeAhead(feet, move_dir))
            requestJump();
    }
    runJump();

    if (roll_speedhack && roll_speedhack_navbot && !g_pLocalPlayer->bZoomed && !(current_user_cmd->buttons & IN_JUMP))
        current_user_cmd->buttons |= IN_DUCK;
}

static uint32_t currentLink()
{
    const uint32_t here = localNode();
    if (here != NO_NODE)
        for (uint32_t li : path_route)
            if (map->links[li].from == here)
                return li;
    for (const PathPoint &p : path)
        if (p.node != here && p.link != NO_LINK)
            return p.link;
    return path.empty() ? NO_LINK : path.front().link;
}

static std::vector<uint32_t> routeLinksBetween(uint32_t from_node, uint32_t to_node)
{
    size_t first = SIZE_MAX, last = SIZE_MAX;
    for (size_t r = 0; r < path_route.size(); ++r)
    {
        if (first == SIZE_MAX && map->links[path_route[r]].from == from_node)
            first = r;
        if (map->links[path_route[r]].to == to_node)
            last = r;
    }
    if (first == SIZE_MAX || last == SIZE_MAX || first > last)
        return {};
    return { path_route.begin() + first, path_route.begin() + last + 1 };
}

static bool playerBlocking(const Vector &feet)
{
    if (crumbs.empty())
        return false;
    Vector dir{ steer_point.x - feet.x, steer_point.y - feet.y, 0.0f };
    if (dir.NormalizeInPlace() < 0.001f)
        return false;
    for (int i = 1; i <= g_IEngine->GetMaxClients(); i++)
    {
        if (i == g_pLocalPlayer->entity_idx)
            continue;
        CachedEntity *ent = ENTITY(i);
        if (CE_BAD(ent) || !ent->m_bAlivePlayer())
            continue;
        const Vector other = ent->m_vecOrigin();
        const Vector to{ other.x - feet.x, other.y - feet.y, 0.0f };
        if (to.Length() < PLAYER_WIDTH * 1.5f && std::fabs(other.z - feet.z) < PLAYER_JUMP_HEIGHT && to.x * dir.x + to.y * dir.y > 0.0f)
            return true;
    }
    return false;
}

static void updateRecovery()
{
    if (crumbs.empty())
        return;
    const Vector feet = g_pLocalPlayer->v_Origin;
    if (!movement_owned)
    {
        markProgress(feet);
        return;
    }
    if (remainingDistance(feet) < recovery.best_remaining - 12.0f)
    {
        markProgress(feet);
        return;
    }

    const unsigned t_nudge = unsigned(std::clamp(*stuck_time, 100, 5000));
    const unsigned t_block = unsigned(std::clamp(*stuck_detect_time, 1, 30)) * 1000u;
    const unsigned t_soft  = std::max(t_nudge + 400u, t_block / 2u);
    const unsigned t_quit  = t_block + t_soft;

    if (crumbs.size() == 1 && recovery.last_progress.check(t_nudge))
    {
        onPathComplete();
        return;
    }

    if (recovery.stage >= 1 && recovery.last_nudge.check(800))
    {
        recovery.last_nudge.update();
        requestJump();
        recovery.strafing    = true;
        recovery.strafe_sign = -recovery.strafe_sign;
        recovery.strafe_until.update();
    }
    if (recovery.stage == 0 && recovery.last_progress.check(t_nudge))
    {
        recovery.stage = 1;
        recovery.last_nudge.update();
        requestJump();
        recovery.strafing    = true;
        recovery.strafe_sign = UniformRandomInt(0, 1) ? 1.0f : -1.0f;
        recovery.strafe_until.update();
        if (log_pathing)
            logging::Info("Pathing: stuck, nudging");
    }
    else if (recovery.stage == 1 && recovery.last_progress.check(t_soft))
    {
        recovery.stage    = 2;
        const uint32_t li = currentLink();
        if (li != NO_LINK)
            map->link_penalty_until[li] = TICKCOUNT_TIMESTAMP(std::clamp(*stuck_expire_time, 1, 600));
        repath("stuck: penalised link", Ladder::Keep);
    }
    else if (recovery.stage == 2 && recovery.last_progress.check(t_block))
    {
        recovery.stage    = 3;
        const uint32_t li = currentLink();
        if (playerBlocking(feet))
        {
            if (li != NO_LINK)
                map->link_penalty_until[li] = TICKCOUNT_TIMESTAMP(std::clamp(*stuck_expire_time, 1, 600));
            repath("stuck: player in the way", Ladder::Keep);
            return;
        }
        if (li != NO_LINK)
        {
            const int block_seconds        = std::clamp(*stuck_blacklist_time, 10, 600);
            map->link_blocked_until[li]    = TICKCOUNT_TIMESTAMP(block_seconds);
            ++navdebug.stuck_blocks;
            const uint32_t to              = map->links[li].to;
            auto &strike                   = area_strikes[to];
            if (strike.second < g_GlobalVars->tickcount)
                strike = { 0, 0 };
            strike.first += 1;
            strike.second = TICKCOUNT_TIMESTAMP(30);
            if (strike.first >= 2)
            {
                if (to == path_goal_node)
                {
                    ++navdebug.give_ups;
                    if (log_pathing)
                        logging::Info("Pathing: destination area unreachable, giving up");
                    last_failed_dest = path_destination;
                    have_failed_dest = true;
                    navto_fail_cooldown.update();
                    cancelPath();
                    return;
                }
                map->area_blocked_until[to] = TICKCOUNT_TIMESTAMP(block_seconds);
            }
            if (log_pathing)
                logging::Info("Pathing: stuck, blocked link #%u -> #%u for %ds", map->nodes[map->links[li].from].area->m_id, map->nodes[to].area->m_id, block_seconds);
        }
        repath("stuck: blocked link", Ladder::Keep);
    }
    else if (recovery.stage == 3 && recovery.last_progress.check(t_quit))
    {
        ++navdebug.give_ups;
        if (log_pathing)
            logging::Info("Pathing: still stuck after blocking, giving up");
        last_failed_dest = path_destination;
        have_failed_dest = true;
        navto_fail_cooldown.update();
        cancelPath();
    }
}

static void runtimeCheck()
{
    if (!vischeck_runtime || crumbs.size() < 2 || !runtime_check_timer.test_and_set(std::max(100, *vischeck_time)))
        return;
    for (size_t k = 0; k + 1 < path.size() && k < 3; ++k)
    {
        const PathPoint &a = path[k], &b = path[k + 1];
        if (b.type != CrumbType::Walk || std::fabs(b.pos.z - a.pos.z) > PLAYER_JUMP_HEIGHT)
            continue;
        if (IsPlayerPassableNavigation(lifted(a.pos), lifted(b.pos)))
            continue;
        bool link_failed = false;
        for (uint32_t li : routeLinksBetween(a.node, b.node))
        {
            map->link_check_until[li] = 0;
            if (!map->validateLink(li))
                link_failed = true;
        }
        repath(link_failed ? "link blocked" : "shortcut blocked", Ladder::Auto);
        return;
    }
}

static void checkDanger()
{
    if (!danger_check_timer.test_and_set(500) || crumbs.empty())
        return;
    if (IsPlayerInvulnerable(LOCAL_E))
        return;
    const uint32_t here = localNode();
    const bool in_danger = here != NO_NODE && map->area_danger[here];
    if (path_soft_danger && in_danger)
        return;
    size_t first = 0;
    for (size_t r = 0; r < path_route.size(); ++r)
        if (map->links[path_route[r]].from == here)
        {
            first = r;
            break;
        }
    SearchContext policy;
    policy.soft_enemy = path_soft_enemy;
    for (size_t r = first; r < path_route.size(); ++r)
        if (dangerBlocks(map->area_danger[map->links[path_route[r]].to], policy))
        {
            repath("path runs into danger", Ladder::Auto);
            return;
        }
}

static void checkDisplacement()
{
    const Vector &origin = g_pLocalPlayer->v_Origin;
    const bool jumped    = have_last_origin && origin.DistTo(last_origin) > TELEPORT_DISTANCE;
    last_origin          = origin;
    have_last_origin     = true;
    if (!(jumped || respawned) || !isPathing())
    {
        respawned = false;
        return;
    }
    respawned = false;
    if (log_pathing)
        logging::Info("Pathing: displaced, re-planning");
    repath("displaced", Ladder::Reset);
}

#if ENABLE_VISUALS
static void updateDrawSnapshot();
#endif

static void CreateMove()
{
    ++navdebug.cm_calls;
    wrote_movement = false;
    ensureMapLoaded();
#if ENABLE_VISUALS
    updateDrawSnapshot();
#endif
    const bool hard_unavailable = !g_IEngine->IsInGame() || !map || !map->ok || (!enabled && !hacks::tf2::NavBot::isEnabled());
    if (hard_unavailable)
    {
        if (isPathing() || current_priority)
            cancelPath();
        return;
    }
    if (!isReady())
        return;
    if (CE_BAD(LOCAL_E) || !LOCAL_E->m_bAlivePlayer())
    {
        if (isPathing() || current_priority)
            cancelPath();
        have_last_origin = false;
        return;
    }

    const bool gates_changed = map->updateRoundState();
    if ((gates_changed || std::exchange(map->round_changed, false)) && isPathing())
        repath("round state changed", Ladder::Auto);
    map->updateIgnores();
    map->syncDanger();

    checkDisplacement();
    if (repath_pending && isPathing() && repath_timer.check(200))
    {
        const std::string reason = repath_pending_reason;
        repath(reason.c_str(), Ladder::Auto);
    }
    if (isPathing())
    {
        checkDanger();
        runtimeCheck();
    }
    followPath();
    updateRecovery();

    if (log_pathing)
    {
        static Timer status_timer{};
        if (status_timer.test_and_set(2000))
            logging::Info("NavDbg: crumbs=%zu prio=%s(%d) bl=%zu stage=%d fail='%s'", crumbs.size(), getPriorityName(current_priority), current_priority, map->free_blacklist.size(), recovery.stage, navdebug.navto_reason.c_str());
    }
}

static void VerifyMovement()
{
    if (!wrote_movement)
        return;
    wrote_movement = false;
    movement_owned = current_user_cmd->forwardmove == written_fwd && current_user_cmd->sidemove == written_side;
}

void LevelInit()
{
    map_dirty = true;
    cancelPathInternal();
    have_last_origin = false;
    respawned        = false;
}

std::unordered_map<CNavArea *, BlacklistReason> *getFreeBlacklist()
{
    return map ? &map->free_blacklist : &empty_blacklist;
}

std::unordered_map<CNavArea *, BlacklistReason> getFreeBlacklist(BlacklistReason reason)
{
    std::unordered_map<CNavArea *, BlacklistReason> return_map;
    for (auto const &entry : *getFreeBlacklist())
        if (entry.second.value == reason.value)
            return_map[entry.first] = entry.second;
    return return_map;
}

void clearFreeBlacklist()
{
    getFreeBlacklist()->clear();
}

void clearFreeBlacklist(BlacklistReason reason)
{
    std::erase_if(*getFreeBlacklist(), [&](const auto &entry) { return entry.second.value == reason.value; });
}

static long long msSince(const Timer &t)
{
    return std::chrono::duration_cast<std::chrono::milliseconds>(Timer::clock::now() - t.last).count();
}

static const char *crumbTypeName(CrumbType type)
{
    return type == CrumbType::Jump ? "jump" : type == CrumbType::Drop ? "drop" : "walk";
}

std::vector<std::string> getDebugInfoLines()
{
    std::vector<std::string> lines;
    lines.push_back(::format("cm:", navdebug.cm_calls, " nav:", *enabled ? "1" : "0", "/", hacks::tf2::NavBot::isEnabled() ? "1" : "0", " ready:", navdebug.ready_reason.empty() ? "yes" : ::format("no(", navdebug.ready_reason, ")")));
    if (map)
        lines.push_back(::format("map '", map->mapname, "' ok:", map->ok ? "1" : "0", " areas:", navdebug.areas, " links:", navdebug.links, " (j", navdebug.jump_links, " d", navdebug.drop_links, " cut", navdebug.cut_links, " gap", navdebug.repaired_links, ") main:", map->reachable_count, " iso:", navdebug.isolated_areas, " fixed:", navdebug.repaired_areas));
    else
        lines.push_back(::format("map: not loaded level '", navdebug.level_name, "'"));
    lines.push_back(::format("navfile: '", navdebug.nav_path, "'"));
    lines.push_back(::format("ingame:", g_IEngine->IsInGame() ? "1" : "0", " rm:", (int) g_pGameRules->RoundMode(), " crumbs:", crumbs.size(), " prio:", getPriorityName(current_priority), "(", current_priority, ") rp:", repath_on_fail ? "1" : "0", path_soft_danger ? " escaping" : ""));
    if (!crumbs.empty() && CE_GOOD(LOCAL_E))
    {
        const Crumb &c0  = crumbs[0];
        std::string line = ::format("c0 #", c0.navarea ? (int) c0.navarea->m_id : -1, " ", crumbTypeName(c0.type), " (", (int) c0.vec.x, ",", (int) c0.vec.y, ",", (int) c0.vec.z, ") d2:", (int) dist2D(c0.vec, g_pLocalPlayer->v_Origin), " dz:", (int) (g_pLocalPlayer->v_Origin.z - c0.vec.z), " steer:", steer_index);
        lines.push_back(line);
    }
    lines.push_back(::format("stuck stage:", recovery.stage, " noprog:", msSince(recovery.last_progress), "ms repaths:", recovery.repaths, " owned:", movement_owned ? "1" : "0", " jump:", jump_state));
    lines.push_back(::format("navTo: ", navdebug.navto_reason.empty() ? "ok" : navdebug.navto_reason, " ok:", navdebug.navto_ok, " same:", navdebug.navto_same, " fail:", navdebug.navto_fail));
    lines.push_back(::format("solve us:", navdebug.last_solve_us, " exp:", navdebug.last_solve_expanded, " tries:", navdebug.last_solve_attempts, " links:", navdebug.last_path_links, " crumbs:", navdebug.last_path_crumbs));
    lines.push_back(::format("repath:", navdebug.repaths, " (", navdebug.last_repath_reason, ") ab:", navdebug.abandons, " cc:", navdebug.cancels, " lfail:", navdebug.link_check_fail, " sblk:", navdebug.stuck_blocks, " quit:", navdebug.give_ups));
    if (map && map->ok && CE_GOOD(LOCAL_E))
    {
        const uint32_t here = localNode();
        if (here != NO_NODE)
        {
            const CNavArea *la = map->nodes[here].area;
            lines.push_back(::format("area #", la->m_id, " a:", la->m_attributeFlags, " tf:", la->m_TFattributeFlags, " links:", map->nodes[here].link_count, " danger:", (int) map->area_danger[here], " bl:", map->free_blacklist.size()));
        }
        else
            lines.push_back(::format("local area: NONE | bl:", map->free_blacklist.size()));
    }
    return lines;
}

void drawDebugInfo()
{
#if ENABLE_VISUALS
    AddSideString("--- NavEngine ---", colors::gui);
    std::lock_guard<std::mutex> lock(navdraw_mutex);
    for (auto &line : debug_lines_snapshot)
        AddSideString(line);
#endif
}

#if ENABLE_VISUALS
static AreaQuad quadOf(const CNavArea *area)
{
    return { area->m_nwCorner, area->getNeCorner(), area->m_seCorner, area->getSwCorner() };
}

static void updateDrawSnapshot()
{
    std::lock_guard<std::mutex> lock(navdraw_mutex);
    debug_lines_snapshot = getDebugInfoLines();
    draw_state.crumbs.clear();
    draw_state.corridor.clear();
    draw_state.area_valid = false;
    draw_state.ready      = draw && map && map->ok && isReady() && CE_GOOD(LOCAL_E) && LOCAL_E->m_bAlivePlayer();
    if (!draw_state.ready)
        return;
    const Vector feet       = g_pLocalPlayer->v_Origin;
    draw_state.crumbs       = crumbs;
    draw_state.steer_point  = steer_point;
    draw_state.feet         = feet;
    draw_state.remaining    = crumbs.empty() ? 0.0f : remainingDistance(feet);
    draw_state.stuck_stage  = crumbs.empty() ? 0 : recovery.stage;
    draw_state.escaping     = !crumbs.empty() && path_soft_danger;
    const uint32_t here     = localNode();
    if (draw_debug_areas && here != NO_NODE)
    {
        draw_state.area       = quadOf(map->nodes[here].area);
        draw_state.area_valid = true;
    }
    if (draw_corridor && !crumbs.empty() && !path_route.empty())
    {
        size_t first = 0;
        for (size_t r = 0; r < path_route.size(); ++r)
            if (map->links[path_route[r]].from == here)
            {
                first = r;
                break;
            }
        draw_state.corridor.push_back(quadOf(map->nodes[map->links[path_route[first]].from].area));
        for (size_t r = first; r < path_route.size() && draw_state.corridor.size() < 256; ++r)
            draw_state.corridor.push_back(quadOf(map->nodes[map->links[path_route[r]].to].area));
    }
}

static float viewDepth(const Vector &p)
{
    return draw::wts[3][0] * p.x + draw::wts[3][1] * p.y + draw::wts[3][2] * p.z + draw::wts[3][3];
}

static bool projectSegment(Vector a, Vector b, Vector &sa, Vector &sb)
{
    constexpr float NEAR_DEPTH = 8.0f;
    const float wa = viewDepth(a), wb = viewDepth(b);
    if (wa < NEAR_DEPTH && wb < NEAR_DEPTH)
        return false;
    if (wa < NEAR_DEPTH || wb < NEAR_DEPTH)
    {
        const Vector cut              = a + (b - a) * ((NEAR_DEPTH - wa) / (wb - wa));
        (wa < NEAR_DEPTH ? a : b)     = cut;
    }
    return draw::WorldToScreen(a, sa) && draw::WorldToScreen(b, sb);
}

static rgba_t withAlpha(rgba_t color, float alpha)
{
    color.a *= alpha;
    return color;
}

static float fadeAt(const Vector &eye, const Vector &p)
{
    return std::clamp(1.0f - (eye.DistTo(p) - 1500.0f) / 2500.0f, 0.35f, 1.0f);
}

static void worldLine(const Vector &a, const Vector &b, const rgba_t &color, float thickness, bool outline)
{
    Vector sa, sb;
    if (!projectSegment(a, b, sa, sb))
        return;
    const float dx = sb.x - sa.x, dy = sb.y - sa.y;
    if (outline)
        draw::Line(sa.x, sa.y, dx, dy, rgba_t(0.0f, 0.0f, 0.0f, 0.6f * color.a), thickness + 2.0f);
    draw::Line(sa.x, sa.y, dx, dy, color, thickness);
}

static void worldRing(const Vector &center, float radius, const rgba_t &color, float thickness)
{
    constexpr int STEPS = 24;
    Vector prev         = center + Vector(radius, 0.0f, 0.0f);
    for (int i = 1; i <= STEPS; ++i)
    {
        const float angle = 2.0f * float(M_PI) * float(i) / float(STEPS);
        const Vector next = center + Vector(std::cos(angle) * radius, std::sin(angle) * radius, 0.0f);
        worldLine(prev, next, color, thickness, true);
        prev = next;
    }
}

static void worldLabel(const Vector &pos, const std::string &text, const rgba_t &color)
{
    Vector screen;
    if (viewDepth(pos) < 1.0f || !draw::WorldToScreen(pos, screen))
        return;
    float width = 0.0f, height = 0.0f;
    fonts::esp->stringSize(text, &width, &height);
    const int x = int(screen.x - width / 2.0f), y = int(screen.y - height - 6.0f);
    draw::String(x + 1, y + 1, rgba_t(0.0f, 0.0f, 0.0f, 0.7f * color.a), text.c_str(), *fonts::esp);
    draw::String(x, y, color, text.c_str(), *fonts::esp);
}

static int drawArrows(const Vector &a, const Vector &b, float start, float spacing, float phase, const rgba_t &color, int budget)
{
    const float length = a.DistTo(b);
    if (length < 1.0f)
        return budget;
    const Vector dir = (b - a) / length;
    float t          = std::ceil((start - phase) / spacing) * spacing + phase - start;
    for (; t < length && budget > 0; t += spacing)
    {
        const Vector tip = a + dir * t;
        Vector s_tip, s_ahead;
        if (!projectSegment(tip, tip + dir * 8.0f, s_tip, s_ahead))
            continue;
        float dx = s_ahead.x - s_tip.x, dy = s_ahead.y - s_tip.y;
        const float l = std::sqrt(dx * dx + dy * dy);
        if (l < 0.5f)
            continue;
        dx /= l, dy /= l;
        constexpr float SIZE = 6.0f;
        const float back_x = -dx * SIZE, back_y = -dy * SIZE;
        const float side_x = -dy * SIZE * 0.6f, side_y = dx * SIZE * 0.6f;
        draw::Line(s_tip.x, s_tip.y, back_x + side_x, back_y + side_y, color, 2.0f);
        draw::Line(s_tip.x, s_tip.y, back_x - side_x, back_y - side_y, color, 2.0f);
        --budget;
    }
    return budget;
}

static void Draw()
{
    if (!draw)
        return;
    std::lock_guard<std::mutex> lock(navdraw_mutex);
    const auto &st = draw_state;
    if (!st.ready)
        return;
    const rgba_t path_color = *draw_color;
    const float now         = g_GlobalVars->realtime;
    const bool live   = CE_GOOD(LOCAL_E) && LOCAL_E->m_bAlivePlayer();
    const Vector feet = live ? g_pLocalPlayer->v_Origin : st.feet;
    const Vector eye  = live ? g_pLocalPlayer->v_Eye : st.feet + Vector(0.0f, 0.0f, 64.0f);
    const Vector up{ 0.0f, 0.0f, 4.0f };

    if (st.area_valid)
        for (int i = 0; i < 4; ++i)
            worldLine(st.area[i] + up, st.area[(i + 1) % 4] + up, withAlpha(colors::green, 0.8f), 1.0f, false);
    for (const AreaQuad &quad : st.corridor)
    {
        const float fade = fadeAt(eye, (quad[0] + quad[2]) * 0.5f);
        for (int i = 0; i < 4; ++i)
            worldLine(quad[i] + up, quad[(i + 1) % 4] + up, withAlpha(path_color, 0.3f * fade), 1.0f, false);
    }
    if (st.crumbs.empty())
        return;

    std::vector<Vector> points;
    points.reserve(st.crumbs.size() + 1);
    points.push_back(feet + up);
    for (const Crumb &crumb : st.crumbs)
        points.push_back(crumb.vec + up);
    constexpr float ARROW_SPACING = 72.0f;
    const float phase             = std::fmod(now * 60.0f, ARROW_SPACING);
    float along                   = 0.0f;
    int arrows                    = 64;
    for (size_t i = 1; i < points.size(); ++i)
    {
        const Crumb &crumb = st.crumbs[i - 1];
        const float fade   = fadeAt(eye, (points[i - 1] + points[i]) * 0.5f);
        const rgba_t color = withAlpha(crumb.type == CrumbType::Jump ? colors::yellow : crumb.type == CrumbType::Drop ? colors::orange : path_color, fade);
        worldLine(points[i - 1], points[i], color, 2.0f, true);
        if (eye.DistTo(points[i - 1]) < 2000.0f || eye.DistTo(points[i]) < 2000.0f)
            arrows = drawArrows(points[i - 1], points[i], along, ARROW_SPACING, phase, withAlpha(colors::white, 0.85f * fade), arrows);
        along += points[i - 1].DistTo(points[i]);
    }

    for (size_t i = 0; i + 1 < st.crumbs.size(); ++i)
    {
        const Crumb &crumb = st.crumbs[i];
        if (eye.DistTo(crumb.vec) > 2500.0f)
            continue;
        const float fade = fadeAt(eye, crumb.vec);
        if (crumb.type == CrumbType::Walk)
        {
            Vector screen;
            if (viewDepth(crumb.vec + up) < 1.0f || !draw::WorldToScreen(crumb.vec + up, screen))
                continue;
            draw::Rectangle(screen.x - 3.0f, screen.y - 3.0f, 6.0f, 6.0f, rgba_t(0.0f, 0.0f, 0.0f, 0.6f * fade));
            draw::Rectangle(screen.x - 2.0f, screen.y - 2.0f, 4.0f, 4.0f, withAlpha(path_color, fade));
            continue;
        }
        const bool jump    = crumb.type == CrumbType::Jump;
        const rgba_t color = withAlpha(jump ? colors::yellow : colors::orange, fade);
        const Vector top   = jump ? crumb.vec + Vector(0.0f, 0.0f, 32.0f) : Vector(crumb.vec.x, crumb.vec.y, std::max(points[i].z, crumb.vec.z + 32.0f));
        worldLine(crumb.vec + up, top, color, 2.0f, true);
        worldRing(crumb.vec + up, 10.0f, color, 1.5f);
        if (draw_labels)
            worldLabel(top, jump ? "JUMP" : "DROP", color);
    }

    const rgba_t steer_color = st.stuck_stage > 0 ? colors::red_s : colors::green;
    worldLine(feet + up, st.steer_point + up, withAlpha(steer_color, 0.9f), 1.0f, false);
    worldRing(st.steer_point + up, 8.0f, steer_color, 1.5f);

    const Vector destination = st.crumbs.back().vec + up;
    const float pulse        = 0.5f + 0.5f * std::sin(now * 4.0f);
    worldRing(destination, 20.0f, path_color, 2.0f);
    worldRing(destination, 20.0f + 14.0f * pulse, withAlpha(path_color, 0.7f * (1.0f - pulse)), 1.5f);

    if (draw_labels)
    {
        worldLabel(destination + Vector(0.0f, 0.0f, 24.0f), ::format(int(st.remaining), " u"), path_color);
        if (st.stuck_stage > 0)
            worldLabel(feet + Vector(0.0f, 0.0f, 90.0f), ::format("STUCK ", st.stuck_stage), colors::red_s);
        else if (st.escaping)
            worldLabel(feet + Vector(0.0f, 0.0f, 90.0f), "ESCAPING", colors::orange);
    }
}
#endif

class CNavEventListener : public IGameEventListener
{
public:
    void FireGameEvent(KeyValues *event) override
    {
        if (!map)
            return;
        const char *name = event->GetName();
        if (!strcmp(name, "teamplay_round_start"))
            map->onRoundStart();
        else if (!strcmp(name, "teamplay_point_captured"))
            map->onPointCaptured(event->GetInt("cp"));
        else
            respawned = true;
    }
};

CNavEventListener &listener()
{
    static CNavEventListener l{};
    return l;
}
}

static Vector loc;

static CatCommand nav_set("nav_set", "Debug nav find", []() { loc = g_pLocalPlayer->v_Origin; });

static CatCommand nav_path("nav_path", "Debug nav path", []() { NavEngine::navTo(loc, 20, true, true, false); });

static CatCommand nav_path_noreapth("nav_path_norepath", "Debug nav path", []() { NavEngine::navTo(loc, 20, false, true, false); });

static CatCommand nav_debug_dump("nav_debug_dump", "Dump navengine/navbot debug state to the log",
                                 []()
                                 {
                                     for (auto &line : NavEngine::getDebugInfoLines())
                                         logging::Info("navdbg: %s", line.c_str());
                                     for (auto &line : hacks::tf2::NavBot::getDebugInfoLines())
                                         logging::Info("navdbg: %s", line.c_str());
                                 });

static CatCommand nav_init("nav_init", "Reload nav mesh",
                           []()
                           {
                               NavEngine::cancelPathInternal();
                               NavEngine::map.reset();
                               NavEngine::LevelInit();
                           });

static uint32_t debugLink()
{
    if (!NavEngine::isReady() || !NavEngine::map)
        return NO_LINK;
    auto *from = NavEngine::findClosestNavSquare(loc);
    auto *to   = NavEngine::findClosestNavSquare(g_pLocalPlayer->v_Origin);
    if (!from || !to)
        return NO_LINK;
    const uint32_t fi = NavEngine::map->nodeOf(from), ti = NavEngine::map->nodeOf(to);
    const NavNode &node = NavEngine::map->nodes[fi];
    for (uint32_t li = node.first_link; li < node.first_link + node.link_count; ++li)
        if (NavEngine::map->links[li].to == ti)
            return li;
    logging::Info("Nav: no link #%u -> #%u", from->m_id, to->m_id);
    return NO_LINK;
}

static CatCommand nav_debug_check("nav_debug_check", "Trace the link between two areas. First area: cat_nav_set Second area: Your location while running this command.",
                                  []()
                                  {
                                      const uint32_t li = debugLink();
                                      if (li == NO_LINK)
                                          return;
                                      auto &map           = *NavEngine::map;
                                      const NavLink &link = map.links[li];
                                      map.link_check_until[li] = 0;
                                      const bool pass          = map.validateLink(li);
                                      logging::Info("Nav: link #%u -> #%u %s, rise %.1f, portal (%.0f,%.0f)-(%.0f,%.0f), %s", map.nodes[link.from].area->m_id, map.nodes[link.to].area->m_id, link.type == LinkType::Jump ? "jump" : link.type == LinkType::Drop ? "drop" : "walk", link.z_to - link.z_from, link.a.x, link.a.y, link.b.x, link.b.y, pass ? "passable" : "NOT passable");
                                  });

static CatCommand nav_debug_blacklist("nav_debug_blacklist", "Block the link between two areas for 30s. First area: cat_nav_set Second area: Your location while running this command.",
                                      []()
                                      {
                                          const uint32_t li = debugLink();
                                          if (li == NO_LINK)
                                              return;
                                          auto &map                  = *NavEngine::map;
                                          map.link_blocked_until[li] = TICKCOUNT_TIMESTAMP(30);
                                          logging::Info("Nav: link #%u -> #%u blocked for 30s.", map.nodes[map.links[li].from].area->m_id, map.nodes[map.links[li].to].area->m_id);
                                      });

static InitRoutine init(
    []()
    {
        g_IGameEventManager->AddListener(&NavEngine::listener(), "localplayer_respawn", false);
        g_IGameEventManager->AddListener(&NavEngine::listener(), "teamplay_round_start", false);
        g_IGameEventManager->AddListener(&NavEngine::listener(), "teamplay_point_captured", false);
        EC::Register(
            EC::Shutdown,
            []()
            {
                g_IGameEventManager->RemoveListener(&NavEngine::listener());
                NavEngine::cancelPathInternal();
                NavEngine::map.reset();
            },
            "navengine_shutdown");
        EC::Register(EC::CreateMove_NoEnginePred, NavEngine::CreateMove, "navengine_cm");
        EC::Register(EC::CreateMove, NavEngine::VerifyMovement, "navengine_verify", EC::very_late);
        EC::Register(EC::CreateMoveWarp, NavEngine::VerifyMovement, "navengine_verify", EC::very_late);
        EC::Register(EC::LevelInit, NavEngine::LevelInit, "navengine_levelinit");
#if ENABLE_VISUALS
        EC::Register(EC::Draw, NavEngine::Draw, "navengine_draw");
#endif
        enabled.installChangeCallback(
            [](settings::VariableBase<bool> &, bool after)
            {
                if (after && g_IEngine->IsInGame())
                    NavEngine::LevelInit();
            });
    });

}
