#include "MusicLevel.h"

#include <windows.h>
#include <audiopolicy.h>
#include <mmdeviceapi.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>
#include <functional>

using Microsoft::WRL::ComPtr;

namespace {

// Calls fn(instanceId, volume) for every session on the endpoint that isn't
// ours and isn't the system-sounds session.
void forEachOther(const std::wstring& endpointId,
                  const std::function<void(const std::wstring&, ISimpleAudioVolume*)>& fn) {
    ComPtr<IMMDeviceEnumerator> en;
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&en)))) return;
    ComPtr<IMMDevice> dev;
    const HRESULT hr = endpointId.empty() ? en->GetDefaultAudioEndpoint(eRender, eConsole, &dev)
                                          : en->GetDevice(endpointId.c_str(), &dev);
    if (FAILED(hr)) return;
    ComPtr<IAudioSessionManager2> mgr;
    if (FAILED(dev->Activate(__uuidof(IAudioSessionManager2), CLSCTX_ALL, nullptr, &mgr))) return;
    ComPtr<IAudioSessionEnumerator> list;
    if (FAILED(mgr->GetSessionEnumerator(&list))) return;
    int n = 0;
    list->GetCount(&n);
    const DWORD self = GetCurrentProcessId();
    for (int i = 0; i < n; ++i) {
        ComPtr<IAudioSessionControl> c;
        ComPtr<IAudioSessionControl2> c2;
        ComPtr<ISimpleAudioVolume> vol;
        if (FAILED(list->GetSession(i, &c)) || FAILED(c.As(&c2)) || FAILED(c.As(&vol))) continue;
        DWORD pid = 0;
        c2->GetProcessId(&pid);
        if (pid == self || c2->IsSystemSoundsSession() == S_OK) continue;
        LPWSTR id = nullptr;
        if (FAILED(c2->GetSessionInstanceIdentifier(&id)) || !id) continue;
        const std::wstring key = id;
        CoTaskMemFree(id);
        fn(key, vol.Get());
    }
}

} // namespace

void MusicLevel::apply(const std::wstring& endpointId, float scale) {
    if (endpointId != endpoint_) { restore(); endpoint_ = endpointId; }
    if (scale >= 0.999f) { restore(); return; }
    scale = std::max(0.f, scale);
    forEachOther(endpoint_, [&](const std::wstring& key, ISimpleAudioVolume* v) {
        float cur = 1.f;
        if (FAILED(v->GetMasterVolume(&cur))) return;
        auto it = saved_.find(key);
        if (it == saved_.end()) {
            it = saved_.emplace(key, Saved{cur, -1.f}).first;
        } else if (std::fabs(cur - it->second.applied) > 0.01f) {
            // The user moved this app in the Windows mixer: take that as its new level.
            it->second.original = scale > 0.001f ? std::min(1.f, cur / scale) : cur;
        }
        const float want = it->second.original * scale;
        if (std::fabs(cur - want) > 0.001f) v->SetMasterVolume(want, nullptr);
        it->second.applied = want;
    });
}

void MusicLevel::restore() {
    if (saved_.empty()) return;
    forEachOther(endpoint_, [&](const std::wstring& key, ISimpleAudioVolume* v) {
        const auto it = saved_.find(key);
        if (it == saved_.end()) return;
        float cur = 1.f;
        // Only undo our own change; leave it if the user has set it since.
        if (SUCCEEDED(v->GetMasterVolume(&cur)) && std::fabs(cur - it->second.applied) <= 0.01f)
            v->SetMasterVolume(it->second.original, nullptr);
    });
    saved_.clear();
}
