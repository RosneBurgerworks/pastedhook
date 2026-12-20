/*
 * drawmgr.cpp
 *
 *  Created on: May 22, 2017
 *      Author: nullifiedcat
 */

#include <MiscTemporary.hpp>
#include <hacks/Aimbot.hpp>
#include <hacks/hacklist.hpp>
#if ENABLE_IMGUI_DRAWING
#include "imgui/imrenderer.hpp"
#elif ENABLE_GLEZ_DRAWING
#include <glez/glez.hpp>
#include <glez/record.hpp>
#include <glez/draw.hpp>
#endif
#include <settings/Bool.hpp>
#include <settings/Float.hpp>
#include <menu/GuiInterface.hpp>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <ctime>
#include <utility>
#include "common.hpp"
#include "visual/drawing.hpp"
#include "hack.hpp"
#include "menu/menu/Menu.hpp"
#include "drawmgr.hpp"

static settings::Boolean info_text{ "hack-info.enable", "true" };
static settings::Boolean info_text_min{ "hack-info.minimal", "false" };
static settings::Boolean info_text_compact{ "hack-info.compact", "false" };

// Ping for the compact watermark, in ms, or -1 off a server. Read on the game thread (EC::Paint runs
// there every frame, menus included) since the overlay may draw on the render thread.
static std::atomic<int> watermark_ping{ -1 };

static InitRoutine watermark_ping_init(
    []()
    {
        EC::Register(
            EC::Paint,
            []()
            {
                int ping = -1;
                auto *ch = g_IEngine && g_IEngine->IsConnected() ? g_IEngine->GetNetChannelInfo() : nullptr;
                if (ch)
                {
                    // The average: this is redrawn every frame, and the instant value jitters too much to read
                    const float latency = ch->GetAvgLatency(FLOW_OUTGOING);
                    if (std::isfinite(latency) && latency >= 0.0f)
                        ping = int(latency * 1000.0f + 0.5f);
                }
                watermark_ping = ping;
            },
            "watermark_ping");
    });

