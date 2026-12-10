#include "views.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

#include "imgui.h"
#include "theme.h"

using namespace theme;
using namespace widgets;

namespace ui {

namespace {

constexpr auto kRelaxed = std::memory_order_relaxed;

struct ModeChoice { WasapiMode mode; const char* label; };
constexpr ModeChoice kModes[] = {
    {WasapiMode::Auto, "Auto (exclusive if free)"},
    {WasapiMode::Exclusive, "Exclusive only"},
    {WasapiMode::Shared, "Shared (other apps keep working)"},
};

struct BufferChoice { unsigned frames; const char* label; };
constexpr BufferChoice kBuffers[] = {
    {1, "Driver minimum"}, {0, "Driver preferred"}, {16, "16"}, {32, "32"}, {48, "48"}, {64, "64"},
    {96, "96"}, {128, "128"}, {192, "192"}, {256, "256"}, {512, "512"},
};
constexpr int kFirstFixedBuffer = 2;   // entries before this are ASIO-only
constexpr int kWasapiDefaultBuffer = 3; // 32 frames

constexpr const char* kTakeNames[3] = {"Room Noise", "Soft Singing", "Loud Belt"};
constexpr const char* kTakeHints[3] = {
    "Stay silent for 5 s so the room tone can be measured.",
    "Sing a quiet verse, the softest you'd perform.",
    "Belt your loudest line, with S and T sounds.",
};

// Classic-chain defaults (match Params' initialisers) for slider resets.
constexpr float kGateThresh = -40.f, kEqLowCut = 80.f, kEqMidHz = 2500.f;
constexpr float kCompThresh = -20.f, kCompRatio = 3.f, kCompMakeup = 4.f;

// Move toward `target`, instantly when it grows in magnitude, slowly back.
void follow(float& s, float target, float dt, float rate = 5.f) {
    if (std::fabs(target) > std::fabs(s)) s = target;
    else s += (target - s) * (1.f - std::exp(-rate * dt));
}

const std::wstring kNoEndpoint;

} // namespace

// ---------------------------------------------------------------------------
// Meter ballistics
// ---------------------------------------------------------------------------
// Two-column tabs end both columns on the same line: the last card of the shorter
// column stretches to the taller one (measured last frame; never shrinks content).
float ColumnFit::beginLast(int col) {
    used = ImGui::GetCursorScreenPos().y - top;
    const float want = std::max(total[0], total[1]) - used;
    return want > natural[col] + 1.f ? std::floor(want) : 0.f;
}
void ColumnFit::endLast(int col) {
    natural[col] = ImGui::GetCursorPosY() - S(kItemSpacing) + S(kPad);
    total[col] = used + natural[col];
}

void MeterState::update(float peakLin, float clipLin, float dt, double now) {
    const float pdb = std::max(-90.f, dsp::linToDb(peakLin));
    db = pdb >= db ? pdb : std::max(pdb, db - 26.f * dt); // 26 dB/s fall
    if (pdb >= holdDb) { holdDb = pdb; holdTime = now; }
    else if (now - holdTime > 1.5) holdDb = std::max(pdb, holdDb - 15.f * dt);
    if (peakLin >= clipLin) clip = true;
}

// ---------------------------------------------------------------------------
// Setup / actions
// ---------------------------------------------------------------------------
App::App() : drivers(AudioEngine::drivers()) {}

void App::init() {
    loadPreset();
    refreshDevices();
}

void App::shutdown() { engine.stop(); }

void App::loadPreset() {
    calib::Preset pr;
    if (calib::loadPreset(pr)) {
        engine.params.setVocal(pr.settings);
        engine.params.inputGainDb.store(pr.inputGainDb);
        baseline = pr.settings;
        if (pr.hasMicLevel) { watchLevel = true; expectedLevelDb = pr.micLevelDb; }
        presetMsg = "Loaded your calibrated vocal preset.";
    } else {
        baseline = calib::defaults();
        engine.params.setVocal(baseline);
        presetMsg = "Not calibrated yet: using defaults.";
    }
}

const std::wstring& App::micEndpoint() const {
    return engine.exclusive() && inDev >= 0 ? devs[inDev].endpointId : kNoEndpoint;
}

const std::wstring& App::outEndpoint() const {
    return engine.exclusive() && outDev >= 0 ? devs[outDev].endpointId : kNoEndpoint;
}

void App::pollMicInfo(double now) {
    const std::wstring& id = micEndpoint();
    if (id == micInfoFor && now - micInfoTime < 1.0) return;
    if (id != micInfoFor) micInfoFor = id; // copies only when the device changes
    micInfoTime = now;
    micLevel = id.empty() ? calib::MicLevel{} : calib::getMicLevel(id);
    micFormat = id.empty() ? calib::EndpointFormat{} : calib::getEndpointFormat(id);
}

void App::refreshDevices() {
    devs = engine.devices();
    // "Driver minimum/preferred" only make sense for ASIO; on WASAPI a
    // 1-frame request opens fine but never delivers audio.
    if (isAsio()) bufIdx = 0;
    else if (bufIdx < kFirstFixedBuffer) bufIdx = kWasapiDefaultBuffer;
    inDev = outDev = -1;
    for (int i = 0; i < (int)devs.size(); ++i) {
        const auto& d = devs[i];
        if (isAsio()) {
            if (d.inputs > 0 && d.outputs >= 2) { inDev = outDev = i; break; }
        } else {
            if (d.isDefaultIn && d.inputs > 0) inDev = i;
            if (d.isDefaultOut && d.outputs >= 2) outDev = i;
        }
    }
    if (!isAsio()) {
        for (int i = 0; i < (int)devs.size() && inDev < 0; ++i) if (devs[i].inputs > 0) inDev = i;
        for (int i = 0; i < (int)devs.size() && outDev < 0; ++i) if (devs[i].outputs >= 2) outDev = i;
    }
    inCh = outPair = 0;
    pickRate();
}

void App::pickRate() {
    rates.clear();
    if (inDev >= 0 && outDev >= 0) {
        for (unsigned a : devs[inDev].sampleRates)
            if (std::find(devs[outDev].sampleRates.begin(), devs[outDev].sampleRates.end(), a) !=
                devs[outDev].sampleRates.end())
                rates.push_back(a);
        // Exclusive mode can bridge mismatched rates (it resamples the mic).
        if (rates.empty() && engine.exclusive()) rates = devs[outDev].sampleRates;
    }
    if (rates.empty() || std::find(rates.begin(), rates.end(), rate) != rates.end()) return;
    // Higher rates shave a little converter latency; 48k is the sweet spot.
    rate = std::find(rates.begin(), rates.end(), 48000u) != rates.end() ? 48000u : rates.back();
}

void App::startStop() {
    error.clear();
    errorDismissed = false;
    if (engine.running()) { engine.stop(); return; }
    if (inDev < 0 || outDev < 0) { error = "Select an input and an output device in Setup."; return; }
    StreamConfig cfg;
    cfg.inDevice = devs[inDev].id;
    cfg.outDevice = devs[outDev].id;
    cfg.inEndpoint = devs[inDev].endpointId;
    cfg.outEndpoint = devs[outDev].endpointId;
    cfg.inChannel = (unsigned)inCh;
    cfg.outFirstChannel = (unsigned)outPair * 2;
    cfg.sampleRate = rate;
    cfg.bufferFrames = kBuffers[bufIdx].frames;
    cfg.inMode = kModes[micMode].mode;
    cfg.outMode = kModes[hpMode].mode;
    if (!engine.start(cfg)) {
        error = engine.lastError();
        if (error.empty()) error = "Could not open the audio stream.";
    }
    lastCallbacks = engine.meters.callbacks.load();
    lastCallbackTime = lastCaptureTime = ImGui::GetTime();
    lastCaptured = 0;
}

void App::setBypass(bool on) {
    auto& p = engine.params;
    if (on == bypassed) return;
    if (on) {
        snap = {p.vocalOn.load(), p.gateOn.load(), p.eqOn.load(), p.compOn.load(), p.voiceBoostDb.load()};
        p.vocalOn.store(false);
        p.gateOn.store(false);
        p.eqOn.store(false);
        p.compOn.store(false);
        p.voiceBoostDb.store(0.f);
    } else {
        p.gateOn.store(snap.gate);
        p.eqOn.store(snap.eq);
        p.compOn.store(snap.comp);
        p.voiceBoostDb.store(snap.boost);
        p.vocalOn.store(snap.vocal);
    }
    bypassed = on;
}

void App::clearBypass() { setBypass(false); }

void App::finishTake() {
    if (recordingTake >= 0 && engine.recordingDone()) {
        takes[recordingTake] = engine.takeRecording();
        takeRate = (float)engine.streamSampleRate();
        recordingTake = -1;
    } else if (recordingTake >= 0 && engine.recordingProgress() < 0.f && !engine.recordingDone()) {
        recordingTake = -1; // stream stopped mid-take
    }
}

void App::analyzeAndApply() {
    const std::wstring& micId = micEndpoint();
    calResult = calib::run(takes[0], takes[1], takes[2], takeRate, micId);
    calRan = true;
    if (calResult.beltClipped) for (auto& t : takes) t.clear(); // level changed: redo all
    if (calResult.ok) {
        clearBypass();
        auto& p = engine.params;
        p.setVocal(calResult.settings);
        p.vocalOn.store(true);
        p.inputGainDb.store(0.f);
        baseline = calResult.settings;
        calib::Preset pr;
        pr.settings = calResult.settings;
        pr.inputGainDb = 0.f;
        if (calib::MicLevel lv = calib::getMicLevel(micId); lv.ok) {
            pr.micLevelDb = lv.db;
            pr.hasMicLevel = true;
            watchLevel = true;
            expectedLevelDb = lv.db;
        }
        presetMsg = calib::savePreset(pr) ? "Calibrated preset saved next to the exe."
                                          : "Applied, but the preset file could not be written.";
    }
    micInfoTime = -10;
}

float App::rttMs() const {
    const float sr = (float)std::max(1u, engine.streamSampleRate());
    float ms = 1000.f * (float)engine.streamLatencyFrames() / sr;
    if (engine.exclusive()) ms += engine.wasapi().autoJitterMs.load(kRelaxed);
    return ms;
}

// ---------------------------------------------------------------------------
// Frame
// ---------------------------------------------------------------------------
void App::poll() {
    ImGuiIO& io = ImGui::GetIO();
    const float dt = std::max(io.DeltaTime, 1e-4f);
    const double now = ImGui::GetTime();
    auto& m = engine.meters;
    auto& p = engine.params;
    const bool running = engine.running();

    // Peaks are "max since last read": read exactly once per frame, here.
    inM.update(m.inPeak.exchange(0.f, kRelaxed), 0.995f, dt, now);   // raw ADC full scale
    outM.update(m.outPeak.exchange(0.f, kRelaxed), 0.944f, dt, now); // above the -1 dBFS ceiling
    // Pitch: analyse the newest ~43 ms whenever >= ~5 ms of new audio arrived.
    {
        const float sr = (float)std::max(1u, engine.streamSampleRate());
        const uint64_t pos = engine.micTapPosition();
        if (running && pos != pitchPos) {
            pitchSampleTime = now;
            if (pos - pitchPos >= (uint64_t)(sr * 0.005f)) {
                const int n = PitchTracker::rawFor(sr);
                if (engine.readMicTap(pitch.raw, (size_t)n)) pitch.analyze(pitch.raw, n, sr);
                pitchPos = pos;
            }
        }
        if (!running || now - pitchSampleTime > 0.2) pitch.reset(); // stopped or the driver stalled
        if (pitch.voiced) { lastVoicedTime = now; heldMidi = pitch.midi; heldHz = pitch.hz; }
    }
    history.push(inM.db, outM.db, dt);
    pitchHistory.push(pitch.voiced ? pitch.midi : 0.f, dt);

    const bool vocalOn = p.vocalOn.load(kRelaxed);
    const float lim = std::min(0.f, m.limiterGainDb.load(kRelaxed));
    const float gr = vocalOn ? std::min(0.f, m.vC1GainDb.load(kRelaxed)) + m.vC2GrDb.load(kRelaxed) + lim
                             : m.compGainDb.load(kRelaxed) + lim;
    follow(grShown, running ? gr : 0.f, dt, 4.f);
    follow(expShown, running ? m.vExpGrDb.load(kRelaxed) : 0.f, dt);
    follow(mudShown, running ? m.vMudCutDb.load(kRelaxed) : 0.f, dt);
    follow(sibShown, running ? m.vSibCutDb.load(kRelaxed) : 0.f, dt);
    follow(levShown, running ? m.vC1GainDb.load(kRelaxed) : 0.f, dt);
    follow(peakShown, running ? m.vC2GrDb.load(kRelaxed) : 0.f, dt);
    follow(compShown, running ? m.compGainDb.load(kRelaxed) : 0.f, dt);
    follow(boostShown, running ? m.boostGainDb.load(kRelaxed) : 0.f, dt);
    follow(limShown, running ? lim : 0.f, dt);
    if (m.vClipping.exchange(false, kRelaxed)) clipActiveUntil = now + 0.3;
    cpuShown += ((running ? m.cpuLoad.load(kRelaxed) : 0.f) - cpuShown) * (1.f - std::exp(-4.f * dt));

    // A driver can open "successfully" yet never run (e.g. ASIO4ALL with no
    // devices enabled); some USB mics accept exclusive mode but send nothing.
    const uint64_t c = m.callbacks.load(kRelaxed);
    if (c != lastCallbacks) { lastCallbacks = c; lastCallbackTime = now; }
    stalled = running && now - lastCallbackTime > 1.0;
    micSilent = false;
    if (running && engine.exclusive()) {
        const uint64_t cf = engine.wasapi().capturedFrames.load(kRelaxed);
        if (cf != lastCaptured) { lastCaptured = cf; lastCaptureTime = now; }
        micSilent = now - lastCaptureTime > 1.0;
    }

    finishTake();
    pollMicInfo(now);
    if (now - musicTime > 1.0) { // also catches apps that start playing later
        music.apply(outEndpoint(), musicPct / 100.f);
        musicTime = now;
    }

    if (!io.WantTextInput && !ImGui::IsAnyItemActive()) {
        if (ImGui::IsKeyPressed(ImGuiKey_M, false)) p.mute.store(!p.mute.load());
        if (ImGui::IsKeyPressed(ImGuiKey_B, false)) setBypass(!bypassed);
        if (ImGui::IsKeyPressed(ImGuiKey_P, false)) graphMode = 1 - graphMode;
        for (int i = 0; i < 4; ++i)
            if (ImGui::IsKeyPressed((ImGuiKey)(ImGuiKey_1 + i), false)) tab = (Tab)i;
    }
}

void App::draw() {
    poll();

    const ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(vp->WorkPos);
    ImGui::SetNextWindowSize(vp->WorkSize);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::Begin("main", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                     ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PopStyleVar();

    drawHeader();
    drawAlerts();

    // Scrollable page below the header; scrollbars only when the window is
    // smaller than the content.
    const ImVec2 wp = ImGui::GetWindowPos();
    const float remain = wp.y + ImGui::GetWindowHeight() - ImGui::GetCursorScreenPos().y;
    ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0, 0, 0, 0));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(S(kPad), S(14)));
    // Always reserve the scrollbar gutter so every tab has the same content width;
    // the grab is only visible when the page actually scrolls.
    if (!pageScrolls) {
        ImGui::PushStyleColor(ImGuiCol_ScrollbarGrab, ImVec4(0, 0, 0, 0));
        ImGui::PushStyleColor(ImGuiCol_ScrollbarGrabHovered, ImVec4(0, 0, 0, 0));
        ImGui::PushStyleColor(ImGuiCol_ScrollbarGrabActive, ImVec4(0, 0, 0, 0));
    }
    ImGui::BeginChild("page", ImVec2(ImGui::GetWindowWidth(), std::max(remain, S(40))),
                      ImGuiChildFlags_AlwaysUseWindowPadding, ImGuiWindowFlags_AlwaysVerticalScrollbar);
    if (!pageScrolls) ImGui::PopStyleColor(3);
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();
    // One grid for every tab: cards are kGap apart horizontally and vertically.
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(S(kItemSpacing), S(kGap)));
    switch (tab) {
    case TabPerform: drawPerform(); break;
    case TabVocal: drawVocal(); break;
    case TabCalibrate: drawCalibrate(); break;
    case TabSetup: drawSetup(); break;
    }
    ImGui::PopStyleVar();
    pageScrolls = ImGui::GetScrollMaxY() > 0.5f;
    ImGui::EndChild();
    ImGui::End();
}

