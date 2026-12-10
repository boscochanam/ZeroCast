#include "widgets.h"

#include <algorithm>
#include <cmath>
#include <complex>
#include <cstdio>
#include <cstring>

#include "../Dsp.h"
#include "theme.h"

using namespace theme;

namespace widgets {

namespace {

// Text up to a "##" id suffix.
const char* textEnd(const char* s) {
    const char* e = std::strstr(s, "##");
    return e ? e : s + std::strlen(s);
}

void upper(char* dst, size_t n, const char* src) {
    const char* end = textEnd(src);
    size_t i = 0;
    for (; src + i < end && i + 1 < n; ++i) {
        const char c = src[i];
        dst[i] = (c >= 'a' && c <= 'z') ? (char)(c - 32) : c;
    }
    dst[i] = 0;
}

ImVec2 textSize(ImFont* f, const char* s, const char* e = nullptr) {
    return f->CalcTextSizeA(f->FontSize, FLT_MAX, 0.f, s, e);
}

void text(ImDrawList* dl, ImFont* f, ImVec2 p, ImU32 col, const char* s, const char* e = nullptr) {
    dl->AddText(f, f->FontSize, ImVec2(std::floor(p.x), std::floor(p.y)), col, s, e);
}

ImU32 lerpCol(ImU32 a, ImU32 b, float t) {
    const ImVec4 x = ImGui::ColorConvertU32ToFloat4(a), y = ImGui::ColorConvertU32ToFloat4(b);
    return ImGui::GetColorU32(ImVec4(x.x + (y.x - x.x) * t, x.y + (y.y - x.y) * t, x.z + (y.z - x.z) * t,
                                     x.w + (y.w - x.w) * t));
}

// Exponential approach for small UI animations (frame-rate independent).
float animate(ImGuiID id, float target, float speed = 14.f) {
    ImGuiStorage* st = ImGui::GetStateStorage();
    float* v = st->GetFloatRef(id, target);
    const float k = 1.f - std::exp(-speed * ImGui::GetIO().DeltaTime);
    *v += (target - *v) * k;
    if (std::fabs(target - *v) < 1e-3f) *v = target;
    return *v;
}

struct CardCtx {
    float headerY = 0, headerH = 0, right = 0;
    bool hasHeader = false;
};
CardCtx s_cards[4];
int s_cardDepth = 0;

float s_labelW = 0.f;
int s_readChars = 9;

} // namespace

// ---------------------------------------------------------------------------
// Cards
// ---------------------------------------------------------------------------
void BeginCard(const char* id, const char* title, ImVec2 size) {
    ImGui::PushStyleColor(ImGuiCol_ChildBg, Rgbv(kCard));
    ImGui::PushStyleColor(ImGuiCol_Border, Rgbv(kBorder));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(S(kPad), S(kPad)));
    ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, S(kCardRounding));
    ImGuiChildFlags cf = ImGuiChildFlags_Borders | ImGuiChildFlags_AlwaysUseWindowPadding;
    if (size.y <= 0.f) { cf |= ImGuiChildFlags_AutoResizeY; size.y = 0.f; }
    if (size.x < 0.f) size.x = 0.f;
    ImGui::BeginChild(id, size, cf, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PopStyleVar(2);
    ImGui::PopStyleColor(2);
    // Pages space cards by kGap; inside a card items keep the tighter default.
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(S(kItemSpacing), S(kItemSpacing)));

    CardCtx& c = s_cards[std::min(s_cardDepth, 3)];
    ++s_cardDepth;
    c = CardCtx{};
    c.right = ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x;
    if (title && *title) {
        char buf[64];
        upper(buf, sizeof buf, title);
        ImGui::PushFont(F().header);
        ImGui::PushStyleColor(ImGuiCol_Text, Rgbv(kMuted));
        ImGui::TextUnformatted(buf);
        ImGui::PopStyleColor();
        ImGui::PopFont();
        c.headerY = ImGui::GetItemRectMin().y;
        c.headerH = ImGui::GetItemRectSize().y;
        c.hasHeader = true;
        ImGui::Dummy(ImVec2(0, S(2)));
    }
}

void EndCard() {
    ImGui::PopStyleVar();
    ImGui::EndChild();
    if (s_cardDepth > 0) --s_cardDepth;
}

void CardHeaderNote(const char* t, ImU32 color) {
    if (s_cardDepth <= 0) return;
    const CardCtx& c = s_cards[std::min(s_cardDepth - 1, 3)];
    if (!c.hasHeader) return;
    ImFont* f = F().body;
    const ImVec2 sz = textSize(f, t);
    text(ImGui::GetWindowDrawList(), f, ImVec2(c.right - sz.x, c.headerY + (c.headerH - sz.y) * 0.5f),
         color ? color : Col(kMuted), t);
}

bool CardHeaderToggle(const char* id, bool* v) {
    if (s_cardDepth <= 0) return false;
    const CardCtx& c = s_cards[std::min(s_cardDepth - 1, 3)];
    if (!c.hasHeader) return false;
    const ImVec2 back = ImGui::GetCursorScreenPos();
    ImGui::SetCursorScreenPos(ImVec2(c.right - S(36), c.headerY + (c.headerH - S(20)) * 0.5f));
    const bool r = ToggleSwitchInline(id, v);
    ImGui::SetCursorScreenPos(back);
    return r;
}

// ---- brand + page structure ---------------------------------------------------
// Optical rules for the wordmark (geometry is adjusted to how it reads, not to boxes):
//  * the mark's pills taper to the outside and end in round caps, so at cap height it
//    looks smaller and lighter than the letters: it is drawn taller than the caps
//    (like an "O" overshooting the baseline), centred on the measured cap height;
//  * the gap is measured ink to ink (Z's side bearing removed), and tightened a little
//    because the pale echo halves read as part of the gap;
//  * display sizes read loose with text spacing, so the name gets slight negative
//    tracking plus a few hand-kerned pairs (ImGui has no kerning);
//  * the short, round first pill hangs a hair left of the column edge so the mark
//    looks aligned with the cards below it.
namespace {
constexpr float kMarkHeights[5] = {240.f, 440.f, 620.f, 440.f, 240.f}; // icon geometry, 620 = tallest
constexpr float kMarkW = 584.f, kMarkH = 620.f, kPill = 58.f, kPillEcho = 92.8f, kPillGap = 30.f;
constexpr float kMarkToCap = 1.42f;  // mark height / cap height (thin, tapering pills need the extra height)
constexpr float kGapEm = 0.28f;      // mark ink to Z ink
constexpr float kTrackEm = -0.012f;
constexpr float kHangOfPill = 0.18f; // share of a pill width the mark hangs left
constexpr char kName[] = "ZeroCast";
struct KernPair { char a, b; float em; };
constexpr KernPair kKerns[] = {{'Z', 'e', -0.02f}, {'r', 'o', -0.02f}, {'o', 'C', -0.045f},
                               {'C', 'a', -0.015f}, {'s', 't', -0.01f}};
float kernEm(char a, char b) {
    for (const auto& k : kKerns) if (k.a == a && k.b == b) return k.em;
    return 0.f;
}
struct WordmarkMetrics { float capTop, capH, markH, markW, hang, gap, textW, zBearing; };
WordmarkMetrics wordmarkMetrics() {
    ImFont* f = F().brand;
    const float px = f->FontSize;
    WordmarkMetrics m{};
    const ImFontGlyph* z = f->FindGlyph('Z');
    m.capTop = z ? z->Y0 : px * 0.2f;
    m.capH = z ? z->Y1 - z->Y0 : px * 0.7f;
    m.zBearing = z ? z->X0 : 0.f;
    m.markH = std::round(m.capH * kMarkToCap);
    m.markW = kMarkW * m.markH / kMarkH;
    m.hang = kPill * m.markH / kMarkH * kHangOfPill;
    m.gap = px * kGapEm;
    float w = 0.f;
    for (const char* c = kName; *c; ++c) {
        const ImFontGlyph* g = f->FindGlyph((ImWchar)*c);
        if (!c[1]) { w += g ? g->X1 : 0.f; break; } // last glyph: ink edge, not advance
        w += (g ? g->AdvanceX : 0.f) + px * (kTrackEm + kernEm(c[0], c[1]));
    }
    m.textW = w - m.zBearing;
    return m;
}
} // namespace

void DrawEchoMark(ImDrawList* dl, ImVec2 p, float h, ImU32 solid, ImU32 tint) {
    const float s = h / kMarkH;
    float x = p.x;
    for (float bh : kMarkHeights) {
        const float y0 = p.y + (kMarkH - bh) * 0.5f * s, y1 = y0 + bh * s;
        dl->AddRectFilled(ImVec2(x, y0), ImVec2(x + kPillEcho * s, y1), tint, kPillEcho * s * 0.5f);
        dl->AddRectFilled(ImVec2(x, y0), ImVec2(x + kPill * s, y1), solid, kPill * s * 0.5f);
        x += (kPillEcho + kPillGap) * s;
    }
}

float WordmarkWidth() {
    const WordmarkMetrics m = wordmarkMetrics();
    return m.markW - m.hang + m.gap + m.textW;
}

