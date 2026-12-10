// Live-singing vocal chain with zero algorithmic latency: every stage is a
// per-sample IIR filter or a feed-forward gain computer. No lookahead, no
// FFT, no oversampling FIR, no buffering.
//
//   HPF (4th-order Butterworth, 80-100 Hz)
//   -> gentle downward expander (soft knee, limited range: never a hard gate)
//   -> dynamic EQ: 200-350 Hz mud band, 5.5-8 kHz sibilance band
//   -> stage 1: upward + downward leveling compressor (RMS, parallel blend)
//   -> stage 2: fast peak compressor
//      (both compressor detectors listen through a 120-150 Hz side-chain HPF
//       so desk bumps and plosive thumps don't pump the gain)
//   -> makeup gain -> tanh soft clipper above a knee
//   (the -1 dBFS instant-attack brick-wall ceiling runs at the very end of
//    AudioEngine::process, after echo/reverb and headphone volume)
#pragma once
#include "Dsp.h"

namespace dsp {

// A plain snapshot of the chain's settings, read from atomics once per block.
struct VocalSettings {
    float hpfHz = 90.f;

    float expThreshDb = -62.f; // below this the expander starts working
    float expRatio = 1.6f;     // 1.6:1 below threshold - gentle
    float expRangeDb = 10.f;   // maximum attenuation; room tone is only lowered

    float mudHz = 280.f, mudThreshDb = -34.f, mudMaxCutDb = 4.f;
    float sibHz = 6500.f, sibThreshDb = -40.f, sibMaxCutDb = 6.f;

    float scHpfHz = 140.f; // compressor detector high-pass

    float upThreshDb = -34.f; // quieter singing than this is lifted...
    float upMaxDb = 6.f;      // ...by up to this much (never near the noise floor)
    float c1ThreshDb = -27.f, c1Ratio = 2.5f;
    float c1Mix = 1.f; // parallel blend: 1 = fully compressed, 0 = dry
    float c2ThreshDb = -16.f, c2Ratio = 6.f;

    float makeupDb = 9.f;
    bool clipOn = true;
    float clipKneeDb = -6.f; // linear below, tanh above, asymptote 0 dBFS
};

struct VocalChain {
    // Live readouts for the UI (written by the audio thread once per block).
    float expGrDb = 0, mudCutDb = 0, sibCutDb = 0, c1GainDb = 0, c2GrDb = 0;
    bool clipping = false;

    void prepare(float sr) {
        sr_ = sr;
        cache_ = VocalSettings{};
        cache_.hpfHz = -1; // force coefficient update
        for (auto* b : {&hpf1_, &hpf2_, &mudBp_, &sibBp_, &sc1_, &sc2_}) *b = Biquad{};
        expMs_ = c1Ms_ = 1e-7f;
        expGain_ = c1Gain_ = c2Gain_ = 0.f;
        mudEnv_ = sibEnv_ = c2Env_ = 0.f;
        aFast_ = onePoleCoef(1.f, sr);
        aExpRel_ = onePoleCoef(90.f, sr);
        aRms_ = onePoleCoef(10.f, sr);
        aC1Att_ = onePoleCoef(8.f, sr);
        aC1Rel_ = onePoleCoef(140.f, sr);
        aC2Att_ = onePoleCoef(0.5f, sr);
        aC2Rel_ = onePoleCoef(60.f, sr);
        aMudAtt_ = onePoleCoef(8.f, sr);
        aMudRel_ = onePoleCoef(120.f, sr);
        aSibAtt_ = onePoleCoef(1.f, sr);
        aSibRel_ = onePoleCoef(50.f, sr);
    }

    // Recompute filter coefficients only when a frequency changed.
    void update(const VocalSettings& s) {
        if (s.hpfHz != cache_.hpfHz) {
            // 4th-order Butterworth = biquads with Q 0.5412 and 1.3066.
            hpf1_.setHighPass(sr_, s.hpfHz, 0.54119610f);
            hpf2_.setHighPass(sr_, s.hpfHz, 1.30656296f);
        }
        if (s.mudHz != cache_.mudHz) mudBp_.setBandPass(sr_, s.mudHz, 1.2f);
        if (s.sibHz != cache_.sibHz) sibBp_.setBandPass(sr_, std::min(s.sibHz, 0.45f * sr_), 2.5f);
        if (s.scHpfHz != cache_.scHpfHz) {
            sc1_.setHighPass(sr_, s.scHpfHz, 0.54119610f);
            sc2_.setHighPass(sr_, s.scHpfHz, 1.30656296f);
        }
        cache_ = s;
    }

