// "Studio Obsidian" design tokens: palette, spacing, DPI-scaled fonts and the
// native dark title bar. Everything here runs on the UI thread only.
#pragma once
#include <cstdint>

#include "imgui.h"

namespace theme {

// ---- palette ----------------------------------------------------------------
constexpr uint32_t kCanvas = 0x0B0D12;      // WindowBg
constexpr uint32_t kHeaderBg = 0x0E1118;    // top bar, a hair above the canvas
constexpr uint32_t kCard = 0x13161F;        // ChildBg
constexpr uint32_t kBorder = 0x222736;      // hairline
constexpr uint32_t kFrame = 0x1B202C;       // control surface
constexpr uint32_t kFrameHover = 0x242B3B;
constexpr uint32_t kFrameActive = 0x2D364A;
constexpr uint32_t kWell = 0x0F1219;        // recessed plot / meter background
constexpr uint32_t kAccent = 0xFF4F8B;      // primary: controls, live signal (matches the icon)
constexpr uint32_t kAccentHover = 0xFF7AA6;
constexpr uint32_t kAccent2 = 0x38BDF8;     // secondary: pitch / analysis
constexpr uint32_t kText = 0xF1F5F9;
constexpr uint32_t kText2 = 0x94A3B8;
constexpr uint32_t kMuted = 0x64748B;
constexpr uint32_t kSafe = 0x22C55E;        // -inf .. -12 dB
constexpr uint32_t kWarm = 0xF59E0B;        // -12 .. -3 dB
constexpr uint32_t kClip = 0xEF4444;        // > -3 dB
constexpr uint32_t kGr = 0xF97316;          // gain reduction
constexpr uint32_t kPitch = kAccent2;      // pitch trace / note readout

// 0xRRGGBB (+ alpha) -> ImGui colour. Pass through Col() at draw time so
// BeginDisabled()'s style alpha is respected.
constexpr ImU32 Rgb(uint32_t hex, float a = 1.f) {
    return ((ImU32)(a * 255.f + 0.5f) << 24) | ((hex & 0xFF) << 16) | (hex & 0xFF00) | ((hex >> 16) & 0xFF);
}
inline ImVec4 Rgbv(uint32_t hex, float a = 1.f) {
    return ImVec4(((hex >> 16) & 0xFF) / 255.f, ((hex >> 8) & 0xFF) / 255.f, (hex & 0xFF) / 255.f, a);
}
inline ImU32 Col(uint32_t hex, float a = 1.f) { return ImGui::GetColorU32(Rgb(hex, a)); }

// ---- spacing (unscaled px; multiply with S()) -------------------------------
constexpr float kPad = 16.f;         // card padding / page margin
constexpr float kCardRounding = 10.f;
constexpr float kFrameRounding = 6.f;
constexpr float kHeaderH = 52.f;
constexpr float kGap = 16.f;         // between cards / columns, both directions
constexpr float kItemSpacing = 10.f; // default spacing between items inside a card
constexpr float kPageHeadH = 56.f;   // shared title row at the top of every tab
constexpr float kColumnSplit = 0.5f; // left column share on every two-column tab

// ---- DPI --------------------------------------------------------------------
float Dpi();
inline float S(float px) { return px * Dpi(); }

// ---- fonts ------------------------------------------------------------------
struct Fonts {
    ImFont* body = nullptr;      // 15 px regular
    ImFont* semibold = nullptr;  // 15 px semibold
    ImFont* header = nullptr;    // 13 px semibold, uppercase section headers
    ImFont* title = nullptr;     // 20 px semibold
    ImFont* mono = nullptr;      // 14 px readouts
    ImFont* monoSmall = nullptr; // 11 px tick labels
    ImFont* monoLarge = nullptr; // 26 px hero numbers
    ImFont* brand = nullptr;     // 28 px bold, ZeroCast wordmark
};
const Fonts& F();

// (Re)build style + font atlas for a DPI scale. Call outside NewFrame/Render;
// the DX11 backend must re-upload the atlas afterwards
// (ImGui_ImplDX11_InvalidateDeviceObjects).
void Apply(float dpi);

// Native dark caption on Windows 10 20H1+/11 (DWM). `hwnd` is an HWND.
void ApplyDarkTitleBar(void* hwnd);

} // namespace theme