float DrawWordmark(ImDrawList* dl, ImVec2 pos) {
    ImFont* f = F().brand;
    const float px = f->FontSize;
    const WordmarkMetrics m = wordmarkMetrics();
    const float capMid = pos.y + m.capTop + m.capH * 0.5f;
    DrawEchoMark(dl, ImVec2(pos.x - m.hang, std::round(capMid - m.markH * 0.5f)), m.markH, Col(kAccent),
                 Col(kAccent, 0.5f));
    float x = pos.x - m.hang + m.markW + m.gap - m.zBearing;
    for (const char* c = kName; *c; ++c) {
        const char s[2] = {*c, 0};
        dl->AddText(f, px, ImVec2(std::round(x), pos.y), Col(kText), s);
        const ImFontGlyph* g = f->FindGlyph((ImWchar)*c);
        x += (g ? g->AdvanceX : 0.f) + px * (kTrackEm + (c[1] ? kernEm(c[0], c[1]) : 0.f));
    }
    return m.markW - m.hang + m.gap + m.textW;
}

namespace {
struct PageHead { ImVec2 p; float W, H, used; const char* title; const char* subtitle; bool wordmark; } s_ph;

// Text whose first glyph's ink (not its side bearing) starts at p.x, so titles line up
// with the card edges below them.
void inkText(ImDrawList* dl, ImFont* f, ImVec2 p, ImU32 col, const char* s) {
    const ImFontGlyph* g = s && *s ? f->FindGlyph((ImWchar)(unsigned char)*s) : nullptr;
    text(dl, f, ImVec2(std::round(p.x - (g ? g->X0 : 0.f)), p.y), col, s);
}
} // namespace

void BeginPageHeader(const char* title, const char* subtitle, bool wordmark) {
    s_ph = {ImGui::GetCursorScreenPos(), ImGui::GetContentRegionAvail().x, S(kPageHeadH), 0.f, title, subtitle, wordmark};
}

void PageHeaderSlot(float w, float h) {
    s_ph.used += w;
    ImGui::SetCursorScreenPos(ImVec2(std::floor(s_ph.p.x + s_ph.W - s_ph.used), std::floor(s_ph.p.y + (s_ph.H - h) * 0.5f)));
    s_ph.used += S(10);
}

void EndPageHeader() {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImFont* top = s_ph.wordmark ? F().brand : F().title;
    ImFont* sub = F().body;
    // Centre the block on its ink: from the title's cap top to the subtitle's baseline.
    const ImFontGlyph* cap = top->FindGlyph(s_ph.wordmark ? 'Z' : 'A');
    const ImFontGlyph* base = sub->FindGlyph('x');
    const float capTop = cap ? cap->Y0 : 0.f;
    const float lead = S(s_ph.wordmark ? 8.f : 6.f);
    const float subTop = top->FontSize + lead - capTop;      // relative to cap top
    const float inkH = subTop + (base ? base->Y1 : sub->FontSize);
    const float y = std::round(s_ph.p.y + (s_ph.H - inkH) * 0.5f - capTop);
    const float clipR = s_ph.p.x + s_ph.W - s_ph.used - (s_ph.used > 0.f ? S(14) : 0.f);
    dl->PushClipRect(ImVec2(s_ph.p.x - S(4), s_ph.p.y), ImVec2(clipR, s_ph.p.y + s_ph.H), true);
    if (s_ph.wordmark) DrawWordmark(dl, ImVec2(s_ph.p.x, y));
    else if (s_ph.title) inkText(dl, top, ImVec2(s_ph.p.x, y), Col(kText), s_ph.title);
    if (s_ph.subtitle) inkText(dl, sub, ImVec2(s_ph.p.x, y + top->FontSize + lead), Col(kText2), s_ph.subtitle);
    dl->PopClipRect();
    ImGui::SetCursorScreenPos(s_ph.p);
    ImGui::Dummy(ImVec2(s_ph.W, s_ph.H));
}

void SectionLabel(const char* t) {
    char buf[64];
    upper(buf, sizeof buf, t);
    ImGui::PushFont(F().header);
    ImGui::PushStyleColor(ImGuiCol_Text, Rgbv(kMuted));
    ImGui::TextUnformatted(buf);
    ImGui::PopStyleColor();
    ImGui::PopFont();
}

void Tooltip(const char* t) {
    if (!ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip | ImGuiHoveredFlags_AllowWhenDisabled)) return;
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(S(12), S(10)));
    ImGui::BeginTooltip();
    ImGui::PushTextWrapPos(S(340));
    ImGui::TextUnformatted(t);
    ImGui::PopTextWrapPos();
    ImGui::EndTooltip();
    ImGui::PopStyleVar();
}

void HelpMarker(const char* t) {
    const float d = S(16);
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const float lineH = ImGui::GetTextLineHeight();
    const float y = p.y + (lineH - d) * 0.5f;
    ImGui::Dummy(ImVec2(d, lineH));
    const bool hov = ImGui::IsItemHovered();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 c(p.x + d * 0.5f, y + d * 0.5f);
    dl->AddCircle(c, d * 0.5f - 0.5f, Col(hov ? kText2 : kMuted, hov ? 1.f : 0.7f), 0, 1.f);
    ImFont* f = F().header;
    const ImVec2 qs = textSize(f, "?");
    text(dl, f, ImVec2(c.x - qs.x * 0.5f, c.y - qs.y * 0.5f), Col(hov ? kText : kMuted), "?");
    Tooltip(t);
}

// ---------------------------------------------------------------------------
// Toggles
// ---------------------------------------------------------------------------
static void drawToggle(ImDrawList* dl, ImVec2 p, bool on, bool hovered, ImGuiID id) {
    const float w = S(36), h = S(20), r = h * 0.5f;
    const float t = animate(id, on ? 1.f : 0.f);
    const ImU32 off = Col(hovered ? 0x3A4560 : kFrameActive);
    const ImU32 onc = Col(hovered ? kAccentHover : kAccent);
    dl->AddRectFilled(p, ImVec2(p.x + w, p.y + h), lerpCol(off, onc, t), r);
    const float pad = S(3), tr = r - pad;
    const float cx = p.x + r + (w - 2 * r) * t;
    dl->AddCircleFilled(ImVec2(cx, p.y + r), tr, Col(on ? 0x0B0D12 : kText2, 1.f), 0);
    if (on) dl->AddCircleFilled(ImVec2(cx, p.y + r), tr - S(1), Col(kText), 0);
}

bool ToggleSwitchInline(const char* id, bool* v) {
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const bool pressed = ImGui::InvisibleButton(id, ImVec2(S(36), S(20)));
    if (pressed) *v = !*v;
    drawToggle(ImGui::GetWindowDrawList(), p, *v, ImGui::IsItemHovered(), ImGui::GetItemID());
    return pressed;
}

bool ToggleSwitch(const char* label, bool* v) {
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const float w = ImGui::GetContentRegionAvail().x, h = ImGui::GetFrameHeight();
    const bool pressed = ImGui::InvisibleButton(label, ImVec2(std::max(w, S(60)), h));
    if (pressed) *v = !*v;
    const bool hov = ImGui::IsItemHovered();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const char* e = textEnd(label);
    const ImVec2 ts = textSize(F().body, label, e);
    text(dl, F().body, ImVec2(p.x, p.y + (h - ts.y) * 0.5f), Col(hov ? kText : kText2), label, e);
    drawToggle(dl, ImVec2(p.x + w - S(36), p.y + (h - S(20)) * 0.5f), *v, hov, ImGui::GetItemID());
    return pressed;
}

bool ToggleSwitch(const char* label, std::atomic<bool>& a) {
    bool v = a.load(std::memory_order_relaxed);
    const bool c = ToggleSwitch(label, &v);
    if (c) a.store(v, std::memory_order_relaxed);
    return c;
}

// ---------------------------------------------------------------------------
// ProSlider
// ---------------------------------------------------------------------------
void SetSliderLabelWidth(float w) { s_labelW = w; }
void SetSliderReadoutChars(int n) { s_readChars = n > 0 ? n : 9; }

static float toNorm(float v, float lo, float hi, bool lg) {
    if (lg) return std::clamp(std::log(std::max(v, lo) / lo) / std::log(hi / lo), 0.f, 1.f);
    return std::clamp((v - lo) / (hi - lo), 0.f, 1.f);
}
static float fromNorm(float t, float lo, float hi, bool lg) {
    t = std::clamp(t, 0.f, 1.f);
    return lg ? lo * std::pow(hi / lo, t) : lo + (hi - lo) * t;
}

