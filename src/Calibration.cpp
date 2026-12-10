#include "Calibration.h"

#include <windows.h>
#include <endpointvolume.h>
#include <mmdeviceapi.h>
#include <mmreg.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>
#include <complex>
#include <cstdio>
#include <fstream>
#include <sstream>

using Microsoft::WRL::ComPtr;

namespace calib {
namespace {

constexpr PROPERTYKEY kDeviceFormat = {{0xf19f064d, 0x082c, 0x4e27, {0xbc, 0x73, 0x68, 0x82, 0xa1, 0xbb, 0x8e, 0x4c}}, 0};
constexpr PROPERTYKEY kDisableSysFx = {{0x1da5d803, 0xd492, 0x4edd, {0x8c, 0x23, 0xe0, 0xc0, 0xff, 0xee, 0x7f, 0x0e}}, 5};

// Belt peaks should land here (raw dBFS): loud enough to keep the noise floor
// far below the voice, with headroom for the unexpected.
constexpr float kBeltPeakTargetDb = -4.5f, kBeltPeakLowDb = -6.f, kBeltPeakHighDb = -3.f;
constexpr float kClipDb = -0.3f;
constexpr float kSkipSec = 0.3f; // ignore the click / reaction time at the start of a take

float powDb(double meanSquare) { return static_cast<float>(10.0 * std::log10(std::max(meanSquare, 1e-12))); }
float ampDb(float a) { return 20.f * std::log10(std::max(a, 1e-6f)); }

ComPtr<IMMDevice> device(const std::wstring& id) {
    ComPtr<IMMDeviceEnumerator> en;
    ComPtr<IMMDevice> dev;
    if (id.empty()) return dev;
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&en)))) return dev;
    en->GetDevice(id.c_str(), &dev);
    return dev;
}

std::vector<float> highPass(const std::vector<float>& x, float sr, float hz) {
    dsp::Biquad a, b;
    a.setHighPass(sr, hz, 0.54119610f);
    b.setHighPass(sr, hz, 1.30656296f);
    std::vector<float> y(x.size());
    for (size_t i = 0; i < x.size(); ++i) y[i] = b.process(a.process(x[i]));
    return y;
}

// 10 ms block mean squares.
std::vector<double> blockPower(const std::vector<float>& x, size_t block, size_t skip) {
    std::vector<double> out;
    for (size_t i = skip; i + block <= x.size(); i += block) {
        double s = 0;
        for (size_t k = 0; k < block; ++k) s += double(x[i + k]) * x[i + k];
        out.push_back(s / block);
    }
    return out;
}

float percentile(std::vector<float> v, float p) {
    if (v.empty()) return -120.f;
    const size_t i = std::min(v.size() - 1, static_cast<size_t>(p * (v.size() - 1)));
    std::nth_element(v.begin(), v.begin() + i, v.end());
    return v[i];
}

// Iterative radix-2 FFT.
void fft(std::vector<std::complex<float>>& a) {
    const size_t n = a.size();
    for (size_t i = 1, j = 0; i < n; ++i) {
        size_t bit = n >> 1;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i < j) std::swap(a[i], a[j]);
    }
    for (size_t len = 2; len <= n; len <<= 1) {
        const float ang = -2.f * dsp::kPi / static_cast<float>(len);
        const std::complex<float> wl(std::cos(ang), std::sin(ang));
        for (size_t i = 0; i < n; i += len) {
            std::complex<float> w(1.f, 0.f);
            for (size_t k = 0; k < len / 2; ++k) {
                const auto u = a[i + k], v = a[i + k + len / 2] * w;
                a[i + k] = u + v;
                a[i + k + len / 2] = u - v;
                w *= wl;
            }
        }
    }
}

constexpr size_t kFft = 4096;