    void process(float* x, unsigned n, const VocalSettings& s) {
        update(s);
        const float expSlope = std::max(0.f, s.expRatio - 1.f);
        const float upSlope = 1.f - 1.f / 2.f; // 2:1 upward
        const float c1Slope = 1.f - 1.f / std::max(1.f, s.c1Ratio);
        const float c2Slope = 1.f - 1.f / std::max(1.f, s.c2Ratio);
        const float mix = std::clamp(s.c1Mix, 0.f, 1.f);
        const float makeup = dbToLin(s.makeupDb);
        const float knee = dbToLin(std::min(s.clipKneeDb, -0.5f));
        const float span = 1.f - knee;
        bool clipped = false;
        float maxExp = 0, maxMud = 0, maxSib = 0, maxC2 = 0;

        for (unsigned k = 0; k < n; ++k) {
            // ---- HPF ---------------------------------------------------------
            float v = hpf2_.process(hpf1_.process(x[k]));

            // ---- expander (RMS detector, dB-domain gain smoothing) ----------
            expMs_ += aRms_ * (v * v - expMs_);
            const float lvl = 4.3429448f * std::log(std::max(expMs_, 1e-12f)); // 10*log10
            const float below = s.expThreshDb - lvl;
            float target = 0.f;
            if (below > -1.5f) {
                const float b = below < 1.5f ? (below + 1.5f) * (below + 1.5f) / 6.f : below; // 3 dB soft knee
                target = -std::min(s.expRangeDb, b * expSlope);
            }
            expGain_ += (target > expGain_ ? aFast_ : aExpRel_) * (target - expGain_);
            v *= dbToLin(expGain_);
            maxExp = std::min(maxExp, expGain_);

            // ---- dynamic EQ: mud ---------------------------------------------
            {
                const float b = mudBp_.process(v);
                const float a = std::fabs(b);
                mudEnv_ += (a > mudEnv_ ? aMudAtt_ : aMudRel_) * (a - mudEnv_);
                const float over = linToDb(mudEnv_) - s.mudThreshDb;
                const float cut = std::clamp(over * 0.5f, 0.f, s.mudMaxCutDb); // 2:1 above threshold
                v += (dbToLin(-cut) - 1.f) * b;
                maxMud = std::max(maxMud, cut);
            }
            // ---- dynamic EQ: sibilance ---------------------------------------
            {
                const float b = sibBp_.process(v);
                const float a = std::fabs(b);
                sibEnv_ += (a > sibEnv_ ? aSibAtt_ : aSibRel_) * (a - sibEnv_);
                const float over = linToDb(sibEnv_) - s.sibThreshDb;
                const float cut = std::clamp(over * 0.6f, 0.f, s.sibMaxCutDb);
                v += (dbToLin(-cut) - 1.f) * b;
                maxSib = std::max(maxSib, cut);
            }

            // ---- side chain ----------------------------------------------------
            const float sc = sc2_.process(sc1_.process(v));

            // ---- stage 1: upward + downward leveler (RMS) ---------------------
            c1Ms_ += aRms_ * (sc * sc - c1Ms_);
            const float l1 = 4.3429448f * std::log(std::max(c1Ms_, 1e-12f));
            float g1 = 0.f;
            {
                const float over = l1 - s.c1ThreshDb; // downward, 6 dB soft knee
                if (over >= 3.f) g1 = -over * c1Slope;
                else if (over > -3.f) g1 = -c1Slope * (over + 3.f) * (over + 3.f) / 12.f;
                const float under = s.upThreshDb - l1; // upward, faded out near the noise floor
                if (under > 0.f) {
                    const float fade = std::clamp((l1 - s.expThreshDb) / 8.f, 0.f, 1.f);
                    g1 += std::min(s.upMaxDb, under * upSlope) * fade;
                }
            }
            c1Gain_ += (g1 < c1Gain_ ? aC1Att_ : aC1Rel_) * (g1 - c1Gain_);
            const float lin1 = mix * dbToLin(c1Gain_) + (1.f - mix); // parallel = phase-coherent gain blend
            v *= lin1;

            // ---- stage 2: peak compressor (detector after stage 1) ------------
            const float a2 = std::fabs(sc * lin1);
            c2Env_ += (a2 > c2Env_ ? aC2Att_ : aC2Rel_) * (a2 - c2Env_);
            const float over2 = linToDb(c2Env_) - s.c2ThreshDb;
            float g2 = 0.f;
            if (over2 >= 1.f) g2 = -over2 * c2Slope;
            else if (over2 > -1.f) g2 = -c2Slope * (over2 + 1.f) * (over2 + 1.f) / 4.f; // 2 dB knee
            c2Gain_ = g2; // envelope already smooth
            v *= dbToLin(c2Gain_);
            maxC2 = std::min(maxC2, c2Gain_);

            // ---- makeup + soft clip ------------------------------------------
            v *= makeup;
            if (s.clipOn) {
                const float a = std::fabs(v);
                if (a > knee) {
                    const float y = knee + span * std::tanh((a - knee) / span); // C1-continuous at the knee
                    v = v < 0 ? -y : y;
                    clipped = true;
                }
            }
            x[k] = v;
        }
        expGrDb = maxExp;
        mudCutDb = maxMud;
        sibCutDb = maxSib;
        c1GainDb = c1Gain_;
        c2GrDb = maxC2;
        clipping = clipped;
    }

private:
    float sr_ = 48000.f;
    VocalSettings cache_;
    Biquad hpf1_, hpf2_, mudBp_, sibBp_, sc1_, sc2_;
    float expMs_ = 0, expGain_ = 0, c1Ms_ = 0, c1Gain_ = 0, c2Env_ = 0, c2Gain_ = 0;
    float mudEnv_ = 0, sibEnv_ = 0;
    float aFast_ = 0, aExpRel_ = 0, aRms_ = 0, aC1Att_ = 0, aC1Rel_ = 0, aC2Att_ = 0, aC2Rel_ = 0;
    float aMudAtt_ = 0, aMudRel_ = 0, aSibAtt_ = 0, aSibRel_ = 0;
};

} // namespace dsp