// ---------------------------------------------------------------------------
// Header
// ---------------------------------------------------------------------------
void App::drawHeader() {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 wp = ImGui::GetWindowPos();
    const float W = ImGui::GetWindowWidth(), H = S(kHeaderH), pad = S(kPad);
    dl->AddRectFilled(wp, ImVec2(wp.x + W, wp.y + H), Col(kHeaderBg));
    dl->AddLine(ImVec2(wp.x, wp.y + H - 1.f), ImVec2(wp.x + W, wp.y + H - 1.f), Col(kBorder), 1.f);

    const bool live = engine.running();
    ImGui::SetCursorScreenPos(ImVec2(wp.x + pad, wp.y + (H - S(28)) * 0.5f));
    StatusPill(live);
    ImGui::SetCursorScreenPos(ImVec2(ImGui::GetItemRectMax().x + S(10), wp.y + (H - S(32)) * 0.5f));
    if (PillButton(live ? "Stop###startstop" : "Start###startstop", ImVec2(S(84), S(32)),
                   live ? Button_Danger : Button_Primary))
        startStop();
    const float leftEnd = ImGui::GetItemRectMax().x;

    // Right: telemetry.
    char rtt[24], dsp[24], drops[24];
    if (live) std::snprintf(rtt, sizeof rtt, "%.1f ms", (double)rttMs());
    else std::snprintf(rtt, sizeof rtt, "--");
    std::snprintf(dsp, sizeof dsp, "%.1f%%", (double)(100.f * cpuShown));
    const uint32_t xr = engine.meters.xruns.load(kRelaxed);
    std::snprintf(drops, sizeof drops, "%u", xr);
    const float gap = S(6);
    const float rw = TelemetryPillWidth("RTT", rtt) + TelemetryPillWidth("DSP", dsp) +
                     TelemetryPillWidth("DROPS", drops) + 2 * gap;
    const float rightStart = wp.x + W - pad - rw;

    // Centre: navigation.
    static const char* const kTabs[] = {"Perform", "Vocal Chain", "Calibrate", "Setup"};
    const float segW = SegmentedControlWidth(kTabs, 4);
    float cx = wp.x + (W - segW) * 0.5f;
    if (cx + segW > rightStart - S(16)) cx = rightStart - S(16) - segW;
    cx = std::max(cx, leftEnd + S(16));
    ImGui::SetCursorScreenPos(ImVec2(std::floor(cx), wp.y + (H - S(34)) * 0.5f));
    int t = (int)tab;
    if (SegmentedControl("tabs", kTabs, 4, &t, S(34))) tab = (Tab)t;
    Tooltip("Keys 1-4 switch views.");

    ImGui::SetCursorScreenPos(ImVec2(rightStart, wp.y + (H - S(28)) * 0.5f));
    TelemetryPill("##rtt", "RTT", rtt, 0, false);
    Tooltip(engine.exclusive() ? "Estimated round trip: both device periods, FIFO and jitter margin. Measure the real "
                                 "value in Setup."
                               : "Driver-reported I/O latency. Measure the real value in Setup.");
    ImGui::SameLine(0, gap);
    const float cpu = cpuShown;
    TelemetryPill("##dsp", "DSP", dsp, cpu > 0.7f ? Col(kClip) : cpu > 0.4f ? Col(kWarm) : 0, false);
    {
        char tip[96];
        std::snprintf(tip, sizeof tip, "Share of each audio period spent in DSP. Peak %.1f%%.",
                      (double)(100.f * engine.meters.cpuPeak.load(kRelaxed)));
        Tooltip(tip);
    }
    ImGui::SameLine(0, gap);
    if (TelemetryPill("##drops", "DROPS", drops, xr ? Col(kClip) : Col(kSafe), true)) {
        engine.meters.xruns.store(0);
        engine.meters.cpuPeak.store(0);
    }
    Tooltip("Audio dropouts (buffer under/overruns). Click to reset.");

    ImGui::SetCursorScreenPos(ImVec2(wp.x, wp.y + H));
}