// Welch power spectrum (dB per bin) over the given segments.
std::vector<float> spectrum(const std::vector<const std::vector<float>*>& takes,
                            const std::vector<std::vector<bool>>& voiced, size_t block) {
    std::vector<double> acc(kFft / 2 + 1, 0.0);
    std::vector<float> win(kFft);
    for (size_t i = 0; i < kFft; ++i) win[i] = 0.5f - 0.5f * std::cos(2.f * dsp::kPi * i / (kFft - 1));
    size_t frames = 0;
    std::vector<std::complex<float>> buf(kFft);
    for (size_t t = 0; t < takes.size(); ++t) {
        const auto& x = *takes[t];
        for (size_t start = 0; start + kFft <= x.size(); start += kFft / 2) {
            // Only frames that are mostly voice (or everything for the noise take).
            if (!voiced.empty() && !voiced[t].empty()) {
                size_t v = 0, c = 0;
                for (size_t b = start / block; b < (start + kFft) / block && b < voiced[t].size(); ++b, ++c) v += voiced[t][b];
                if (c == 0 || v * 4 < c * 3) continue;
            }
            for (size_t i = 0; i < kFft; ++i) buf[i] = {x[start + i] * win[i], 0.f};
            fft(buf);
            for (size_t i = 0; i <= kFft / 2; ++i) acc[i] += std::norm(buf[i]);
            ++frames;
        }
    }
    std::vector<float> db(kFft / 2 + 1, -200.f);
    if (frames == 0) return {};
    for (size_t i = 0; i <= kFft / 2; ++i) db[i] = powDb(acc[i] / frames);
    return db;
}

float bandPowerDb(const std::vector<float>& specDb, float sr, float lo, float hi) {
    double s = 0;
    for (size_t i = 0; i < specDb.size(); ++i) {
        const float f = i * sr / kFft;
        if (f >= lo && f <= hi) s += std::pow(10.0, specDb[i] / 10.0);
    }
    return powDb(s);
}

// Prominence = spectrum minus its +-1/3-octave average: what sticks out.
std::vector<float> prominence(const std::vector<float>& specDb, float sr) {
    const size_t n = specDb.size();
    std::vector<float> p(n, 0.f);
    for (size_t i = 1; i < n; ++i) {
        const float f = i * sr / kFft;
        const size_t lo = std::max<size_t>(1, static_cast<size_t>(f * 0.794f * kFft / sr));
        const size_t hi = std::min(n - 1, static_cast<size_t>(f * 1.26f * kFft / sr) + 1);
        double s = 0;
        for (size_t k = lo; k <= hi; ++k) s += specDb[k];
        p[i] = specDb[i] - static_cast<float>(s / (hi - lo + 1));
    }
    return p;
}

Resonance peakIn(const std::vector<float>& prom, const std::vector<float>& specDb, float sr, float lo, float hi, float fallback) {
    Resonance best{fallback, -99.f};
    for (size_t i = 1; i < prom.size(); ++i) {
        const float f = i * sr / kFft;
        if (f < lo || f > hi) continue;
        // Light smoothing over 3 bins so one noisy bin doesn't win.
        const float v = (prom[i - 1] + prom[i] + prom[std::min(i + 1, prom.size() - 1)]) / 3.f;
        if (v > best.prominenceDb && specDb[i] > -150.f) best = {f, v};
    }
    if (best.prominenceDb < 0.5f) best.hz = fallback; // nothing really sticks out
    return best;
}

// Same band-pass + envelope as VocalChain's dynamic EQ, so the thresholds are
// in exactly the detector's units.
std::vector<float> bandEnvelopeDb(const std::vector<const std::vector<float>*>& takes,
                                  const std::vector<std::vector<bool>>& voiced, size_t block, float sr,
                                  float hz, float q, float attMs, float relMs) {
    std::vector<float> out;
    const float att = dsp::onePoleCoef(attMs, sr), rel = dsp::onePoleCoef(relMs, sr);
    for (size_t t = 0; t < takes.size(); ++t) {
        dsp::Biquad bp;
        bp.setBandPass(sr, std::min(hz, 0.45f * sr), q);
        float env = 0, blockMax = 0;
        const auto& x = *takes[t];
        for (size_t i = 0; i < x.size(); ++i) {
            const float a = std::fabs(bp.process(x[i]));
            env += (a > env ? att : rel) * (a - env);
            blockMax = std::max(blockMax, env);
            if ((i + 1) % block == 0) {
                const size_t b = i / block;
                if (b < voiced[t].size() && voiced[t][b]) out.push_back(dsp::linToDb(blockMax));
                blockMax = 0;
            }
        }
    }
    return out;
}

} // namespace