// A small status strip in the top-left: name, clock, frame rate, and ping when connected.
// Everything here is sized from fixed-width slots rather than the live text, because a box that
// resizes whenever a digit changes reads as flicker at the edge of your vision.
static void DrawCompactWatermark()
{
    const rgba_t shadow       = colors::FromRGBA8(0, 0, 0, 120);
    const rgba_t background   = colors::FromRGBA8(16, 16, 19, 232);
    const rgba_t hairline     = colors::FromRGBA8(255, 255, 255, 20);
    const rgba_t highlight    = colors::FromRGBA8(255, 255, 255, 14);
    const rgba_t name_color   = colors::FromRGBA8(246, 247, 250, 255);
    const rgba_t separator    = colors::FromRGBA8(104, 110, 124, 255);
    const rgba_t value        = colors::FromRGBA8(216, 221, 232, 255);
    // Two stops: at this size a single flat colour just reads as another border
    const rgba_t accent_start = colors::FromRGBA8(96, 165, 250, 255);
    const rgba_t accent_end   = colors::FromRGBA8(167, 139, 250, 255);

    char clock_text[16];
    const std::time_t now = std::time(nullptr);
    std::tm local{};
    localtime_r(&now, &local);
    std::snprintf(clock_text, sizeof(clock_text), "%02d:%02d:%02d", local.tm_hour, local.tm_min, local.tm_sec);

    // Moving average: the raw frame time swings too fast to read as a number
    static float smoothed_ms = 0.0f;
    static auto last_frame   = std::chrono::steady_clock::now();
    const auto frame         = std::chrono::steady_clock::now();
    const float frame_ms     = std::chrono::duration<float, std::milli>(frame - last_frame).count();
    last_frame               = frame;
    if (frame_ms > 0.0f && frame_ms < 1000.0f)
        smoothed_ms = smoothed_ms <= 0.0f ? frame_ms : smoothed_ms + (frame_ms - smoothed_ms) * 0.05f;
    const int fps = smoothed_ms > 0.0f ? std::min(int(1000.0f / smoothed_ms + 0.5f), 9999) : 0;
    const int ping = watermark_ping;

    char fps_text[16], ping_text[16];
    std::snprintf(fps_text, sizeof(fps_text), "%d fps", fps);
    std::snprintf(ping_text, sizeof(ping_text), "%d ms", std::min(ping, 999));

    // Green / amber / red, so the number is readable without being read
    auto grade = [](int v, int good, int fair, bool higher_is_better)
    {
        const bool is_good = higher_is_better ? v >= good : v <= good;
        const bool is_fair = higher_is_better ? v >= fair : v <= fair;
        if (is_good)
            return colors::FromRGBA8(126, 217, 136, 255);
        if (is_fair)
            return colors::FromRGBA8(240, 200, 100, 255);
        return colors::FromRGBA8(235, 112, 112, 255);
    };

    struct Segment
    {
        const char *text;
        rgba_t color;
        const char *slot; // widest string this field can reach, or null to size to the text
        bool divider;     // drawn as a hairline rule rather than text, so no glyph has to exist
    };
    Segment segments[8];
    int count         = 0;
    segments[count++] = { "pastedhook indev", name_color, nullptr, false };
    segments[count++] = { "   ", separator, nullptr, true };
    segments[count++] = { clock_text, value, "00:00:00", false };
    segments[count++] = { "   ", separator, nullptr, true };
    segments[count++] = { fps_text, grade(fps, 120, 60, true), "9999 fps", false };
    if (ping >= 0)
    {
        segments[count++] = { "   ", separator, nullptr, true };
        segments[count++] = { ping_text, grade(ping, 60, 120, false), "999 ms", false };
    }

    auto measure = [](const char *text)
    {
        float w = 0.0f, h = 0.0f;
        fonts::center_screen->stringSize(text, &w, &h);
        // The font may not be resolved on the very first frames
        return std::pair<float, float>{ w > 0.0f ? w : float(std::strlen(text)) * 7.0f, h };
    };

    float widths[8], slots[8], text_height = 0.0f, content_width = 0.0f;
    for (int i = 0; i < count; ++i)
    {
        const auto [w, h] = measure(segments[i].text);
        widths[i]         = w;
        slots[i]          = segments[i].slot ? std::max(w, measure(segments[i].slot).first) : w;
        text_height       = std::max(text_height, h > 0.0f ? h : float(fonts::center_screen->size));
        content_width += slots[i];
    }

    const float accent_w = 3.0f, pad_x = 8.0f, pad_y = 5.0f;
    const float x = 8.0f, y = 8.0f;
    const float box_w = accent_w + pad_x * 2.0f + content_width;
    const float box_h = text_height + pad_y * 2.0f;

    draw::Rectangle(x + 1.0f, y + 2.0f, box_w, box_h, shadow);
    draw::Rectangle(x, y, box_w, box_h, background);
    draw::RectangleOutlined(x, y, box_w, box_h, hairline, 1.0f);
    // A single lit pixel row along the top: cheap depth, keeps the box from looking like a flat hole
    draw::Rectangle(x + 1.0f, y + 1.0f, box_w - 2.0f, 1.0f, highlight);

    // Vertical gradient down the accent bar, in short slices since there is no gradient primitive
    constexpr int slices = 24;
    for (int i = 0; i < slices; ++i)
    {
        const float t = (i + 0.5f) / slices;
        const rgba_t color(accent_start.r + (accent_end.r - accent_start.r) * t, accent_start.g + (accent_end.g - accent_start.g) * t, accent_start.b + (accent_end.b - accent_start.b) * t, 1.0f);
        draw::Rectangle(x + 1.0f, y + 1.0f + (box_h - 2.0f) * i / slices, accent_w, (box_h - 2.0f) / slices + 0.5f, color);
    }

    float cursor = x + accent_w + pad_x;
    for (int i = 0; i < count; ++i)
    {
        if (segments[i].divider)
        {
            const float rule_h = std::max(text_height * 0.62f, 4.0f);
            draw::Rectangle(std::round(cursor + slots[i] * 0.5f), std::round(y + (box_h - rule_h) * 0.5f), 1.0f, rule_h, segments[i].color);
        }
        else
        {
            // Numbers sit at the right of their slot so the unit stays put as digits come and go
            const float offset = segments[i].slot ? slots[i] - widths[i] : 0.0f;
            draw::String(int(cursor + offset), int(y + pad_y), segments[i].color, segments[i].text, *fonts::center_screen);
        }
        cursor += slots[i];
    }

    // Keep the other top-left strings clear of the box
    SetSideStringsTop(int(y + box_h + 4.0f));
}

