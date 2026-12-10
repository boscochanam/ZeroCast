// Low Latency Karaoke – mic -> effects -> headphones with the smallest
// possible buffer. This file owns only the Win32 window, the D3D11 device and
// the frame loop; the UI lives in ui/ and the audio path in AudioEngine,
// which never waits on this thread.
#include <windows.h>
#include <d3d11.h>
#include <objbase.h>

#include "imgui.h"
#include "imgui_impl_dx11.h"
#include "imgui_impl_win32.h"

#include "ui/theme.h"
#include "ui/views.h"

// Client-area sizes at 100 % scaling.
constexpr int kDefaultW = 1040, kDefaultH = 700;
constexpr int kMinW = 860, kMinH = 580;

// ---------------------------------------------------------------------------
// D3D11 boilerplate (adapted from the Dear ImGui example)
// ---------------------------------------------------------------------------
static ID3D11Device* g_device = nullptr;
static ID3D11DeviceContext* g_context = nullptr;
static IDXGISwapChain* g_swapChain = nullptr;
static ID3D11RenderTargetView* g_rtv = nullptr;
static bool g_occluded = false;
static UINT g_resizeW = 0, g_resizeH = 0;
static float g_pendingDpi = 0.f; // set by WM_DPICHANGED, applied between frames

static UINT WindowDpi(HWND hwnd) {
    const UINT d = GetDpiForWindow(hwnd);
    return d ? d : USER_DEFAULT_SCREEN_DPI;
}

// Window size for a client size at a DPI.
static SIZE OuterSize(int w, int h, UINT dpi) {
    RECT rc{0, 0, MulDiv(w, (int)dpi, 96), MulDiv(h, (int)dpi, 96)};
    AdjustWindowRectExForDpi(&rc, WS_OVERLAPPEDWINDOW, FALSE, 0, dpi);
    return SIZE{rc.right - rc.left, rc.bottom - rc.top};
}

static void CreateRenderTarget() {
    ID3D11Texture2D* back = nullptr;
    g_swapChain->GetBuffer(0, IID_PPV_ARGS(&back));
    g_device->CreateRenderTargetView(back, nullptr, &g_rtv);
    back->Release();
}

static void CleanupRenderTarget() {
    if (g_rtv) { g_rtv->Release(); g_rtv = nullptr; }
}

static bool CreateDeviceD3D(HWND hwnd) {
    DXGI_SWAP_CHAIN_DESC sd{};
    sd.BufferCount = 2;
    sd.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    sd.BufferDesc.RefreshRate = {60, 1};
    sd.Flags = DXGI_SWAP_CHAIN_FLAG_ALLOW_MODE_SWITCH;
    sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.OutputWindow = hwnd;
    sd.SampleDesc.Count = 1;
    sd.Windowed = TRUE;
    sd.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;

    const D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_0};
    D3D_FEATURE_LEVEL got;
    HRESULT hr = D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, levels, 2,
                                               D3D11_SDK_VERSION, &sd, &g_swapChain, &g_device, &got, &g_context);
    if (hr == DXGI_ERROR_UNSUPPORTED)
        hr = D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, levels, 2, D3D11_SDK_VERSION,
                                           &sd, &g_swapChain, &g_device, &got, &g_context);
    if (hr != S_OK) return false;
    CreateRenderTarget();
    return true;
}

static void CleanupDeviceD3D() {
    CleanupRenderTarget();
    if (g_swapChain) { g_swapChain->Release(); g_swapChain = nullptr; }
    if (g_context) { g_context->Release(); g_context = nullptr; }
    if (g_device) { g_device->Release(); g_device = nullptr; }
}

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND, UINT, WPARAM, LPARAM);