dsp::VocalSettings derive(float N, float S, float B, float Bp, float hpfHz) {
    dsp::VocalSettings s;
    s.hpfHz = hpfHz;
    // Expander: just above the room, well below the softest singing.
    s.expThreshDb = std::min(N + 8.f, S - 12.f);
    s.expRatio = 1.6f;
    s.expRangeDb = 10.f;
    // Stage 1 levels the 25-40 dB singing range: lift soft lines, pull the
    // loud ones down, threshold half way between the two.
    s.upThreshDb = S + 2.f;
    s.upMaxDb = std::clamp(0.3f * (B - S), 3.f, 8.f);
    s.c1ThreshDb = S + 0.5f * (B - S);
    s.c1Ratio = 2.5f;
    s.c1Mix = 1.f;
    const float red1 = std::max(0.f, B - s.c1ThreshDb) * (1.f - 1.f / s.c1Ratio);
    const float B1 = B - red1, Bp1 = Bp - red1;
    // Stage 2 only touches the belt's transients.
    s.c2ThreshDb = Bp1 - 6.f;
    s.c2Ratio = 8.f;
    const float Bp2 = Bp1 - 6.f * (1.f - 1.f / s.c2Ratio);
    // Makeup: the voice has to sit on top of a mastered backing track (~-9
    // dBFS RMS), so aim the belt RMS at -10 dBFS. Belt transients may reach
    // +2 dBFS before the tanh clipper (knee -6, asymptote 0), which rounds
    // them off softly; the -1 dBFS ceiling catches the rest.
    s.makeupDb = std::clamp(std::min(-10.f - B1, 2.f - Bp2), 0.f, 36.f);
    s.scHpfHz = 140.f;
    return s;
}

dsp::VocalSettings defaults() {
    dsp::VocalSettings s = derive(-70.f, -38.f, -18.f, -6.f, 90.f);
    s.mudThreshDb = -34.f;
    s.sibThreshDb = -40.f;
    return s;
}

