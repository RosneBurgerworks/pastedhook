/*
  Created by Jenny White on 29.04.18.
  Copyright (c) 2018 nullworks. All rights reserved.
*/

#include "lagcomp.hpp"
#include <MiscTemporary.hpp>
#include <hacks/hacklist.hpp>
#include <settings/Bool.hpp>
#include <hacks/Thirdperson.hpp>
#include <hacks/Misc.hpp>
#include "HookedMethods.hpp"
#include "hacks/Backtrack.hpp"
#include "AntiAntiAim.hpp"
#include "animationlayer.h"
#include "reclasses.hpp"

static settings::Float nightmode_gui{ "visual.night-mode.gui", "0" };
static settings::Float nightmode_world{ "visual.night-mode.world", "0" };
static settings::Float nightmode_skybox{ "visual.night-mode.skybox", "0" };
static settings::Rgba nightmode_gui_color{ "visual.night-mode.gui-color", "000000FF" };
static settings::Rgba nightmode_world_color{ "visual.night-mode.world-color", "000000FF" };
static settings::Rgba nightmode_skybox_color{ "visual.night-mode.skybox-color", "000000FF" };
static settings::Boolean no_shake{ "visual.no-shake", "true" };
static settings::Boolean remove_taunts{ "remove.taunts", "false" };
static settings::Boolean override_textures{ "visual.override-textures", "false" };
static settings::String override_textures_texture{ "visual.override-textures.custom-texture", "dev/dev_measuregeneric01b" };
static settings::Int skybox_changer{ "misc.skybox-override", "0" };

const char *skynum[] = { "", "sky_tf2_04", "sky_upward", "sky_dustbowl_01", "sky_goldrush_01", "sky_granary_01", "sky_well_01", "sky_gravel_01", "sky_badlands_01", "sky_hydro_01", "sky_night_01", "sky_nightfall_01", "sky_trainyard_01", "sky_stormfront_01", "sky_morningsnow_01", "sky_alpinestorm_01", "sky_harvest_01", "sky_harvest_night_01", "sky_halloween", "sky_halloween_night_01", "sky_halloween_night2014_01", "sky_island_01", "sky_jungle_01", "sky_invasion2fort_01", "sky_well_02", "sky_outpost_01", "sky_coastal_01", "sky_rainbow_01", "sky_badlands_pyroland_01", "sky_pyroland_01", "sky_pyroland_02", "sky_pyroland_03" };

// Should we update?
static bool update_nightmode         = false;
static bool update_override_textures = false;
static bool update_skybox            = false;
static bool nightmode_applied        = false;
static int skybox_retries            = 0;
static bool skybox_overridden        = false;

constexpr int TAUNT_GESTURE_SLOT    = 5;
constexpr int OVERLAY_COUNT_OFFSET = 16;

struct HiddenTaunt
{
    IClientEntity *ent;
    int index;
    float weight;
};
static std::vector<HiddenTaunt> hidden_taunts;

static C_AnimationLayer *tauntLayer(IClientEntity *ent)
{
    if (!ent || netvar.m_AnimOverlay <= 0)
        return nullptr;
    auto *layers    = *reinterpret_cast<C_AnimationLayer **>(uintptr_t(ent) + netvar.m_AnimOverlay);
    const int count = *reinterpret_cast<const int *>(uintptr_t(ent) + netvar.m_AnimOverlay + OVERLAY_COUNT_OFFSET);
    if (!layers || count <= TAUNT_GESTURE_SLOT || count > 15)
        return nullptr;
    C_AnimationLayer *layer = &layers[TAUNT_GESTURE_SLOT];
    return layer->m_nOrder == TAUNT_GESTURE_SLOT ? layer : nullptr;
}

static void restoreTaunts()
{
    for (const HiddenTaunt &hidden : hidden_taunts)
    {
        if (g_IEntityList->GetClientEntity(hidden.index) != hidden.ent)
            continue;
        if (C_AnimationLayer *layer = tauntLayer(hidden.ent))
        {
            layer->m_flWeight = hidden.weight;
            re::C_BaseAnimating::InvalidateBoneCache(hidden.ent);
        }
    }
    hidden_taunts.clear();
}