bool ProSlider(const char* label, float* v, float lo, float hi, float def, const char* fmt, int flags,
               const char* help) {
    ImGuiIO& io = ImGui::GetIO();
    const bool lg = (flags & SliderFlags_Log) != 0 && lo > 0.f;
    ImGui::PushID(label);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const float avail = ImGui::GetContentRegionAvail().x;
    const float h = ImGui::GetFrameHeight();

    // Label column: never narrower than the label itself.
    const char* le = textEnd(label);
    const ImVec2 ls = textSize(F().body, label, le);
    const float helpW = help ? S(20) : 0.f;
    const float autoW = std::clamp(avail * 0.34f, S(76), S(150));
    const float labelW = std::max(s_labelW > 0.f ? s_labelW : autoW, ls.x + helpW + S(10));

    char buf[48];
    std::snprintf(buf, sizeof buf, fmt, (double)*v);
    ImFont* mono = F().mono;
    const float readW = std::max(textSize(mono, "0").x * (float)s_readChars, textSize(mono, buf).x);
    const float trackW = std::max(S(48), avail - labelW - readW - S(12));

    // ---- interaction ----
    ImGui::SetCursorScreenPos(ImVec2(p.x + labelW, p.y));
    ImGui::InvisibleButton("##track", ImVec2(trackW, h));
    const bool hovered = ImGui::IsItemHovered();
    const bool active = ImGui::IsItemActive();
    const float r = S(7);
    const float x0 = p.x + labelW + r, x1 = p.x + labelW + trackW - r;
    float t = toNorm(*v, lo, hi, lg);
    bool changed = false;
    const float old = *v;

    if (ImGui::IsItemActivated()) {
        if (io.KeyCtrl) {
            *v = def;
        } else if (!io.KeyShift) {
            const float thumbX = x0 + t * (x1 - x0);
            if (std::fabs(io.MousePos.x - thumbX) > r * 1.6f) // click on the track jumps there
                *v = fromNorm((io.MousePos.x - x0) / (x1 - x0), lo, hi, lg);
        }
    } else if (active && !io.KeyCtrl && io.MouseDelta.x != 0.f) {
        t += io.MouseDelta.x / (x1 - x0) * (io.KeyShift ? 0.1f : 1.f);
        *v = fromNorm(t, lo, hi, lg);
    }
    if (hovered && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) *v = def;
    if (hovered) {
        ImGui::SetItemKeyOwner(ImGuiKey_MouseWheelY);
        ImGui::SetItemKeyOwner(ImGuiKey_MouseWheelX);
        float wheel = io.MouseWheel;
        if (wheel == 0.f) wheel = io.MouseWheelH; // some drivers turn Shift+wheel horizontal
        if (wheel != 0.f) *v = fromNorm(toNorm(*v, lo, hi, lg) + wheel * (io.KeyShift ? 0.002f : 0.01f), lo, hi, lg);
    }
    *v = std::clamp(*v, std::min(lo, hi), std::max(lo, hi));
    changed = *v != old;
    if (changed) std::snprintf(buf, sizeof buf, fmt, (double)*v);
    t = toNorm(*v, lo, hi, lg);

    // ---- draw ----
    const float cy = std::floor(p.y + h * 0.5f);
    const ImU32 labelCol = Col(hovered || active ? kText : kText2);
    text(dl, F().body, ImVec2(p.x, p.y + (h - ls.y) * 0.5f), labelCol, label, le);
    if (help) {
        const ImVec2 hp(p.x + ls.x + S(6), p.y);
        ImGui::SetCursorScreenPos(hp);
        ImGui::PushID("help");
        const float d = S(14);
        ImGui::InvisibleButton("##h", ImVec2(d, h));
        const bool hh = ImGui::IsItemHovered();
        const ImVec2 c(hp.x + d * 0.5f, cy);
        dl->AddCircle(c, d * 0.5f - 0.5f, Col(hh ? kText2 : kMuted, hh ? 1.f : 0.6f), 0, 1.f);
        const ImVec2 qs = textSize(F().header, "?");
        text(dl, F().header, ImVec2(c.x - qs.x * 0.5f, c.y - qs.y * 0.5f), Col(hh ? kText : kMuted), "?");
        Tooltip(help);
        ImGui::PopID();
    }

    const float th = S(2);
    dl->AddRectFilled(ImVec2(x0, cy - th), ImVec2(x1, cy + th), Col(kFrameActive), th);
    // Bipolar ranges fill from 0, others from the minimum.
    const float origin = (lo < 0.f && hi > 0.f) ? toNorm(0.f, lo, hi, lg) : 0.f;
    const float fa = x0 + std::min(origin, t) * (x1 - x0), fb = x0 + std::max(origin, t) * (x1 - x0);
    if (fb - fa > 0.5f) dl->AddRectFilled(ImVec2(fa, cy - th), ImVec2(fb, cy + th), Col(active ? kAccentHover : kAccent), th);
    const float tx = x0 + t * (x1 - x0);
    if (hovered || active) dl->AddCircleFilled(ImVec2(tx, cy), r + S(5), Col(kAccent, active ? 0.28f : 0.16f), 0);
    dl->AddCircleFilled(ImVec2(tx, cy), r, Col(kText), 0);
    dl->AddCircle(ImVec2(tx, cy), r, Col(0x0B0D12, 0.35f), 0, 1.f);

    const ImVec2 rs = textSize(mono, buf);
    const float rx = p.x + labelW + trackW + S(12) + readW - rs.x;
    text(dl, mono, ImVec2(rx, p.y + (h - rs.y) * 0.5f), Col(active ? kAccent : kText), buf);

    if (hovered && !active && !help) Tooltip("Ctrl+click or double-click: reset   Shift+drag: fine   Wheel: nudge");

    // Reserve the whole row.
    ImGui::SetCursorScreenPos(p);
    ImGui::Dummy(ImVec2(std::max(avail, labelW + trackW + S(12) + readW), h));
    ImGui::PopID();
    return changed;
}

bool ProSlider(const char* label, std::atomic<float>& a, float lo, float hi, float def, const char* fmt, int flags,
               const char* help) {
    float v = a.load(std::memory_order_relaxed);
    const bool c = ProSlider(label, &v, lo, hi, def, fmt, flags, help);
    if (c) a.store(v, std::memory_order_relaxed);
    return c;
}

// ---------------------------------------------------------------------------
// Buttons
// ---------------------------------------------------------------------------
// Label may carry a key hint after a tab: "Mute\tM".
static void drawButtonLabel(ImDrawList* dl, ImVec2 a, ImVec2 b, const char* label, ImU32 col, ImFont* f) {
    const char* e = textEnd(label);
    const char* tab = std::strchr(label, '\t');
    if (tab && tab > e) tab = nullptr;
    const char* mainEnd = tab ? tab : e;
    const ImVec2 ms = textSize(f, label, mainEnd);
    float keyW = 0.f;
    ImVec2 ks{};
    if (tab) {
        ks = textSize(F().monoSmall, tab + 1, e);
        keyW = std::max(ks.x + S(8), S(16)) + S(8);
    }
    const float x = std::floor((a.x + b.x - ms.x - keyW) * 0.5f);
    const float y = std::floor((a.y + b.y - ms.y) * 0.5f);
    text(dl, f, ImVec2(x, y), col, label, mainEnd);
    if (tab) {
        const float kx = x + ms.x + S(8), kh = S(16), ky = std::floor((a.y + b.y - kh) * 0.5f);
        const float kw = keyW - S(8);
        dl->AddRect(ImVec2(kx, ky), ImVec2(kx + kw, ky + kh), (col & 0x00FFFFFF) | 0x66000000, S(4), 0, 1.f);
        text(dl, F().monoSmall, ImVec2(kx + (kw - ks.x) * 0.5f, ky + (kh - ks.y) * 0.5f), col, tab + 1, e);
    }
}

static ImVec2 buttonSize(const char* label, ImVec2 size, ImFont* f) {
    if (size.y <= 0.f) size.y = ImGui::GetFrameHeight() + S(4);
    if (size.x == 0.f) size.x = textSize(f, label, textEnd(label)).x + S(36);
    else if (size.x < 0.f) size.x = std::max(S(40), ImGui::GetContentRegionAvail().x + size.x);
    return size;
}

bool PillButton(const char* label, ImVec2 size, ButtonKind kind) {
    ImFont* f = F().semibold;
    size = buttonSize(label, size, f);
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const bool pressed = ImGui::InvisibleButton(label, size);
    const bool hov = ImGui::IsItemHovered(), held = ImGui::IsItemActive();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 q(p.x + size.x, p.y + size.y);
    const float r = size.y * 0.5f;
    ImU32 bg = 0, border = 0, fg = 0;
    switch (kind) {
    case Button_Primary:
        bg = Col(held ? kAccent : hov ? kAccentHover : kAccent, held ? 0.85f : 1.f);
        fg = Col(0x0B0D12);
        break;
    case Button_Danger:
        bg = Col(kClip, held ? 0.32f : hov ? 0.24f : 0.16f);
        border = Col(kClip, 0.55f);
        fg = Col(0xFCA5A5);
        break;
    case Button_Ghost:
        bg = hov ? Col(kFrame) : 0;
        fg = Col(hov ? kText : kText2);
        break;
    default:
        bg = Col(held ? kFrameActive : hov ? kFrameHover : kFrame);
        border = Col(kBorder);
        fg = Col(kText);
    }
    if (bg) dl->AddRectFilled(p, q, bg, r);
    if (border) dl->AddRect(p, q, border, r, 0, 1.f);
    drawButtonLabel(dl, p, q, label, fg, f);
    return pressed;
}

bool PillToggle(const char* label, bool on, ImU32 color, ImVec2 size) {
    ImFont* f = F().semibold;
    size = buttonSize(label, size, f);
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const bool pressed = ImGui::InvisibleButton(label, size);
    const bool hov = ImGui::IsItemHovered();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 q(p.x + size.x, p.y + size.y);
    const float r = size.y * 0.5f;
    const ImVec4 c = ImGui::ColorConvertU32ToFloat4(color);
    if (on) {
        dl->AddRectFilled(p, q, ImGui::GetColorU32(ImVec4(c.x, c.y, c.z, hov ? 0.26f : 0.18f)), r);
        dl->AddRect(p, q, ImGui::GetColorU32(ImVec4(c.x, c.y, c.z, 0.7f)), r, 0, 1.f);
        drawButtonLabel(dl, p, q, label, ImGui::GetColorU32(ImVec4(c.x, c.y, c.z, 1.f)), f);
    } else {
        dl->AddRectFilled(p, q, Col(hov ? kFrameHover : kFrame), r);
        dl->AddRect(p, q, Col(kBorder), r, 0, 1.f);
        drawButtonLabel(dl, p, q, label, Col(hov ? kText : kText2), f);
    }
    return pressed;
}

