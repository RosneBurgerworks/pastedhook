#include "common.hpp"
#include "hacks/Keybinds.hpp"
#include <settings/Bool.hpp>
#include <settings/Int.hpp>
#include <chrono>
#include <mutex>

namespace hacks::shared::keybinds
{
static settings::Boolean enable{ "keybinds.enable", "false" };
static settings::Boolean show_inactive{ "keybinds.show-inactive", "true" };
static settings::Int pos_x{ "keybinds.x", "8" };
static settings::Int pos_y{ "keybinds.y", "420" };

using steady = std::chrono::steady_clock;
constexpr auto REPORT_TTL = std::chrono::milliseconds(300);

struct Entry
{
    const char *label;
    settings::Variable<settings::Key> *key;
    Mode mode;
    bool active;
    steady::time_point seen;
};

struct Line
{
    std::string label;
    std::string bind;
    bool active;
};

static std::vector<Entry> entries;
static std::mutex draw_mutex;
static std::vector<Line> draw_lines;
static Timer draw_stamp{};

constexpr rgba_t panel_fill     = colors::FromRGBA8(0x1a, 0x1c, 0x1e, 235);
constexpr rgba_t panel_border   = colors::FromRGBA8(0x3c, 0x3e, 0x40, 255);
constexpr rgba_t title_color    = colors::FromRGBA8(0xe8, 0xea, 0xec, 255);
constexpr rgba_t active_color   = colors::FromRGBA8(0x53, 0xbc, 0x31, 255);
constexpr rgba_t inactive_color = colors::FromRGBA8(0x8a, 0x8c, 0x8e, 255);
constexpr rgba_t bind_color     = colors::FromRGBA8(0xb4, 0xb6, 0xb8, 255);

static const char *modeName(Mode mode)
{
    switch (mode)
    {
    case Mode::Release:
        return "release";
    case Mode::Toggle:
        return "toggle";
    default:
        return "hold";
    }
}

void Report(const char *label, settings::Variable<settings::Key> &key, Mode mode, bool active)
{
    if (!*enable || !key)
        return;
    const auto now = steady::now();
    for (auto &e : entries)
        if (e.label == label || !std::strcmp(e.label, label))
        {
            e.key    = &key;
            e.mode   = mode;
            e.active = active;
            e.seen   = now;
            return;
        }
    entries.push_back(Entry{ label, &key, mode, active, now });
}

static void BuildDrawState()
{
    std::vector<Line> next;
    if (*enable)
    {
        const auto now = steady::now();
        for (auto &e : entries)
        {
            if (now - e.seen > REPORT_TTL || !*e.key)
                continue;
            if (!e.active && !*show_inactive)
                continue;
            next.push_back(Line{ e.label, e.key->toString() + " " + modeName(e.mode), e.active });
        }
        std::sort(next.begin(), next.end(), [](const Line &a, const Line &b) { return a.label < b.label; });
    }
    std::lock_guard<std::mutex> lock(draw_mutex);
    draw_lines = std::move(next);
    draw_stamp.update();
}

static void LevelShutdown()
{
    entries.clear();
}

static float textWidth(const std::string &text)
{
    float width = 0.0f, height = 0.0f;
    fonts::esp->stringSize(text, &width, &height);
    return width > 0.0f ? width : float(text.size()) * 7.0f;
}

static void shadowedString(float x, float y, const rgba_t &color, const std::string &text)
{
    draw::String(int(x + 1.0f), int(y + 1.0f), rgba_t(0.0f, 0.0f, 0.0f, 0.7f), text.c_str(), *fonts::esp);
    draw::String(int(x), int(y), color, text.c_str(), *fonts::esp);
}

static void Draw()
{
    if (!*enable || !fonts::esp)
        return;
    std::lock_guard<std::mutex> lock(draw_mutex);
    if (draw_stamp.check(500))
        return;

    const std::string title = "KEYBINDS";
    constexpr float padding = 6.0f;
    constexpr float gap     = 16.0f;
    const float line_height = float(fonts::esp->size + 3);

    float label_width = textWidth(title);
    float bind_width  = 0.0f;
    for (const auto &l : draw_lines)
    {
        label_width = std::max(label_width, textWidth(l.label));
        bind_width  = std::max(bind_width, textWidth(l.bind));
    }
    const float content_width = std::max(130.0f, label_width + (bind_width > 0.0f ? gap + bind_width : 0.0f));

    const float left   = float(*pos_x);
    const float top    = float(*pos_y);
    const float width  = content_width + padding * 2.0f;
    const float height = padding + line_height * float(1 + draw_lines.size()) + (draw_lines.empty() ? 0.0f : 3.0f) + padding * 0.5f;

    draw::Rectangle(left, top, width, height, panel_fill);
    draw::RectangleOutlined(left, top, width, height, panel_border, 1.0f);

    float y = top + padding * 0.5f;
    shadowedString(left + padding, y, title_color, title);
    y += line_height;
    if (draw_lines.empty())
        return;
    draw::Rectangle(left + padding, y, content_width, 1.0f, panel_border);
    y += 3.0f;

    for (const auto &l : draw_lines)
    {
        shadowedString(left + padding, y, l.active ? active_color : inactive_color, l.label);
        shadowedString(left + padding + content_width - textWidth(l.bind), y, l.active ? bind_color : inactive_color, l.bind);
        y += line_height;
    }
}

static InitRoutine init(
    []()
    {
        EC::Register(EC::CreateMoveLate, BuildDrawState, "keybinds_state", EC::very_late);
        EC::Register(EC::LevelShutdown, LevelShutdown, "keybinds_lvlshutdown");
        EC::Register(EC::Draw, Draw, "keybinds_draw");
    });
} // namespace hacks::shared::keybinds