// ---------------------------------------------------------------------------
// Alert strip
// ---------------------------------------------------------------------------
void App::drawAlerts() {
    enum Action { None, Dismiss, Restore, Stop };
    struct Alert { uint32_t color; const char* title; char body[384]; Action action; };
    Alert a[8];
    int n = 0;
    const bool running = engine.running();
    auto add = [&](uint32_t col, const char* title, Action act) -> char* {
        Alert& x = a[n++];
        x.color = col;
        x.title = title;
        x.action = act;
        x.body[0] = 0;
        return x.body;
    };

    if (!error.empty() && !errorDismissed)
        std::snprintf(add(kClip, "Audio didn't start", Dismiss), 384, "%s", error.c_str());
    if (running && engine.exclusive() && engine.wasapi().deviceLost.load(kRelaxed))
        std::snprintf(add(kClip, "Device disconnected", Stop), 384,
                      "A device was unplugged or disabled. Stop, reconnect it, then press Rescan in Setup.");
    if (micSilent)
        std::snprintf(add(kClip, "The mic isn't delivering audio", Stop), 384,
                      "Some USB mics accept exclusive mode but never send data. Stop, set Mic mode to Shared in "
                      "Setup, then Start again.");
    if (stalled)
        std::snprintf(add(kClip, "No audio is flowing from the driver", Stop), 384,
                      "Stop and try another driver or device, or a larger buffer (ASIO4ALL needs its devices "
                      "enabled in its own panel).");
    if (micFormat.ok && (micFormat.rate != 48000 || micFormat.bits < 24)) {
        char stream[48] = "";
        if (running && engine.streamSampleRate() != micFormat.rate)
            std::snprintf(stream, sizeof stream, " (stream runs at %u Hz)", engine.streamSampleRate());
        std::snprintf(add(kWarm, "Mic format mismatch", None), 384,
                      "Windows runs your mic at %u Hz %u-bit%s; the app is tuned for 48000 Hz 24-bit. Fix: Win+R, "
                      "mmsys.cpl, Recording tab, your mic, Properties, Advanced, Default Format: 48000 Hz 24-bit. "
                      "Then Stop and Start.",
                      micFormat.rate, micFormat.bits, stream);
    }
    if (micFormat.enhancements == 1)
        std::snprintf(add(kWarm, "Windows audio enhancements are on", None), 384,
                      "They add latency and colour the voice. Fix: Settings, System, Sound, your mic, Audio "
                      "enhancements: Off.");
    if (micLevel.ok && watchLevel && std::fabs(micLevel.db - expectedLevelDb) > 0.5f)
        std::snprintf(add(kWarm, "Something changed the Windows mic level", Restore), 384,
                      "Now %+.1f dB, calibrated %+.1f dB. Turn off Discord's 'Automatically determine input "
                      "sensitivity' and Automatic Gain Control, then restore the level.",
                      (double)micLevel.db, (double)expectedLevelDb);
    else if (micLevel.ok && !watchLevel && micLevel.scalar < 0.08f)
        std::snprintf(add(kWarm, "Windows mic level is very low", None), 384,
                      "It is at %.0f%%. Run Calibrate to set it for your voice, or raise it: Settings, System, "
                      "Sound, your mic, Input volume.",
                      (double)(micLevel.scalar * 100.f));

    if (n == 0) return;
    const ImVec2 wp = ImGui::GetWindowPos();
    const float pad = S(kPad), W = ImGui::GetWindowWidth() - 2 * pad;
    float y = ImGui::GetCursorScreenPos().y + S(12);
    for (int i = 0; i < n; ++i) {
        const Alert& al = a[i];
        ImGui::SetCursorScreenPos(ImVec2(wp.x + pad, y));
        ImGui::PushID(i);
        ImGui::PushStyleColor(ImGuiCol_ChildBg, Rgbv(al.color, 0.08f));
        ImGui::PushStyleColor(ImGuiCol_Border, Rgbv(al.color, 0.45f));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(S(14), S(10)));
        ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, S(8));
        ImGui::BeginChild("alert", ImVec2(W, 0),
                          ImGuiChildFlags_Borders | ImGuiChildFlags_AutoResizeY | ImGuiChildFlags_AlwaysUseWindowPadding,
                          ImGuiWindowFlags_NoScrollbar);
        ImGui::PopStyleVar(2);
        ImGui::PopStyleColor(2);
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(S(10), S(2)));

        // Icon.
        ImDrawList* dl = ImGui::GetWindowDrawList();
        const ImVec2 ip = ImGui::GetCursorScreenPos();
        const float d = S(18);
        const ImVec2 c(ip.x + d * 0.5f, ip.y + ImGui::GetTextLineHeight() * 0.5f);
        dl->AddCircleFilled(c, d * 0.5f, Col(al.color, 0.9f), 0);
        ImFont* hf = F().header;
        const ImVec2 bs = hf->CalcTextSizeA(hf->FontSize, FLT_MAX, 0, "!");
        dl->AddText(hf, hf->FontSize, ImVec2(std::floor(c.x - bs.x * 0.5f), std::floor(c.y - bs.y * 0.5f)),
                    Col(0x0B0D12), "!");
        ImGui::Dummy(ImVec2(d, d));
        ImGui::SameLine(0, S(10));

        const char* btn = al.action == Dismiss ? "Dismiss" : al.action == Restore ? "Restore level"
                          : al.action == Stop ? "Stop"
                                              : nullptr;
        const float btnW = btn ? ImGui::CalcTextSize(btn).x + S(36) : 0.f;
        ImGui::BeginGroup();
        const float wrap = ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x - (btn ? btnW + S(12) : 0.f);
        ImGui::PushTextWrapPos(wrap);
        ImGui::PushFont(F().semibold);
        ImGui::PushStyleColor(ImGuiCol_Text, Rgbv(al.color));
        ImGui::TextWrapped("%s", al.title);
        ImGui::PopStyleColor();
        ImGui::PopFont();
        ImGui::PushStyleColor(ImGuiCol_Text, Rgbv(kText));
        ImGui::TextWrapped("%s", al.body);
        ImGui::PopStyleColor();
        ImGui::PopTextWrapPos();
        ImGui::EndGroup();
        if (btn) {
            const float groupH = ImGui::GetItemRectSize().y;
            const float bh = ImGui::GetFrameHeight();
            const ImVec2 back = ImGui::GetCursorScreenPos();
            ImGui::SetCursorScreenPos(ImVec2(ImGui::GetWindowPos().x + ImGui::GetWindowWidth() - S(14) - btnW,
                                             ImGui::GetItemRectMin().y + std::max(0.f, (groupH - bh) * 0.5f)));
            if (PillButton(btn, ImVec2(btnW, bh), al.action == Stop ? Button_Danger : Button_Secondary)) {
                if (al.action == Dismiss) errorDismissed = true;
                else if (al.action == Restore) { calib::setMicLevelDb(micEndpoint(), expectedLevelDb); micInfoTime = -10; }
                else if (al.action == Stop && engine.running()) startStop();
            }
            ImGui::SetCursorScreenPos(back);
            ImGui::Dummy(ImVec2(0, 0));
        }
        ImGui::PopStyleVar();
        ImGui::EndChild();
        ImGui::PopID();
        y = ImGui::GetItemRectMax().y + S(8);
    }
    ImGui::SetCursorScreenPos(ImVec2(wp.x, y - S(8)));
}