float SegmentedControlWidth(const char* const* items, int count) {
    float w = S(6);
    for (int i = 0; i < count; ++i) w += textSize(F().semibold, items[i], textEnd(items[i])).x + S(28);
    return w;
}

bool SegmentedControl(const char* id, const char* const* items, int count, int* sel, float height) {
    ImGui::PushID(id);
    ImFont* f = F().semibold;
    const float h = height > 0.f ? height : ImGui::GetFrameHeight() + S(4);
    const float pad = S(3);
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const float total = SegmentedControlWidth(items, count);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(p, ImVec2(p.x + total, p.y + h), Col(kCard), S(8));
    dl->AddRect(p, ImVec2(p.x + total, p.y + h), Col(kBorder), S(8), 0, 1.f);

    float xs[8] = {}, ws[8] = {};
    const int n = std::min(count, 8);
    float x = p.x + pad;
    for (int i = 0; i < n; ++i) {
        ws[i] = textSize(f, items[i], textEnd(items[i])).x + S(28);
        xs[i] = x;
        x += ws[i];
    }
    const int s = std::clamp(*sel, 0, n - 1);
    const float hx = animate(ImGui::GetID("##hx"), xs[s] - p.x, 18.f);
    const float hw = animate(ImGui::GetID("##hw"), ws[s], 18.f);
    dl->AddRectFilled(ImVec2(p.x + hx, p.y + pad), ImVec2(p.x + hx + hw, p.y + h - pad), Col(kFrameActive), S(6));

    bool changed = false;
    for (int i = 0; i < n; ++i) {
        ImGui::SetCursorScreenPos(ImVec2(xs[i], p.y + pad));
        if (ImGui::InvisibleButton(items[i], ImVec2(ws[i], h - 2 * pad)) && *sel != i) { *sel = i; changed = true; }
        const bool hov = ImGui::IsItemHovered();
        const char* e = textEnd(items[i]);
        const ImVec2 ts = textSize(f, items[i], e);
        text(dl, f, ImVec2(xs[i] + (ws[i] - ts.x) * 0.5f, p.y + (h - ts.y) * 0.5f),
             Col(i == *sel ? kText : hov ? kText : kText2, i == *sel || hov ? 1.f : 0.9f), items[i], e);
    }
    ImGui::SetCursorScreenPos(p);
    ImGui::Dummy(ImVec2(total, h));
    ImGui::PopID();
    return changed;
}

// ---------------------------------------------------------------------------
// Status pills
// ---------------------------------------------------------------------------
float StatusPillWidth(bool live) {
    return S(10) + S(8) + S(8) + textSize(F().header, live ? "LIVE" : "STOPPED").x + S(12);
}

void StatusPill(bool live) {
    const char* label = live ? "LIVE" : "STOPPED";
    const float w = StatusPillWidth(live), h = S(28);
    const ImVec2 p = ImGui::GetCursorScreenPos();
    ImGui::Dummy(ImVec2(w, h));
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 q(p.x + w, p.y + h);
    const uint32_t c = live ? kSafe : kMuted;
    dl->AddRectFilled(p, q, Col(live ? kSafe : kFrame, live ? 0.12f : 1.f), h * 0.5f);
    dl->AddRect(p, q, Col(live ? kSafe : kBorder, live ? 0.4f : 1.f), h * 0.5f, 0, 1.f);
    const ImVec2 dc(p.x + S(10) + S(4), p.y + h * 0.5f);
    if (live) {
        const float ph = (float)std::fmod(ImGui::GetTime(), 1.6) / 1.6f; // expanding halo
        dl->AddCircleFilled(dc, S(4) + ph * S(5), Col(kSafe, 0.35f * (1.f - ph)), 0);
        const float pulse = 0.75f + 0.25f * std::sin((float)ImGui::GetTime() * 4.f);
        dl->AddCircleFilled(dc, S(4), Col(kSafe, pulse), 0);
    } else {
        dl->AddCircleFilled(dc, S(4), Col(kMuted), 0);
    }
    const ImVec2 ts = textSize(F().header, label);
    text(dl, F().header, ImVec2(p.x + S(26), p.y + (h - ts.y) * 0.5f), Col(c), label);
}

float TelemetryPillWidth(const char* label, const char* value) {
    return S(10) + textSize(F().header, label).x + S(7) + textSize(F().mono, value).x + S(10);
}

bool TelemetryPill(const char* id, const char* label, const char* value, ImU32 valueColor, bool clickable) {
    const float w = TelemetryPillWidth(label, value), h = S(28);
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const bool pressed = ImGui::InvisibleButton(id, ImVec2(w, h));
    const bool hov = clickable && ImGui::IsItemHovered();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 q(p.x + w, p.y + h);
    dl->AddRectFilled(p, q, Col(hov ? kFrameHover : kCard), S(7));
    dl->AddRect(p, q, Col(kBorder), S(7), 0, 1.f);
    const ImVec2 ls = textSize(F().header, label);
    text(dl, F().header, ImVec2(p.x + S(10), p.y + (h - ls.y) * 0.5f), Col(kMuted), label);
    const ImVec2 vs = textSize(F().mono, value);
    text(dl, F().mono, ImVec2(p.x + S(10) + ls.x + S(7), p.y + (h - vs.y) * 0.5f), valueColor ? valueColor : Col(kText),
         value);
    return pressed && clickable;
}

float ChipWidth(const char* t) { return textSize(F().header, t).x + S(14); }

void Chip(const char* t, ImU32 color) {
    ImFont* f = F().header;
    const ImVec2 ts = textSize(f, t);
    const ImVec2 sz(ts.x + S(14), ts.y + S(6));
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const float y = p.y + std::max(0.f, (ImGui::GetTextLineHeight() - sz.y) * 0.5f);
    ImGui::Dummy(ImVec2(sz.x, std::max(sz.y, ImGui::GetTextLineHeight())));
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec4 c = ImGui::ColorConvertU32ToFloat4(color);
    dl->AddRectFilled(ImVec2(p.x, y), ImVec2(p.x + sz.x, y + sz.y), ImGui::GetColorU32(ImVec4(c.x, c.y, c.z, 0.14f)),
                      sz.y * 0.5f);
    text(dl, f, ImVec2(p.x + S(7), y + S(3)), color, t);
}

// ---------------------------------------------------------------------------
// Meters
// ---------------------------------------------------------------------------
float MeterFrac(float db) {
    // IEC 60268-18 style: more resolution near the top.
    float pct;
    if (db < -70.f) pct = 0.f;
    else if (db < -60.f) pct = (db + 70.f) * 0.25f;
    else if (db < -50.f) pct = 2.5f + (db + 60.f) * 0.5f;
    else if (db < -40.f) pct = 7.5f + (db + 50.f) * 0.75f;
    else if (db < -30.f) pct = 15.f + (db + 40.f) * 1.5f;
    else if (db < -20.f) pct = 30.f + (db + 30.f) * 2.f;
    else if (db < 0.f) pct = 50.f + (db + 20.f) * 2.5f;
    else pct = 100.f;
    // Re-map so -60 dB sits at the left edge.
    return std::clamp((pct - 2.5f) / 97.5f, 0.f, 1.f);
}

static uint32_t zoneColor(float db) { return db > -3.f ? kClip : db > -12.f ? kWarm : kSafe; }

static void drawTicks(ImDrawList* dl, float x0, float w, float y, const float* dbs, const char* const* labels, int n,
                      bool linear18) {
    ImFont* f = F().monoSmall;
    for (int i = 0; i < n; ++i) {
        const float frac = linear18 ? 1.f + dbs[i] / 18.f : MeterFrac(dbs[i]);
        const float x = std::floor(x0 + frac * w);
        dl->AddRectFilled(ImVec2(x, y), ImVec2(x + 1.f, y + S(3)), Col(kMuted, 0.6f));
        const ImVec2 ts = textSize(f, labels[i]);
        float tx = x - ts.x * 0.5f;
        tx = std::clamp(tx, x0, x0 + w - ts.x);
        text(dl, f, ImVec2(tx, y + S(4)), Col(kMuted), labels[i]);
    }
}

