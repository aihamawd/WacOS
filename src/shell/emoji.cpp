// Mac-style Emoji Picker floating panel (Ctrl+Alt+E).
// Direct2D Liquid Glass grid with instant click-to-insert into the previously focused window via SendInput Unicode.
#include "shell.h"
#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

namespace emoji {
namespace {

constexpr int kCols = 8;
constexpr int kCell = 40;
constexpr int kHeaderH = 38;
constexpr int kPanelW = kCols * kCell + 24;
constexpr int kPanelH = 356;

const wchar_t* const kEmojis[] = {
    L"😀", L"😂", L"🥹", L"😊", L"😍", L"🥰", L"😎", L"🤔",
    L"😅", L"😭", L"😤", L"🤯", L"🥳", L"😴", L"🫡", L"🤝",
    L"👍", L"👎", L"👏", L"🙌", L"🙏", L"🔥", L"✨", L"💯",
    L"❤️", L"🧡", L"💛", L"💚", L"💙", L"💜", L"🖤", L"🤍",
    L"🎉", L"🚀", L"⚡", L"💡", L"📌", L"📎", L"🔒", L"🔑",
    L"✅", L"❌", L"⚠️", L"❓", L"💬", L"📢", L"🎵", L"🎮",
    L"☀️", L"🌙", L"⭐", L"🌈", L"☕", L"🍕", L"🍔", L"🍎"
};
constexpr int kCount = (int)(sizeof(kEmojis) / sizeof(kEmojis[0]));

HWND g_wnd = nullptr;
HWND g_prevFg = nullptr;
ui::Surface g_surf{};
int g_hover = -1;
bool g_open = false;

void Close() {
    g_open = false;
    if (g_wnd) ShowWindow(g_wnd, SW_HIDE);
}

void InsertEmoji(const wchar_t* s) {
    Close();
    if (g_prevFg && IsWindow(g_prevFg)) {
        SetForegroundWindow(g_prevFg);
        Sleep(35);
    }
    std::vector<INPUT> inputs;
    for (const wchar_t* p = s; *p; ++p) {
        INPUT down{};
        down.type = INPUT_KEYBOARD;
        down.ki.wScan = *p;
        down.ki.dwFlags = KEYEVENTF_UNICODE;
        INPUT up = down;
        up.ki.dwFlags = KEYEVENTF_UNICODE | KEYEVENTF_KEYUP;
        inputs.push_back(down);
        inputs.push_back(up);
    }
    if (!inputs.empty()) SendInput((UINT)inputs.size(), inputs.data(), sizeof(INPUT));
}

void Paint() {
    if (!g_wnd || !g_open) return;
    float sc = ui::Scale(g_wnd);
    RECT wr{}; GetWindowRect(g_wnd, &wr);
    int w = wr.right - wr.left, h = wr.bottom - wr.top;
    ID2D1RenderTarget* rt = ui::Begin(g_surf, w, h, sc);
    if (!rt) return;

    float fw = w / sc, fh = h / sc;
    bool dark = ui::Dark();
    rt->Clear(D2D1::ColorF(0, 0, 0, 0));

    ID2D1SolidColorBrush* br = nullptr;
    if (SUCCEEDED(rt->CreateSolidColorBrush(D2D1::ColorF(0, 0, 0, 1), &br)) && br) {
        D2D1_RECT_F card = D2D1::RectF(1, 1, fw - 1, fh - 1);
        br->SetColor(dark ? D2D1::ColorF(0.13f, 0.13f, 0.15f, 0.94f) : D2D1::ColorF(0.96f, 0.96f, 0.98f, 0.95f));
        rt->FillRoundedRectangle(D2D1::RoundedRect(card, 16, 16), br);
        br->SetColor(dark ? D2D1::ColorF(1, 1, 1, 0.18f) : D2D1::ColorF(0, 0, 0, 0.14f));
        rt->DrawRoundedRectangle(D2D1::RoundedRect(card, 16, 16), br, 1.0f);

        IDWriteTextFormat* tfHdr = ui::Format(13.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD);
        IDWriteTextFormat* tfEm  = ui::FormatFace(L"Segoe UI Emoji", 22.0f, DWRITE_FONT_WEIGHT_NORMAL);
        if (tfEm) {
            tfEm->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
            tfEm->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        }

        br->SetColor(dark ? D2D1::ColorF(1, 1, 1, 0.95f) : D2D1::ColorF(0, 0, 0, 0.88f));
        std::wstring hdr = L"Emojis e Símbolos";
        if (tfHdr) rt->DrawTextW(hdr.c_str(), (UINT32)hdr.size(), tfHdr, D2D1::RectF(14, 10, fw - 14, 30), br);

        br->SetColor(dark ? D2D1::ColorF(1, 1, 1, 0.10f) : D2D1::ColorF(0, 0, 0, 0.08f));
        rt->DrawLine(D2D1::Point2F(12, (float)kHeaderH), D2D1::Point2F(fw - 12, (float)kHeaderH), br, 1.0f);

        for (int i = 0; i < kCount; i++) {
            int col = i % kCols, row = i / kCols;
            float x = 12.0f + col * kCell;
            float y = kHeaderH + 8.0f + row * kCell;
            D2D1_RECT_F rc = D2D1::RectF(x, y, x + kCell, y + kCell);
            if (i == g_hover) {
                br->SetColor(dark ? D2D1::ColorF(1, 1, 1, 0.14f) : D2D1::ColorF(0, 0, 0, 0.09f));
                rt->FillRoundedRectangle(D2D1::RoundedRect(rc, 9, 9), br);
            }
            br->SetColor(dark ? D2D1::ColorF(1, 1, 1, 0.95f) : D2D1::ColorF(0, 0, 0, 0.95f));
            if (tfEm) {
                rt->DrawTextW(kEmojis[i], (UINT32)wcslen(kEmojis[i]), tfEm, rc, br, D2D1_DRAW_TEXT_OPTIONS_ENABLE_COLOR_FONT);
            }
        }
        br->Release();
    }
    ui::End(g_surf, true, { wr.left, wr.top });
}

int HitCell(int px, int py) {
    float sc = ui::Scale(g_wnd);
    float x = px / sc - 12.0f;
    float y = py / sc - (kHeaderH + 8.0f);
    if (x < 0 || y < 0) return -1;
    int col = (int)(x / kCell), row = (int)(y / kCell);
    if (col < 0 || col >= kCols) return -1;
    int idx = row * kCols + col;
    return (idx >= 0 && idx < kCount) ? idx : -1;
}

LRESULT CALLBACK Proc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == WM_ACTIVATE && LOWORD(w) == WA_INACTIVE) { Close(); return 0; }
    if (m == WM_KEYDOWN && w == VK_ESCAPE) { Close(); return 0; }
    if (m == WM_MOUSEMOVE) {
        int idx = HitCell((short)LOWORD(l), (short)HIWORD(l));
        if (idx != g_hover) { g_hover = idx; Paint(); }
        return 0;
    }
    if (m == WM_LBUTTONUP) {
        int idx = HitCell((short)LOWORD(l), (short)HIWORD(l));
        if (idx >= 0) InsertEmoji(kEmojis[idx]);
        return 0;
    }
    return DefWindowProcW(h, m, w, l);
}

}  // namespace

