
#include "visual/imgui/imgui_impl.h"
#include "visual/imgui/imgui_impl_dx9.h"
#include "visual/overlay.hpp"
#include "visual/drawing.hpp"
#include "visual/imgui/imgui.h"
#include "visual/imgui/imgui_freetype.h"
#include "core/logging.hpp"
#include <GL/gl.h>
#include <SDL2/SDL.h>
#include <sys/stat.h>

#include "pathio.hpp"

#ifndef GL_CURRENT_PROGRAM
#define GL_CURRENT_PROGRAM 0x8B8D
#endif
#ifndef GL_FRAMEBUFFER_SRGB
#define GL_FRAMEBUFFER_SRGB 0x8DB9
#endif
#ifndef GL_ACTIVE_TEXTURE
#define GL_ACTIVE_TEXTURE 0x84E0
#endif
#ifndef GL_TEXTURE0
#define GL_TEXTURE0 0x84C0
#endif
#ifndef GL_ARRAY_BUFFER
#define GL_ARRAY_BUFFER 0x8892
#endif
#ifndef GL_ELEMENT_ARRAY_BUFFER
#define GL_ELEMENT_ARRAY_BUFFER 0x8893
#endif
#ifndef GL_ARRAY_BUFFER_BINDING
#define GL_ARRAY_BUFFER_BINDING 0x8894
#endif
#ifndef GL_ELEMENT_ARRAY_BUFFER_BINDING
#define GL_ELEMENT_ARRAY_BUFFER_BINDING 0x8895
#endif
#ifndef GL_VERTEX_ARRAY_BINDING
#define GL_VERTEX_ARRAY_BINDING 0x85B5
#endif
#ifndef GL_PIXEL_UNPACK_BUFFER
#define GL_PIXEL_UNPACK_BUFFER 0x88EC
#endif
#ifndef GL_PIXEL_UNPACK_BUFFER_BINDING
#define GL_PIXEL_UNPACK_BUFFER_BINDING 0x88EF
#endif
#ifndef GL_DRAW_FRAMEBUFFER
#define GL_DRAW_FRAMEBUFFER 0x8CA9
#endif
#ifndef GL_READ_FRAMEBUFFER
#define GL_READ_FRAMEBUFFER 0x8CA8
#endif
#ifndef GL_DRAW_FRAMEBUFFER_BINDING
#define GL_DRAW_FRAMEBUFFER_BINDING 0x8CA6
#endif
#ifndef GL_READ_FRAMEBUFFER_BINDING
#define GL_READ_FRAMEBUFFER_BINDING 0x8CAA
#endif
#ifndef GL_DRAW_BUFFER
#define GL_DRAW_BUFFER 0x0C01
#endif
#ifndef GL_COLOR_WRITEMASK
#define GL_COLOR_WRITEMASK 0x0C23
#endif
#ifndef GL_TEXTURE_3D
#define GL_TEXTURE_3D 0x806F
#endif
#ifndef GL_TEXTURE_CUBE_MAP
#define GL_TEXTURE_CUBE_MAP 0x8513
#endif
#ifndef GL_COLOR_SUM
#define GL_COLOR_SUM 0x8458
#endif
#ifndef GL_SAMPLE_ALPHA_TO_COVERAGE
#define GL_SAMPLE_ALPHA_TO_COVERAGE 0x809E
#endif

using GlUseProgramFn = void (*)(GLuint);
using GlBindBufferFn = void (*)(GLenum, GLuint);
using GlBindVertexArrayFn = void (*)(GLuint);
using GlBindFramebufferFn = void (*)(GLenum, GLuint);

static GlUseProgramFn gl_use_program()
{
    static GlUseProgramFn fn;
    if (!fn)
        fn = reinterpret_cast<GlUseProgramFn>(SDL_GL_GetProcAddress("glUseProgram"));
    return fn;
}

static GlBindBufferFn gl_bind_buffer()
{
    static GlBindBufferFn fn;
    if (!fn)
        fn = reinterpret_cast<GlBindBufferFn>(SDL_GL_GetProcAddress("glBindBuffer"));
    return fn;
}

static GlBindVertexArrayFn gl_bind_vertex_array()
{
    static GlBindVertexArrayFn fn;
    if (!fn)
        fn = reinterpret_cast<GlBindVertexArrayFn>(SDL_GL_GetProcAddress("glBindVertexArray"));
    return fn;
}

