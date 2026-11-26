/*
 * imrenderer.cpp
 *
 *  Created on: Mar 09, 2019
 *      Author: UNKN0WN
 */

#include "visual/imgui/imrenderer.hpp"
#include "core/logging.hpp"
#include "visual/SDLHooks.hpp"
#include "visual/colors.hpp"
#include "visual/imgui/imgui.h"
#include "visual/imgui/imgui_freetype.h"
#include "visual/imgui/imgui_impl.h"
#include "visual/imgui/imgui_internal.h"
#include "visual/picopng.hpp"
#include "visual/overlay.hpp"
#include <GL/gl.h>
#include <SDL2/SDL.h>
#include <fstream>           // Loading files
#include <mathlib/mathlib.h> // SinCos
#include <stack>             // Loading textures

extern int currentBuffer;

namespace im_renderer
{
static int overlay_logs = 0;

// Built in init(), once there is a context to take the shared draw data from. Everything that
// draws goes through target(), so a frame before the overlay is up simply draws nothing.
static ImDrawList *buffers[2] = { nullptr, nullptr };

static ImDrawList *target()
{
    return buffers[currentBuffer ? 1 : 0];
}

void resetFrameLog()
{
    overlay_logs = 0;
}
std::stack<Texture *> &textures()
{
    static std::stack<Texture *> stack{};
    return stack;
}

font::font(std::string path, int fontsize, bool outline) : path{ path }, size{ fontsize }, outline{ outline }
{
}

font::operator ImFont *()
{
    if (handle || failed)
        return handle;
    // Fonts are constructed during startup, before the overlay has a context. Nothing can be
    // loaded until it does, so leave the handle null and try again on a later frame.
    if (!ImGui::GetCurrentContext())
        return nullptr;
    ImFontConfig config{};
    // Carried over from the old per-font atlas: brightened output, so thin glyphs stay readable
    config.RasterizerMultiply = 2.0f;
    handle                    = ImGui::GetIO().Fonts->AddFontFromFileTTF(path.c_str(), float(size), &config);
    if (!handle)
    {
        failed = true;
        logging::Info("imgui: font %s failed to load", path.c_str());
    }
    return handle;
}

void font::stringSize(std::string string, float *x, float *y)
{
    ImFont *resolved = *this;
    if (!resolved)
    {
        if (x)
            *x = 0.0f;
        if (y)
            *y = 0.0f;
        return;
    }
    const ImVec2 result = resolved->CalcTextSizeA(float(size), FLT_MAX, 0.0f, string.c_str());
    if (x)
        *x = result.x;
    if (y)
        *y = result.y;
}

void font::changeSize(int new_font_size)
{
    // No atlas rebuild any more: the size is simply what we pass to the next draw call
    size = new_font_size;
}

Texture::Texture(std::string path) : path{ path }
{
    textures().push(this);
}

Texture::Texture(void *id, int h, int w) : texture_id(id), height(h), width(w)
{
}

Texture::~Texture()
{
    ImGui_Impl_DestroyTexture((ImTextureID)(intptr_t) texture_id);
}

void Texture::load()
{
    std::ifstream file(path.c_str(), std::ios::in | std::ios::binary | std::ios::ate);

    std::streamsize size = 0;
    if (file.seekg(0, std::ios::end).good())
        size = file.tellg();
    if (file.seekg(0, std::ios::beg).good())
        size -= file.tellg();

    if (size < 1)
    {
        logging::Info("Error loading texture, size is under 1");
        throw std::runtime_error("Couldn't init texture!");
    }

    unsigned char *buffer = new unsigned char[(size_t) size + 1];
    file.read((char *) buffer, size);
    file.close();
    int error = decodePNG(data, width, height, buffer, size);

    // if there's an error, display it and return false to indicate failure
    if (error != 0)
    {
        logging::Info("Error loading texture, error code %i", error);
        throw std::runtime_error("Couldn't init texture!");
    }
    // Upload texture to graphics system
    texture_id = (void *)(intptr_t) ImGui_Impl_CreateTexture(data, width, height, false);
    if (!texture_id)
        logging::Info("imgui: texture upload %s failed", path.c_str());
}

void *Texture::get()
{
    return texture_id;
}

static void loadPendingTextures()
{
    while (!textures().empty())
    {
        Texture *texture = textures().top();
        textures().pop();
        try
        {
            texture->load();
        }
        catch (const std::exception &e)
        {
            logging::Info("imgui: texture load failed: %s", e.what());
        }
    }
}

void init()
{
    logging::Info("imgui: ImplSdl_Init");
    ImGui_ImplSdl_Init();
    if (!buffers[0])
    {
        // Our own draw lists, sharing the context's data so they use the same atlas and tables
        buffers[0] = IM_NEW(ImDrawList)(ImGui::GetDrawListSharedData());
        buffers[1] = IM_NEW(ImDrawList)(ImGui::GetDrawListSharedData());
    }
    logging::Info("imgui: loading textures");
    try
    {
        loadPendingTextures();
    }
    catch (const std::exception &e)
    {
        logging::Info("imgui: texture load failed: %s", e.what());
    }
}

void bufferBegin()
{
    ImDrawList *buffer = target();
    if (!buffer)
        return;
    // _ResetForNewFrame pushes the first (empty) draw command itself, and wants the pixel density
    // set after it - that is what scales anti-aliasing fringes.
    buffer->_ResetForNewFrame();
    // _ResetForNewFrame takes the context's initial flags, which have anti-aliasing on. The ESP
    // was drawn without it before the 1.93 update, so keep it off here rather than quietly
    // resoftening every box and line. Drop this line to turn it on.
    buffer->Flags = ImDrawListFlags_None;
    const float density = ImGui::GetIO().DisplayFramebufferScale.x;
    buffer->_SetPixelDensity(density > 0.0f ? density : 1.0f);
    // Bind the font atlas for the whole buffer, the way ImGui does for its own lists. AddText does
    // not do this itself: without it the glyph quads carry no texture, and untextured shapes would
    // be sampling TexUvWhitePixel from nothing. AddImageQuad still swaps in its own texture and
    // restores this one afterwards.
    buffer->PushTexture(ImGui::GetIO().Fonts->TexRef);
    buffer->PushClipRectFullScreen();
}

void renderStart()
{
    loadPendingTextures();
    ImGui_ImplSdl_NewFrame(sdl_hooks::window);
}

void renderEnd()
{
    ImGui::Render();
    auto *drawdata = ImGui::GetDrawData();
    if (!drawdata)
        return;
    // Append the buffer filled during the last frame's Paint. ImDrawData::AddDrawList is the
    // supported way to hand an externally built list to the renderer.
    if (ImDrawList *recorded = buffers[currentBuffer ? 0 : 1])
        drawdata->AddDrawList(recorded);
    if (drawdata->CmdLists.Size > 0)
        ImGui_Impl_Render(drawdata);
    if (overlay_logs < 5)
    {
        int verts = 0;
        for (const ImDrawList *list : drawdata->CmdLists)
            verts += list->VtxBuffer.Size;
        if (overlay::api() == overlay::Api::GL)
            logging::Info("overlay frame lists=%d verts=%d glerr=%u", drawdata->CmdLists.Size, verts, (unsigned) glGetError());
        else
            logging::Info("overlay frame lists=%d verts=%d", drawdata->CmdLists.Size, verts);
        overlay_logs++;
    }
}
namespace draw
{
static ImU32 pack(rgba_t color)
{
    return ImGui::GetColorU32(ImVec4(color.r, color.g, color.b, color.a));
}

void line(float x1, float y1, float x2, float y2, rgba_t color, float thickness)
{
    if (ImDrawList *buffer = target())
        buffer->AddLine(ImVec2(x1, y1), ImVec2(x1 + x2, y1 + y2 /* why */), pack(color), thickness);
}
void string(int x, int y, rgba_t color, const char *text, font &font)
{
    ImDrawList *buffer    = target();
    ImFont *internal_font = font;
    if (!buffer || !internal_font)
        return;

    // No texture to push: AddText binds the atlas page the glyphs were rasterized into itself,
    // and a size of 0 would mean "the size this font was added at", which is not what we want.
    const float size = float(font.size);
    const auto pos   = ImVec2(x, y);
    if (font.outline)
        for (int i = -1; i < 2; i += 2) // ty ben xd
        {
            buffer->AddText(internal_font, size, ImVec2(pos.x + i, pos.y), pack({ 0, 0, 0, color.a }), text);
            buffer->AddText(internal_font, size, ImVec2(pos.x, pos.y + i), pack({ 0, 0, 0, color.a }), text);
        }

    buffer->AddText(internal_font, size, pos, pack(color), text);
}
void rectangle(float x, float y, float w, float h, rgba_t color)
{
    if (ImDrawList *buffer = target())
        buffer->AddRectFilled(ImVec2(x, y), ImVec2(x + w, y + h), pack(color));
}
void triangle(float x, float y, float x2, float y2, float x3, float y3, rgba_t color)
{
    if (ImDrawList *buffer = target())
        buffer->AddTriangleFilled(ImVec2(x, y), ImVec2(x2, y2), ImVec2(x3, y3), pack(color));
}
void rectangleOutlined(float x, float y, float w, float h, rgba_t color, float thickness)
{
    // 1.92.8 swapped AddRect's thickness and flags arguments, so both are spelled out here
    if (ImDrawList *buffer = target())
        buffer->AddRect(ImVec2(x, y), ImVec2(x + w, y + h), pack(color), 0.0f, thickness, 0);
}
void rectangleTextured(float x, float y, float w, float h, rgba_t color, Texture &texture, float tx, float ty, float tw, float th, float angle)
{
    ImDrawList *buffer = target();
    if (!buffer || !texture.get())
        return;
    x += w / 2 - 1;
    y += h / 2;
    float cos_a;
    float sin_a;
    SinCos(angle, &sin_a, &cos_a);
    float tex_width  = texture.getWidth();
    float tex_height = texture.getHeight();
    ImVec2 center    = ImVec2(x, y);
    ImVec2 pos[4]    = { center + ImRotate(ImVec2(-w * 0.5f, -h * 0.5f), cos_a, sin_a), center + ImRotate(ImVec2(+w * 0.5f, -h * 0.5f), cos_a, sin_a), center + ImRotate(ImVec2(+w * 0.5f, +h * 0.5f), cos_a, sin_a), center + ImRotate(ImVec2(-w * 0.5f, +h * 0.5f), cos_a, sin_a) };
    ImVec2 uvs[4]    = { ImVec2(tx / tex_width, ty / tex_height), ImVec2((tx + tw) / tex_width, ty / tex_height), ImVec2((tx + tw) / tex_width, (ty + th) / tex_height), ImVec2(tx / tex_width, (ty + th) / tex_height) };

    buffer->AddImageQuad(texture.get(), pos[0], pos[1], pos[2], pos[3], uvs[0], uvs[1], uvs[2], uvs[3], pack(color));
}
void circle(float x, float y, float radius, rgba_t color, float thickness, int steps)
{
    if (ImDrawList *buffer = target())
        buffer->AddCircle(ImVec2(x, y), radius, pack(color), steps, thickness);
}
} // namespace draw
} // namespace im_renderer
