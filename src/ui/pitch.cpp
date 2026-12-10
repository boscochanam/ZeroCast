#include "pitch.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace ui {

namespace {
constexpr float kMinHz = 65.f;    // C2: lowest sung bass note
constexpr float kMaxHz = 1100.f;  // ~C#6: above any sung fundamental
constexpr float kGateRms = 0.0032f; // -50 dBFS: quieter windows are "unvoiced"
constexpr float kYinThresh = 0.15f;

int decimationFor(float sr) { return std::clamp((int)std::lround(sr / 24000.f), 1, 4); }
} // namespace

int PitchTracker::rawFor(float sampleRate) { return kN * decimationFor(sampleRate); }

void PitchTracker::analyze(const float* in, int n, float sr) {
    const int dec = decimationFor(sr);
    const int m = std::min(kN, n / dec);
    const float fs = sr / (float)dec;
    voiced = false;
    if (m < kN / 2) return;

    // Box-filter decimate to ~24 kHz (plenty for voice fundamentals) and remove DC.
    float mean = 0.f;
    for (int i = 0; i < m; ++i) {
        float s = 0.f;
        for (int k = 0; k < dec; ++k) s += in[i * dec + k];
        x_[i] = s / (float)dec;
        mean += x_[i];
    }
    mean /= (float)m;
    float energy = 0.f;
    for (int i = 0; i < m; ++i) { x_[i] -= mean; energy += x_[i] * x_[i]; }
    if (std::sqrt(energy / (float)m) < kGateRms) { histN = 0; return; }

    const int tauMin = std::max(2, (int)(fs / kMaxHz));
    const int tauMax = std::min(m / 2 - 1, (int)std::ceil(fs / kMinHz));
    const int w = m - tauMax;

    // YIN: difference function, then cumulative-mean normalisation.
    d_[0] = 1.f;
    float running = 0.f;
    for (int tau = 1; tau <= tauMax; ++tau) {
        float s = 0.f;
        const float* a = x_;
        const float* b = x_ + tau;
        for (int j = 0; j < w; ++j) {
            const float e = a[j] - b[j];
            s += e * e;
        }
        running += s;
        d_[tau] = running > 0.f ? s * (float)tau / running : 1.f;
    }

    // First dip under the threshold, then walk to its local minimum.
    int best = -1;
    for (int tau = tauMin; tau <= tauMax; ++tau) {
        if (d_[tau] < kYinThresh) {
            while (tau + 1 <= tauMax && d_[tau + 1] < d_[tau]) ++tau;
            best = tau;
            break;
        }
    }
    if (best < 0) { histN = 0; return; }

    // Parabolic interpolation around the minimum for sub-sample period.
    float t = (float)best;
    if (best > 1 && best < tauMax) {
        const float a = d_[best - 1], b = d_[best], c = d_[best + 1];
        const float den = a - 2.f * b + c;
        if (std::fabs(den) > 1e-9f) t += 0.5f * (a - c) / den;
    }
    const float f = fs / t;
    if (f < kMinHz || f > kMaxHz) { histN = 0; return; }

    // Median of the last three estimates rejects single-window octave slips.
    hist_[0] = hist_[1];
    hist_[1] = hist_[2];
    hist_[2] = f;
    histN = std::min(histN + 1, 3);
    float est = f;
    if (histN == 3) {
        const float p = hist_[0], q = hist_[1], r = hist_[2];
        est = std::max(std::min(p, q), std::min(std::max(p, q), r));
    }
    hz = est;
    midi = 69.f + 12.f * std::log2(est / 440.f);
    confidence = 1.f - d_[best];
    voiced = true;
}

void NoteName(float midi, char* buf, int size, int* cents) {
    static const char* const kNames[12] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
    const int note = (int)std::lround(midi);
    if (cents) *cents = (int)std::lround((midi - (float)note) * 100.f);
    const int idx = ((note % 12) + 12) % 12;
    const int octave = (int)std::floor(note / 12.0) - 1;
    std::snprintf(buf, (size_t)size, "%s%d", kNames[idx], octave);
}

} // namespace ui
