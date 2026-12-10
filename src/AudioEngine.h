#pragma once
#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include <RtAudio.h>

#include "Dsp.h"
#include "VocalChain.h"
#include "WasapiExclusive.h"

// Everything the UI can tweak. Written by the UI thread, read once per block
// by the audio thread (relaxed atomics – no locks on the real-time path).
struct Params {
    // Calibration sets the Windows mic level so belts peak at -6..-3 dBFS raw;
    // the vocal chain's makeup does the rest, so no digital boost up front.
    std::atomic<float> inputGainDb{0.f};
    std::atomic<float> outputGainDb{0.f};
    std::atomic<bool> mute{false};
    std::atomic<float> voiceBoostDb{0.f}; // louder without clipping (leveler + limiter)
    std::atomic<bool> testTone{false}; // 440 Hz beep to check the headphone path

    std::atomic<bool> gateOn{false}; // classic chain only; the vocal chain uses a gentle expander

    // ---- vocal chain (live singing, zero lookahead) ------------------------
    // Replaces gate / EQ / compressor / voice boost when on.
    std::atomic<bool> vocalOn{true};
    std::atomic<float> vHpfHz{90.f};
    std::atomic<float> vExpThreshDb{-62.f}, vExpRatio{1.6f}, vExpRangeDb{10.f};
    std::atomic<float> vMudHz{280.f}, vMudThreshDb{-34.f}, vMudMaxCutDb{4.f};
    std::atomic<float> vSibHz{6500.f}, vSibThreshDb{-40.f}, vSibMaxCutDb{6.f};
    std::atomic<float> vScHpfHz{140.f};
    std::atomic<float> vUpThreshDb{-34.f}, vUpMaxDb{6.f};
    std::atomic<float> vC1ThreshDb{-27.f}, vC1Ratio{2.5f}, vC1Mix{1.f};
    std::atomic<float> vC2ThreshDb{-16.f}, vC2Ratio{6.f};
    std::atomic<float> vMakeupDb{9.f};
    std::atomic<bool> vClipOn{true};
    std::atomic<float> vClipKneeDb{-6.f};

    dsp::VocalSettings vocal() const;
    void setVocal(const dsp::VocalSettings& s);
    std::atomic<float> gateThreshDb{-40.f};

    std::atomic<bool> eqOn{false};
    std::atomic<float> eqLowCutHz{80.f};
    std::atomic<float> eqLowDb{0.f};
    std::atomic<float> eqMidDb{0.f};
    std::atomic<float> eqMidHz{2500.f};
    std::atomic<float> eqHighDb{0.f};

    std::atomic<bool> compOn{false};
    std::atomic<float> compThreshDb{-20.f};
    std::atomic<float> compRatio{3.f};
    std::atomic<float> compMakeupDb{4.f};

    std::atomic<bool> echoOn{false};
    std::atomic<float> echoMs{300.f};
    std::atomic<float> echoFeedback{0.3f};
    std::atomic<float> echoMix{0.25f};

    std::atomic<bool> reverbOn{true};
    std::atomic<float> reverbSize{0.55f};
    std::atomic<float> reverbDamp{0.5f};
    std::atomic<float> reverbMix{0.2f};

    // WASAPI exclusive only: extra FIFO headroom between the two devices.
    std::atomic<float> jitterMs{1.0f};
};

// Written by the audio thread, read by the UI.
struct Meters {
    std::atomic<float> inPeak{0.f};      // max since last UI read
    std::atomic<float> outPeak{0.f};
    std::atomic<float> gateGain{0.f};
    std::atomic<float> compGainDb{0.f};
    std::atomic<float> boostGainDb{0.f};   // what Voice boost is currently adding
    std::atomic<float> limiterGainDb{0.f}; // <0 when the output limiter is catching peaks
    // Vocal chain readouts.
    std::atomic<float> vExpGrDb{0.f}, vMudCutDb{0.f}, vSibCutDb{0.f}, vC1GainDb{0.f}, vC2GrDb{0.f};
    std::atomic<bool> vClipping{false};
    std::atomic<float> cpuLoad{0.f};     // fraction of the buffer period used by DSP
    std::atomic<float> cpuPeak{0.f};
    std::atomic<uint32_t> xruns{0};
    std::atomic<uint64_t> callbacks{0};  // lets the UI detect a stalled driver
};

struct DeviceInfo {
    unsigned id = 0;
    std::wstring endpointId; // WASAPI exclusive only
    std::string name;
    unsigned inputs = 0, outputs = 0;
    std::vector<unsigned> sampleRates;
    unsigned preferredRate = 0;
    bool isDefaultIn = false, isDefaultOut = false;
};

struct DriverChoice {
    std::string name;
    bool exclusive = false;               // our native WASAPI exclusive backend
    RtAudio::Api api = RtAudio::UNSPECIFIED; // otherwise an RtAudio API
};

