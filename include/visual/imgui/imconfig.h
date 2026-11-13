#pragma once

// Courtesy operators for ImVec2/ImVec4 (imrenderer uses ImVec2 + and ImRotate)
#define IMGUI_DEFINE_MATH_OPERATORS

// 32-bit indices: the ESP draw lists can exceed 64k vertices in one buffer
#define ImDrawIdx unsigned int
