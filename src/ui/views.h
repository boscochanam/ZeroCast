// Application state + the four views (Perform, Vocal Chain, Calibrate, Setup)
// under a slim top bar. UI thread only; talks to the audio thread solely
// through AudioEngine::params / meters (relaxed atomics).
#pragma once
#include <cstdint>
#include <string>
#include <vector>

#include "../AudioEngine.h"
#include "../Calibration.h"
#include "../MusicLevel.h"
#include "pitch.h"
#include "widgets.h"

namespace ui {

// Ballistics for one meter: smooth fall, peak hold, clip latch.
struct ColumnFit {
    float top = 0.f, used = 0.f;
    float natural[2] = {0.f, 0.f}; // content height of each column's last card
    float total[2] = {0.f, 0.f};   // each column's natural height
    float beginLast(int col);      // height for the column's last card (0 = fit content)
    void endLast(int col);         // call inside that card, just before EndCard()
};

struct MeterState {
    float db = -90.f, holdDb = -90.f;
    double holdTime = 0.0;
    bool clip = false;
    void update(float peakLin, float clipLin, float dt, double now);
};

class App {
public:
    App();
    void init();     // load preset + scan devices
    void draw();     // one frame: call between ImGui::NewFrame and Render
    void shutdown(); // stop audio before COM/D3D go away

private:
    enum Tab { TabPerform, TabVocal, TabCalibrate, TabSetup };

    // ---- per-frame ----
    void poll();
    void drawHeader();
    void drawAlerts();
    void drawPerform();
    void drawVocal();
    void drawCalibrate();
    void drawSetup();

    void drawFlowStrip();
    void drawEqCard();
    void drawVocalCards();
    void drawClassicCards();
    void drawCalReport();

    // ---- actions ----
    void loadPreset();
    void refreshDevices();
    void pickRate();
    void startStop();
    void setBypass(bool on);
    void clearBypass(); // drop the bypass flag without restoring (a mode was chosen)
    void finishTake();
    void analyzeAndApply();
    bool isAsio() const { return engine.api() == RtAudio::WINDOWS_ASIO; }
    const std::wstring& micEndpoint() const;
    const std::wstring& outEndpoint() const;
    void pollMicInfo(double now);
    bool deviceCombo(const char* label, int& idx, bool wantInput, bool wantOutput);
    float rttMs() const;

    AudioEngine engine;
    Tab tab = TabPerform;

    // devices
    std::vector<DriverChoice> drivers;
    int driverIdx = 0;
    std::vector<DeviceInfo> devs;
    std::vector<unsigned> rates; // common rates for the chosen pair (refreshed on change)
    int inDev = -1, outDev = -1, inCh = 0, outPair = 0;
    unsigned rate = 48000;
    int bufIdx = 0;
    int micMode = 0, hpMode = 2; // index into kModes
    std::string error;
    bool errorDismissed = false;

    // stall detection
    uint64_t lastCallbacks = 0, lastCaptured = 0;
    double lastCallbackTime = 0, lastCaptureTime = 0;
    bool stalled = false, micSilent = false;

    // metering
    MeterState inM, outM;
    widgets::LevelHistory history;
    float grShown = 0.f, cpuShown = 0.f;
    float expShown = 0, mudShown = 0, sibShown = 0, levShown = 0, peakShown = 0, compShown = 0, boostShown = 0, limShown = 0;
    double clipActiveUntil = 0;
    // pitch (UI-thread YIN over the engine's mic tap)
    PitchTracker pitch;
    uint64_t pitchPos = 0;      // tap position at the last analysis
    double pitchSampleTime = 0; // when the tap last advanced
    double lastVoicedTime = -10;
    float heldMidi = 0.f, heldHz = 0.f;
    widgets::PitchHistory pitchHistory;
    int graphMode = 0; // 0 = Level, 1 = Pitch
    float perfRightH = 0.f; // right column height last frame (left card matches it)
    ColumnFit fits[4];      // per tab
    ColumnFit classicFit;   // Classic Chain cards on the Vocal tab
    bool pageScrolls = false;

    // bypass (UI-side: switches the existing stage flags off and back on)
    bool bypassed = false;
    struct { bool vocal, gate, eq, comp; float boost; } snap{};

    // calibration
    static constexpr float kTakeSec = 5.f;
    std::vector<float> takes[3];
    int recordingTake = -1;
    float takeRate = 0;
    calib::Result calResult;
    bool calRan = false;
    std::string presetMsg;
    dsp::VocalSettings baseline; // reset target for the fine-tune sliders
    bool watchLevel = false;
    float expectedLevelDb = 0;
    calib::MicLevel micLevel;
    calib::EndpointFormat micFormat;
    std::wstring micInfoFor;
    double micInfoTime = -10;

    // music level
    MusicLevel music;
    float musicPct = 100.f;
    double musicTime = -10;
};

} // namespace ui