static void hideTaunts()
{
    if (!remove_taunts)
        return;
    for (CachedEntity *player : entity_cache::player_cache)
    {
        if (CE_BAD(player) || !HasCondition<TFCond_Taunting>(player))
            continue;
        IClientEntity *ent      = RAW_ENT(player);
        C_AnimationLayer *layer = tauntLayer(ent);
        if (!layer)
            continue;
        const float weight = layer->m_flWeight;
        if (!(weight > 0.0f))
            continue;
        hidden_taunts.push_back({ ent, player->m_IDX, weight });
        layer->m_flWeight = 0.0f;
        re::C_BaseAnimating::InvalidateBoneCache(ent);
    }
}

constexpr uint32_t CALC_VIEW_INDEX = 299;

typedef void (*CalcView_t)(IClientEntity *, Vector &, Vector &, float &, float &, float &);
static CalcView_t calc_view_original = nullptr;
static IClientEntity *calc_view_object = nullptr;
static bool calc_view_unavailable     = false;

static void CalcView_hook(IClientEntity *this_, Vector &origin, Vector &angles, float &znear, float &zfar, float &fov)
{
    if (!no_shake || !netvar.vecPunchAngle || !isHackActive())
        return calc_view_original(this_, origin, angles, znear, zfar, fov);
    Vector &punch      = NET_VECTOR(this_, netvar.vecPunchAngle);
    const Vector saved = punch;
    punch              = { 0.0f, 0.0f, 0.0f };
    calc_view_original(this_, origin, angles, znear, zfar, fov);
    punch = saved;
}

static void ensureCalcViewHook()
{
    if (calc_view_unavailable || CE_BAD(LOCAL_E))
        return;
    IClientEntity *ent = RAW_ENT(LOCAL_E);
    if (hooks::localbaseent.IsHooked(ent))
        return;
    if (calc_view_object != ent)
    {
        hooks::localbaseent.vtable_ptr      = nullptr;
        hooks::localbaseent.vtable_hooked   = nullptr;
        hooks::localbaseent.vtable_original = nullptr;
    }
    hooks::localbaseent.Set(ent);
    if (hooks::CountMethods(hooks::localbaseent.vtable_original) <= CALC_VIEW_INDEX + 1)
    {
        logging::Info("no-shake: local player vtable too short, visual recoil removal disabled");
        hooks::localbaseent.vtable_ptr = nullptr;
        calc_view_unavailable          = true;
        return;
    }
    hooks::localbaseent.HookMethod(CalcView_hook, CALC_VIEW_INDEX, &calc_view_original);
    hooks::localbaseent.Apply();
    calc_view_object = ent;
}

// Which strings trigger this nightmode option
std::vector<std::string> world_strings         = { "World" };
std::vector<std::string> skybox_strings        = { "SkyBox" };
std::vector<std::string> gui_strings           = { "Other", "VGUI" };
std::vector<std::string> dont_override_strings = { "glass", "door", "water", "tools", "player", "wall28", "wall26" };
std::vector<std::string> nodraw_strings        = { "decal", "overlay", "hay" };