void Create(HINSTANCE hi) {
    if (g_wnd) return;
    WNDCLASSW wc{};
    wc.lpfnWndProc = Proc;
    wc.hInstance = hi;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = L"WacOSEmoji";
    RegisterClassW(&wc);
    g_wnd = CreateWindowExW(WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_TOPMOST, L"WacOSEmoji", L"", WS_POPUP, 0, 0, kPanelW, kPanelH, nullptr, nullptr, hi, nullptr);
    if (g_wnd) apps::ours.push_back(g_wnd);
}

void Toggle() {
    if (!g_wnd) return;
    if (g_open) { Close(); return; }
    g_prevFg = GetForegroundWindow();
    POINT pt{}; GetCursorPos(&pt);
    MONITORINFO mi{ sizeof(mi) };
    GetMonitorInfoW(MonitorFromPoint(pt, MONITOR_DEFAULTTOPRIMARY), &mi);
    float sc = ui::Scale(g_wnd);
    int w = (int)std::lround(kPanelW * sc), h = (int)std::lround(kPanelH * sc);
    int x = std::clamp((int)pt.x - w / 2, (int)mi.rcWork.left + 8, (int)mi.rcWork.right - w - 8);
    int y = std::clamp((int)pt.y - 20, (int)mi.rcWork.top + 8, (int)mi.rcWork.bottom - h - 8);
    g_hover = -1; g_open = true;
    SetWindowPos(g_wnd, HWND_TOPMOST, x, y, w, h, SWP_SHOWWINDOW);
    SetForegroundWindow(g_wnd);
    Paint();
}

void Stop() {
    if (g_wnd) {
        ui::Free(g_surf);
        auto& ours = apps::ours;
        ours.erase(std::remove(ours.begin(), ours.end(), g_wnd), ours.end());
        DestroyWindow(g_wnd);
        g_wnd = nullptr;
    }
}

}  // namespace emoji
