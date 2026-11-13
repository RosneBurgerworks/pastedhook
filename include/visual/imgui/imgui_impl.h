#pragma once

#include <GL/gl.h>
#include <SDL2/SDL.h>
#include "imgui.h"

struct SDL_Window;

IMGUI_API void ImGui_Impl_Render(ImDrawData *draw_data);
IMGUI_API bool ImGui_ImplSdl_Init();
IMGUI_API void ImGui_ImplSdl_Shutdown();
IMGUI_API void ImGui_ImplSdl_NewFrame(SDL_Window *window);
// Since 1.92 the font atlas is dynamic: ImGui hands the renderer create/update/destroy requests
// for its textures, and Render services them before anything samples one.
IMGUI_API void ImGui_Impl_UpdateTexture(ImTextureData *tex);
// Upload RGBA8 pixels with whichever renderer the overlay runs on. For our own images (PNGs);
// the font atlas goes through ImGui_Impl_UpdateTexture instead.
IMGUI_API ImTextureID ImGui_Impl_CreateTexture(const unsigned char *rgba, int width, int height, bool linear);
IMGUI_API void ImGui_Impl_DestroyTexture(ImTextureID texture);