namespace hooked_methods
{
#include "reclasses.hpp"
DEFINE_HOOKED_METHOD(FrameStageNotify, void, void *this_, ClientFrameStage_t stage)
{
    restoreTaunts();
    if (!isHackActive())
        return original::FrameStageNotify(this_, stage);

    PROF_SECTION(FrameStageNotify_TOTAL);

    if (update_override_textures)
    {
        if (override_textures)
        {
            for (MaterialHandle_t i = g_IMaterialSystem->FirstMaterial(); i != g_IMaterialSystem->InvalidMaterial(); i = g_IMaterialSystem->NextMaterial(i))
            {
                CMaterial *pMaterial = g_IMaterialSystem->GetMaterial(i);
                if (!pMaterial)
                    continue;

                auto name = std::string(pMaterial->GetTextureGroupName());
                auto path = std::string(pMaterial->GetName());

                // Ensure world mat
                if (name.find("World") == std::string::npos)
                    continue;
                if (pMaterial->IsErrorMaterial() || !pMaterial->IsPrecached() || pMaterial->IsTranslucent() || pMaterial->IsSpriteCard())
                    continue;
                // Don't override this stuff
                bool good = true;
                for (auto const &entry : dont_override_strings)
                    if (path.find(entry) != path.npos)
                    {
                        good = false;
                    }
                // Don't draw this stuff
                for (auto const &entry : nodraw_strings)
                    if (path.find(entry) != path.npos)
                    {
                        pMaterial->SetMaterialVarFlag(MATERIAL_VAR_NO_DRAW, true);
                        good = false;
                    }
                if (!good)
                    continue;

                if (!pMaterial->GetMaterialVarFlag(MATERIAL_VAR_NO_DRAW))
                {
                    auto *kv = new KeyValues("LightmappedGeneric" /*pMaterial->GetShaderName()*/);
                    kv->SetString("$basetexture", (*override_textures_texture).c_str());
                    // kv->SetString("$basetexturetransform", "center .5 .5 scale 6 6 rotate 0 translate 0 0");
                    kv->SetString("$surfaceprop", "concrete");
                    pMaterial->SetShaderAndParams(kv);
                }
            }
        }
        update_override_textures = false;
    }

    if (update_nightmode && *nightmode_gui <= 0.0f && *nightmode_world <= 0.0f && *nightmode_skybox <= 0.0f && !nightmode_applied)
        update_nightmode = false;

    if (update_nightmode)
    {
        static ConVar *r_DrawSpecificStaticProp = g_ICvar->FindVar("r_DrawSpecificStaticProp");
        if (!r_DrawSpecificStaticProp)
        {
            r_DrawSpecificStaticProp = g_ICvar->FindVar("r_DrawSpecificStaticProp");
            return;
        }
        bool nightmode_enabled = *nightmode_gui > 0.0f || *nightmode_world > 0.0f || *nightmode_skybox > 0.0f;
        r_DrawSpecificStaticProp->SetValue(nightmode_enabled ? 0 : -1);

        for (MaterialHandle_t i = g_IMaterialSystem->FirstMaterial(); i != g_IMaterialSystem->InvalidMaterial(); i = g_IMaterialSystem->NextMaterial(i))
        {
            CMaterial *pMaterial = g_IMaterialSystem->GetMaterial(i);

            if (!pMaterial)
                continue;
            const char *group = pMaterial->GetTextureGroupName();
            if (!group)
                continue;

            // 0 = do not filter, 1 = Gui filter, 2 = World filter, 3 = Skybox filter
            int should_filter = 0;
            auto name         = std::string(group);

            for (auto const &entry : gui_strings)
                if (name.find(entry) != name.npos)
                    should_filter = 1;

            for (auto const &entry : world_strings)
                if (name.find(entry) != name.npos)
                    should_filter = 2;

            for (auto const &entry : skybox_strings)
                if (name.find(entry) != name.npos)
                    should_filter = 3;

            if (should_filter)
            {
                if (should_filter == 1 && *nightmode_gui > 0.0f)
                {
                    // Map to PI/2 so we get full color scale
                    rgba_t draw_color = colors::Fade(colors::white, *nightmode_gui_color, (*nightmode_gui / 100.0f) * (PI / 2), 1.0f);

                    // Check for change
                    float r, g, b, a;
                    pMaterial->GetColorModulation(&r, &g, &b);
                    a = pMaterial->GetAlphaModulation();

                    if (r != draw_color.r || g != draw_color.g || b != draw_color.b)
                        pMaterial->ColorModulate(draw_color.r, draw_color.g, draw_color.b);
                    if (a != draw_color.a)
                        pMaterial->AlphaModulate((*nightmode_gui_color).a);
                }
                else if (should_filter == 2 && *nightmode_world > 0.0f)
                {
                    // Map to PI/2 so we get full color scale
                    rgba_t draw_color = colors::Fade(colors::white, *nightmode_world_color, (*nightmode_world / 100.0f) * (PI / 2), 1.0f);

                    // Check for change
                    float r, g, b, a;
                    pMaterial->GetColorModulation(&r, &g, &b);
                    a = pMaterial->GetAlphaModulation();
                    if (r != draw_color.r || g != draw_color.g || b != draw_color.b)
                        pMaterial->ColorModulate(draw_color.r, draw_color.g, draw_color.b);
                    if (a != draw_color.a)
                        pMaterial->AlphaModulate((*nightmode_world_color).a);
                }
                else if (should_filter == 3 && *nightmode_skybox > 0.0f)
                {
                    // Map to PI/2 so we get full color scale
                    rgba_t draw_color = colors::Fade(colors::white, *nightmode_skybox_color, (*nightmode_skybox / 100.0f) * (PI / 2), 1.0f);

                    // Check for change
                    float r, g, b, a;
                    pMaterial->GetColorModulation(&r, &g, &b);
                    a = pMaterial->GetAlphaModulation();
                    if (r != draw_color.r || g != draw_color.g || b != draw_color.b)
                        pMaterial->ColorModulate(draw_color.r, draw_color.g, draw_color.b);
                    if (a != draw_color.a)
                        pMaterial->AlphaModulate((*nightmode_skybox_color).a);
                }
                else
                {
                    float r, g, b, a;
                    pMaterial->GetColorModulation(&r, &g, &b);
                    a = pMaterial->GetAlphaModulation();
                    if (r != 1.0f || g != 1.0f || b != 1.0f)
                        pMaterial->ColorModulate(1.0f, 1.0f, 1.0f);
                    if (a != 1.0f)
                        pMaterial->AlphaModulate(1.0f);
                }
            }
        }
        nightmode_applied = nightmode_enabled;
        update_nightmode  = false;
    }

    if (update_skybox && g_IEngine->IsInGame())
    {
        typedef bool (*LoadNamedSkys_Fn)(const char *);
        static LoadNamedSkys_Fn LoadNamedSkys = LoadNamedSkys_Fn(gSignatures.GetEngineSignature(sigs::load_named_skys));
        const char *skyname = nullptr;
        int idx             = (int) skybox_changer;
        if (idx > 0 && idx < (int) (sizeof(skynum) / sizeof(*skynum)))
            skyname = skynum[idx];
        else if (skybox_overridden)
        {
            static ConVar *sv_skyname = g_ICvar->FindVar("sv_skyname");
            if (sv_skyname)
                skyname = sv_skyname->GetString();
        }
        if (!LoadNamedSkys || !skyname || !*skyname)
        {
            update_skybox  = false;
            skybox_retries = 0;
        }
        else if (LoadNamedSkys(skyname))
        {
            skybox_overridden = idx > 0;
            update_skybox     = false;
            skybox_retries    = 0;
        }
        else if (++skybox_retries > 240)
        {
            update_skybox  = false;
            skybox_retries = 0;
        }
    }

    if (!g_IEngine->IsInGame())
        g_Settings.bInvalid = true;
    {
        PROF_SECTION(FSN_antiantiaim);
        hacks::shared::anti_anti_aim::frameStageNotify(stage);
    }
    {
        PROF_SECTION(FSN_skinchanger);
        hacks::tf2::skinchanger::FrameStageNotify(stage);
    }
    if (isHackActive() && !g_Settings.bInvalid && stage == FRAME_RENDER_START)
    {
        ensureCalcViewHook();
        hacks::tf::thirdperson::frameStageNotify();
#if !ENFORCE_STREAM_SAFETY && ENABLE_VISUALS
        hacks::shared::misc::forceLocalDrawFrameStage();
#endif
    }
    original::FrameStageNotify(this_, stage);
    if (isHackActive() && !g_Settings.bInvalid && stage == FRAME_NET_UPDATE_END)
        lagcomp::onNetUpdateEnd();
    if (isHackActive() && !g_Settings.bInvalid && stage == FRAME_RENDER_START)
    {
        hideTaunts();
        lagcomp::onRenderStart();
    }
}
template <typename T> void rvarCallback(settings::VariableBase<T> &, T)
{
    update_nightmode = true;
}
static InitRoutine init_fsn(
    []()
    {
        nightmode_gui.installChangeCallback(rvarCallback<float>);
        nightmode_world.installChangeCallback(rvarCallback<float>);
        nightmode_skybox.installChangeCallback(rvarCallback<float>);
        nightmode_gui_color.installChangeCallback(rvarCallback<rgba_t>);
        nightmode_world_color.installChangeCallback(rvarCallback<rgba_t>);
        nightmode_skybox_color.installChangeCallback(rvarCallback<rgba_t>);
        override_textures.installChangeCallback([](settings::VariableBase<bool> &, bool after) { update_override_textures = true; });
        override_textures_texture.installChangeCallback([](settings::VariableBase<std::string> &, std::string after) { update_override_textures = true; });
        skybox_changer.installChangeCallback([](settings::VariableBase<int> &, int after) { update_skybox = true; });
        EC::Register(
            EC::LevelInit,
            []()
            {
                update_nightmode         = true;
                update_override_textures = true;
                update_skybox            = true;
            },
            "levelinit_fsn");
    });
} // namespace hooked_methods
