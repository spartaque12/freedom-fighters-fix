// Dear ImGui renderer backend for Direct3D 8 (ported from imgui_impl_dx9.cpp).
#pragma once
#include "imgui.h"

struct IDirect3DDevice8;

bool ImGui_ImplDX8_Init(IDirect3DDevice8* device);
void ImGui_ImplDX8_Shutdown();
void ImGui_ImplDX8_NewFrame();
void ImGui_ImplDX8_RenderDrawData(ImDrawData* draw_data);
void ImGui_ImplDX8_InvalidateDeviceObjects();   // call before IDirect3DDevice8::Reset