static LRESULT WINAPI WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (ImGui_ImplWin32_WndProcHandler(hwnd, msg, wParam, lParam)) return true;
    switch (msg) {
    case WM_SIZE:
        if (wParam == SIZE_MINIMIZED) return 0;
        g_resizeW = LOWORD(lParam);
        g_resizeH = HIWORD(lParam);
        return 0;
    case WM_GETMINMAXINFO: {
        const SIZE m = OuterSize(kMinW, kMinH, WindowDpi(hwnd));
        reinterpret_cast<MINMAXINFO*>(lParam)->ptMinTrackSize = POINT{m.cx, m.cy};
        return 0;
    }
    case WM_DPICHANGED: { // moved to a monitor with another scale: rebuild fonts, take the suggested rect
        g_pendingDpi = HIWORD(wParam) / 96.f;
        const RECT* r = reinterpret_cast<const RECT*>(lParam);
        SetWindowPos(hwnd, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top,
                     SWP_NOZORDER | SWP_NOACTIVATE);
        return 0;
    }
    case WM_SYSCOMMAND:
        if ((wParam & 0xfff0) == SC_KEYMENU) return 0; // no ALT menu
        break;
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

// ---------------------------------------------------------------------------
// Process-level tweaks for steady real-time scheduling
// ---------------------------------------------------------------------------
static void TuneProcessForAudio() {
    SetPriorityClass(GetCurrentProcess(), HIGH_PRIORITY_CLASS);
    // Opt out of EcoQoS: otherwise Windows 11 may park us on efficiency cores
    // or clock us down whenever the window is in the background.
    PROCESS_POWER_THROTTLING_STATE state{};
    state.Version = PROCESS_POWER_THROTTLING_CURRENT_VERSION;
    state.ControlMask = PROCESS_POWER_THROTTLING_EXECUTION_SPEED;
    state.StateMask = 0;
    SetProcessInformation(GetCurrentProcess(), ProcessPowerThrottling, &state, sizeof(state));
}

int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE, PWSTR, int) {
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED); // device enumeration (ASIO wants STA too)
    TuneProcessForAudio();
    ImGui_ImplWin32_EnableDpiAwareness();
    const float monitorDpi =
        ImGui_ImplWin32_GetDpiScaleForMonitor(MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY));
    const UINT startDpi = (UINT)(monitorDpi * 96.f + 0.5f);

    WNDCLASSEXW wc = {sizeof(wc), CS_CLASSDC, WndProc, 0, 0, hInst, LoadIconW(hInst, MAKEINTRESOURCEW(1)), LoadCursor(nullptr, IDC_ARROW),
                      nullptr, nullptr, L"LowLatencyKaraoke", LoadIconW(hInst, MAKEINTRESOURCEW(1))};
    RegisterClassExW(&wc);
    const SIZE sz = OuterSize(kDefaultW, kDefaultH, startDpi);
    HWND hwnd = CreateWindowW(wc.lpszClassName, L"Low Latency Karaoke", WS_OVERLAPPEDWINDOW, CW_USEDEFAULT,
                              CW_USEDEFAULT, sz.cx, sz.cy, nullptr, nullptr, hInst, nullptr);
    theme::ApplyDarkTitleBar(hwnd); // before the first paint so the caption never flashes white
    if (!CreateDeviceD3D(hwnd)) {
        CleanupDeviceD3D();
        UnregisterClassW(wc.lpszClassName, hInst);
        return 1;
    }

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    const UINT dpi = WindowDpi(hwnd);
    if (dpi != startDpi) { // opened on a monitor with a different scale
        const SIZE s2 = OuterSize(kDefaultW, kDefaultH, dpi);
        SetWindowPos(hwnd, nullptr, 0, 0, s2.cx, s2.cy, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    }
    theme::Apply(dpi / 96.f);

    ImGui_ImplWin32_Init(hwnd);
    ImGui_ImplDX11_Init(g_device, g_context);
    ShowWindow(hwnd, SW_SHOWDEFAULT);
    UpdateWindow(hwnd);

    {
        ui::App app;
        app.init();

        bool done = false;
        while (!done) {
            MSG msg;
            while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
                if (msg.message == WM_QUIT) done = true;
            }
            if (done) break;

            if (g_occluded && g_swapChain->Present(0, DXGI_PRESENT_TEST) == DXGI_STATUS_OCCLUDED) {
                Sleep(16); // minimised / hidden: don't spin
                continue;
            }
            g_occluded = false;

            if (g_resizeW != 0 && g_resizeH != 0) {
                CleanupRenderTarget();
                g_swapChain->ResizeBuffers(0, g_resizeW, g_resizeH, DXGI_FORMAT_UNKNOWN, 0);
                g_resizeW = g_resizeH = 0;
                CreateRenderTarget();
            }
            if (g_pendingDpi > 0.f) {
                theme::Apply(g_pendingDpi);
                ImGui_ImplDX11_InvalidateDeviceObjects(); // font atlas re-uploads on the next NewFrame
                g_pendingDpi = 0.f;
            }

            ImGui_ImplDX11_NewFrame();
            ImGui_ImplWin32_NewFrame();
            ImGui::NewFrame();
            app.draw();
            ImGui::Render();

            const float clear[4] = {0x0B / 255.f, 0x0D / 255.f, 0x12 / 255.f, 1.f}; // #0B0D12 canvas
            g_context->OMSetRenderTargets(1, &g_rtv, nullptr);
            g_context->ClearRenderTargetView(g_rtv, clear);
            ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
            g_occluded = g_swapChain->Present(1, 0) == DXGI_STATUS_OCCLUDED; // vsync keeps the UI cheap
        }
        app.shutdown();
    }

    ImGui_ImplDX11_Shutdown();
    ImGui_ImplWin32_Shutdown();
    ImGui::DestroyContext();
    CleanupDeviceD3D();
    DestroyWindow(hwnd);
    UnregisterClassW(wc.lpszClassName, hInst);
    return 0;
}
