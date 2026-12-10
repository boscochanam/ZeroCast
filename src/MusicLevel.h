// "Music level": scales every other app's volume on the headphone device
// (Windows per-app mixer, ISimpleAudioVolume) so the monitored voice can sit
// on top of the backing track without touching the system volume.
// Original volumes are remembered and restored at 100% and on exit.
// UI thread only (COM must be initialised).
#pragma once
#include <string>
#include <unordered_map>

class MusicLevel {
public:
    ~MusicLevel() { restore(); }

    // Call regularly (e.g. once a second): applies `scale` (0..1) to every
    // other session on the endpoint, including ones that appeared since.
    // An empty endpoint id means the default playback device.
    void apply(const std::wstring& endpointId, float scale);
    void restore();
    int sessions() const { return static_cast<int>(saved_.size()); }

private:
    struct Saved { float original, applied; };
    std::wstring endpoint_;
    std::unordered_map<std::wstring, Saved> saved_; // session instance id -> volumes
};