static GlBindFramebufferFn gl_bind_framebuffer()
{
    static GlBindFramebufferFn fn;
    if (!fn)
        fn = reinterpret_cast<GlBindFramebufferFn>(SDL_GL_GetProcAddress("glBindFramebuffer"));
    return fn;
}

static Uint64 g_Time = 0;

static void ImGui_ImplGL_Render(ImDrawData *draw_data);

void ImGui_Impl_Render(ImDrawData *draw_data)
{
    // The atlas rasterizes glyphs as they are first drawn, so a frame can be the first to need a
    // texture that does not exist on the GPU yet. Honour those requests before anything samples one.
    if (draw_data && draw_data->Textures)
        for (ImTextureData *tex : *draw_data->Textures)
            if (tex->Status != ImTextureStatus_OK)
                ImGui_Impl_UpdateTexture(tex);
    if (overlay::api() == overlay::Api::DX9)
        ImGui_ImplDX9_Render(draw_data);
    else
        ImGui_ImplGL_Render(draw_data);
}

static ImTextureID ImGui_ImplGL_CreateTexture(const unsigned char *rgba, int width, int height, bool linear)
{
    GLuint texture;
    GLint last_texture, last_unpack_buffer = 0;
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &last_texture);
    glGetIntegerv(GL_PIXEL_UNPACK_BUFFER_BINDING, &last_unpack_buffer);
    glGenTextures(1, &texture);
    glBindTexture(GL_TEXTURE_2D, texture);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, linear ? GL_LINEAR : GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, linear ? GL_LINEAR : GL_NEAREST);
    glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
    if (auto bind_buffer = gl_bind_buffer(); bind_buffer && last_unpack_buffer)
        bind_buffer(GL_PIXEL_UNPACK_BUFFER, 0);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
    if (auto err = glGetError())
        logging::Info("imgui: texture upload %dx%d glerr=%u", width, height, (unsigned) err);
    // Restore state
    if (auto bind_buffer = gl_bind_buffer(); bind_buffer && last_unpack_buffer)
        bind_buffer(GL_PIXEL_UNPACK_BUFFER, (GLuint) last_unpack_buffer);
    glBindTexture(GL_TEXTURE_2D, last_texture);
    return (ImTextureID) (intptr_t) texture;
}

ImTextureID ImGui_Impl_CreateTexture(const unsigned char *rgba, int width, int height, bool linear)
{
    if (overlay::api() == overlay::Api::DX9)
        return ImGui_ImplDX9_CreateTexture(rgba, width, height, linear);
    return ImGui_ImplGL_CreateTexture(rgba, width, height, linear);
}

void ImGui_Impl_DestroyTexture(ImTextureID texture)
{
    if (!texture)
        return;
    if (overlay::api() == overlay::Api::DX9)
    {
        ImGui_ImplDX9_DestroyTexture(texture);
        return;
    }
    GLuint name = (GLuint) (intptr_t) texture;
    glDeleteTextures(1, &name);
}