// ---------------------------------------------------------------------------
// Tab 1: Perform
// ---------------------------------------------------------------------------
void App::drawPerform() {
    auto& p = engine.params;
    const float avail = ImGui::GetContentRegionAvail().x;
    const float gap = S(kGap);
    BeginPageHeader(nullptr, "Low-latency vocal monitor. Sing over anything you play.", true);
    EndPageHeader();
    const float leftW = std::floor((avail - gap) * kColumnSplit);
    const float leftH = std::max(perfRightH, S(420));

    ImGui::BeginGroup();
    BeginCard("metering", "Metering", ImVec2(leftW, leftH));
    if (engine.running()) {
        char note[32];
        std::snprintf(note, sizeof note, "%u Hz", engine.streamSampleRate());
        CardHeaderNote(note);
    }
    if (PeakMeter("Mic In", inM.db, inM.holdDb, inM.clip)) inM.clip = false;
    if (PeakMeter("Out", outM.db, outM.holdDb, outM.clip)) outM.clip = false;
    GainReductionBar("Gain Reduction", grShown);
    {
        // Level / Pitch switch, with the live tuner beside it in Pitch mode.
        static const char* const kGraphModes[] = {"Level", "Pitch"};
        const float rowH = S(30);
        const float rowY = ImGui::GetCursorPosY();
        SegmentedControl("graphmode", kGraphModes, 2, &graphMode, rowH);
        Tooltip("Loudness history or sung pitch (P).");
        PitchReadout pr;
        pr.running = engine.running();
        pr.voiced = pitch.voiced;
        pr.midi = heldMidi;
        pr.hz = heldHz;
        const float since = (float)(ImGui::GetTime() - lastVoicedTime); // hold the last note, then fade
        pr.alpha = pitch.voiced ? 1.f : std::clamp(1.f - (since - 0.6f) / 0.6f, 0.f, 1.f);
        if (graphMode == 1) {
            ImGui::SameLine(0, S(16));
            ImGui::SetCursorPosY(rowY);
            PitchTuner(pr, ImGui::GetContentRegionAvail().x);
        }
        ImGui::SetCursorPosY(rowY + rowH + S(8));
        const ImVec2 gs(0, ImGui::GetContentRegionAvail().y);
        if (graphMode == 1) PitchGraph(pitchHistory, gs, pr);
        else RollingLevelGraph(history, gs);
    }
    EndCard();
    ImGui::EndGroup();

    ImGui::SameLine(0, gap);
    ImGui::BeginGroup();
    // ---- Mix ----
    BeginCard("mix", "Mix");
    if (musicPct < 99.9f) {
        char note[48];
        const int s = music.sessions();
        std::snprintf(note, sizeof note, "Ducking %d app%s", s, s == 1 ? "" : "s");
        CardHeaderNote(note);
    }
    SetSliderLabelWidth(S(112));
    ProSlider("Voice Level", p.outputGainDb, -40.f, 18.f, 0.f, "%+.1f dB", 0,
              "Your voice in the headphones. Above 0 dB it pushes into the -1 dBFS ceiling: louder, never clipping, "
              "but the loudest notes get flattened. If it's still too quiet, lower Music Level instead and raise "
              "the Windows volume.");
    if (ProSlider("Music Level", &musicPct, 0.f, 100.f, 100.f, "%.0f%%", 0,
                  "Turns every other app on the headphone device down (Windows per-app mixer), so you can raise the "
                  "Windows volume for your voice without the backing track getting louder too. Apps get their own "
                  "levels back at 100% or when this app closes.")) {
        music.apply(outEndpoint(), musicPct / 100.f);
        musicTime = ImGui::GetTime();
    }
    ProSlider("Mic Gain", p.inputGainDb, -24.f, 36.f, 0.f, "%+.1f dB", 0,
              "Digital gain before the chain. With the vocal chain keep it at 0 dB: calibration sets the Windows mic "
              "level so your loudest belt peaks at -6 to -3 dB on the Mic In meter.");
    ImGui::BeginDisabled(bypassed);
    if (p.vocalOn.load(kRelaxed))
        ProSlider("Voice Boost", p.vMakeupDb, 0.f, 36.f, baseline.makeupDb, "%+.1f dB", 0,
                  "Vocal chain makeup gain. The soft clipper and the -1 dBFS ceiling keep it from clipping. "
                  "Double-click to return to your calibrated value.");
    else
        ProSlider("Voice Boost", p.voiceBoostDb, 0.f, 18.f, 0.f, "+%.1f dB", 0,
                  "Makes your voice louder without clipping: quiet and medium singing is lifted by up to this amount, "
                  "loud notes are left alone, and a limiter catches any peak. Use this instead of Mic Gain.");
    ImGui::EndDisabled();
    SetSliderLabelWidth(0.f);
    {
        const float sp = ImGui::GetStyle().ItemSpacing.x;
        const float bw = std::floor((ImGui::GetContentRegionAvail().x - 2 * sp) / 3.f);
        const ImVec2 bs(bw, S(34));
        if (PillToggle("Mute\tM", p.mute.load(kRelaxed), Rgb(kClip), bs)) p.mute.store(!p.mute.load());
        Tooltip("Silence the monitored voice (M).");
        ImGui::SameLine();
        if (PillToggle("Bypass\tB", bypassed, Rgb(kWarm), bs)) setBypass(!bypassed);
        Tooltip("Hear the raw mic: skips the vocal / classic chain (B). Reverb and echo stay on.");
        ImGui::SameLine();
        if (PillToggle("Test Tone", p.testTone.load(kRelaxed), Rgb(kAccent), bs)) p.testTone.store(!p.testTone.load());
        Tooltip("440 Hz beep to check the headphone path.");
    }
    EndCard();

    // ---- Space ----
    BeginCard("space", "Space");
    ImGui::PushStyleVar(ImGuiStyleVar_CellPadding, ImVec2(S(12), 0));
    if (ImGui::BeginTable("spacecols", 2, ImGuiTableFlags_SizingStretchSame | ImGuiTableFlags_BordersInnerV)) {
        SetSliderReadoutChars(6);
        SetSliderLabelWidth(S(70));
        ImGui::TableNextColumn();
        ToggleSwitch("Reverb", p.reverbOn);
        ImGui::PushStyleVar(ImGuiStyleVar_Alpha, p.reverbOn.load(kRelaxed) ? 1.f : 0.5f);
        ProSlider("Room", p.reverbSize, 0.f, 1.f, 0.55f, "%.2f");
        ProSlider("Damping", p.reverbDamp, 0.f, 1.f, 0.5f, "%.2f");
        ProSlider("Mix", p.reverbMix, 0.f, 1.f, 0.2f, "%.2f");
        ImGui::PopStyleVar();
        ImGui::TableNextColumn();
        ToggleSwitch("Echo", p.echoOn);
        ImGui::PushStyleVar(ImGuiStyleVar_Alpha, p.echoOn.load(kRelaxed) ? 1.f : 0.5f);
        ProSlider("Time", p.echoMs, 20.f, 1500.f, 300.f, "%.0f ms", SliderFlags_Log);
        ProSlider("Feedback", p.echoFeedback, 0.f, 0.95f, 0.3f, "%.2f");
        ProSlider("Mix##echo", p.echoMix, 0.f, 1.f, 0.25f, "%.2f");
        ImGui::PopStyleVar();
        SetSliderReadoutChars(9);
        SetSliderLabelWidth(0.f);
        ImGui::EndTable();
    }
    ImGui::PopStyleVar();
    EndCard();
    ImGui::EndGroup();
    perfRightH = ImGui::GetItemRectSize().y;
}

// ---------------------------------------------------------------------------
// Tab 2: Vocal Chain
// ---------------------------------------------------------------------------
void App::drawVocal() {
    auto& p = engine.params;
    static const char* const kModesUi[] = {"Vocal Chain", "Classic Chain"};
    const bool vocalNow = bypassed ? snap.vocal : p.vocalOn.load(kRelaxed);
    int mode = vocalNow ? 0 : 1;
    BeginPageHeader("Vocal Chain", mode == 0 ? "Zero lookahead: every stage runs sample by sample."
                                             : "Gate, EQ and compressor. Voice Boost is on Perform.");
    const float segH = S(34);
    PageHeaderSlot(SegmentedControlWidth(kModesUi, 2), segH);
    if (SegmentedControl("chainmode", kModesUi, 2, &mode, segH)) {
        clearBypass();
        p.vocalOn.store(mode == 0);
    }
    if (bypassed) {
        static const char kBy[] = "BYPASSED - PRESS B TO RESTORE";
        PageHeaderSlot(ChipWidth(kBy), ImGui::GetTextLineHeight());
        Chip(kBy, Col(kWarm));
    }
    EndPageHeader();

    drawFlowStrip();
    drawEqCard();
    if (vocalNow) drawVocalCards();
    else drawClassicCards();
}

