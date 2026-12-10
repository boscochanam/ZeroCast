#include "theme.h"

#include <windows.h>
#include <dwmapi.h>

namespace theme {

namespace {

float g_dpi = 1.f;
Fonts g_fonts;

// Latin-1 plus the few typographic marks the UI uses (dashes, bullet, ellipsis, minus).
const ImWchar kRanges[] = {0x0020, 0x00FF, 0x2013, 0x2014, 0x2022, 0x2022, 0x2026, 0x2026, 0x2212, 0x2212, 0};

bool exists(const char* path) { return GetFileAttributesA(path) != INVALID_FILE_ATTRIBUTES; }

const char* pick(const char* a, const char* b, const char* c = nullptr) {
    if (a && exists(a)) return a;
    if (b && exists(b)) return b;
    if (c && exists(c)) return c;
    return nullptr;
}

ImFont* load(const char* path, float px) {
    ImGuiIO& io = ImGui::GetIO();
    ImFontConfig cfg;
    cfg.OversampleH = 2;
    cfg.OversampleV = 1;
    cfg.PixelSnapH = true;
    if (path) {
        if (ImFont* f = io.Fonts->AddFontFromFileTTF(path, px, &cfg, kRanges)) return f;
    }
    cfg.SizePixels = px; // bundled ProggyClean fallback, scaled
    return io.Fonts->AddFontDefault(&cfg);
}

void loadFonts(float dpi) {
    ImGuiIO& io = ImGui::GetIO();
    io.Fonts->Clear();
    const char* regular = pick("C:\\Windows\\Fonts\\SegUIVar.ttf", "C:\\Windows\\Fonts\\segoeui.ttf");
    const char* semi = pick("C:\\Windows\\Fonts\\seguisb.ttf", "C:\\Windows\\Fonts\\segoeuib.ttf", regular);
    const char* mono = pick("C:\\Windows\\Fonts\\CascadiaMono.ttf", "C:\\Windows\\Fonts\\consola.ttf");
    // Round to whole pixels: fractional sizes blur at 125 %.
    auto px = [dpi](float v) { return (float)(int)(v * dpi + 0.5f); };
    g_fonts.body = load(regular, px(15.f)); // first = default font
    g_fonts.semibold = load(semi, px(15.f));
    g_fonts.header = load(semi, px(13.f));
    g_fonts.title = load(semi, px(20.f));
    g_fonts.mono = load(mono, px(14.f));
    g_fonts.monoSmall = load(mono, px(11.f));
    g_fonts.monoLarge = load(mono, px(26.f));
    // The wordmark is display text: bold, so its stems match the mark's pills.
    g_fonts.brand = load(pick("C:\\Windows\\Fonts\\segoeuib.ttf", semi), px(28.f));
    io.Fonts->Build();
}

void buildStyle(float dpi) {
    ImGuiStyle s; // fresh defaults, so repeated DPI changes never compound
    s.WindowPadding = ImVec2(kPad, kPad);
    s.WindowRounding = 0.f;
    s.WindowBorderSize = 0.f;
    s.ChildRounding = kCardRounding;
    s.ChildBorderSize = 1.f;
    s.PopupRounding = 8.f;
    s.PopupBorderSize = 1.f;
    s.FramePadding = ImVec2(10.f, 7.f);
    s.FrameRounding = kFrameRounding;
    s.FrameBorderSize = 0.f;
    s.ItemSpacing = ImVec2(10.f, 10.f);
    s.ItemInnerSpacing = ImVec2(8.f, 6.f);
    s.CellPadding = ImVec2(10.f, 6.f);
    s.IndentSpacing = 18.f;
    s.ScrollbarSize = 8.f;
    s.ScrollbarRounding = 8.f;
    s.GrabMinSize = 10.f;
    s.GrabRounding = kFrameRounding;
    s.TabRounding = kFrameRounding;
    s.SeparatorTextBorderSize = 1.f;
    s.SelectableTextAlign = ImVec2(0.f, 0.5f);
    s.DisabledAlpha = 0.45f;
    s.AntiAliasedLines = s.AntiAliasedFill = true;

    ImVec4* c = s.Colors;
    c[ImGuiCol_Text] = Rgbv(kText);
    c[ImGuiCol_TextDisabled] = Rgbv(kMuted);
    c[ImGuiCol_WindowBg] = Rgbv(kCanvas);
    c[ImGuiCol_ChildBg] = Rgbv(kCard);
    c[ImGuiCol_PopupBg] = Rgbv(0x161A24);
    c[ImGuiCol_Border] = Rgbv(kBorder);
    c[ImGuiCol_BorderShadow] = ImVec4(0, 0, 0, 0);
    c[ImGuiCol_FrameBg] = Rgbv(kFrame);
    c[ImGuiCol_FrameBgHovered] = Rgbv(kFrameHover);
    c[ImGuiCol_FrameBgActive] = Rgbv(kFrameActive);
    c[ImGuiCol_TitleBg] = c[ImGuiCol_TitleBgActive] = c[ImGuiCol_TitleBgCollapsed] = Rgbv(kCanvas);
    c[ImGuiCol_MenuBarBg] = Rgbv(kHeaderBg);
    c[ImGuiCol_ScrollbarBg] = ImVec4(0, 0, 0, 0);
    c[ImGuiCol_ScrollbarGrab] = Rgbv(kFrameActive);
    c[ImGuiCol_ScrollbarGrabHovered] = Rgbv(0x3A4560);
    c[ImGuiCol_ScrollbarGrabActive] = Rgbv(kAccent, 0.7f);
    c[ImGuiCol_CheckMark] = Rgbv(kAccent);
    c[ImGuiCol_SliderGrab] = Rgbv(kAccent);
    c[ImGuiCol_SliderGrabActive] = Rgbv(kAccentHover);
    c[ImGuiCol_Button] = Rgbv(kFrame);
    c[ImGuiCol_ButtonHovered] = Rgbv(kFrameHover);
    c[ImGuiCol_ButtonActive] = Rgbv(kFrameActive);
    c[ImGuiCol_Header] = Rgbv(kFrameHover);
    c[ImGuiCol_HeaderHovered] = Rgbv(kFrameActive);
    c[ImGuiCol_HeaderActive] = Rgbv(kAccent, 0.35f);
    c[ImGuiCol_Separator] = c[ImGuiCol_SeparatorHovered] = c[ImGuiCol_SeparatorActive] = Rgbv(kBorder);
    c[ImGuiCol_ResizeGrip] = c[ImGuiCol_ResizeGripHovered] = c[ImGuiCol_ResizeGripActive] = ImVec4(0, 0, 0, 0);
    c[ImGuiCol_Tab] = Rgbv(kFrame);
    c[ImGuiCol_TabHovered] = Rgbv(kFrameHover);
    c[ImGuiCol_TabSelected] = Rgbv(kFrameActive);
    c[ImGuiCol_TabSelectedOverline] = Rgbv(kAccent);
    c[ImGuiCol_PlotLines] = c[ImGuiCol_PlotHistogram] = Rgbv(kAccent);
    c[ImGuiCol_PlotLinesHovered] = c[ImGuiCol_PlotHistogramHovered] = Rgbv(kAccentHover);
    c[ImGuiCol_TableHeaderBg] = Rgbv(kFrame);
    c[ImGuiCol_TableBorderStrong] = Rgbv(kBorder);
    c[ImGuiCol_TableBorderLight] = Rgbv(0x1C2130);
    c[ImGuiCol_TableRowBg] = ImVec4(0, 0, 0, 0);
    c[ImGuiCol_TableRowBgAlt] = ImVec4(1, 1, 1, 0.02f);
    c[ImGuiCol_TextLink] = Rgbv(kAccent);
    c[ImGuiCol_TextSelectedBg] = Rgbv(kAccent, 0.3f);
    c[ImGuiCol_DragDropTarget] = Rgbv(kAccent);
    c[ImGuiCol_NavCursor] = Rgbv(kAccent);
    c[ImGuiCol_NavWindowingHighlight] = Rgbv(kText, 0.7f);
    c[ImGuiCol_NavWindowingDimBg] = c[ImGuiCol_ModalWindowDimBg] = ImVec4(0, 0, 0, 0.55f);

    s.ScaleAllSizes(dpi); // border sizes stay 1 px hairlines
    ImGui::GetStyle() = s;
}

} // namespace

float Dpi() { return g_dpi; }
const Fonts& F() { return g_fonts; }

void Apply(float dpi) {
    g_dpi = dpi > 0.f ? dpi : 1.f;
    buildStyle(g_dpi);
    loadFonts(g_dpi);
}

void ApplyDarkTitleBar(void* hwnd) {
    HWND h = static_cast<HWND>(hwnd);
    const BOOL dark = TRUE;
    DwmSetWindowAttribute(h, 20 /*DWMWA_USE_IMMERSIVE_DARK_MODE*/, &dark, sizeof dark);
    const COLORREF caption = 0x00120D0B; // #0B0D12 (COLORREF is 0x00BBGGRR); Win11 only
    DwmSetWindowAttribute(h, 35 /*DWMWA_CAPTION_COLOR*/, &caption, sizeof caption);
    const COLORREF text = 0x00F9F5F1; // #F1F5F9
    DwmSetWindowAttribute(h, 36 /*DWMWA_TEXT_COLOR*/, &text, sizeof text);
}

} // namespace theme