static void ImGui_ImplGL_Render(ImDrawData *draw_data)
{
    if (!draw_data)
        return;

    // Avoid rendering when minimized, scale coordinates for retina displays
    // (screen coordinates != framebuffer coordinates)
    ImGuiIO &io   = ImGui::GetIO();
    int fb_width  = (int) (io.DisplaySize.x * io.DisplayFramebufferScale.x);
    int fb_height = (int) (io.DisplaySize.y * io.DisplayFramebufferScale.y);
    if (fb_width == 0 || fb_height == 0)
        return;

    GLint last_program = 0;
    glGetIntegerv(GL_CURRENT_PROGRAM, &last_program);
    if (auto use_program = gl_use_program())
        use_program(0);

    GLint last_active_texture = 0;
    glGetIntegerv(GL_ACTIVE_TEXTURE, &last_active_texture);
    glActiveTexture(GL_TEXTURE0);

    const GLboolean framebuffer_srgb = glIsEnabled(GL_FRAMEBUFFER_SRGB);
    if (framebuffer_srgb)
        glDisable(GL_FRAMEBUFFER_SRGB);

    // We are using the OpenGL fixed pipeline to make the example code simpler
    // to read! Setup render state: alpha-blending enabled, no face culling, no
    // depth testing, scissor enabled, vertex/texcoord/color pointers, polygon
    // fill.
    GLint last_vao = 0;
    if (auto bind_vao = gl_bind_vertex_array())
    {
        glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &last_vao);
        if (last_vao)
            bind_vao(0);
    }
    GLint last_array_buffer = 0, last_element_array_buffer = 0;
    if (auto bind_buffer = gl_bind_buffer())
    {
        glGetIntegerv(GL_ARRAY_BUFFER_BINDING, &last_array_buffer);
        glGetIntegerv(GL_ELEMENT_ARRAY_BUFFER_BINDING, &last_element_array_buffer);
        if (last_array_buffer)
            bind_buffer(GL_ARRAY_BUFFER, 0);
        if (last_element_array_buffer)
            bind_buffer(GL_ELEMENT_ARRAY_BUFFER, 0);
    }
    GLint last_draw_fbo = 0, last_read_fbo = 0;
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &last_draw_fbo);
    glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &last_read_fbo);
    if (auto bind_fb = gl_bind_framebuffer())
    {
        if (last_draw_fbo || last_read_fbo)
            bind_fb(GL_FRAMEBUFFER, 0);
    }
    GLint last_draw_buffer = GL_BACK;
    glGetIntegerv(GL_DRAW_BUFFER, &last_draw_buffer);
    if (last_draw_buffer != GL_BACK)
        glDrawBuffer(GL_BACK);
    GLboolean last_color_mask[4];
    glGetBooleanv(GL_COLOR_WRITEMASK, last_color_mask);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);

    GLint last_texture;
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &last_texture);
    GLint last_polygon_mode[2];
    glGetIntegerv(GL_POLYGON_MODE, last_polygon_mode);
    GLint last_viewport[4];
    glGetIntegerv(GL_VIEWPORT, last_viewport);
    GLint last_scissor_box[4];
    glGetIntegerv(GL_SCISSOR_BOX, last_scissor_box);
    glPushAttrib(GL_ENABLE_BIT | GL_COLOR_BUFFER_BIT | GL_TRANSFORM_BIT);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    // glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE);
    glDisable(GL_CULL_FACE);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_LIGHTING);
    glDisable(GL_COLOR_MATERIAL);
    glEnable(GL_SCISSOR_TEST);
    glDisable(GL_STENCIL_TEST);
    glDisable(GL_ALPHA_TEST);
    glDisable(GL_FOG);
    glDisable(GL_COLOR_LOGIC_OP);
    glDisable(GL_COLOR_SUM);
    glDisable(GL_SAMPLE_ALPHA_TO_COVERAGE);
    for (int i = 0; i < 6; i++)
        glDisable((GLenum) (GL_CLIP_PLANE0 + i));
    glDisable((GLenum) 0x8620);
    glDisable((GLenum) 0x8804);
    for (int i = 7; i > 0; i--)
    {
        glActiveTexture((GLenum) (GL_TEXTURE0 + i));
        glDisable(GL_TEXTURE_2D);
        glDisable(GL_TEXTURE_1D);
        glDisable(GL_TEXTURE_3D);
        glDisable(GL_TEXTURE_CUBE_MAP);
    }
    glActiveTexture(GL_TEXTURE0);
    glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_MODULATE);
    glClientActiveTexture(GL_TEXTURE0);
    glDisableClientState(GL_NORMAL_ARRAY);
    glDisableClientState(GL_INDEX_ARRAY);
    glDisableClientState(GL_EDGE_FLAG_ARRAY);
    glDisableClientState((GLenum) 0x8457);
    glDisableClientState((GLenum) 0x845E);
    {
        using GlDisableVertexAttribArrayFn = void (*)(GLuint);
        static auto disable_attrib = reinterpret_cast<GlDisableVertexAttribArrayFn>(
            SDL_GL_GetProcAddress("glDisableVertexAttribArray"));
        if (disable_attrib)
            for (GLuint i = 0; i < 16; i++)
                disable_attrib(i);
    }
    glEnableClientState(GL_VERTEX_ARRAY);
    glEnableClientState(GL_TEXTURE_COORD_ARRAY);
    glEnableClientState(GL_COLOR_ARRAY);
    glEnable(GL_TEXTURE_2D);
    glPolygonMode(GL_FRONT_AND_BACK, GL_FILL);

    // If you are using this code with non-legacy OpenGL header/contexts (which
    // you should not, prefer using imgui_impl_opengl3.cpp!!), you may need to
    // backup/reset/restore current shader using the lines below. DO NOT MODIFY
    // THIS FILE! Add the code in your calling function:
    //  GLint last_program;
    //  glGetIntegerv(GL_CURRENT_PROGRAM, &last_program);
    //  glUseProgram(0);
    //  ImGui_ImplOpenGL2_RenderDrawData(...);
    //  glUseProgram(last_program)

    // Setup viewport, orthographic projection matrix
    // Our visible imgui space lies from draw_data->DisplayPos (top left) to
    // draw_data->DisplayPos+data_data->DisplaySize (bottom right). DisplayMin
    // is typically (0,0) for single viewport apps.
    glViewport(0, 0, (GLsizei) fb_width, (GLsizei) fb_height);
    glMatrixMode(GL_PROJECTION);
    glPushMatrix();
    glLoadIdentity();
    glOrtho(draw_data->DisplayPos.x, draw_data->DisplayPos.x + draw_data->DisplaySize.x, draw_data->DisplayPos.y + draw_data->DisplaySize.y, draw_data->DisplayPos.y, -1.0f, +1.0f);
    glMatrixMode(GL_MODELVIEW);
    glPushMatrix();
    glLoadIdentity();

    // Will project scissor/clipping rectangles into framebuffer space
    ImVec2 clip_off   = draw_data->DisplayPos;       // (0,0) unless using multi-viewports
    ImVec2 clip_scale = draw_data->FramebufferScale; // (1,1) unless using retina display which
                                                     // are often (2,2)

    static bool dumped_state = false;
    if (!dumped_state)
    {
        dumped_state = true;
        GLint pix_unpack = 0;
        glGetIntegerv(GL_PIXEL_UNPACK_BUFFER_BINDING, &pix_unpack);
        logging::Info("imgui render state: prog=%d vao=%d abo=%d eabo=%d pubo=%d dfbo=%d rfbo=%d dbuf=0x%x cmask=%d%d%d%d vp=%d,%d %dx%d",
                      (int) last_program, (int) last_vao, (int) last_array_buffer, (int) last_element_array_buffer,
                      (int) pix_unpack, (int) last_draw_fbo, (int) last_read_fbo, (int) last_draw_buffer,
                      (int) last_color_mask[0], (int) last_color_mask[1], (int) last_color_mask[2],
                      (int) last_color_mask[3], (int) last_viewport[0], (int) last_viewport[1], (int) last_viewport[2],
                      (int) last_viewport[3]);
    }

    // Render command lists
    for (int n = 0; n < draw_data->CmdLists.Size; n++)
    {
        const ImDrawList *cmd_list   = draw_data->CmdLists[n];
        const ImDrawVert *vtx_buffer = cmd_list->VtxBuffer.Data;
        const ImDrawIdx *idx_buffer  = cmd_list->IdxBuffer.Data;
        glVertexPointer(2, GL_FLOAT, sizeof(ImDrawVert), (const GLvoid *) ((const char *) vtx_buffer + offsetof(ImDrawVert, pos)));
        glTexCoordPointer(2, GL_FLOAT, sizeof(ImDrawVert), (const GLvoid *) ((const char *) vtx_buffer + offsetof(ImDrawVert, uv)));
        glColorPointer(4, GL_UNSIGNED_BYTE, sizeof(ImDrawVert), (const GLvoid *) ((const char *) vtx_buffer + offsetof(ImDrawVert, col)));

        for (int cmd_i = 0; cmd_i < cmd_list->CmdBuffer.Size; cmd_i++)
        {
            const ImDrawCmd *pcmd = &cmd_list->CmdBuffer[cmd_i];
            if (pcmd->UserCallback)
            {
                // User callback (registered via ImDrawList::AddCallback)
                pcmd->UserCallback(cmd_list, pcmd);
            }
            else
            {
                // Project scissor/clipping rectangles into framebuffer space
                ImVec4 clip_rect;
                clip_rect.x = (pcmd->ClipRect.x - clip_off.x) * clip_scale.x;
                clip_rect.y = (pcmd->ClipRect.y - clip_off.y) * clip_scale.y;
                clip_rect.z = (pcmd->ClipRect.z - clip_off.x) * clip_scale.x;
                clip_rect.w = (pcmd->ClipRect.w - clip_off.y) * clip_scale.y;

                if (clip_rect.x < fb_width && clip_rect.y < fb_height && clip_rect.z >= 0.0f && clip_rect.w >= 0.0f)
                {
                    // Apply scissor/clipping rectangle
                    glScissor((int) clip_rect.x, (int) (fb_height - clip_rect.w), (int) (clip_rect.z - clip_rect.x), (int) (clip_rect.w - clip_rect.y));

                    // Bind texture, Draw
                    glBindTexture(GL_TEXTURE_2D, (GLuint)(intptr_t) pcmd->GetTexID());
                    glDrawElements(GL_TRIANGLES, (GLsizei) pcmd->ElemCount, sizeof(ImDrawIdx) == 2 ? GL_UNSIGNED_SHORT : GL_UNSIGNED_INT, idx_buffer);
                }
            }
            idx_buffer += pcmd->ElemCount;
        }
    }



    // Restore modified state
    if (auto bind_buffer = gl_bind_buffer())
    {
        bind_buffer(GL_ARRAY_BUFFER, (GLuint) last_array_buffer);
        bind_buffer(GL_ELEMENT_ARRAY_BUFFER, (GLuint) last_element_array_buffer);
    }
    if (auto bind_vao = gl_bind_vertex_array())
    {
        if (last_vao)
            bind_vao((GLuint) last_vao);
    }
    glDisableClientState(GL_COLOR_ARRAY);
    glDisableClientState(GL_TEXTURE_COORD_ARRAY);
    glDisableClientState(GL_VERTEX_ARRAY);
    glBindTexture(GL_TEXTURE_2D, (GLuint) last_texture);
    glMatrixMode(GL_MODELVIEW);
    glPopMatrix();
    glMatrixMode(GL_PROJECTION);
    glPopMatrix();
    glPopAttrib();
    glPolygonMode(GL_FRONT, (GLenum) last_polygon_mode[0]);
    glPolygonMode(GL_BACK, (GLenum) last_polygon_mode[1]);
    glViewport(last_viewport[0], last_viewport[1], (GLsizei) last_viewport[2], (GLsizei) last_viewport[3]);
    glScissor(last_scissor_box[0], last_scissor_box[1], (GLsizei) last_scissor_box[2], (GLsizei) last_scissor_box[3]);
    if (auto bind_fb = gl_bind_framebuffer())
    {
        bind_fb(GL_DRAW_FRAMEBUFFER, (GLuint) last_draw_fbo);
        bind_fb(GL_READ_FRAMEBUFFER, (GLuint) last_read_fbo);
    }
    if (last_draw_buffer != GL_BACK)
        glDrawBuffer((GLenum) last_draw_buffer);
    glColorMask(last_color_mask[0], last_color_mask[1], last_color_mask[2], last_color_mask[3]);
    if (framebuffer_srgb)
        glEnable(GL_FRAMEBUFFER_SRGB);
    glActiveTexture((GLenum) last_active_texture);
    if (auto use_program = gl_use_program())
        use_program((GLuint) last_program);
}

