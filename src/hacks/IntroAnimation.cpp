/*
 * IntroAnimation.cpp
 *
 * A short typewriter intro drawn over the game right after injection.
 */

#include "common.hpp"
#include "drawing.hpp"
#include "hack.hpp"
#include "pathio.hpp"
#include <chrono>
#include <cmath>
#include <cstring>
#include <memory>
#include <string>

namespace hacks::visual::intro
{
static settings::Boolean enable{ "hack-info.intro", "true" };

static constexpr const char *title = "pastedhook";

// Phase lengths in seconds. Typing is per character, so the title's length sets the total.
static constexpr float per_char  = 0.085f;
static constexpr float hold_time = 1.4f;
static constexpr float fade_time = 0.8f;
static constexpr float rule_time = 0.3f; // how long the underline takes to draw itself in
static constexpr float blink     = 0.8f; // cursor period

// Its own font: the shared ones are small and are sized by the user's own settings
static std::unique_ptr<fonts::font> title_font;

static void Draw()
{
    static bool finished = false;
    if (finished)
        return;
    if (!enable)
    {
        finished = true;
        return;
    }
    // The first frames can arrive before the overlay knows how big the screen is
    if (draw::width <= 0 || draw::height <= 0)
        return;

    using clock = std::chrono::steady_clock;
    static clock::time_point start{};
    static bool started = false;
    if (!started)
    {
        started = true;
        start   = clock::now();
    }

    const int length       = int(std::strlen(title));
    const float type_total = length * per_char;
    const float fade_start = type_total + hold_time;
    const float elapsed    = std::chrono::duration<float>(clock::now() - start).count();
    if (elapsed >= fade_start + fade_time)
    {
        // Leave the callback registered: EC::Unregister erases from the vector EC::run is
        // walking, so dropping ourselves from inside here would be undefined.
        finished = true;
        return;
    }

    const float alpha = elapsed < fade_start ? 1.0f : 1.0f - (elapsed - fade_start) / fade_time;
    auto shade        = [alpha](int r, int g, int b, int a) { return colors::FromRGBA8(r, g, b, int(a * alpha)); };

    if (!title_font)
        title_font = std::make_unique<fonts::font>(paths::getDataPath("/fonts/Verdana.ttf"), 34);

    // Reveal one character at a time, with a cursor that stops blinking once the fade starts
    const int shown = std::min(length, int(elapsed / per_char));
    std::string text(title, shown);
    if (elapsed < fade_start && std::fmod(elapsed, blink) < blink * 0.6f)
        text += "_";

    // Measure the finished string as well, so the panel does not grow as characters appear
    float text_w = 0.0f, text_h = 0.0f, full_w = 0.0f, full_h = 0.0f;
    title_font->stringSize(text, &text_w, &text_h);
    title_font->stringSize(std::string(title) + "_", &full_w, &full_h);
    if (full_h <= 0.0f)
        return; // font not resolved yet; try again next frame

    const std::string subtitle = hack::GetVersion() + "   " + hack::GetType();
    float sub_w = 0.0f, sub_h = 0.0f;
    fonts::center_screen->stringSize(subtitle, &sub_w, &sub_h);

    const float pad_x = 26.0f, pad_y = 18.0f, gap = 10.0f;
    const float content_w = std::max(full_w, sub_w);
    const float panel_w   = content_w + pad_x * 2.0f;
    const float panel_h   = full_h + gap * 2.0f + 2.0f + sub_h + pad_y * 2.0f;
    const float cx        = draw::width * 0.5f;
    const float panel_x   = cx - panel_w * 0.5f;
    const float panel_y   = draw::height * 0.38f - panel_h * 0.5f;

    draw::Rectangle(panel_x + 2.0f, panel_y + 3.0f, panel_w, panel_h, shade(0, 0, 0, 90));
    draw::Rectangle(panel_x, panel_y, panel_w, panel_h, shade(14, 14, 17, 214));
    draw::RectangleOutlined(panel_x, panel_y, panel_w, panel_h, shade(255, 255, 255, 22), 1.0f);

    // Title, left-aligned at the panel's text column so the cursor marches rightwards
    const float text_x = cx - full_w * 0.5f;
    const float text_y = panel_y + pad_y;
    draw::String(int(text_x + 2.0f), int(text_y + 2.0f), shade(0, 0, 0, 170), text.c_str(), *title_font);
    draw::String(int(text_x), int(text_y), shade(246, 247, 250, 255), text.c_str(), *title_font);

    // The underline draws itself in from the middle once the typing is done
    const float rule_y = text_y + full_h + gap;
    const float grown  = std::min(1.0f, std::max(0.0f, (elapsed - type_total) / rule_time));
    if (grown > 0.0f)
    {
        const float rule_w = content_w * grown;
        constexpr int slices = 24;
        for (int i = 0; i < slices; ++i)
        {
            const float t = (i + 0.5f) / slices;
            // Same blue to purple as the compact watermark, so they read as one look
            const rgba_t color(0.376f + (0.655f - 0.376f) * t, 0.647f + (0.545f - 0.647f) * t, 0.980f + (0.980f - 0.980f) * t, alpha);
            draw::Rectangle(cx - rule_w * 0.5f + rule_w * i / slices, rule_y, rule_w / slices + 0.5f, 2.0f, color);
        }
    }

    // Subtitle fades in behind the underline rather than appearing with it
    const float sub_in = std::min(1.0f, std::max(0.0f, (elapsed - type_total - rule_time * 0.5f) / 0.4f));
    if (sub_in > 0.0f)
        draw::String(int(cx - sub_w * 0.5f), int(rule_y + 2.0f + gap), colors::FromRGBA8(150, 156, 168, int(255 * alpha * sub_in)), subtitle.c_str(), *fonts::center_screen);
}

static InitRoutine init([]() { EC::Register(EC::Draw, Draw, "intro_animation", EC::very_late); });
} // namespace hacks::visual::intro