void render_cheat_visuals()
{
    {
        PROF_SECTION(BeginCheatVisuals);
        BeginCheatVisuals();
    }
    {
        PROF_SECTION(DrawCheatVisuals);
        DrawCheatVisuals();
    }
    {
        PROF_SECTION(EndCheatVisuals);
        EndCheatVisuals();
    }
}
#if ENABLE_GLEZ_DRAWING
glez::record::Record bufferA{};
glez::record::Record bufferB{};

glez::record::Record *buffers[] = { &bufferA, &bufferB };
#endif
int currentBuffer = 0;

void BeginCheatVisuals()
{
#if ENABLE_IMGUI_DRAWING
    im_renderer::bufferBegin();
#elif ENABLE_GLEZ_DRAWING
    buffers[currentBuffer]->begin();
#endif
    ResetStrings();
}


double getRandom(double lower_bound, double upper_bound)
{
    std::uniform_real_distribution<double> unif(lower_bound, upper_bound);
    static std::mt19937 rand_engine(std::time(nullptr));

    double x = unif(rand_engine);
    return x;
}

void DrawCheatVisuals()
{
    {
        PROF_SECTION(DRAW_info);
        std::string name_s, reason_s;
        PROF_SECTION(PT_info_text);
        if (info_text && info_text_compact)
            DrawCompactWatermark();
        else if (info_text)
        {
            auto color = colors::yellow;
            color.a    = 1.0f;
            AddSideString("pastedhook indev", color);
            if (!info_text_min)
            {
                AddSideString(hack::GetVersion(),
                              colors::gui);                  // github commit and date
                AddSideString(hack::GetType(), colors::gui); //  Compile type
#if ENABLE_GUI
                AddSideString("Press '" + open_gui_button.toString() + "' key to open/close cheat menu.", colors::gui);
                AddSideString("Use mouse to navigate in menu.", colors::gui);
#endif
            }
        }
    }
    if (spectator_target)
    {
        AddCenterString("Press SPACE to stop spectating");
    }
    {
        PROF_SECTION(DRAW_WRAPPER);
        EC::run(EC::Draw);
    }
    if (CE_GOOD(g_pLocalPlayer->entity) && !g_Settings.bInvalid)
    {
        {
            PROF_SECTION(DRAW_skinchanger);
            hacks::tf2::skinchanger::DrawText();
        }
        Prediction_PaintTraverse();
    }
    {
        PROF_SECTION(DRAW_strings);
        DrawStrings();
    }
#if ENABLE_GUI
    {
        PROF_SECTION(DRAW_GUI);
        gui::draw();
    }
#endif
}

void EndCheatVisuals()
{
#if ENABLE_GLEZ_DRAWING
    buffers[currentBuffer]->end();
#endif
#if ENABLE_GLEZ_DRAWING || ENABLE_IMGUI_DRAWING
    currentBuffer = !currentBuffer;
#endif
}

void DrawCache()
{
#if ENABLE_GLEZ_DRAWING
    buffers[!currentBuffer]->replay();
#endif
}