struct StreamConfig {
    unsigned inDevice = 0, outDevice = 0;
    std::wstring inEndpoint, outEndpoint; // WASAPI exclusive only
    unsigned inChannel = 0;       // mono mic input channel
    unsigned outFirstChannel = 0; // stereo pair starting here
    unsigned sampleRate = 48000;
    unsigned bufferFrames = 1;    // 1 = ask driver for its minimum
    WasapiMode inMode = WasapiMode::Auto;    // native WASAPI only
    WasapiMode outMode = WasapiMode::Shared;
};

class AudioEngine {
public:
    AudioEngine();
    ~AudioEngine();

    static std::vector<DriverChoice> drivers();
    void setDriver(const DriverChoice& d);
    bool exclusive() const { return exclusive_; }
    RtAudio::Api api() const { return exclusive_ ? RtAudio::UNSPECIFIED : api_; }
    const WasapiExclusive& wasapi() const { return wasapi_; }
    std::vector<DeviceInfo> devices();

    bool start(const StreamConfig& cfg);
    void stop();
    bool running() const { return running_; }

    unsigned streamSampleRate() const { return sampleRate_; }
    unsigned streamBufferFrames() const { return bufferFrames_; }
    long streamLatencyFrames() const { return latencyFrames_; }
    std::string lastError();

    // Round-trip test: patch an output into the input with a cable (or hold
    // headphones to the mic), then call this. Normal monitoring pauses.
    void requestLatencyTest() { ltState_.store(kLtRequested, std::memory_order_release); }
    bool latencyTestBusy() const;
    // > 0: measured round trip in frames; 0: none yet; -1: timed out.
    long latencyTestResult() const { return ltResult_.load(std::memory_order_acquire); }

    // Calibration recorder: captures raw mic samples (before Mic gain) at the
    // stream rate. UI thread only; the audio thread fills the buffer.
    bool startRecording(float seconds);
    float recordingProgress() const; // 0..1, or -1 when idle
    bool recordingDone() const { return recState_.load(std::memory_order_acquire) == kRecDone; }
    std::vector<float> takeRecording();
    void cancelRecording();

    // Live mic tap for UI analysis (pitch): the audio thread copies raw mic
    // samples (before Mic gain) into a fixed ring each block - wait-free, no
    // locks, no added latency. Copies the newest `n` samples (n <= kTapSize/2)
    // into `dst`; returns false if fewer are available yet or the copy was
    // overrun. UI thread only.
    static constexpr size_t kTapSize = 8192; // power of two
    bool readMicTap(float* dst, size_t n) const;
    uint64_t micTapPosition() const { return tapWrite_.load(std::memory_order_acquire); }

    Params params;
    Meters meters;

private:
    static int rtCallback(void* out, void* in, unsigned int nFrames, double streamTime,
                          RtAudioStreamStatus status, void* user);
    static void wasapiPrepare(void* user, unsigned rate, unsigned maxFrames);
    static void wasapiProcess(void* user, const float* in, float* outL, float* outR, unsigned n, bool xrun);
    void setApi(RtAudio::Api api);
    bool startRtAudio(const StreamConfig& cfg);
    bool startExclusive(const StreamConfig& cfg);
    void processBlock(const float* in, float* outL, float* outR, unsigned n, bool xrun);
    void prepare(float sr, unsigned maxFrames);
    void process(const float* in, float* outL, float* outR, unsigned n);
    bool runLatencyTest(const float* in, float* outL, float* outR, unsigned n);

    std::unique_ptr<RtAudio> rt_;
    RtAudio::Api api_ = RtAudio::UNSPECIFIED;
    bool exclusive_ = false;
    WasapiExclusive wasapi_;
    bool running_ = false;
    unsigned sampleRate_ = 0, bufferFrames_ = 0;
    long latencyFrames_ = 0;
    std::mutex errMutex_;
    std::string lastError_;

    // ---- audio-thread state (touched only by the callback after start) ----
    float sr_ = 48000.f;
    std::vector<float> scratch_;
    dsp::Smoothed inGain_, outGain_;
    dsp::NoiseGate gate_;
    dsp::Biquad lowCut_, lowShelf_, midPeak_, highShelf_;
    float eqCache_[5] = {-1, -1, -1, -1, -1};
    dsp::Compressor comp_;
    dsp::Leveler leveler_;
    dsp::Limiter limiter_;
    dsp::Echo echo_;
    dsp::Reverb reverb_;
    bool echoWasOn_ = false, reverbWasOn_ = false;
    float tonePhase_ = 0.f;
    dsp::VocalChain vocal_;

    enum { kRecIdle = 0, kRecRunning, kRecDone, kRecCancel };
    std::atomic<int> recState_{kRecIdle};
    std::atomic<size_t> recPos_{0};
    std::vector<float> recBuf_;

    float tap_[kTapSize] = {};
    std::atomic<uint64_t> tapWrite_{0}; // total samples written

    enum { kLtIdle = 0, kLtRequested, kLtRunning };
    std::atomic<int> ltState_{kLtIdle};
    std::atomic<long> ltResult_{0};
    long ltCount_ = 0, ltPulseAt_ = 0;
    float ltNoise_ = 0;
};
