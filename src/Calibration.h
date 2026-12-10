// Empirical calibration: three 5-second takes (room noise, soft singing, loud
// belt) -> noise floor, RMS, peaks, spectral resonances -> Windows mic level
// and every vocal-chain parameter. Also the small Core Audio helpers it needs
// (endpoint volume, device format, enhancements flag) and preset load/save.
// Runs on the UI thread only.
#pragma once
#include <string>
#include <vector>

#include "VocalChain.h"

namespace calib {

struct TakeStats {
    float rmsDb = -120;      // whole take (noise) or voiced blocks only (singing), after the HPF
    float peakDb = -120;     // after the HPF
    float rawPeakDb = -120;  // raw samples, what the ADC saw
    float voicedPct = 0;     // share of 10 ms blocks above noise + 10 dB
};

struct Resonance { float hz, prominenceDb; };

struct Result {
    bool ok = false;
    std::string error;          // why analysis could not run
    std::vector<std::string> notes; // human-readable findings / warnings

    TakeStats noise, soft, belt;
    float rumbleDb = 0;          // room-noise energy 30-90 Hz relative to 150-500 Hz
    float mudHz = 280, mudProminenceDb = 0;
    float sibHz = 6500, sibProminenceDb = 0;
    std::vector<Resonance> resonances;

    bool beltClipped = false;    // redo the belt take after the level was lowered
    float micDeltaDb = 0;        // applied to the Windows mic level
    float micLevelDb = 0, micLevelPct = 0; // level after calibration

    dsp::VocalSettings settings;
};

// Takes are raw mic samples at `sr`. `micId` empty = don't touch the Windows level.
Result run(std::vector<float> noise, std::vector<float> soft, std::vector<float> belt, float sr,
           const std::wstring& micId);

// The parameters used before any calibration (typical SoloCast at ~45%).
dsp::VocalSettings defaults();

// ---- Core Audio ------------------------------------------------------------
struct MicLevel { bool ok = false; float db = 0, minDb = 0, maxDb = 0, scalar = 0; };
MicLevel getMicLevel(const std::wstring& endpointId);
bool setMicLevelDb(const std::wstring& endpointId, float db);

struct EndpointFormat {
    bool ok = false;
    unsigned rate = 0, bits = 0;
    int enhancements = -1; // 1 on, 0 off, -1 unknown
};
EndpointFormat getEndpointFormat(const std::wstring& endpointId);

// ---- preset file (next to the exe) -----------------------------------------
struct Preset {
    dsp::VocalSettings settings;
    float inputGainDb = 0;
    float micLevelDb = 0;
    bool hasMicLevel = false;
};
std::wstring presetPath();
bool savePreset(const Preset& p);
bool loadPreset(Preset& p);

} // namespace calib
