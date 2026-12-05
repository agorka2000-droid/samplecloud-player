#pragma once
// Drawing for skeuomorphic themes: panels with depth, wood and metal, 3D knobs, glass screens.
// Every function reads the current theme and draws nothing extra for flat themes, except where
// it replaces a flat drawing (Knob, FaderCap, ScreenBack), which it then draws flat.

#include "theme.h"

#include <imgui.h>

#include <cstdint>

namespace scp::skin
{

/// rgb lightened (k > 0, towards white) or darkened (k < 0, towards black).
uint32_t Shade(uint32_t rgb, float k);
ImU32 U32(uint32_t rgb, float alpha = 1.0f);

/// A panel (the current child window) with a gradient and a bevel. Call right after
/// BeginChild.
void PanelBackground(float rounding, float scale);
/// Width of the wood or metal cheeks at the window's sides; 0 when the theme has none.
float CheekWidth(float scale);
/// Background of the main window: brushed metal, wood or metal cheeks in the side margins.
void WindowBackground(float scale);

/// A knob dial: face (or body and cap), pointer at angle (radians). theme: another theme than the
/// current one (the theme cards in the settings).
void KnobDial(ImDrawList* dl, ImVec2 c, float r, float angle, float alpha, bool hot, float scale, const Theme* theme = nullptr);

/// A screen: background (with an LCD grid) before the content, glass and inner shadow after it.
void ScreenBack(ImDrawList* dl, ImVec2 a, ImVec2 b, float rounding, float scale);
void ScreenGlass(ImDrawList* dl, ImVec2 a, ImVec2 b, float rounding, float scale);

/// Gloss and an edge on the last item (a button).
void Gloss();

/// The fader cap, centered on capY.
void FaderCap(ImDrawList* dl, ImVec2 a, ImVec2 b, bool hot, bool active, float scale);

/// Depth on a key already filled with its color (black keys get a bevel at the front).
void KeyDepth(ImDrawList* dl, ImVec2 a, ImVec2 b, uint32_t fill, bool black, float rounding, float scale);
/// Shadows of the cheeks on a keyboard that runs up to them.
void CheekShadows(ImDrawList* dl, ImVec2 a, ImVec2 b, float scale);
/// The felt strip above the keys and its shadow.
void Felt(ImDrawList* dl, ImVec2 a, float width, float scale);

} // namespace scp::skin