bool PeakMeter(const char* label, float db, float holdDb, bool clipped) {
    ImGui::PushID(label);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const float w = ImGui::GetContentRegionAvail().x;
    const float lineH = ImGui::GetTextLineHeight();
    const float rowH = std::max(lineH, S(20));
    const float barH = S(16), tickH = S(4) + F().monoSmall->FontSize;
    const float total = rowH + S(6) + barH + tickH;

    // Row: label, CLIP latch, readout.
    const char* le = textEnd(label);
    const ImVec2 ls = textSize(F().semibold, label, le);
    text(dl, F().semibold, ImVec2(p.x, p.y + (rowH - ls.y) * 0.5f), Col(kText), label, le);
    char buf[24];
    if (db <= -60.f) std::snprintf(buf, sizeof buf, " -inf dB");
    else std::snprintf(buf, sizeof buf, "%5.1f dB", (double)db);
    const ImVec2 rs = textSize(F().mono, buf);
    const float readW = textSize(F().mono, "-00.0 dB").x;
    text(dl, F().mono, ImVec2(p.x + w - rs.x, p.y + (rowH - rs.y) * 0.5f), Col(db > -3.f ? kClip : kText), buf);

    const ImVec2 cs = textSize(F().header, "CLIP");
    const ImVec2 bsz(cs.x + S(14), S(20));
    const ImVec2 bp(p.x + w - readW - S(10) - bsz.x, p.y + (rowH - bsz.y) * 0.5f);
    ImGui::SetCursorScreenPos(bp);
    const bool clicked = ImGui::InvisibleButton("##clip", bsz);
    const bool bh = ImGui::IsItemHovered();
    if (clipped) {
        dl->AddRectFilled(bp, ImVec2(bp.x + bsz.x, bp.y + bsz.y), Col(kClip, bh ? 0.85f : 1.f), S(5));
        text(dl, F().header, ImVec2(bp.x + S(7), bp.y + (bsz.y - cs.y) * 0.5f), Col(0xFFFFFF), "CLIP");
        Tooltip("The signal hit full scale. Click to reset.");
    } else {
        dl->AddRect(bp, ImVec2(bp.x + bsz.x, bp.y + bsz.y), Col(kBorder), S(5), 0, 1.f);
        text(dl, F().header, ImVec2(bp.x + S(7), bp.y + (bsz.y - cs.y) * 0.5f), Col(kMuted, 0.6f), "CLIP");
    }

    // Segmented bar.
    const float by = std::floor(p.y + rowH + S(6));
    const float bx = std::floor(p.x);
    dl->AddRectFilled(ImVec2(bx, by), ImVec2(bx + w, by + barH), Col(kWell), S(3));
    const float level = MeterFrac(db);
    const float seg = std::max(2.f, std::floor(S(3))), gap = std::max(1.f, std::floor(S(1.5f)));
    const float inset = S(2);
    const float iw = w - 2 * inset;
    const int n = std::max(1, (int)((iw + gap) / (seg + gap)));
    const float step = (iw + gap) / (float)n;
    const float fWarm = MeterFrac(-12.f), fClip = MeterFrac(-3.f);
    for (int i = 0; i < n; ++i) {
        const float sx = std::floor(bx + inset + i * step);
        const float ex = std::floor(bx + inset + i * step + step - gap);
        const float c = (i + 0.5f) / (float)n;
        const uint32_t zc = c >= fClip ? kClip : c >= fWarm ? kWarm : kSafe;
        const bool lit = c <= level;
        dl->AddRectFilled(ImVec2(sx, by + inset), ImVec2(std::max(ex, sx + 1.f), by + barH - inset),
                          Col(zc, lit ? 1.f : 0.10f));
    }
    if (holdDb > -60.f) {
        const float hx = std::floor(bx + inset + MeterFrac(holdDb) * iw);
        dl->AddRectFilled(ImVec2(hx - 1.f, by + 1.f), ImVec2(hx + 1.f, by + barH - 1.f), Col(zoneColor(holdDb)));
    }

    static const float kDbs[] = {-48.f, -24.f, -12.f, -6.f, -3.f, 0.f};
    static const char* const kLabels[] = {"-48", "-24", "-12", "-6", "-3", "0"};
    drawTicks(dl, bx + inset, iw, by + barH + S(2), kDbs, kLabels, 6, false);

    ImGui::SetCursorScreenPos(p);
    ImGui::Dummy(ImVec2(w, total));
    ImGui::PopID();
    return clicked;
}

void GainReductionBar(const char* label, float gr) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const float w = ImGui::GetContentRegionAvail().x;
    const float rowH = ImGui::GetTextLineHeight();
    const float barH = S(8), tickH = S(4) + F().monoSmall->FontSize;
    const char* le = textEnd(label);
    const ImVec2 ls = textSize(F().semibold, label, le);
    text(dl, F().semibold, p, Col(kText), label, le);
    char buf[24];
    std::snprintf(buf, sizeof buf, "%5.1f dB", (double)std::min(0.f, gr));
    const ImVec2 rs = textSize(F().mono, buf);
    text(dl, F().mono, ImVec2(p.x + w - rs.x, p.y + (rowH - rs.y) * 0.5f), Col(gr < -0.5f ? kGr : kText2), buf);
    (void)ls;

    const float by = std::floor(p.y + rowH + S(6)), bx = std::floor(p.x);
    dl->AddRectFilled(ImVec2(bx, by), ImVec2(bx + w, by + barH), Col(kFrameActive, 0.6f), barH * 0.5f);
    const float frac = std::clamp(-gr / 18.f, 0.f, 1.f);
    if (frac > 0.002f)
        dl->AddRectFilled(ImVec2(bx + w - frac * w, by), ImVec2(bx + w, by + barH), Col(kGr), barH * 0.5f);
    static const float kDbs[] = {-18.f, -12.f, -6.f, -3.f, 0.f};
    static const char* const kLabels[] = {"-18", "-12", "-6", "-3", "0"};
    drawTicks(dl, bx, w, by + barH + S(2), kDbs, kLabels, 5, true);
    ImGui::Dummy(ImVec2(w, rowH + S(6) + barH + tickH));
}

LevelHistory::LevelHistory() {
    std::fill(mic, mic + kSize, -90.f);
    std::fill(out, out + kSize, -90.f);
}

void LevelHistory::push(float micDb, float outDb, float dt) {
    constexpr float kStep = 1.f / 60.f;
    pendMic = std::max(pendMic, micDb);
    pendOut = std::max(pendOut, outDb);
    acc += dt;
    if (acc < kStep) return;
    int guard = 0;
    while (acc >= kStep && guard++ < 8) {
        mic[head] = pendMic;
        out[head] = pendOut;
        head = (head + 1) % kSize;
        acc -= kStep;
    }
    if (acc >= kStep) acc = 0.f; // long stall (window dragged): don't replay it
    pendMic = pendOut = -90.f;
}

void RollingLevelGraph(const LevelHistory& h, ImVec2 size) {
    const ImVec2 avail = ImGui::GetContentRegionAvail();
    if (size.x <= 0.f) size.x = avail.x;
    if (size.y <= 0.f) size.y = avail.y;
    size.y = std::max(size.y, S(60));
    const ImVec2 p = ImGui::GetCursorScreenPos();
    ImGui::Dummy(size);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 q(p.x + size.x, p.y + size.y);
    dl->AddRectFilled(p, q, Col(kWell), S(6));
    dl->AddRect(p, q, Col(kBorder), S(6), 0, 1.f);

    const float top = p.y + S(26), bot = q.y - S(6);
    const float x0 = p.x + S(1), x1 = q.x - S(34);
    auto yOf = [&](float db) { return bot - MeterFrac(db) * (bot - top); };

    static const float kGrid[] = {0.f, -6.f, -12.f, -24.f, -48.f};
    static const char* const kGridL[] = {"0", "-6", "-12", "-24", "-48"};
    for (int i = 0; i < 5; ++i) {
        const float y = std::floor(yOf(kGrid[i]));
        dl->AddLine(ImVec2(x0 + S(4), y), ImVec2(x1, y), Col(kBorder, i == 0 ? 1.f : 0.7f), 1.f);
        const ImVec2 ts = textSize(F().monoSmall, kGridL[i]);
        text(dl, F().monoSmall, ImVec2(q.x - S(8) - ts.x, y - ts.y * 0.5f), Col(kMuted), kGridL[i]);
    }

    ImFont* lf = F().header;
    float lx = p.x + S(12);
    const float ly = p.y + S(8);
    const struct { const char* name; ImU32 c; } leg[2] = {{"MIC", Col(kAccent)}, {"OUT", Col(kText, 0.75f)}};
    for (const auto& l : leg) {
        dl->AddCircleFilled(ImVec2(lx + S(4), ly + lf->FontSize * 0.5f), S(3.5f), l.c, 0);
        text(dl, lf, ImVec2(lx + S(12), ly), Col(kText2), l.name);
        lx += S(12) + textSize(lf, l.name).x + S(14);
    }

    constexpr int N = LevelHistory::kSize;
    ImVec2 pm[N], po[N];
    for (int i = 0; i < N; ++i) {
        const int k = (h.head + i) % N;
        const float x = x0 + (x1 - x0) * (float)i / (float)(N - 1);
        pm[i] = ImVec2(x, yOf(h.mic[k]));
        po[i] = ImVec2(x, yOf(h.out[k]));
    }
    dl->PushClipRect(ImVec2(x0, top - S(2)), ImVec2(x1 + 1.f, bot + 1.f), true);
    const ImDrawListFlags saved = dl->Flags;
    dl->Flags &= ~ImDrawListFlags_AntiAliasedFill; // seamless adjacent quads
    const ImU32 fill = Col(kAccent, 0.13f);
    for (int i = 0; i + 1 < N; ++i)
        dl->AddQuadFilled(pm[i], pm[i + 1], ImVec2(pm[i + 1].x, bot), ImVec2(pm[i].x, bot), fill);
    dl->Flags = saved;
    dl->AddPolyline(po, N, Col(kText, 0.75f), 0, S(1.25f));
    dl->AddPolyline(pm, N, Col(kAccent), 0, S(1.75f));
    dl->PopClipRect();
}