// Since 1.92 the font atlas is dynamic: ImGui rasterizes glyphs when they are first drawn and asks
// the renderer to create, grow or drop the textures that hold them.
static void ImGui_ImplGL_UpdateTexture(ImTextureData *tex)
{
    GLint last_texture = 0, last_unpack_row = 0, last_unpack_alignment = 0, last_unpack_buffer = 0;
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &last_texture);
    glGetIntegerv(GL_UNPACK_ROW_LENGTH, &last_unpack_row);
    glGetIntegerv(GL_UNPACK_ALIGNMENT, &last_unpack_alignment);
    glGetIntegerv(GL_PIXEL_UNPACK_BUFFER_BINDING, &last_unpack_buffer);
    auto bind_buffer = gl_bind_buffer();
    if (bind_buffer && last_unpack_buffer)
        bind_buffer(GL_PIXEL_UNPACK_BUFFER, 0);

    if (tex->Status == ImTextureStatus_WantCreate)
    {
        GLuint name = 0;
        glGenTextures(1, &name);
        glBindTexture(GL_TEXTURE_2D, name);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, tex->Width, tex->Height, 0, GL_RGBA, GL_UNSIGNED_BYTE, tex->GetPixels());
        if (auto err = glGetError())
            logging::Info("imgui: atlas create %dx%d glerr=%u", tex->Width, tex->Height, (unsigned) err);
        tex->SetTexID((ImTextureID)(intptr_t) name);
        tex->SetStatus(ImTextureStatus_OK);
    }
    else if (tex->Status == ImTextureStatus_WantUpdates)
    {
        // Only the rectangles ImGui just rasterized into, not the whole atlas
        glBindTexture(GL_TEXTURE_2D, (GLuint)(intptr_t) tex->TexID);
        glPixelStorei(GL_UNPACK_ROW_LENGTH, tex->Width);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
        for (const ImTextureRect &r : tex->Updates)
            glTexSubImage2D(GL_TEXTURE_2D, 0, r.x, r.y, r.w, r.h, GL_RGBA, GL_UNSIGNED_BYTE, tex->GetPixelsAt(r.x, r.y));
        tex->SetStatus(ImTextureStatus_OK);
    }
    else if (tex->Status == ImTextureStatus_WantDestroy)
    {
        GLuint name = (GLuint)(intptr_t) tex->TexID;
        glDeleteTextures(1, &name);
        tex->SetTexID(ImTextureID_Invalid);
        tex->SetStatus(ImTextureStatus_Destroyed);
    }

    glPixelStorei(GL_UNPACK_ROW_LENGTH, last_unpack_row);
    glPixelStorei(GL_UNPACK_ALIGNMENT, last_unpack_alignment);
    if (bind_buffer && last_unpack_buffer)
        bind_buffer(GL_PIXEL_UNPACK_BUFFER, (GLuint) last_unpack_buffer);
    glBindTexture(GL_TEXTURE_2D, (GLuint) last_texture);
}