void App::drawFlowStrip() {
    auto& p = engine.params;
    auto& m = engine.meters;
    const bool running = engine.running();
    const bool vocal = !bypassed && p.vocalOn.load(kRelaxed);
    BeginCard("flow", "Signal Flow");
    CardHeaderNote(bypassed ? "Bypassed" : running ? "Live" : "Audio stopped",
                   bypassed ? Col(kWarm) : running ? Col(kSafe) : 0);

    struct Node { const char* name; char value[24]; bool active; ImU32 color; };
    Node nodes[6];
    int n = 0;
    auto add = [&](const char* name, bool active, ImU32 color) -> char* {
        Node& x = nodes[n++];
        x.name = name;
        x.active = active && running && !bypassed;
        x.color = color;
        x.value[0] = 0;
        return x.value;
    };
    const ImU32 accent = Col(kAccent), gr = Col(kGr), warm = Col(kWarm), safe = Col(kSafe);
    if (vocal || (bypassed && snap.vocal)) {
        std::snprintf(add("HPF", true, accent), 24, "%.0f Hz", (double)p.vHpfHz.load(kRelaxed));
        std::snprintf(add("Expander", expShown < -0.5f, gr), 24, "%.1f dB", (double)expShown);
        std::snprintf(add("Dyn EQ", mudShown > 0.3f || sibShown > 0.3f, gr), 24, "%.1f | %.1f",
                      mudShown > 0.05f ? -(double)mudShown : 0.0, sibShown > 0.05f ? -(double)sibShown : 0.0);
        std::snprintf(add("Leveler", std::fabs(levShown) > 0.5f, levShown > 0 ? accent : gr), 24, "%+.1f dB",
                      (double)levShown);
        std::snprintf(add("Peak Tamer", peakShown < -0.5f, gr), 24, "%.1f dB", (double)peakShown);
        const bool clipOn = p.vClipOn.load(kRelaxed);
        const bool clipAct = ImGui::GetTime() < clipActiveUntil;
        std::snprintf(add("Soft Clip", clipOn && clipAct, warm), 24, "%s", !clipOn ? "off" : clipAct ? "ACTIVE" : "idle");
    } else {
        const bool gate = p.gateOn.load(kRelaxed), eq = p.eqOn.load(kRelaxed), comp = p.compOn.load(kRelaxed);
        const bool open = m.gateGain.load(kRelaxed) > 0.5f;
        std::snprintf(add("Gate", gate, open ? safe : gr), 24, "%s", !gate ? "off" : open ? "open" : "closed");
        std::snprintf(add("EQ", eq, accent), 24, "%s", eq ? "on" : "off");
        if (comp) std::snprintf(add("Compressor", compShown < -0.5f, gr), 24, "%.1f dB", (double)compShown);
        else std::snprintf(add("Compressor", false, gr), 24, "off");
        std::snprintf(add("Boost", boostShown > 0.3f, accent), 24, "%+.1f dB", (double)boostShown);
        std::snprintf(add("Ceiling", limShown < -0.3f, gr), 24, "%.1f dB", (double)limShown);
    }
    if (bypassed) for (int i = 0; i < n; ++i) std::snprintf(nodes[i].value, 24, "bypass");

    const float avail = ImGui::GetContentRegionAvail().x;
    const float arrowW = S(16), sp = S(4);
    const float nodeW = std::floor((avail - (n - 1) * (arrowW + 2 * sp)) / (float)n);
    const float nodeH = S(58);
    for (int i = 0; i < n; ++i) {
        if (i) {
            ImGui::SameLine(0, sp);
            FlowArrow(ImVec2(arrowW, nodeH));
            ImGui::SameLine(0, sp);
        }
        FlowNode(nodes[i].name, nodes[i].value, nodes[i].active, nodes[i].color, ImVec2(nodeW, nodeH));
    }
    EndCard();
}

void App::drawEqCard() {
    auto& p = engine.params;
    BeginCard("eqcard", "EQ Curve");
    EqCurveParams ep;
    ep.sampleRate = engine.running() ? (float)engine.streamSampleRate() : 48000.f;
    const bool vocal = p.vocalOn.load(kRelaxed);
    if (bypassed) {
        ep.emptyNote = "Chain bypassed: flat response";
        CardHeaderNote("Bypassed", Col(kWarm));
    } else if (vocal) {
        CardHeaderNote("Drag the handles  -  orange: full dynamic cut");
        ep.bands[0] = {EqBand::HighPass4, p.vHpfHz.load(kRelaxed), 0.707f, 0.f, 0.f, 0.f};
        ep.bands[1] = {EqBand::Dynamic, p.vMudHz.load(kRelaxed), 1.2f, 0.f, mudShown, p.vMudMaxCutDb.load(kRelaxed)};
        ep.bands[2] = {EqBand::Dynamic, p.vSibHz.load(kRelaxed), 2.5f, 0.f, sibShown, p.vSibMaxCutDb.load(kRelaxed)};
        ep.bandCount = 3;
        ep.handles[0] = {&p.vHpfHz, nullptr, 0.f, 60.f, 140.f, 0.f, 0.f, "HPF", Col(kText)};
        ep.handles[1] = {&p.vMudHz, nullptr, 0.f, 200.f, 350.f, 0.f, 0.f, "Mud", Col(kWarm)};
        ep.handles[2] = {&p.vSibHz, nullptr, 0.f, 5500.f, 8000.f, 0.f, 0.f, "Ess", Col(kGr)};
        ep.handleCount = 3;
    } else if (p.eqOn.load(kRelaxed)) {
        CardHeaderNote("Drag the handles");
        ep.bands[0] = {EqBand::HighPass2, p.eqLowCutHz.load(kRelaxed), 0.7071f, 0.f, 0.f, 0.f};
        ep.bands[1] = {EqBand::LowShelf, 200.f, 0.707f, p.eqLowDb.load(kRelaxed), 0.f, 0.f};
        ep.bands[2] = {EqBand::Peak, p.eqMidHz.load(kRelaxed), 1.f, p.eqMidDb.load(kRelaxed), 0.f, 0.f};
        ep.bands[3] = {EqBand::HighShelf, 8000.f, 0.707f, p.eqHighDb.load(kRelaxed), 0.f, 0.f};
        ep.bandCount = 4;
        ep.handles[0] = {&p.eqLowCutHz, nullptr, 0.f, 20.f, 300.f, 0.f, 0.f, "Low cut", Col(kText)};
        ep.handles[1] = {nullptr, &p.eqLowDb, 200.f, 200.f, 200.f, -12.f, 12.f, "Bass", Col(kWarm)};
        ep.handles[2] = {&p.eqMidHz, &p.eqMidDb, 0.f, 300.f, 6000.f, -12.f, 12.f, "Mid", Col(kAccent)};
        ep.handles[3] = {nullptr, &p.eqHighDb, 8000.f, 8000.f, 8000.f, -12.f, 12.f, "Air", Col(kGr)};
        ep.handleCount = 4;
    } else {
        ep.emptyNote = "EQ is off: switch it on below to shape the curve";
    }
    EqCurvePlot("##eqplot", ep, ImVec2(0, S(170)));
    EndCard();
}

void App::drawVocalCards() {
    auto& p = engine.params;
    const dsp::VocalSettings& b = baseline;
    const float avail = ImGui::GetContentRegionAvail().x, gap = S(kGap);
    const float colW = std::floor((avail - gap) * kColumnSplit);
    SetSliderLabelWidth(S(142));
    ColumnFit& fit = fits[TabVocal];
    fit.top = ImGui::GetCursorScreenPos().y;

    ImGui::BeginGroup();
    BeginCard("cleanup", "Clean-up", ImVec2(colW, 0));
    ProSlider("High-pass", p.vHpfHz, 60.f, 140.f, b.hpfHz, "%.0f Hz");
    ProSlider("Expander threshold", p.vExpThreshDb, -90.f, -30.f, b.expThreshDb, "%.0f dB");
    ProSlider("Expander ratio", p.vExpRatio, 1.f, 3.f, b.expRatio, "%.1f : 1");
    ProSlider("Expander range", p.vExpRangeDb, 0.f, 20.f, b.expRangeDb, "%.0f dB");
    ProSlider("Side-chain HPF", p.vScHpfHz, 60.f, 200.f, b.scHpfHz, "%.0f Hz", 0,
              "Both compressors listen through this high-pass so desk bumps and plosives don't pump the gain.");
    EndCard();
    BeginCard("dyneq", "Dynamic EQ", ImVec2(colW, fit.beginLast(0)));
    ProSlider("Mud freq", p.vMudHz, 200.f, 350.f, b.mudHz, "%.0f Hz");
    ProSlider("Mud threshold", p.vMudThreshDb, -70.f, -10.f, b.mudThreshDb, "%.0f dB");
    ProSlider("Mud max cut", p.vMudMaxCutDb, 0.f, 12.f, b.mudMaxCutDb, "%.1f dB");
    ProSlider("Ess freq", p.vSibHz, 5500.f, 8000.f, b.sibHz, "%.0f Hz");
    ProSlider("Ess threshold", p.vSibThreshDb, -70.f, -10.f, b.sibThreshDb, "%.0f dB");
    ProSlider("Ess max cut", p.vSibMaxCutDb, 0.f, 12.f, b.sibMaxCutDb, "%.1f dB");
    fit.endLast(0);
    EndCard();
    ImGui::EndGroup();

    ImGui::SameLine(0, gap);
    ImGui::BeginGroup();
    BeginCard("leveler", "Leveler", ImVec2(0, 0));
    ProSlider("Lift below", p.vUpThreshDb, -70.f, -10.f, b.upThreshDb, "%.0f dB", 0,
              "Quieter singing than this is lifted (2:1 upward), faded out near the noise floor.");
    ProSlider("Max lift", p.vUpMaxDb, 0.f, 12.f, b.upMaxDb, "%.1f dB");
    ProSlider("Leveler threshold", p.vC1ThreshDb, -60.f, 0.f, b.c1ThreshDb, "%.0f dB");
    ProSlider("Leveler ratio", p.vC1Ratio, 1.f, 8.f, b.c1Ratio, "%.1f : 1");
    ProSlider("Leveler mix", p.vC1Mix, 0.f, 1.f, b.c1Mix, "%.2f");
    EndCard();
    BeginCard("output", "Peak & Output", ImVec2(0, fit.beginLast(1)));
    ProSlider("Peak threshold", p.vC2ThreshDb, -40.f, 0.f, b.c2ThreshDb, "%.0f dB");
    ProSlider("Peak ratio", p.vC2Ratio, 2.f, 20.f, b.c2Ratio, "%.1f : 1");
    ProSlider("Makeup", p.vMakeupDb, 0.f, 36.f, b.makeupDb, "%+.1f dB");
    ToggleSwitch("Soft clipper", p.vClipOn);
    ImGui::BeginDisabled(!p.vClipOn.load(kRelaxed));
    ProSlider("Clipper knee", p.vClipKneeDb, -12.f, -1.f, b.clipKneeDb, "%.1f dB");
    ImGui::EndDisabled();
    fit.endLast(1);
    EndCard();
    ImGui::EndGroup();
    SetSliderLabelWidth(0.f);
}

