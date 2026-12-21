// Rounded screen corners (cantos_tela=1, cantos_tela_raio=12 pt):
// 4 click-through, DPI-aware, 4x4 antialiased black quarter-circle overlays per monitor.
// Auto-hides during fullscreen games (jogo::Ativo()) and excluded from screenshots (WDA_EXCLUDEFROMCAPTURE).
#include "shell.h"
#include <shellscalingapi.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <sstream>
#include <string>
#include <vector>

namespace cantos_tela {
namespace {

constexpr wchar_t kClassName[] = L"WacOSCantosTela";
constexpr UINT_PTR kTimerRebuild = 0x4354;
constexpr UINT_PTR kTimerTop = 0x4355;

HINSTANCE g_hi = nullptr;
std::vector<HWND> g_wins;
std::wstring g_key;
UINT_PTR g_topTimer = 0;
std::atomic<bool> g_hidden{ false };
std::atomic<bool> g_rebuildPending{ false };
bool g_classReg = false;

bool Enabled() {
    return shell::Setting(L"cantos_tela", L"0") == L"1";
}

float RadiusPt() {
    std::wstring s = shell::Setting(L"cantos_tela_raio", L"12");
    for (auto& ch : s) if (ch == L',') ch = L'.';
    float v = (float)_wtof(s.c_str());
    if (v <= 0.0f) v = 12.0f;
    return std::clamp(v, 1.0f, 100.0f);
}

void CALLBACK RebuildTimerProc(HWND, UINT, UINT_PTR id, DWORD) {
    KillTimer(nullptr, id);
    g_rebuildPending.store(false, std::memory_order_relaxed);
    cantos_tela::Sync(g_hi);
}

void CALLBACK TopTimerProc(HWND, UINT, UINT_PTR, DWORD) {
    if (g_wins.empty()) return;
    bool hide = jogo::Ativo();
    if (hide != g_hidden.exchange(hide, std::memory_order_relaxed)) {
        for (HWND h : g_wins) ShowWindow(h, hide ? SW_HIDE : SW_SHOWNOACTIVATE);
    }
    if (!hide) {
        for (HWND h : g_wins) {
            SetWindowPos(h, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER);
        }
    }
}

LRESULT CALLBACK CornerProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == WM_DISPLAYCHANGE || m == WM_DPICHANGED) {
        if (!g_rebuildPending.exchange(true, std::memory_order_relaxed)) {
            SetTimer(nullptr, kTimerRebuild, 800, RebuildTimerProc);
        }
        return 0;
    }
    if (m == WM_NCHITTEST) return HTTRANSPARENT;
    if (m == WM_MOUSEACTIVATE) return MA_NOACTIVATE;
    return DefWindowProcW(h, m, w, l);
}

struct MonInfo {
    RECT rc;
    float scale;
};

std::vector<MonInfo> EnumMonitors() {
    std::vector<MonInfo> out;
    EnumDisplayMonitors(nullptr, nullptr, [](HMONITOR hm, HDC, LPRECT, LPARAM lp) -> BOOL {
        auto* v = (std::vector<MonInfo>*)lp;
        MONITORINFO mi{ sizeof(mi) };
        if (GetMonitorInfoW(hm, &mi)) {
            UINT dx = 96, dy = 96;
            float k = (SUCCEEDED(GetDpiForMonitor(hm, MDT_EFFECTIVE_DPI, &dx, &dy)) && dx > 0) ? (float)dx / 96.0f : 1.0f;
            v->push_back({ mi.rcMonitor, k });
        }
        return TRUE;
    }, (LPARAM)&out);
    return out;
}

void CloseAll() {
    for (HWND h : g_wins) {
        auto& ours = apps::ours;
        ours.erase(std::remove(ours.begin(), ours.end(), h), ours.end());
        DestroyWindow(h);
    }
    g_wins.clear();
    if (g_topTimer) {
        KillTimer(nullptr, g_topTimer);
        g_topTimer = 0;
    }
    g_key.clear();
}