void ImGui_Impl_UpdateTexture(ImTextureData *tex)
{
    if (!tex)
        return;
    if (overlay::api() == overlay::Api::DX9)
        ImGui_ImplDX9_UpdateTexture(tex);
    else
        ImGui_ImplGL_UpdateTexture(tex);
}

bool ImGui_ImplSdl_Init()
{
    ImGui::CreateContext();
    ImGuiIO &io = ImGui::GetIO();
    // No ImGui windows or widgets are ever drawn: the menu is zerokernel and everything else is raw
    // draw lists built by imrenderer. So no input is fed in, and there is no state worth saving.
    io.IniFilename         = nullptr;
    io.BackendPlatformName = "SDL";
    io.BackendRendererName = overlay::api() == overlay::Api::DX9 ? "DX9" : "GL";
    // Both renderers implement ImGui_Impl_UpdateTexture, which is what lets the atlas grow on demand
    io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
    // FreeType rather than stb_truetype: better hinting at the sizes the ESP text is drawn at
    io.Fonts->SetFontLoader(ImGuiFreeType::GetFontLoader());
    {
        const std::string font_path = paths::getDataPath("/fonts/tf2build.ttf");
        struct stat st{};
        if (stat(font_path.c_str(), &st) == 0)
            io.Fonts->AddFontFromFileTTF(font_path.c_str(), 13.0f);
        else
            logging::Info("imgui: missing font %s, using default atlas", font_path.c_str());
    }
    return true;
}