void App::drawClassicCards() {
    auto& p = engine.params;
    auto& m = engine.meters;
    const float avail = ImGui::GetContentRegionAvail().x, gap = S(kGap);
    const float colW = std::floor((avail - gap) * kColumnSplit);
    SetSliderLabelWidth(S(120));
    ColumnFit& fit = classicFit;
    fit.top = ImGui::GetCursorScreenPos().y;
    auto headerToggle = [](const char* id, std::atomic<bool>& a) {
        bool v = a.load(kRelaxed);
        if (CardHeaderToggle(id, &v)) a.store(v, kRelaxed);
        return v;
    };

    ImGui::BeginGroup();
    BeginCard("gate", "Noise Gate", ImVec2(colW, 0));
    {
        const bool on = headerToggle("##gateon", p.gateOn);
        ImGui::PushStyleVar(ImGuiStyleVar_Alpha, on ? 1.f : 0.5f);
        ProSlider("Threshold##gate", p.gateThreshDb, -80.f, -10.f, kGateThresh, "%.0f dB");
        ImGui::PopStyleVar();
        if (on) {
            const bool open = m.gateGain.load(kRelaxed) > 0.5f && engine.running();
            Chip(open ? "OPEN" : "CLOSED", open ? Col(kSafe) : Col(kMuted));
        }
    }
    EndCard();
    BeginCard("comp", "Compressor", ImVec2(colW, fit.beginLast(0)));
    {
        const bool on = headerToggle("##compon", p.compOn);
        ImGui::PushStyleVar(ImGuiStyleVar_Alpha, on ? 1.f : 0.5f);
        ProSlider("Threshold##comp", p.compThreshDb, -50.f, 0.f, kCompThresh, "%.0f dB");
        ProSlider("Ratio", p.compRatio, 1.f, 20.f, kCompRatio, "%.1f : 1", SliderFlags_Log);
        ProSlider("Makeup##comp", p.compMakeupDb, 0.f, 24.f, kCompMakeup, "%+.1f dB");
        GainReductionBar("Gain Reduction", on ? compShown : 0.f);
        ImGui::PopStyleVar();
    }
    fit.endLast(0);
    EndCard();
    ImGui::EndGroup();

    ImGui::SameLine(0, gap);
    ImGui::BeginGroup();
    BeginCard("eq", "EQ", ImVec2(0, fit.beginLast(1)));
    {
        const bool on = headerToggle("##eqon", p.eqOn);
        ImGui::PushStyleVar(ImGuiStyleVar_Alpha, on ? 1.f : 0.5f);
        ProSlider("Low cut", p.eqLowCutHz, 20.f, 300.f, kEqLowCut, "%.0f Hz", SliderFlags_Log);
        ProSlider("Bass (200 Hz)", p.eqLowDb, -12.f, 12.f, 0.f, "%+.1f dB");
        ProSlider("Mid", p.eqMidDb, -12.f, 12.f, 0.f, "%+.1f dB");
        ProSlider("Mid freq", p.eqMidHz, 300.f, 6000.f, kEqMidHz, "%.0f Hz", SliderFlags_Log);
        ProSlider("Air (8 kHz)", p.eqHighDb, -12.f, 12.f, 0.f, "%+.1f dB");
        ImGui::PopStyleVar();
    }
    fit.endLast(1);
    EndCard();
    ImGui::EndGroup();
    SetSliderLabelWidth(0.f);
}

// ---------------------------------------------------------------------------
// Tab 3: Calibrate
// ---------------------------------------------------------------------------
void App::drawCalibrate() {
    const bool running = engine.running();
    BeginPageHeader("Calibrate", !micLevel.ok && !engine.exclusive()
                                     ? "Use the WASAPI Low Latency driver (Setup) so the Windows mic level can be set too."
                                     : "Mic 5\xE2\x80\x93" "10 cm away, headphones on. Record three 5 s takes, then Analyze & Apply.");
    if (micLevel.ok) {
        char v[32];
        std::snprintf(v, sizeof v, "%.0f%%  %+.1f dB", (double)(micLevel.scalar * 100.f), (double)micLevel.db);
        PageHeaderSlot(TelemetryPillWidth("MIC LEVEL", v), S(28));
        TelemetryPill("##miclevel", "MIC LEVEL", v, 0, false);
        Tooltip("Windows input level for this mic. Calibration sets it so your loudest belt peaks at -6 to -3 dB.");
    }
    EndPageHeader();

    // ---- 3-step wizard ----
    const float avail = ImGui::GetContentRegionAvail().x;
    const float conn = S(28);
    const float stepW = std::floor((avail - 2 * conn) / 3.f);
    const float lineH = ImGui::GetTextLineHeight();
    const float btnH = S(34);
    const float is = S(kItemSpacing); // spacing inside the step cards
    const float stepH = std::ceil(2 * S(kPad) + S(26) + is + 2 * lineH + is + S(6) + is + btnH + S(6));
    int nextStep = -1;
    for (int t = 0; t < 3 && nextStep < 0; ++t) if (takes[t].empty()) nextStep = t;

    for (int t = 0; t < 3; ++t) {
        if (t) {
            ImGui::SameLine(0, 0);
            FlowArrow(ImVec2(conn, stepH));
            ImGui::SameLine(0, 0);
        }
        ImGui::PushID(t);
        char cid[16];
        std::snprintf(cid, sizeof cid, "step%d", t);
        BeginCard(cid, nullptr, ImVec2(stepW, stepH));
        const bool rec = recordingTake == t;
        const bool done = !takes[t].empty();
        ImDrawList* dl = ImGui::GetWindowDrawList();
        const ImVec2 p0 = ImGui::GetCursorScreenPos();
        const float w = ImGui::GetContentRegionAvail().x;
        // Badge + title + state.
        const float d = S(26);
        const ImVec2 bc(p0.x + d * 0.5f, p0.y + d * 0.5f);
        const uint32_t bcol = done ? kSafe : rec ? kClip : (t == nextStep ? kAccent : kMuted);
        dl->AddCircleFilled(bc, d * 0.5f, Col(bcol, done || rec || t == nextStep ? 0.18f : 0.10f), 0);
        dl->AddCircle(bc, d * 0.5f - 0.5f, Col(bcol, 0.6f), 0, 1.f);
        char num[4];
        std::snprintf(num, sizeof num, "%d", t + 1);
        ImFont* sf = F().semibold;
        const ImVec2 ns = sf->CalcTextSizeA(sf->FontSize, FLT_MAX, 0, num);
        dl->AddText(sf, sf->FontSize, ImVec2(std::floor(bc.x - ns.x * 0.5f), std::floor(bc.y - ns.y * 0.5f)), Col(bcol), num);
        dl->AddText(sf, sf->FontSize, ImVec2(p0.x + d + S(10), std::floor(p0.y + (d - ns.y) * 0.5f)), Col(kText),
                    kTakeNames[t]);
        const char* state = rec ? "RECORDING" : done ? "DONE" : "PENDING";
        ImFont* hf = F().header;
        const ImVec2 ss = hf->CalcTextSizeA(hf->FontSize, FLT_MAX, 0, state);
        float alpha = 1.f;
        if (rec) alpha = 0.6f + 0.4f * std::sin((float)ImGui::GetTime() * 6.f);
        dl->AddText(hf, hf->FontSize, ImVec2(p0.x + w - ss.x, std::floor(p0.y + (d - ss.y) * 0.5f)),
                    Col(done ? kSafe : rec ? kClip : kMuted, alpha), state);
        ImGui::Dummy(ImVec2(w, d));

        ImGui::PushStyleColor(ImGuiCol_Text, Rgbv(kText2));
        ImGui::TextWrapped("%s", kTakeHints[t]);
        ImGui::PopStyleColor();

        // Progress + button pinned to the bottom of the card.
        ImGui::SetCursorPosY(ImGui::GetWindowHeight() - S(kPad) - btnH - S(kItemSpacing) - S(6));
        const ImVec2 pb = ImGui::GetCursorScreenPos();
        const float prog = rec ? std::max(0.f, engine.recordingProgress()) : done ? 1.f : 0.f;
        dl->AddRectFilled(pb, ImVec2(pb.x + w, pb.y + S(6)), Col(kWell), S(3));
        if (prog > 0.f)
            dl->AddRectFilled(pb, ImVec2(pb.x + w * prog, pb.y + S(6)), Col(rec ? kAccent : kSafe), S(3));
        ImGui::Dummy(ImVec2(w, S(6)));

        char label[48];
        ButtonKind kind = Button_Secondary;
        if (rec) {
            std::snprintf(label, sizeof label, "Cancel  %.1f s###rec", (double)(kTakeSec * (1.f - prog)));
            kind = Button_Danger;
        } else {
            std::snprintf(label, sizeof label, "%s###rec", done ? "Re-record" : "Record");
            if (t == nextStep) kind = Button_Primary;
        }
        ImGui::BeginDisabled(!rec && (!running || recordingTake >= 0));
        if (PillButton(label, ImVec2(w, btnH), kind)) {
            if (rec) { engine.cancelRecording(); recordingTake = -1; }
            else if (engine.startRecording(kTakeSec)) recordingTake = t;
        }
        ImGui::EndDisabled();
        if (!running) Tooltip("Press Start first.");
        EndCard();
        ImGui::PopID();
    }

    // ---- actions ----
    const bool all = !takes[0].empty() && !takes[1].empty() && !takes[2].empty();
    ImGui::BeginDisabled(!all || recordingTake >= 0);
    if (PillButton("Analyze & Apply", ImVec2(0, 0), Button_Primary)) analyzeAndApply();
    ImGui::EndDisabled();
    if (!all) Tooltip("Record all three takes first.");
    ImGui::SameLine();
    if (PillButton("Reset to Defaults", ImVec2(0, 0), Button_Secondary)) {
        engine.params.setVocal(calib::defaults());
        baseline = calib::defaults();
        presetMsg = "Defaults restored (the saved preset is unchanged until you calibrate again).";
    }
    if (!presetMsg.empty()) {
        ImGui::SameLine(0, S(14));
        const float y = ImGui::GetCursorPosY();
        ImGui::SetCursorPosY(y + (ImGui::GetFrameHeight() + S(4) - lineH) * 0.5f);
        ImGui::PushStyleColor(ImGuiCol_Text, Rgbv(kMuted));
        ImGui::TextWrapped("%s", presetMsg.c_str());
        ImGui::PopStyleColor();
    }

    drawCalReport();
}