// ---------------------------------------------------------------------------
// Pitch
// ---------------------------------------------------------------------------
void PitchHistory::push(float m, float dt) {
    constexpr float kStep = 1.f / 60.f;
    if (m > 0.f) pend = m; // newest voiced estimate in the step
    acc += dt;
    if (acc < kStep) return;
    int guard = 0;
    while (acc >= kStep && guard++ < 8) {
        midi[head] = pend;
        head = (head + 1) % kSize;
        acc -= kStep;
    }
    if (acc >= kStep) acc = 0.f;
    pend = 0.f;
}

namespace {

const char* const kNoteNames[12] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
bool isBlackKey(int midi) {
    const int i = ((midi % 12) + 12) % 12;
    return i == 1 || i == 3 || i == 6 || i == 8 || i == 10;
}
void noteLabel(int midi, char* buf, size_t n) {
    std::snprintf(buf, n, "%s%d", kNoteNames[((midi % 12) + 12) % 12], (int)std::floor(midi / 12.0) - 1);
}
// Tuning colour: green when locked on a note, amber when close, violet between notes.
uint32_t tuneColor(float cents) {
    const float a = std::fabs(cents);
    return a <= 15.f ? kSafe : a <= 30.f ? kWarm : kPitch;
}
float centsOf(float midi) { return (midi - std::round(midi)) * 100.f; }

} // namespace

void PitchTuner(const PitchReadout& r, float width) {
    const float h = S(30);
    const ImVec2 p = ImGui::GetCursorScreenPos();
    ImGui::Dummy(ImVec2(width, h));
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImFont* tf = F().title;
    ImFont* mf = F().mono;
    const float noteW = textSize(tf, "C#4").x + S(4);
    const float centsW = textSize(mf, "+50").x + textSize(F().body, "\xC2\xA2").x + S(2);
    const float barX0 = p.x + noteW + S(12), barX1 = p.x + width - centsW - S(12);
    const float cy = std::floor(p.y + h * 0.5f);
    const bool hasNote = r.running && r.midi > 0.f && r.alpha > 0.01f;
    const float a = r.voiced ? 1.f : r.alpha * 0.55f;

    // Note name.
    char nb[8] = "--";
    float cents = 0.f;
    if (hasNote) {
        noteLabel((int)std::lround(r.midi), nb, sizeof nb);
        cents = centsOf(r.midi);
    }
    const ImVec2 ns = textSize(tf, nb);
    text(dl, tf, ImVec2(p.x + noteW - ns.x, cy - ns.y * 0.5f), hasNote ? Col(kText, a) : Col(kMuted), nb);

    // Needle track: -50..+50 cents with an in-tune zone.
    if (barX1 - barX0 > S(30)) {
        auto xOf = [&](float c) { return barX0 + (std::clamp(c, -50.f, 50.f) + 50.f) / 100.f * (barX1 - barX0); };
        dl->AddRectFilled(ImVec2(barX0, cy - S(2)), ImVec2(barX1, cy + S(2)), Col(kFrameActive), S(2));
        dl->AddRectFilled(ImVec2(xOf(-15.f), cy - S(2)), ImVec2(xOf(15.f), cy + S(2)), Col(kSafe, 0.35f), S(2));
        for (int c = -50; c <= 50; c += 25) {
            const float x = std::floor(xOf((float)c));
            const float th = c == 0 ? S(9) : S(5);
            dl->AddRectFilled(ImVec2(x, cy - th), ImVec2(x + 1.f, cy + th), Col(c == 0 ? kText2 : kMuted, c == 0 ? 1.f : 0.6f));
        }
        const float shown = animate(ImGui::GetID("##needle"), hasNote ? cents : 0.f, 18.f);
        if (hasNote) {
            const float x = xOf(shown);
            const ImU32 c = Col(tuneColor(cents), a);
            dl->AddRectFilled(ImVec2(x - S(2), cy - S(9)), ImVec2(x + S(2), cy + S(9)), c, S(2));
        }
        // flat / sharp hints under the ends
        ImFont* sf = F().monoSmall;
        text(dl, sf, ImVec2(barX0, cy + S(5)), Col(kMuted, 0.7f), "flat");
        const ImVec2 ss = textSize(sf, "sharp");
        text(dl, sf, ImVec2(barX1 - ss.x, cy + S(5)), Col(kMuted, 0.7f), "sharp");
    }

    // Cents.
    if (hasNote) {
        char cb[16];
        std::snprintf(cb, sizeof cb, "%+d\xC2\xA2", (int)std::lround(cents));
        const ImVec2 cs = textSize(mf, cb);
        text(dl, mf, ImVec2(p.x + width - cs.x, cy - cs.y * 0.5f), Col(tuneColor(cents), a), cb);
    }
}

void PitchGraph(const PitchHistory& h, ImVec2 size, const PitchReadout& r) {
    const ImVec2 avail = ImGui::GetContentRegionAvail();
    if (size.x <= 0.f) size.x = avail.x;
    if (size.y <= 0.f) size.y = avail.y;
    size.y = std::max(size.y, S(80));
    const ImVec2 p = ImGui::GetCursorScreenPos();
    ImGui::PushID("pitchgraph");
    ImGui::Dummy(size);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 q(p.x + size.x, p.y + size.y);
    dl->AddRectFilled(p, q, Col(kWell), S(6));
    dl->AddRect(p, q, Col(kBorder), S(6), 0, 1.f);

    ImFont* sf = F().monoSmall;
    const float gutter = S(36);
    const float x0 = p.x + gutter, x1 = q.x - S(10);
    const float top = p.y + S(8), bot = q.y - S(8) - sf->FontSize - S(4);
    constexpr int N = PitchHistory::kSize;

    // Range: follow what was sung recently (at least an octave), eased.
    float pmin = 1e9f, pmax = -1e9f;
    bool any = false;
    for (int i = 0; i < N; ++i) {
        const float m = h.midi[i];
        if (m > 0.f) { pmin = std::min(pmin, m); pmax = std::max(pmax, m); any = true; }
    }
    ImGuiStorage* st = ImGui::GetStateStorage();
    float* lo = st->GetFloatRef(ImGui::GetID("##lo"), 52.5f); // ~E3..F#4 before anything is sung
    float* span = st->GetFloatRef(ImGui::GetID("##span"), 14.f);
    if (any) {
        const float tSpan = std::clamp(pmax - pmin + 4.f, 12.f, 36.f);
        const float tLo = (pmin + pmax) * 0.5f - tSpan * 0.5f;
        const float k = 1.f - std::exp(-2.5f * ImGui::GetIO().DeltaTime);
        *lo += (tLo - *lo) * k;
        *span += (tSpan - *span) * k;
    }
    auto yP = [&](float m) { return bot - (m - *lo) / *span * (bot - top); };
    const float rowH = (bot - top) / *span;
    const int cur = r.voiced ? (int)std::lround(r.midi) : -1000;

    // Piano-roll rows.
    dl->PushClipRect(ImVec2(p.x + 1.f, top), ImVec2(q.x - 1.f, bot), true);
    const int nLo = (int)std::floor(*lo) - 1, nHi = (int)std::ceil(*lo + *span) + 1;
    const bool labelAll = rowH >= sf->FontSize + 1.f;       // every white key
    const bool labelSome = 2.f * rowH >= sf->FontSize + 1.f; // C, E, G (>= 2 rows apart)
    for (int n = nLo; n <= nHi; ++n) {
        const float ya = yP((float)n + 0.5f), yb = yP((float)n - 0.5f);
        if (n == cur) dl->AddRectFilled(ImVec2(p.x + 1.f, ya), ImVec2(q.x - 1.f, yb), Col(kPitch, 0.14f));
        else if (isBlackKey(n)) dl->AddRectFilled(ImVec2(x0, ya), ImVec2(x1, yb), Col(0x000000, 0.22f));
        const int idx = ((n % 12) + 12) % 12;
        if (idx == 0 || idx == 5) // octave / E-F boundary lines like a keyboard
            dl->AddLine(ImVec2(x0, std::floor(yb)), ImVec2(x1, std::floor(yb)), Col(kBorder, idx == 0 ? 1.f : 0.5f), 1.f);
        const bool some = idx == 0 || idx == 4 || idx == 7;
        const bool nearCur = cur > -1000 && n != cur && std::abs(n - cur) * rowH < sf->FontSize + 1.f;
        if (n == cur || (!nearCur && (idx == 0 || (labelAll && !isBlackKey(n)) || (labelSome && some)))) {
            char lb[8];
            noteLabel(n, lb, sizeof lb);
            const ImVec2 ts = textSize(sf, lb);
            const float yc = (ya + yb) * 0.5f - ts.y * 0.5f;
            const ImU32 c = n == cur ? Col(kText) : idx == 0 ? Col(kText2) : Col(kMuted, 0.8f);
            text(dl, sf, ImVec2(x0 - S(6) - ts.x, yc), c, lb);
        }
    }

    // One-second grid.
    for (int s = 1; s * 60 < N; ++s) {
        const float x = std::floor(x1 - (x1 - x0) * (float)(s * 60) / (float)(N - 1));
        dl->AddLine(ImVec2(x, top), ImVec2(x, bot), Col(kBorder, 0.45f), 1.f);
    }
    dl->PopClipRect();
    for (int s = 0; s * 60 < N; s += 2) {
        const float x = x1 - (x1 - x0) * (float)(s * 60) / (float)(N - 1);
        char lb[8];
        if (s == 0) std::snprintf(lb, sizeof lb, "now");
        else std::snprintf(lb, sizeof lb, "-%ds", s);
        const ImVec2 ts = textSize(sf, lb);
        text(dl, sf, ImVec2(std::clamp(x - ts.x * 0.5f, x0, x1 - ts.x), bot + S(4)), Col(kMuted), lb);
    }

    // Trace, coloured per segment by tuning accuracy; breaks on silence and leaps.
    dl->PushClipRect(ImVec2(x0, top), ImVec2(x1 + S(6), bot), true);
    float prevM = 0.f;
    ImVec2 prevP{};
    ImVec2 last{};
    bool lastSet = false;
    for (int i = 0; i < N; ++i) {
        const float m = h.midi[(h.head + i) % N];
        const ImVec2 pt(x0 + (x1 - x0) * (float)i / (float)(N - 1), yP(m));
        if (m > 0.f) {
            if (prevM > 0.f && std::fabs(m - prevM) <= 7.f)
                dl->AddLine(prevP, pt, Col(tuneColor(centsOf(m))), S(2.5f));
            else
                dl->AddCircleFilled(pt, S(1.4f), Col(tuneColor(centsOf(m))), 0);
            last = pt;
            lastSet = true;
        } else {
            lastSet = false;
        }
        prevM = m;
        prevP = pt;
    }
    if (r.voiced && lastSet) { // playhead at "now"
        const ImU32 c = Col(tuneColor(centsOf(r.midi)));
        dl->AddCircleFilled(last, S(7), (c & 0x00FFFFFF) | 0x40000000, 0);
        dl->AddCircleFilled(last, S(4), c, 0);
    }
    dl->PopClipRect();

    if (!any || !r.running) {
        const char* msg = r.running ? "Sing or hum to see your pitch" : "Press Start to track your pitch";
        const ImVec2 ts = textSize(F().body, msg);
        text(dl, F().body, ImVec2((x0 + x1 - ts.x) * 0.5f, (top + bot - ts.y) * 0.5f), Col(kText2), msg);
    }
    ImGui::PopID();
}