Result run(std::vector<float> noise, std::vector<float> soft, std::vector<float> belt, float sr,
           const std::wstring& micId) {
    Result r;
    const size_t skip = static_cast<size_t>(kSkipSec * sr), block = static_cast<size_t>(0.01f * sr);
    for (auto* t : {&noise, &soft, &belt})
        if (t->size() < skip + kFft * 2) { r.error = "A take is too short. Record all three."; return r; }

    auto rawPeak = [&](const std::vector<float>& x) {
        float p = 0;
        for (size_t i = skip; i < x.size(); ++i) p = std::max(p, std::fabs(x[i]));
        return ampDb(p);
    };

    // ---- 1. Windows mic level: belt peaks at -6..-3 dBFS raw ---------------
    const float beltRaw = rawPeak(belt);
    float delta = 0.f;
    if (beltRaw > kClipDb) {
        r.beltClipped = true;
        delta = -6.f;
    } else if (beltRaw < kBeltPeakLowDb || beltRaw > kBeltPeakHighDb) {
        delta = kBeltPeakTargetDb - beltRaw;
    }
    if (!micId.empty()) {
        MicLevel lv = getMicLevel(micId);
        if (lv.ok && std::fabs(delta) > 0.1f) {
            const float requested = delta;
            const float want = std::clamp(lv.db + delta, lv.minDb, lv.maxDb);
            if (setMicLevelDb(micId, want)) {
                const MicLevel after = getMicLevel(micId);
                delta = after.ok ? after.db - lv.db : want - lv.db;
                if (std::fabs(requested - delta) > 0.5f)
                    r.notes.push_back("The Windows mic level hit the end of its range.");
            } else {
                delta = 0.f;
                r.notes.push_back("Could not change the Windows mic level; calibrated at the current level.");
            }
        } else if (!lv.ok) {
            delta = 0.f;
        }
        lv = getMicLevel(micId);
        if (lv.ok) { r.micLevelDb = lv.db; r.micLevelPct = lv.scalar * 100.f; }
    } else {
        delta = 0.f;
    }
    r.micDeltaDb = delta;
    if (r.beltClipped) {
        if (delta < -0.1f) {
            char b[160];
            std::snprintf(b, sizeof b, "The belt take clipped. The Windows mic level was lowered by %.1f dB: record the "
                                       "takes again, then press Analyze.", -delta);
            r.notes.push_back(b);
        } else {
            r.notes.push_back("The belt take clipped. Turn the Windows mic level down (mmsys.cpl > Recording > Levels) "
                              "and record the takes again.");
        }
        r.error = "Belt take clipped";
        return r;
    }
    if (std::fabs(delta) > 0.1f) {
        // The level control scales everything the mic sends, so rescale the
        // takes instead of asking for them again.
        const float g = dsp::dbToLin(delta);
        for (auto* t : {&noise, &soft, &belt}) for (float& v : *t) v *= g;
    }

    // ---- 2. HPF corner from the room's rumble ------------------------------
    const std::vector<const std::vector<float>*> noiseOnly{&noise};
    const auto noiseSpec = spectrum(noiseOnly, {}, block);
    r.rumbleDb = bandPowerDb(noiseSpec, sr, 30.f, 90.f) - bandPowerDb(noiseSpec, sr, 150.f, 500.f);
    const float hpfHz = r.rumbleDb > 6.f ? 100.f : r.rumbleDb > 0.f ? 90.f : 80.f;

    const auto nH = highPass(noise, sr, hpfHz), sH = highPass(soft, sr, hpfHz), bH = highPass(belt, sr, hpfHz);

    // ---- 3. levels -----------------------------------------------------------
    auto stats = [&](const std::vector<float>& raw, const std::vector<float>& h, float floorDb, bool singing,
                     std::vector<bool>& voiced) {
        TakeStats t;
        t.rawPeakDb = rawPeak(raw);
        float pk = 0;
        for (size_t i = skip; i < h.size(); ++i) pk = std::max(pk, std::fabs(h[i]));
        t.peakDb = ampDb(pk);
        const auto pw = blockPower(h, block, 0);
        voiced.assign(pw.size(), false);
        double sum = 0;
        size_t cnt = 0;
        for (size_t b = skip / block; b < pw.size(); ++b) {
            const bool v = !singing || powDb(pw[b]) > floorDb + 10.f;
            voiced[b] = v && singing;
            if (v) { sum += pw[b]; ++cnt; }
        }
        t.rmsDb = cnt ? powDb(sum / cnt) : -120.f;
        t.voicedPct = singing && !pw.empty() ? 100.f * cnt / (pw.size() - skip / block) : 0.f;
        return t;
    };
    std::vector<bool> vN, vS, vB;
    r.noise = stats(noise, nH, 0, false, vN);
    r.soft = stats(soft, sH, r.noise.rmsDb, true, vS);
    r.belt = stats(belt, bH, r.noise.rmsDb, true, vB);

    if (r.soft.voicedPct < 20.f || r.belt.voicedPct < 20.f) {
        r.error = "Not enough singing was detected. Sing continuously for the whole 5 seconds of each take.";
        return r;
    }

    // ---- 4. spectrum: resonances, mud, sibilance ---------------------------
    const std::vector<const std::vector<float>*> sung{&sH, &bH};
    const std::vector<std::vector<bool>> sungVoiced{vS, vB};
    const auto spec = spectrum(sung, sungVoiced, block);
    if (!spec.empty()) {
        const auto prom = prominence(spec, sr);
        const Resonance mud = peakIn(prom, spec, sr, 200.f, 350.f, 280.f);
        const Resonance sib = peakIn(prom, spec, sr, 5500.f, 8000.f, 6500.f);
        r.mudHz = mud.hz; r.mudProminenceDb = mud.prominenceDb;
        r.sibHz = sib.hz; r.sibProminenceDb = sib.prominenceDb;
        // Top 3 resonances 150 Hz - 10 kHz, at least 1/3 octave apart.
        std::vector<Resonance> cands;
        for (size_t i = 2; i + 2 < prom.size(); ++i) {
            const float f = i * sr / kFft;
            if (f < 150.f || f > 10000.f) continue;
            if (prom[i] > prom[i - 1] && prom[i] >= prom[i + 1] && prom[i] > 2.f) cands.push_back({f, prom[i]});
        }
        std::sort(cands.begin(), cands.end(), [](auto& a, auto& b) { return a.prominenceDb > b.prominenceDb; });
        for (const auto& c : cands) {
            bool tooClose = false;
            for (const auto& k : r.resonances) tooClose |= std::fabs(std::log2(c.hz / k.hz)) < 1.f / 3.f;
            if (!tooClose) r.resonances.push_back(c);
            if (r.resonances.size() == 3) break;
        }
    }

    // ---- 5. parameters --------------------------------------------------------
    r.settings = derive(r.noise.rmsDb, r.soft.rmsDb, r.belt.rmsDb, r.belt.peakDb, hpfHz);
    r.settings.mudHz = r.mudHz;
    r.settings.sibHz = r.sibHz;
    // Dynamic EQ thresholds from the detector's own distribution: mud cuts in
    // on the fullest 25% of the singing, de-essing on the hottest 10%.
    r.settings.mudThreshDb = percentile(bandEnvelopeDb(sung, sungVoiced, block, sr, r.mudHz, 1.2f, 8.f, 120.f), 0.75f);
    r.settings.sibThreshDb = percentile(bandEnvelopeDb(sung, sungVoiced, block, sr, r.sibHz, 2.5f, 1.f, 50.f), 0.90f);
    r.ok = true;

    // ---- 6. findings -----------------------------------------------------------
    char buf[256];
    const float range = r.belt.rmsDb - r.soft.rmsDb;
    std::snprintf(buf, sizeof buf, "Singing dynamic range (soft to belt RMS): %.1f dB.", range);
    r.notes.push_back(buf);
    if (r.soft.rmsDb - r.noise.rmsDb < 15.f) {
        std::snprintf(buf, sizeof buf,
                      "Soft singing is only %.0f dB above the room. Move closer to the mic (5-10 cm) or quiet the room.",
                      r.soft.rmsDb - r.noise.rmsDb);
        r.notes.push_back(buf);
    }
    if (r.noise.rmsDb > -60.f) r.notes.push_back("The room is noisy (above -60 dBFS). Fans, PC or traffic noise will be audible in quiet parts.");
    if (r.rumbleDb > 6.f) r.notes.push_back("Strong low rumble in the room recording (desk or floor vibration): HPF raised to 100 Hz.");
    if (r.micLevelPct > 0 && (r.micLevelPct < 35.f || r.micLevelPct > 55.f)) {
        std::snprintf(buf, sizeof buf,
                      "The Windows mic level ended at %.0f%%, outside the 35-55%% range. %s",
                      r.micLevelPct, r.micLevelPct > 55.f ? "Sing closer to the mic." : "Back off the mic a little.");
        r.notes.push_back(buf);
    }
    return r;
}