void App::drawCalReport() {
    if (!calRan) return;
    const calib::Result& r = calResult;
    BeginCard("report", "Calibration Report");
    if (!r.error.empty()) {
        ImGui::PushStyleColor(ImGuiCol_Text, Rgbv(kClip));
        ImGui::TextWrapped("%s", r.error.c_str());
        ImGui::PopStyleColor();
    }
    if (r.ok) {
        char v[96];
        if (std::fabs(r.micDeltaDb) > 0.05f) {
            std::snprintf(v, sizeof v, "%+.1f dB, now %.0f%% (%+.1f dB)", (double)r.micDeltaDb, (double)r.micLevelPct,
                          (double)r.micLevelDb);
            KeyValue("Windows mic level moved", v);
        }
        // Stat tiles.
        ImGui::PushStyleVar(ImGuiStyleVar_CellPadding, ImVec2(S(8), S(4)));
        if (ImGui::BeginTable("tiles", 3, ImGuiTableFlags_SizingStretchSame | ImGuiTableFlags_BordersInnerV)) {
            struct { const char* k; char v[32]; char sub[32]; } tiles[3];
            tiles[0].k = "Mud peak";
            std::snprintf(tiles[0].v, 32, "%.0f Hz", (double)r.mudHz);
            std::snprintf(tiles[0].sub, 32, "%+.1f dB prominence", (double)r.mudProminenceDb);
            tiles[1].k = "Sibilance peak";
            std::snprintf(tiles[1].v, 32, "%.0f Hz", (double)r.sibHz);
            std::snprintf(tiles[1].sub, 32, "%+.1f dB prominence", (double)r.sibProminenceDb);
            tiles[2].k = "Room rumble";
            std::snprintf(tiles[2].v, 32, "%+.1f dB", (double)r.rumbleDb);
            std::snprintf(tiles[2].sub, 32, "30-90 Hz vs 150-500 Hz");
            for (auto& tl : tiles) {
                ImGui::TableNextColumn();
                SectionLabel(tl.k);
                ImGui::PushFont(F().mono);
                ImGui::TextUnformatted(tl.v);
                ImGui::PopFont();
                ImGui::PushStyleColor(ImGuiCol_Text, Rgbv(kMuted));
                ImGui::TextWrapped("%s", tl.sub);
                ImGui::PopStyleColor();
            }
            ImGui::EndTable();
        }
        ImGui::PopStyleVar();

        ImGui::Spacing();
        if (ImGui::BeginTable("calstats", 5,
                              ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_RowBg)) {
            ImGui::TableSetupColumn("Take", ImGuiTableColumnFlags_WidthStretch, 1.4f);
            ImGui::TableSetupColumn("RMS", ImGuiTableColumnFlags_WidthStretch, 1.f);
            ImGui::TableSetupColumn("Peak", ImGuiTableColumnFlags_WidthStretch, 1.f);
            ImGui::TableSetupColumn("Raw peak", ImGuiTableColumnFlags_WidthStretch, 1.f);
            ImGui::TableSetupColumn("Voiced", ImGuiTableColumnFlags_WidthStretch, 0.8f);
            ImGui::TableNextRow(ImGuiTableRowFlags_Headers);
            for (int c = 0; c < 5; ++c) {
                ImGui::TableSetColumnIndex(c);
                SectionLabel(ImGui::TableGetColumnName(c));
            }
            const calib::TakeStats* stt[3] = {&r.noise, &r.soft, &r.belt};
            for (int t = 0; t < 3; ++t) {
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(kTakeNames[t]);
                ImGui::PushFont(F().mono);
                ImGui::TableNextColumn(); ImGui::Text("%.1f dBFS", (double)stt[t]->rmsDb);
                ImGui::TableNextColumn(); ImGui::Text("%.1f dBFS", (double)stt[t]->peakDb);
                ImGui::TableNextColumn(); ImGui::Text("%.1f dBFS", (double)stt[t]->rawPeakDb);
                ImGui::TableNextColumn(); ImGui::Text("%.0f%%", (double)stt[t]->voicedPct);
                ImGui::PopFont();
            }
            ImGui::EndTable();
        }

        if (!r.resonances.empty()) {
            ImGui::Spacing();
            SectionLabel("Resonances");
            const float right = ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x;
            ImFont* hf = F().header;
            bool first = true;
            for (const auto& x : r.resonances) {
                char b[40];
                std::snprintf(b, sizeof b, "%.0f HZ  +%.1f DB", (double)x.hz, (double)x.prominenceDb);
                const float cw = hf->CalcTextSizeA(hf->FontSize, FLT_MAX, 0, b).x + S(14);
                if (!first) {
                    ImGui::SameLine(0, S(6));
                    if (ImGui::GetCursorScreenPos().x + cw > right) ImGui::NewLine();
                }
                Chip(b, Col(kAccent));
                first = false;
            }
        }
    }
    if (!r.notes.empty()) {
        ImGui::Spacing();
        SectionLabel("Notes");
        for (const auto& note : r.notes) {
            const ImVec2 p = ImGui::GetCursorScreenPos();
            ImGui::GetWindowDrawList()->AddCircleFilled(ImVec2(p.x + S(3), p.y + ImGui::GetTextLineHeight() * 0.5f),
                                                        S(2.5f), Col(kAccent), 0);
            ImGui::Indent(S(14));
            ImGui::PushStyleColor(ImGuiCol_Text, Rgbv(kText2));
            ImGui::TextWrapped("%s", note.c_str());
            ImGui::PopStyleColor();
            ImGui::Unindent(S(14));
        }
    }
    EndCard();
}