// ---------------------------------------------------------------------------
// Signal flow
// ---------------------------------------------------------------------------
void FlowNode(const char* name, const char* value, bool active, ImU32 activeColor, ImVec2 size) {
    const ImVec2 p = ImGui::GetCursorScreenPos();
    ImGui::Dummy(size);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 q(p.x + size.x, p.y + size.y);
    const ImVec4 ac = ImGui::ColorConvertU32ToFloat4(activeColor);
    dl->AddRectFilled(p, q, Col(kFrame), S(8));
    if (active) dl->AddRectFilled(p, q, ImGui::GetColorU32(ImVec4(ac.x, ac.y, ac.z, 0.07f)), S(8));
    dl->AddRect(p, q, active ? ImGui::GetColorU32(ImVec4(ac.x, ac.y, ac.z, 0.55f)) : Col(kBorder), S(8), 0, 1.f);

    char buf[32];
    upper(buf, sizeof buf, name);
    ImFont* hf = F().header;
    const float pad = S(10);
    dl->PushClipRect(p, q, true);
    text(dl, hf, ImVec2(p.x + pad, p.y + pad), Col(active ? kText : kText2), buf);
    dl->AddCircleFilled(ImVec2(q.x - pad - S(3), p.y + pad + hf->FontSize * 0.5f), S(3.5f),
                        active ? activeColor : Col(kMuted, 0.5f), 0);
    ImFont* mf = F().mono;
    text(dl, mf, ImVec2(p.x + pad, q.y - pad - mf->FontSize), active ? activeColor : Col(kMuted), value);
    dl->PopClipRect();
}

void FlowArrow(ImVec2 size) {
    const ImVec2 p = ImGui::GetCursorScreenPos();
    ImGui::Dummy(size);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float cx = p.x + size.x * 0.5f, cy = p.y + size.y * 0.5f, a = S(4);
    dl->AddLine(ImVec2(p.x + S(1), cy), ImVec2(p.x + size.x - S(2), cy), Col(kBorder), 1.f);
    dl->AddLine(ImVec2(cx - a * 0.5f, cy - a), ImVec2(cx + a * 0.5f, cy), Col(kMuted), S(1.5f));
    dl->AddLine(ImVec2(cx + a * 0.5f, cy), ImVec2(cx - a * 0.5f, cy + a), Col(kMuted), S(1.5f));
}

// ---------------------------------------------------------------------------
// EQ curve
// ---------------------------------------------------------------------------
namespace {

using cfloat = std::complex<float>;

struct Stage {
    dsp::Biquad a, b; // b used by 4th-order HPF / unused otherwise
    int kind = 0;     // 0 single, 1 cascade, 2 dynamic band
    float liveG = 1.f, ghostG = 1.f;
};

cfloat response(const dsp::Biquad& q, cfloat z1, cfloat z2) {
    return (q.b0 + q.b1 * z1 + q.b2 * z2) / (1.f + q.a1 * z1 + q.a2 * z2);
}

int buildStages(const EqCurveParams& p, Stage* st) {
    const float sr = p.sampleRate > 1000.f ? p.sampleRate : 48000.f;
    int n = 0;
    for (int i = 0; i < p.bandCount && i < 6; ++i) {
        const EqBand& b = p.bands[i];
        Stage& s = st[n++];
        s = Stage{};
        switch (b.type) {
        case EqBand::HighPass2: s.a.setHighPass(sr, b.hz, b.q); break;
        case EqBand::HighPass4:
            s.a.setHighPass(sr, b.hz, 0.54119610f);
            s.b.setHighPass(sr, b.hz, 1.30656296f);
            s.kind = 1;
            break;
        case EqBand::LowShelf: s.a.setLowShelf(sr, b.hz, b.db); break;
        case EqBand::HighShelf: s.a.setHighShelf(sr, b.hz, b.db); break;
        case EqBand::Peak: s.a.setPeak(sr, b.hz, b.q, b.db); break;
        case EqBand::Dynamic:
            s.a.setBandPass(sr, std::min(b.hz, 0.45f * sr), b.q);
            s.kind = 2;
            s.liveG = dsp::dbToLin(-b.liveCutDb);
            s.ghostG = dsp::dbToLin(-b.maxCutDb);
            break;
        }
    }
    return n;
}

// dB response of all stages at f; `ghost` evaluates dynamic bands at full cut.
float evalDb(const Stage* st, int n, float f, float sr, bool ghost) {
    const float w = 2.f * dsp::kPi * std::min(f, 0.499f * sr) / sr;
    const cfloat z1 = std::polar(1.f, -w), z2 = std::polar(1.f, -2.f * w);
    cfloat h(1.f, 0.f);
    for (int i = 0; i < n; ++i) {
        const Stage& s = st[i];
        if (s.kind == 2) h *= 1.f + ((ghost ? s.ghostG : s.liveG) - 1.f) * response(s.a, z1, z2);
        else if (s.kind == 1) h *= response(s.a, z1, z2) * response(s.b, z1, z2);
        else h *= response(s.a, z1, z2);
    }
    return 20.f * std::log10(std::max(std::abs(h), 1e-6f));
}

int s_eqDrag = -1;
ImGuiID s_eqDragOwner = 0;

} // namespace