// Nothing calls this today. If that changes, imrenderer's draw lists have to be destroyed first:
// they are registered with the context's shared draw data, whose destructor asserts that the list
// is empty, and they would be left pointing at freed memory.
void ImGui_ImplSdl_Shutdown()
{
    ImGui::DestroyContext();
}

void ImGui_ImplSdl_NewFrame(SDL_Window *window)
{
    ImGuiIO &io = ImGui::GetIO();

    // Display size, every frame, so a resize is picked up
    int w = 0, h = 0, display_w = 0, display_h = 0;
    SDL_GetWindowSize(window, &w, &h);
    if (overlay::api() == overlay::Api::DX9)
    {
        ImGui_ImplDX9_NewFrame();
        ImGui_ImplDX9_GetBackBufferSize(&display_w, &display_h);
        if (display_w <= 0 || display_h <= 0)
        {
            display_w = w;
            display_h = h;
        }
    }
    else
        SDL_GL_GetDrawableSize(window, &display_w, &display_h);
    io.DisplaySize             = ImVec2((float) w, (float) h);
    io.DisplayFramebufferScale = ImVec2(w > 0 ? ((float) display_w / w) : 0, h > 0 ? ((float) display_h / h) : 0);

    // Performance counter rather than SDL_GetTicks, which only has millisecond resolution
    static Uint64 frequency = SDL_GetPerformanceFrequency();
    Uint64 current_time     = SDL_GetPerformanceCounter();
    io.DeltaTime            = g_Time > 0 ? (float) ((double) (current_time - g_Time) / frequency) : (float) (1.0f / 60.0f);
    g_Time                  = current_time;

    ImGui::NewFrame();
}