HWND CreateCorner(int x, int y, int r, int cornerIdx) {
    HWND h = CreateWindowExW(
        WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TOPMOST,
        kClassName, L"", WS_POPUP, x, y, r, r, nullptr, nullptr, g_hi, nullptr);
    if (!h) return nullptr;
    SetWindowDisplayAffinity(h, WDA_EXCLUDEFROMCAPTURE);

    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = r;
    bi.bmiHeader.biHeight = -r;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;

    HDC mem = CreateCompatibleDC(nullptr);
    void* bits = nullptr;
    HBITMAP dib = CreateDIBSection(nullptr, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!dib || !bits) {
        DeleteDC(mem);
        DestroyWindow(h);
        return nullptr;
    }
    HGDIOBJ old = SelectObject(mem, dib);
    auto* px = (uint32_t*)bits;
    float rf = (float)r;
    constexpr int kN = 4;
    for (int yy = 0; yy < r; yy++) {
        for (int xx = 0; xx < r; xx++) {
            int lx = (cornerIdx & 1) ? (r - 1 - xx) : xx;
            int ly = (cornerIdx & 2) ? (r - 1 - yy) : yy;
            int outside = 0;
            for (int sy = 0; sy < kN; sy++) {
                for (int sx = 0; sx < kN; sx++) {
                    float fx = (float)lx + ((float)sx + 0.5f) / (float)kN;
                    float fy = (float)ly + ((float)sy + 0.5f) / (float)kN;
                    float dx = rf - fx;
                    float dy = rf - fy;
                    if (dx * dx + dy * dy > rf * rf) outside++;
                }
            }
            uint32_t a = (uint32_t)((outside * 255 + (kN * kN) / 2) / (kN * kN));
            px[yy * r + xx] = a << 24;  // premultiplied black
        }
    }

    POINT pos{ x, y }, zero{ 0, 0 };
    SIZE sz{ r, r };
    BLENDFUNCTION bf{ AC_SRC_OVER, 0, 255, AC_SRC_ALPHA };
    UpdateLayeredWindow(h, nullptr, &pos, &sz, mem, &zero, 0, &bf, ULW_ALPHA);
    SelectObject(mem, old);
    DeleteObject(dib);
    DeleteDC(mem);

    if (!g_hidden.load(std::memory_order_relaxed)) {
        SetWindowPos(h, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
    }
    apps::ours.push_back(h);
    return h;
}

}  // namespace

void Sync(HINSTANCE hi) {
    if (hi) g_hi = hi;
    if (!g_hi) g_hi = GetModuleHandleW(nullptr);
    if (!Enabled()) {
        if (!g_wins.empty()) {
            CloseAll();
            Log(L"cantos_tela: disabled");
        }
        return;
    }

    float rPt = RadiusPt();
    auto mons = EnumMonitors();
    std::wstringstream ss;
    ss << rPt << L"|";
    for (const auto& m : mons) {
        ss << m.rc.left << L"," << m.rc.top << L"," << m.rc.right << L"," << m.rc.bottom << L"," << m.scale << L";";
    }
    std::wstring key = ss.str();
    if (key == g_key && !g_wins.empty()) return;

    CloseAll();
    if (!g_classReg) {
        WNDCLASSW wc{};
        wc.lpfnWndProc = CornerProc;
        wc.hInstance = g_hi;
        wc.lpszClassName = kClassName;
        RegisterClassW(&wc);
        g_classReg = true;
    }

    g_hidden.store(jogo::Ativo(), std::memory_order_relaxed);
    for (const auto& m : mons) {
        int w = m.rc.right - m.rc.left;
        int h = m.rc.bottom - m.rc.top;
        int maxR = std::max(2, std::min(w, h) / 2);
        int r = std::clamp((int)std::lround(rPt * m.scale), 2, maxR);
        for (int q = 0; q < 4; q++) {
            int x = (q & 1) ? (m.rc.right - r) : m.rc.left;
            int y = (q & 2) ? (m.rc.bottom - r) : m.rc.top;
            if (HWND cw = CreateCorner(x, y, r, q)) g_wins.push_back(cw);
        }
    }
    g_key = key;
    g_topTimer = SetTimer(nullptr, kTimerTop, 2000, TopTimerProc);
    Log(L"cantos_tela: radius=%.1fpt monitors=%zu", rPt, mons.size());
}

void Stop() {
    CloseAll();
}

}  // namespace cantos_tela