// ---------------------------------------------------------------------------
// Tab 4: Setup
// ---------------------------------------------------------------------------
bool App::deviceCombo(const char* label, int& idx, bool wantInput, bool wantOutput) {
    const char* preview = idx >= 0 ? devs[idx].name.c_str() : "(none)";
    bool changed = false;
    if (ImGui::BeginCombo(label, preview)) {
        for (int i = 0; i < (int)devs.size(); ++i) {
            const auto& d = devs[i];
            if ((wantInput && d.inputs == 0) || (wantOutput && d.outputs < 2)) continue;
            char name[320];
            std::snprintf(name, sizeof name, "%s  (%u in / %u out)##%d", d.name.c_str(), d.inputs, d.outputs, i);
            if (ImGui::Selectable(name, i == idx)) { idx = i; changed = true; }
        }
        ImGui::EndCombo();
    }
    if (idx >= 0 && ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip | ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("%s", devs[idx].name.c_str());
    return changed;
}

void App::drawSetup() {
    auto& p = engine.params;
    const bool running = engine.running();
    const float avail = ImGui::GetContentRegionAvail().x, gap = S(kGap);
    const float lw = S(124);
    BeginPageHeader("Setup", "Pick your devices and driver, then measure the real round trip.");
    if (running) {
        static const char kStop[] = "STOP AUDIO TO CHANGE DEVICES";
        PageHeaderSlot(ChipWidth(kStop), ImGui::GetTextLineHeight());
        Chip(kStop, Col(kWarm));
    }
    EndPageHeader();
    const float leftW = std::floor((avail - gap) * kColumnSplit);
    ColumnFit& fit = fits[TabSetup];
    fit.top = ImGui::GetCursorScreenPos().y;

    ImGui::BeginGroup();
    BeginCard("device", "Audio Device & Engine", ImVec2(leftW, fit.beginLast(0)));
    ImGui::BeginDisabled(running);
    FormLabel("Driver", lw);
    if (ImGui::BeginCombo("##driver", drivers[driverIdx].name.c_str())) {
        for (int i = 0; i < (int)drivers.size(); ++i) {
            if (ImGui::Selectable(drivers[i].name.c_str(), i == driverIdx) && i != driverIdx) {
                driverIdx = i;
                engine.setDriver(drivers[i]);
                refreshDevices();
            }
        }
        ImGui::EndCombo();
    }
    if (!isAsio() && !engine.exclusive()) {
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() + lw);
        Chip("SHARED MODE ADDS ~10-20 MS", Col(kWarm));
    }
    if (isAsio()) {
        FormLabel("Interface", lw);
        if (deviceCombo("##iface", outDev, true, true)) { inDev = outDev; inCh = outPair = 0; pickRate(); }
    } else {
        FormLabel("Mic", lw);
        if (deviceCombo("##mic", inDev, true, false)) { inCh = 0; pickRate(); }
        FormLabel("Headphones", lw);
        if (deviceCombo("##hp", outDev, false, true)) { outPair = 0; pickRate(); }
        if (engine.exclusive()) {
            FormLabel("Mic mode", lw);
            if (ImGui::BeginCombo("##micmode", kModes[micMode].label)) {
                for (int i = 0; i < (int)std::size(kModes); ++i)
                    if (ImGui::Selectable(kModes[i].label, i == micMode)) micMode = i;
                ImGui::EndCombo();
            }
            FormLabel("Headphone mode", lw);
            if (ImGui::BeginCombo("##hpmode", kModes[hpMode].label)) {
                for (int i = 0; i < (int)std::size(kModes); ++i)
                    if (ImGui::Selectable(kModes[i].label, i == hpMode)) hpMode = i;
                ImGui::EndCombo();
            }
            if (kModes[hpMode].mode != WasapiMode::Shared) {
                ImGui::SetCursorPosX(ImGui::GetCursorPosX() + lw);
                ImGui::PushStyleColor(ImGuiCol_Text, Rgbv(kWarm));
                ImGui::TextWrapped("Exclusive headphones mute every other app, including your music.");
                ImGui::PopStyleColor();
            }
        }
    }
    if (inDev >= 0) {
        char preview[32];
        std::snprintf(preview, sizeof preview, "Input %d", inCh + 1);
        FormLabel("Mic channel", lw);
        if (ImGui::BeginCombo("##inch", preview)) {
            for (unsigned c = 0; c < devs[inDev].inputs; ++c) {
                char n[32];
                std::snprintf(n, sizeof n, "Input %u", c + 1);
                if (ImGui::Selectable(n, (int)c == inCh)) inCh = (int)c;
            }
            ImGui::EndCombo();
        }
    }
    if (outDev >= 0) {
        char preview[32];
        std::snprintf(preview, sizeof preview, "Out %d/%d", outPair * 2 + 1, outPair * 2 + 2);
        FormLabel("Headphone pair", lw);
        if (ImGui::BeginCombo("##outpair", preview)) {
            for (unsigned c = 0; c + 1 < devs[outDev].outputs; c += 2) {
                char n[32];
                std::snprintf(n, sizeof n, "Out %u/%u", c + 1, c + 2);
                if (ImGui::Selectable(n, (int)c / 2 == outPair)) outPair = (int)c / 2;
            }
            ImGui::EndCombo();
        }
    }
    {
        char rateText[32];
        std::snprintf(rateText, sizeof rateText, "%u Hz", rate);
        FormLabel("Sample rate", lw);
        if (ImGui::BeginCombo("##rate", rateText)) {
            for (unsigned r : rates) {
                char n[32];
                std::snprintf(n, sizeof n, "%u Hz", r);
                if (ImGui::Selectable(n, r == rate)) rate = r;
            }
            ImGui::EndCombo();
        }
    }
    FormLabel("Buffer", lw);
    if (engine.exclusive()) {
        ImGui::PushStyleColor(ImGuiCol_Text, Rgbv(kText2));
        ImGui::TextWrapped("Each device's minimum period (automatic)");
        ImGui::PopStyleColor();
    } else if (ImGui::BeginCombo("##buffer", kBuffers[bufIdx].label)) {
        for (int i = isAsio() ? 0 : kFirstFixedBuffer; i < (int)std::size(kBuffers); ++i)
            if (ImGui::Selectable(kBuffers[i].label, i == bufIdx)) bufIdx = i;
        ImGui::EndCombo();
    }
    if (isAsio()) {
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() + lw);
        ImGui::PushStyleColor(ImGuiCol_Text, Rgbv(kMuted));
        ImGui::TextWrapped("Many ASIO drivers fix the buffer in their own control panel.");
        ImGui::PopStyleColor();
    }
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + lw);
    if (PillButton("Rescan Devices", ImVec2(0, 0), Button_Secondary)) refreshDevices();
    ImGui::EndDisabled();

    if (engine.exclusive()) {
        ImGui::Spacing();
        SetSliderLabelWidth(lw);
        ProSlider("Jitter buffer", p.jitterMs, 0.f, 10.f, 1.f, "%.1f ms", 0,
                  "Extra FIFO headroom between the two devices. Live-adjustable: trades latency for robustness "
                  "against crackles.");
        SetSliderLabelWidth(0.f);
    }
    fit.endLast(0);
    EndCard();
    ImGui::EndGroup();

    ImGui::SameLine(0, gap);
    ImGui::BeginGroup();
    BeginCard("latency", "Round-Trip Latency Test");
    {
        ImGui::PushStyleColor(ImGuiCol_Text, Rgbv(kText2));
        ImGui::TextWrapped("Patch a headphone output into the mic input with a cable (turn the volume down first), "
                           "then press Measure. A short click is sent out and timed until it returns.");
        ImGui::PopStyleColor();
        const bool busy = engine.latencyTestBusy();
        const long r = engine.latencyTestResult();
        if (r > 0) {
            char v[32];
            std::snprintf(v, sizeof v, "%.2f ms", 1000.0 * r / (double)std::max(1u, engine.streamSampleRate()));
            ImGui::PushFont(F().monoLarge);
            ImGui::PushStyleColor(ImGuiCol_Text, Rgbv(kAccent));
            ImGui::TextUnformatted(v);
            ImGui::PopStyleColor();
            ImGui::PopFont();
            ImGui::SameLine();
            ImGui::SetCursorPosY(ImGui::GetCursorPosY() + (F().monoLarge->FontSize - ImGui::GetTextLineHeight()) * 0.6f);
            ImGui::PushStyleColor(ImGuiCol_Text, Rgbv(kMuted));
            ImGui::Text("%ld samples", r);
            ImGui::PopStyleColor();
        } else if (r < 0) {
            ImGui::PushStyleColor(ImGuiCol_Text, Rgbv(kWarm));
            ImGui::TextWrapped("No click detected. Check the loopback cable and levels.");
            ImGui::PopStyleColor();
        } else {
            ImGui::PushFont(F().monoLarge);
            ImGui::PushStyleColor(ImGuiCol_Text, Rgbv(kMuted));
            ImGui::TextUnformatted("--.-- ms");
            ImGui::PopStyleColor();
            ImGui::PopFont();
        }
        ImGui::BeginDisabled(!running || busy);
        if (PillButton(busy ? "Measuring...###measure" : "Measure###measure", ImVec2(0, 0), Button_Primary))
            engine.requestLatencyTest();
        ImGui::EndDisabled();
        if (!running) Tooltip("Press Start first.");
    }
    EndCard();

    BeginCard("stream", "Live Stream", ImVec2(0, fit.beginLast(1)));
    if (!running) {
        ImGui::PushStyleColor(ImGuiCol_Text, Rgbv(kMuted));
        ImGui::TextWrapped("Start audio to see live stream details.");
        ImGui::PopStyleColor();
    } else {
        char v[96];
        const float sr = (float)std::max(1u, engine.streamSampleRate());
        if (engine.exclusive()) {
            const auto& w = engine.wasapi();
            const auto& i = w.info();
            std::snprintf(v, sizeof v, "%s, %u Hz, %u-bit", i.captureExclusive ? "Exclusive" : "Shared", i.captureRate,
                          i.captureBits);
            KeyValue("Mic", v, false);
            std::snprintf(v, sizeof v, "%.2f ms", 1000.0 * i.capturePeriod / std::max(1u, i.captureRate));
            KeyValue("Mic period", v);
            std::snprintf(v, sizeof v, "%s, %u Hz, %u-bit", i.renderExclusive ? "Exclusive" : "Shared", i.renderRate,
                          i.renderBits);
            KeyValue("Headphones", v, false);
            std::snprintf(v, sizeof v, "%.2f ms", 1000.0 * i.renderPeriod / std::max(1u, i.renderRate));
            KeyValue("Headphone period", v);
            if (!i.captureExclusive && i.captureMinShared) {
                std::snprintf(v, sizeof v, "%.2f / %.2f ms", 1000.0 * i.captureMinShared / std::max(1u, i.captureRate),
                              i.renderMinShared ? 1000.0 * i.renderMinShared / std::max(1u, i.renderRate) : 0.0);
                KeyValue("Driver min (mic / hp)", v);
                Tooltip("Shared-mode engine period floor each driver allows (IAudioClient3). A USB mic that reports "
                        "10 ms can only go lower in exclusive mode, which needs other apps off the mic.");
            }
            std::snprintf(v, sizeof v, "%.2f ms (+%.1f auto)", (double)w.fifoMs.load(kRelaxed),
                          (double)w.autoJitterMs.load(kRelaxed));
            KeyValue("Jitter buffer fill", v);
            std::snprintf(v, sizeof v, "%+.0f ppm", (double)w.ratePpm.load(kRelaxed));
            KeyValue("Drift trim", v);
        } else {
            const unsigned frames = engine.streamBufferFrames();
            std::snprintf(v, sizeof v, "%u Hz", engine.streamSampleRate());
            KeyValue("Sample rate", v);
            std::snprintf(v, sizeof v, "%u frames (%.2f ms)", frames, 1000.0 * frames / sr);
            KeyValue("Buffer", v);
            std::snprintf(v, sizeof v, "%.2f ms", 1000.0 * engine.streamLatencyFrames() / sr);
            KeyValue("Driver I/O latency", v);
        }
        std::snprintf(v, sizeof v, "%.1f%% (peak %.1f%%)", (double)(100.f * engine.meters.cpuLoad.load(kRelaxed)),
                      (double)(100.f * engine.meters.cpuPeak.load(kRelaxed)));
        KeyValue("DSP load", v);
    }
    fit.endLast(1);
    EndCard();
    ImGui::EndGroup();
}

} // namespace ui