// ---- Core Audio ------------------------------------------------------------
MicLevel getMicLevel(const std::wstring& id) {
    MicLevel m;
    auto dev = device(id);
    ComPtr<IAudioEndpointVolume> ev;
    if (!dev || FAILED(dev->Activate(__uuidof(IAudioEndpointVolume), CLSCTX_ALL, nullptr, &ev))) return m;
    float inc = 0;
    m.ok = SUCCEEDED(ev->GetMasterVolumeLevel(&m.db)) && SUCCEEDED(ev->GetVolumeRange(&m.minDb, &m.maxDb, &inc)) &&
           SUCCEEDED(ev->GetMasterVolumeLevelScalar(&m.scalar));
    return m;
}

bool setMicLevelDb(const std::wstring& id, float db) {
    auto dev = device(id);
    ComPtr<IAudioEndpointVolume> ev;
    if (!dev || FAILED(dev->Activate(__uuidof(IAudioEndpointVolume), CLSCTX_ALL, nullptr, &ev))) return false;
    return SUCCEEDED(ev->SetMasterVolumeLevel(db, nullptr));
}

EndpointFormat getEndpointFormat(const std::wstring& id) {
    EndpointFormat f;
    auto dev = device(id);
    ComPtr<IPropertyStore> ps;
    if (!dev || FAILED(dev->OpenPropertyStore(STGM_READ, &ps))) return f;
    PROPVARIANT v;
    PropVariantInit(&v);
    if (SUCCEEDED(ps->GetValue(kDeviceFormat, &v)) && v.vt == VT_BLOB && v.blob.cbSize >= sizeof(WAVEFORMATEX)) {
        const auto* w = reinterpret_cast<const WAVEFORMATEX*>(v.blob.pBlobData);
        f.rate = w->nSamplesPerSec;
        f.bits = w->wBitsPerSample;
        if (w->wFormatTag == WAVE_FORMAT_EXTENSIBLE && v.blob.cbSize >= sizeof(WAVEFORMATEXTENSIBLE))
            f.bits = reinterpret_cast<const WAVEFORMATEXTENSIBLE*>(w)->Samples.wValidBitsPerSample;
        f.ok = true;
    }
    PropVariantClear(&v);
    PropVariantInit(&v);
    if (SUCCEEDED(ps->GetValue(kDisableSysFx, &v)) && v.vt == VT_UI4) f.enhancements = v.ulVal == 1 ? 0 : 1;
    PropVariantClear(&v);
    return f;
}

