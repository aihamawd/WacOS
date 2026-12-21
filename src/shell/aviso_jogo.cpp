// macOS-style Game Mode banner ("Modo Jogo ligado") shown at top-center of the game monitor
// for 3.5s + 400ms fade-out whenever jogo::Ativo() transitions from false -> true.
// Click-through, no-activate layered window (WacOSAvisoJogo); aviso_modo_jogo=0 disables.
#include "shell.h"
#include <shellscalingapi.h>
#include <algorithm>
#include <cmath>
#include <string>

namespace aviso_jogo {
namespace {

constexpr float kStayMs = 3500.0f;
constexpr float kFadeMs = 400.0f;
constexpr UINT_PTR kTimerFade = 1;
constexpr UINT_PTR kTimerWatch = 2;

HWND g_wnd = nullptr;
bool g_classReg = false;
bool g_lastGame = false;
ULONGLONG g_since = 0;
UINT_PTR g_watchTimer = 0;

void Hide() {
    if (g_wnd) {
        KillTimer(g_wnd, kTimerFade);
        ShowWindow(g_wnd, SW_HIDE);
    }
}

LRESULT CALLBACK Proc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == WM_MOUSEACTIVATE) return MA_NOACTIVATE;
    if (m == WM_NCHITTEST) return HTTRANSPARENT;
    if (m == WM_TIMER && w == kTimerFade) {
        float t = (float)(GetTickCount64() - g_since);
        if (t < kStayMs) return 0;
        float a = 1.0f - std::clamp((t - kStayMs) / kFadeMs, 0.0f, 1.0f);
        if (a <= 0.0f) { Hide(); return 0; }
        BLENDFUNCTION bf{ AC_SRC_OVER, 0, (BYTE)std::lround(a * 255.0f), AC_SRC_ALPHA };
        UpdateLayeredWindow(h, nullptr, nullptr, nullptr, nullptr, nullptr, 0, &bf, ULW_ALPHA);
        return 0;
    }
    return DefWindowProcW(h, m, w, l);
}

void CALLBACK WatchProc(HWND, UINT, UINT_PTR, DWORD) {
    bool active = jogo::Ativo();
    if (active && !g_lastGame) {
        g_lastGame = true;
        aviso_jogo::Mostrar(GetForegroundWindow());
    } else if (!active && g_lastGame) {
        g_lastGame = false;
        Hide();
    }
}

}  // namespace

