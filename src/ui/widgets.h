// Custom ImDrawList audio widgets. No heap allocation in any draw path: all
// scratch data lives on the stack or in fixed-size members.
#pragma once
#include <atomic>

#include "imgui.h"

namespace widgets {

// ---- cards -------------------------------------------------------------------
// Rounded card surface. size.x <= 0: remaining width. size.y <= 0: fit content
// height; > 0: fixed height. Always pair with EndCard().
void BeginCard(const char* id, const char* title, ImVec2 size = ImVec2(0, 0));
void EndCard();
// Muted text right-aligned on the current card's header row.
void CardHeaderNote(const char* text, ImU32 color = 0);
// Pill toggle right-aligned on the current card's header row.
bool CardHeaderToggle(const char* id, bool* v);

void SectionLabel(const char* text); // small uppercase muted label
void HelpMarker(const char* text);   // "?" badge with a wrapped tooltip
void Tooltip(const char* text);      // wrapped tooltip for the last item when hovered

// ---- brand + page structure -------------------------------------------------
// ZeroCast wordmark (echo mark + name), top-left at pos, drawn with F().brand.
// Returns the ink width.
float DrawWordmark(ImDrawList* dl, ImVec2 pos);
float WordmarkWidth();
// The echo mark alone: five two-tone pills, h = tallest pill.
void DrawEchoMark(ImDrawList* dl, ImVec2 pos, float h, ImU32 solid, ImU32 tint);

// Shared title row at the top of every tab. Begin, optionally place right-aligned
// actions with PageHeaderSlot (fills right to left), then End: the title and
// subtitle are drawn last so they can be clipped before the actions.
void BeginPageHeader(const char* title, const char* subtitle, bool wordmark = false);
void PageHeaderSlot(float w, float h); // sets the cursor for one item of size w x h
void EndPageHeader();

// ---- controls ----------------------------------------------------------------
bool ToggleSwitch(const char* label, bool* v);          // full-width row: label left, pill right
bool ToggleSwitch(const char* label, std::atomic<bool>& v);
bool ToggleSwitchInline(const char* id, bool* v);       // just the 36x20 pill

enum SliderFlags_ { SliderFlags_None = 0, SliderFlags_Log = 1 << 0 };
// Label | track | right-aligned mono readout. Ctrl+click or double-click
// resets to defaultVal, Shift+drag = 0.1x, mouse wheel nudges.
bool ProSlider(const char* label, float* value, float min, float max, float defaultVal, const char* format,
               int flags = 0, const char* help = nullptr);
bool ProSlider(const char* label, std::atomic<float>& value, float min, float max, float defaultVal,
               const char* format, int flags = 0, const char* help = nullptr);
// Width of the label column used by ProSlider (0 = automatic). Labels never clip.
void SetSliderLabelWidth(float w);
// Readout column width in mono characters (default 9, e.g. "-40.0 dB").
void SetSliderReadoutChars(int n);

enum ButtonKind { Button_Secondary, Button_Primary, Button_Danger, Button_Ghost };
bool PillButton(const char* label, ImVec2 size, ButtonKind kind = Button_Secondary);
// Latching pill (Mute / Bypass): tinted with `color` while on.
bool PillToggle(const char* label, bool on, ImU32 color, ImVec2 size);
bool SegmentedControl(const char* id, const char* const* items, int count, int* selected, float height = 0.f);
float SegmentedControlWidth(const char* const* items, int count);

// ---- status pills --------------------------------------------------------------
void StatusPill(bool live);                 // pulsing LIVE / STOPPED
float StatusPillWidth(bool live);
// Small telemetry chip: muted label + mono value. Returns true when clicked.
bool TelemetryPill(const char* id, const char* label, const char* value, ImU32 valueColor, bool clickable);
float TelemetryPillWidth(const char* label, const char* value);
void Chip(const char* text, ImU32 color);   // inline tinted tag
float ChipWidth(const char* text);

// ---- meters ----------------------------------------------------------------
// IEC-style dBFS scale used by all meters: 0..1 across -60..0 dB.
float MeterFrac(float db);
// Returns true when the CLIP latch was clicked (caller resets it).
bool PeakMeter(const char* label, float currentDb, float peakHoldDb, bool clipped);
void GainReductionBar(const char* label, float grDb);

// ~3 s of Mic / Out level, sampled at a fixed 60 Hz whatever the refresh rate.
struct LevelHistory {
    static constexpr int kSize = 180;
    float mic[kSize] = {}, out[kSize] = {};
    int head = 0; // next write slot
    float acc = 0.f, pendMic = -90.f, pendOut = -90.f;
    LevelHistory();
    void push(float micDb, float outDb, float dt);
};
void RollingLevelGraph(const LevelHistory& h, ImVec2 size);

// ~6 s of sung pitch (MIDI note numbers, 0 = unvoiced) at a fixed 60 Hz.
struct PitchHistory {
    static constexpr int kSize = 360;
    float midi[kSize] = {};
    int head = 0;
    float acc = 0.f, pend = 0.f;
    void push(float midi, float dt);
};

// Current pitch for the tuner and the graph's playhead.
struct PitchReadout {
    bool running = false; // audio stream live
    bool voiced = false;  // a note is being sung right now
    float midi = 0.f, hz = 0.f; // newest (or held) estimate
    float alpha = 1.f;    // fades the held note after the voice stops
};
// Tuner strip: note name | cents needle (-50..+50) | cents. Height S(30).
void PitchTuner(const PitchReadout& r, float width);
// Piano-roll pitch graph: semitone rows, trace coloured by tuning accuracy.
void PitchGraph(const PitchHistory& h, ImVec2 size, const PitchReadout& r);

// ---- signal flow ------------------------------------------------------------
void FlowNode(const char* name, const char* value, bool active, ImU32 activeColor, ImVec2 size);
void FlowArrow(ImVec2 size);

// ---- EQ curve -----------------------------------------------------------------
struct EqBand {
    enum Type { HighPass2, HighPass4, LowShelf, HighShelf, Peak, Dynamic } type = Peak;
    float hz = 1000.f, q = 0.707f, db = 0.f;
    float liveCutDb = 0.f; // Dynamic: current cut (positive = cut)
    float maxCutDb = 0.f;  // Dynamic: ghost curve at full cut
};
struct EqHandle {
    std::atomic<float>* hz = nullptr;
    std::atomic<float>* db = nullptr; // optional vertical drag
    float fixedHz = 1000.f;           // x position when hz is null
    float hzMin = 20.f, hzMax = 20000.f, dbMin = -12.f, dbMax = 12.f;
    const char* name = "";
    ImU32 color = 0;
};
struct EqCurveParams {
    float sampleRate = 48000.f;
    EqBand bands[6];
    int bandCount = 0;
    EqHandle handles[6];
    int handleCount = 0;
    float dbRange = 18.f;    // +/- visible range
    const char* emptyNote = nullptr; // shown centred when no bands are active
};
// Log-frequency 20 Hz..20 kHz response computed from the real biquad
// coefficients. Handles drag frequency (x) and gain (y). Returns true on edit.
bool EqCurvePlot(const char* id, const EqCurveParams& p, ImVec2 size);

// ---- layout helpers ----------------------------------------------------------
// Muted key on the left, value right-aligned (mono by default).
void KeyValue(const char* key, const char* value, bool mono = true, ImU32 valueColor = 0);
// Form row label for a following full-width control (combo etc).
void FormLabel(const char* label, float labelWidth);

} // namespace widgets
