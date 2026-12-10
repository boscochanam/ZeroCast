// Singing-pitch detector (YIN) that runs on the UI thread over the newest
// ~43 ms of raw mic audio from AudioEngine's tap. Fixed buffers only.
#pragma once

namespace ui {

struct PitchTracker {
    static constexpr int kMaxRaw = 4096; // 1024 analysis samples at up to 4x decimation
    static constexpr int kN = 1024;      // analysis window after decimation (~43 ms at 24 kHz)

    // Results.
    bool voiced = false;
    float hz = 0.f, midi = 0.f, confidence = 0.f;

    // Raw samples needed for a given stream rate.
    static int rawFor(float sampleRate);
    // Analyse `n` raw samples (n == rawFor(sr)).
    void analyze(const float* raw, int n, float sampleRate);
    void reset() { voiced = false; histN = 0; }

    float raw[kMaxRaw] = {};

private:
    float x_[kN] = {};
    float d_[kN / 2] = {};
    float hist_[3] = {};
    int histN = 0;
};

// "A#4" style name for a MIDI note number; cents = deviation from nearest note.
void NoteName(float midi, char* buf, int size, int* cents);

} // namespace ui