void Mostrar(HWND gameHwnd) {
    if (shell::Setting(L"aviso_modo_jogo", L"1") == L"0") return;
    if (!ui::d2d || !ui::dw) return;

    HINSTANCE hi = GetModuleHandleW(nullptr);
    if (!g_classReg) {
        WNDCLASSW wc{};
        wc.lpfnWndProc = Proc;
        wc.hInstance = hi;
        wc.lpszClassName = L"WacOSAvisoJogo";
        RegisterClassW(&wc);
        g_classReg = true;
    }
    if (!g_wnd) {
        g_wnd = CreateWindowExW(
            WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TRANSPARENT | WS_EX_TOPMOST,
            L"WacOSAvisoJogo", L"", WS_POPUP, 0, 0, 10, 10, nullptr, nullptr, hi, nullptr);
        if (!g_wnd) return;
        apps::ours.push_back(g_wnd);
    }

    HMONITOR mon = MonitorFromWindow(gameHwnd ? gameHwnd : GetDesktopWindow(), MONITOR_DEFAULTTOPRIMARY);
    UINT dx = 96, dy = 96;
    GetDpiForMonitor(mon, MDT_EFFECTIVE_DPI, &dx, &dy);
    float sc = std::max(1.0f, (float)dx / 96.0f);

    std::wstring title = L"Modo Jogo ligado";
    std::wstring sub   = L"CPU e GPU priorizados para o jogo";
    bool dark = ui::Dark();

    IDWriteTextFormat* tf1 = ui::Format(13.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD);
    IDWriteTextFormat* tf2 = ui::Format(11.5f, DWRITE_FONT_WEIGHT_NORMAL);
    IDWriteTextFormat* tfi = ui::Format(16.0f, DWRITE_FONT_WEIGHT_NORMAL, true, DWRITE_TEXT_ALIGNMENT_CENTER);
    if (!tf1 || !tf2 || !tfi) return;

    float tw = std::max(ui::TextWidth(tf1, title), ui::TextWidth(tf2, sub));
    constexpr float kShadow = 10.0f;
    constexpr float kIconW = 46.0f;
    float ww = kIconW + std::ceil(tw) + 20.0f + 2.0f * kShadow;
    float hh = 54.0f + 2.0f * kShadow;
    int wpx = (int)std::lround(ww * sc);
    int hpx = (int)std::lround(hh * sc);

    MONITORINFO mi{ sizeof(mi) };
    GetMonitorInfoW(mon, &mi);
    int x = mi.rcMonitor.left + (mi.rcMonitor.right - mi.rcMonitor.left - wpx) / 2;
    int y = mi.rcMonitor.top + (int)std::lround(24.0f * sc);

    HDC screen = GetDC(nullptr);
    HDC mem = CreateCompatibleDC(screen);
    BITMAPINFO bi{};
    bi.bmiHeader = { sizeof(BITMAPINFOHEADER), wpx, -hpx, 1, 32, BI_RGB };
    void* bits = nullptr;
    HBITMAP bmp = CreateDIBSection(mem, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!bmp) { DeleteDC(mem); ReleaseDC(nullptr, screen); return; }
    HGDIOBJ old = SelectObject(mem, bmp);

    D2D1_RENDER_TARGET_PROPERTIES props = D2D1::RenderTargetProperties(
        D2D1_RENDER_TARGET_TYPE_DEFAULT,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
        96.0f * sc, 96.0f * sc);
    ID2D1DCRenderTarget* rt = nullptr;
    if (SUCCEEDED(ui::d2d->CreateDCRenderTarget(&props, &rt)) && rt) {
        RECT rb{ 0, 0, wpx, hpx };
        if (SUCCEEDED(rt->BindDC(mem, &rb))) {
            rt->BeginDraw();
            rt->Clear(D2D1::ColorF(0, 0, 0, 0));
            ID2D1SolidColorBrush* br = nullptr;
            if (SUCCEEDED(rt->CreateSolidColorBrush(D2D1::ColorF(0, 0, 0, 0.05f), &br)) && br) {
                D2D1_RECT_F r = D2D1::RectF(kShadow, kShadow, ww - kShadow, hh - kShadow);
                float rad = 14.0f;
                for (int k = 8; k >= 1; k--) {
                    br->SetColor(D2D1::ColorF(0, 0, 0, dark ? 0.05f : 0.025f));
                    rt->FillRoundedRectangle(D2D1::RoundedRect(
                        D2D1::RectF(r.left - k * 0.7f, r.top - k * 0.3f, r.right + k * 0.7f, r.bottom + k * 1.0f),
                        rad + k * 0.7f, rad + k * 0.7f), br);
                }
                br->SetColor(dark ? D2D1::ColorF(0.15f, 0.15f, 0.17f, 0.96f) : D2D1::ColorF(0.97f, 0.97f, 0.98f, 0.96f));
                rt->FillRoundedRectangle(D2D1::RoundedRect(r, rad, rad), br);
                br->SetColor(dark ? D2D1::ColorF(1, 1, 1, 0.16f) : D2D1::ColorF(0, 0, 0, 0.12f));
                rt->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(r.left + 0.5f, r.top + 0.5f, r.right - 0.5f, r.bottom - 0.5f), rad - 0.5f, rad - 0.5f), br, 0.75f);

                float cx = r.left + 25.0f, cy = (r.top + r.bottom) * 0.5f;
                br->SetColor(ui::Accent());
                rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), 15.0f, 15.0f), br);
                br->SetColor(D2D1::ColorF(1, 1, 1, 1));
                const wchar_t glyph[] = L"\uE7FC";
                rt->DrawTextW(glyph, 1, tfi, D2D1::RectF(cx - 15.0f, cy - 11.0f, cx + 15.0f, cy + 15.0f), br);

                float tx = r.left + kIconW;
                br->SetColor(dark ? D2D1::ColorF(1, 1, 1, 0.95f) : D2D1::ColorF(0, 0, 0, 0.88f));
                rt->DrawTextW(title.c_str(), (UINT32)title.size(), tf1, D2D1::RectF(tx, r.top + 9.0f, r.right - 8.0f, r.top + 27.0f), br);
                br->SetColor(dark ? D2D1::ColorF(1, 1, 1, 0.62f) : D2D1::ColorF(0, 0, 0, 0.55f));
                rt->DrawTextW(sub.c_str(), (UINT32)sub.size(), tf2, D2D1::RectF(tx, r.top + 28.0f, r.right - 8.0f, r.bottom - 6.0f), br);
                br->Release();
            }
            rt->EndDraw();
        }
        rt->Release();
    }

    POINT dst{ x, y }, src{ 0, 0 };
    SIZE sz{ wpx, hpx };
    BLENDFUNCTION bf{ AC_SRC_OVER, 0, 255, AC_SRC_ALPHA };
    UpdateLayeredWindow(g_wnd, screen, &dst, &sz, mem, &src, 0, &bf, ULW_ALPHA);
    SelectObject(mem, old);
    DeleteObject(bmp);
    DeleteDC(mem);
    ReleaseDC(nullptr, screen);

    SetWindowPos(g_wnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
    g_since = GetTickCount64();
    SetTimer(g_wnd, kTimerFade, 30, nullptr);
}

void Start() {
    g_lastGame = jogo::Ativo();
    if (!g_watchTimer) g_watchTimer = SetTimer(nullptr, kTimerWatch, 2000, WatchProc);
}

void Stop() {
    if (g_watchTimer) { KillTimer(nullptr, g_watchTimer); g_watchTimer = 0; }
    Hide();
    if (g_wnd) {
        auto& ours = apps::ours;
        ours.erase(std::remove(ours.begin(), ours.end(), g_wnd), ours.end());
        DestroyWindow(g_wnd);
        g_wnd = nullptr;
    }
}

}  // namespace aviso_jogo