// ---- preset ------------------------------------------------------------------
std::wstring presetPath() {
    wchar_t buf[MAX_PATH];
    const DWORD n = GetModuleFileNameW(nullptr, buf, MAX_PATH);
    std::wstring p(buf, n);
    const size_t slash = p.find_last_of(L"\\/");
    return (slash == std::wstring::npos ? L"" : p.substr(0, slash + 1)) + L"vocal_preset.ini";
}

#define PRESET_FIELDS(X)                                                                                         \
    X(hpfHz) X(expThreshDb) X(expRatio) X(expRangeDb) X(mudHz) X(mudThreshDb) X(mudMaxCutDb) X(sibHz)           \
    X(sibThreshDb) X(sibMaxCutDb) X(scHpfHz) X(upThreshDb) X(upMaxDb) X(c1ThreshDb) X(c1Ratio) X(c1Mix)          \
    X(c2ThreshDb) X(c2Ratio) X(makeupDb) X(clipKneeDb)

bool savePreset(const Preset& p) {
    std::ofstream f(presetPath());
    if (!f) return false;
    f << "# Low Latency Karaoke vocal preset (written by calibration)\n";
#define W(k) f << #k << '=' << p.settings.k << '\n';
    PRESET_FIELDS(W)
#undef W
    f << "clipOn=" << (p.settings.clipOn ? 1 : 0) << '\n';
    f << "inputGainDb=" << p.inputGainDb << '\n';
    if (p.hasMicLevel) f << "micLevelDb=" << p.micLevelDb << '\n';
    return static_cast<bool>(f);
}

bool loadPreset(Preset& p) {
    std::ifstream f(presetPath());
    if (!f) return false;
    p = Preset{};
    p.settings = defaults();
    std::string line;
    while (std::getline(f, line)) {
        const size_t eq = line.find('=');
        if (line.empty() || line[0] == '#' || eq == std::string::npos) continue;
        const std::string k = line.substr(0, eq);
        float v = 0;
        try { v = std::stof(line.substr(eq + 1)); } catch (...) { continue; }
#define R(name) if (k == #name) p.settings.name = v;
        PRESET_FIELDS(R)
#undef R
        if (k == "clipOn") p.settings.clipOn = v != 0;
        if (k == "inputGainDb") p.inputGainDb = v;
        if (k == "micLevelDb") { p.micLevelDb = v; p.hasMicLevel = true; }
    }
    return true;
}

} // namespace calib