bool EqCurvePlot(const char* id, const EqCurveParams& p, ImVec2 size) {
    const ImVec2 avail = ImGui::GetContentRegionAvail();
    if (size.x <= 0.f) size.x = avail.x;
    if (size.y <= 0.f) size.y = S(180);
    const ImVec2 o = ImGui::GetCursorScreenPos();
    ImGui::InvisibleButton(id, size);
    const ImGuiID iid = ImGui::GetItemID();
    const bool hovered = ImGui::IsItemHovered(), active = ImGui::IsItemActive();
    ImGuiIO& io = ImGui::GetIO();
    ImDrawList* dl = ImGui::GetWindowDrawList();

    const ImVec2 q(o.x + size.x, o.y + size.y);
    dl->AddRectFilled(o, q, Col(kWell), S(6));
    dl->AddRect(o, q, Col(kBorder), S(6), 0, 1.f);

    const float L = o.x + S(34), R = q.x - S(12), T = o.y + S(10), B = q.y - S(22);
    const float range = p.dbRange > 0.f ? p.dbRange : 18.f;
    const float sr = p.sampleRate > 1000.f ? p.sampleRate : 48000.f;
    auto xOf = [&](float f) { return L + std::log(f / 20.f) / std::log(1000.f) * (R - L); };
    auto fOf = [&](float x) { return 20.f * std::pow(1000.f, std::clamp((x - L) / (R - L), 0.f, 1.f)); };
    auto yOf = [&](float db) { return (T + B) * 0.5f - std::clamp(db, -range, range) / range * (B - T) * 0.5f; };
    auto dbOf = [&](float y) { return ((T + B) * 0.5f - y) / ((B - T) * 0.5f) * range; };

    // Grid.
    static const float kF[] = {20, 50, 100, 200, 500, 1000, 2000, 5000, 10000, 20000};
    static const char* const kFL[] = {"20", "50", "100", "200", "500", "1k", "2k", "5k", "10k", "20k"};
    ImFont* sf = F().monoSmall;
    for (int i = 0; i < 10; ++i) {
        const float x = std::floor(xOf(kF[i]));
        dl->AddLine(ImVec2(x, T), ImVec2(x, B), Col(kBorder, 0.7f), 1.f);
        const ImVec2 ts = textSize(sf, kFL[i]);
        text(dl, sf, ImVec2(std::clamp(x - ts.x * 0.5f, L, R - ts.x), B + S(5)), Col(kMuted), kFL[i]);
    }
    static const float kD[] = {12.f, 6.f, 0.f, -6.f, -12.f};
    static const char* const kDL[] = {"+12", "+6", "0", "-6", "-12"};
    for (int i = 0; i < 5; ++i) {
        if (std::fabs(kD[i]) > range) continue;
        const float y = std::floor(yOf(kD[i]));
        dl->AddLine(ImVec2(L, y), ImVec2(R, y), Col(kD[i] == 0.f ? kFrameActive : kBorder, kD[i] == 0.f ? 1.f : 0.7f), 1.f);
        const ImVec2 ts = textSize(sf, kDL[i]);
        text(dl, sf, ImVec2(L - S(8) - ts.x, y - ts.y * 0.5f), Col(kMuted), kDL[i]);
    }

    Stage st[6];
    const int ns = buildStages(p, st);
    bool hasDyn = false;
    for (int i = 0; i < ns; ++i) hasDyn |= st[i].kind == 2 && st[i].ghostG < 0.999f;

    constexpr int N = 160;
    ImVec2 live[N], ghost[N];
    const float y0 = yOf(0.f);
    for (int i = 0; i < N; ++i) {
        const float x = L + (R - L) * (float)i / (float)(N - 1);
        const float f = fOf(x);
        live[i] = ImVec2(x, yOf(evalDb(st, ns, f, sr, false)));
        if (hasDyn) ghost[i] = ImVec2(x, yOf(evalDb(st, ns, f, sr, true)));
    }
    dl->PushClipRect(ImVec2(L, T - 1.f), ImVec2(R + 1.f, B + 1.f), true);
    const ImDrawListFlags saved = dl->Flags;
    dl->Flags &= ~ImDrawListFlags_AntiAliasedFill;
    const ImU32 fill = Col(kAccent, 0.12f);
    for (int i = 0; i + 1 < N; ++i)
        dl->AddQuadFilled(live[i], live[i + 1], ImVec2(live[i + 1].x, y0), ImVec2(live[i].x, y0), fill);
    dl->Flags = saved;
    if (hasDyn) dl->AddPolyline(ghost, N, Col(kGr, 0.45f), 0, S(1.f));
    dl->AddPolyline(live, N, Col(kAccent), 0, S(2.f));
    dl->PopClipRect();

    if (ns == 0 && p.emptyNote) {
        const ImVec2 ts = textSize(F().body, p.emptyNote);
        text(dl, F().body, ImVec2((L + R - ts.x) * 0.5f, (T + B) * 0.5f - ts.y - S(6)), Col(kMuted), p.emptyNote);
    }

    // Handles.
    ImVec2 hp[6];
    const int nh = std::min(p.handleCount, 6);
    int hoverHandle = -1;
    for (int k = 0; k < nh; ++k) {
        const EqHandle& eh = p.handles[k];
        const float hz = eh.hz ? eh.hz->load(std::memory_order_relaxed) : eh.fixedHz;
        const float db = eh.db ? eh.db->load(std::memory_order_relaxed) : evalDb(st, ns, hz, sr, false);
        hp[k] = ImVec2(xOf(std::clamp(hz, 20.f, 20000.f)), yOf(db));
        if (hovered && s_eqDrag < 0) {
            const float dx = io.MousePos.x - hp[k].x, dy = io.MousePos.y - hp[k].y;
            if (dx * dx + dy * dy < S(12) * S(12)) hoverHandle = k;
        }
    }
    if (ImGui::IsItemActivated()) {
        s_eqDrag = hoverHandle;
        s_eqDragOwner = iid;
    }
    if (!active && s_eqDragOwner == iid) { s_eqDrag = -1; s_eqDragOwner = 0; }

    bool changed = false;
    const int dragging = (active && s_eqDragOwner == iid) ? s_eqDrag : -1;
    if (dragging >= 0) {
        const EqHandle& eh = p.handles[dragging];
        if (eh.hz) {
            const float f = std::clamp(fOf(io.MousePos.x), eh.hzMin, eh.hzMax);
            if (f != eh.hz->load(std::memory_order_relaxed)) { eh.hz->store(f, std::memory_order_relaxed); changed = true; }
        }
        if (eh.db) {
            const float d = std::clamp(dbOf(io.MousePos.y), eh.dbMin, eh.dbMax);
            if (d != eh.db->load(std::memory_order_relaxed)) { eh.db->store(d, std::memory_order_relaxed); changed = true; }
        }
    }
    for (int k = 0; k < nh; ++k) {
        const EqHandle& eh = p.handles[k];
        const bool hot = k == hoverHandle || k == dragging;
        const ImU32 c = eh.color ? eh.color : Col(kAccent);
        const ImVec2 c0(std::clamp(hp[k].x, L, R), std::clamp(hp[k].y, T, B));
        if (hot) dl->AddCircleFilled(c0, S(11), (c & 0x00FFFFFF) | 0x33000000, 0);
        dl->AddCircleFilled(c0, S(hot ? 6.5f : 5.5f), c, 0);
        dl->AddCircle(c0, S(hot ? 6.5f : 5.5f), Col(0x0B0D12), 0, S(1.5f));
        if (hot) {
            char buf[48];
            const float hz = eh.hz ? eh.hz->load(std::memory_order_relaxed) : eh.fixedHz;
            if (eh.db)
                std::snprintf(buf, sizeof buf, "%s %.0f Hz %+.1f dB", eh.name, (double)hz,
                              (double)eh.db->load(std::memory_order_relaxed));
            else std::snprintf(buf, sizeof buf, "%s %.0f Hz", eh.name, (double)hz);
            const ImVec2 ts = textSize(sf, buf);
            const float tx = std::clamp(c0.x - ts.x * 0.5f, L, R - ts.x);
            const float ty = c0.y - S(14) - ts.y < T ? c0.y + S(12) : c0.y - S(14) - ts.y;
            dl->AddRectFilled(ImVec2(tx - S(5), ty - S(2)), ImVec2(tx + ts.x + S(5), ty + ts.y + S(2)), Col(kCard, 0.92f), S(4));
            text(dl, sf, ImVec2(tx, ty), Col(kText), buf);
        }
    }

    // Crosshair readout.
    if (hovered && dragging < 0 && hoverHandle < 0 && io.MousePos.x >= L && io.MousePos.x <= R) {
        const float f = fOf(io.MousePos.x);
        const float db = evalDb(st, ns, f, sr, false);
        dl->AddLine(ImVec2(io.MousePos.x, T), ImVec2(io.MousePos.x, B), Col(kText2, 0.35f), 1.f);
        dl->AddCircleFilled(ImVec2(io.MousePos.x, yOf(db)), S(3), Col(kAccent), 0);
        char buf[40];
        if (f >= 1000.f) std::snprintf(buf, sizeof buf, "%.2f kHz  %+.1f dB", (double)(f / 1000.f), (double)db);
        else std::snprintf(buf, sizeof buf, "%.0f Hz  %+.1f dB", (double)f, (double)db);
        const ImVec2 ts = textSize(sf, buf);
        text(dl, sf, ImVec2(R - ts.x - S(4), T + S(4)), Col(kText2), buf);
    }
    if (hoverHandle >= 0 || dragging >= 0) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    return changed;
}

// ---------------------------------------------------------------------------
// Layout helpers
// ---------------------------------------------------------------------------
void KeyValue(const char* key, const char* value, bool mono, ImU32 valueColor) {
    const float startX = ImGui::GetCursorPosX();
    const float avail = ImGui::GetContentRegionAvail().x;
    ImGui::PushStyleColor(ImGuiCol_Text, Rgbv(kText2));
    ImGui::TextUnformatted(key);
    ImGui::PopStyleColor();
    const float kw = ImGui::GetItemRectSize().x;
    ImFont* f = mono ? F().mono : F().body;
    const float vw = textSize(f, value).x;
    if (kw + S(12) + vw <= avail) ImGui::SameLine(startX + avail - vw);
    else ImGui::SetCursorPosX(startX + std::max(0.f, avail - vw));
    ImGui::PushFont(f);
    ImGui::PushStyleColor(ImGuiCol_Text, valueColor ? ImGui::ColorConvertU32ToFloat4(valueColor) : Rgbv(kText));
    ImGui::TextUnformatted(value);
    ImGui::PopStyleColor();
    ImGui::PopFont();
}

void FormLabel(const char* label, float labelWidth) {
    const float x = ImGui::GetCursorPosX();
    ImGui::AlignTextToFramePadding();
    ImGui::PushStyleColor(ImGuiCol_Text, Rgbv(kText2));
    ImGui::TextUnformatted(label);
    ImGui::PopStyleColor();
    ImGui::SameLine(x + std::max(labelWidth, ImGui::GetItemRectSize().x + S(12)));
    ImGui::SetNextItemWidth(-FLT_MIN);
}

} // namespace widgets
