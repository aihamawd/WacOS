// Mac-style Clipboard History floating picker (Ctrl+Alt+V).
// Watches WM_CLIPBOARDUPDATE, keeps up to 40 unique text entries, and pastes into the previously
// focused window on click or Enter/1-9.
#include "shell.h"
#include <algorithm>
#include <cmath>
#include <deque>
#include <string>
#include <vector>

namespace copiados {
namespace {

constexpr int kMaxItems = 40;
constexpr int kPanelW = 360;
constexpr int kPanelH = 420;
constexpr int kHeaderH = 40;
constexpr int kRowH = 44;

HWND g_wnd = nullptr;
HWND g_prevFg = nullptr;
ui::Surface g_surf{};
std::deque<std::wstring> g_items;
int g_sel = 0;
int g_hover = -1;
int g_scroll = 0;
bool g_open = false;
bool g_ignoreNextClip = false;

std::wstring OneLinePreview(const std::wstring& s) {
    std::wstring out;
    out.reserve(std::min<size_t>(s.size(), 90));
    bool prevSpace = false;
    for (wchar_t c : s) {
        if (c == L'\r' || c == L'\n' || c == L'\t') c = L' ';
        if (c == L' ') {
            if (out.empty() || prevSpace) continue;
            prevSpace = true;
        } else prevSpace = false;
        out.push_back(c);
        if (out.size() >= 84) { out += L"…"; break; }
    }
    return out;
}

void CaptureClipboard() {
    if (g_ignoreNextClip) { g_ignoreNextClip = false; return; }
    if (!IsClipboardFormatAvailable(CF_UNICODETEXT)) return;
    if (!OpenClipboard(g_wnd)) return;
    std::wstring text;
    if (HANDLE h = GetClipboardData(CF_UNICODETEXT)) {
        if (auto* p = (const wchar_t*)GlobalLock(h)) {
            text = p;
            GlobalUnlock(h);
        }
    }
    CloseClipboard();
    if (text.empty() || text.size() > 65536) return;
    bool allSpace = true;
    for (wchar_t c : text) if (!iswspace(c)) { allSpace = false; break; }
    if (allSpace) return;

    auto it = std::find(g_items.begin(), g_items.end(), text);
    if (it != g_items.end()) g_items.erase(it);
    g_items.push_front(std::move(text));
    if ((int)g_items.size() > kMaxItems) g_items.pop_back();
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
        D2D1_RECT_F card = D2D1::RectF(1.0f, 1.0f, fw - 1.0f, fh - 1.0f);
        br->SetColor(dark ? D2D1::ColorF(0.13f, 0.13f, 0.15f, 0.94f) : D2D1::ColorF(0.96f, 0.96f, 0.98f, 0.95f));
        rt->FillRoundedRectangle(D2D1::RoundedRect(card, 16.0f, 16.0f), br);
        br->SetColor(dark ? D2D1::ColorF(1, 1, 1, 0.18f) : D2D1::ColorF(0, 0, 0, 0.14f));
        rt->DrawRoundedRectangle(D2D1::RoundedRect(card, 16.0f, 16.0f), br, 1.0f);

        IDWriteTextFormat* tfTitle = ui::Format(13.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD);
        IDWriteTextFormat* tfRow   = ui::Format(12.5f, DWRITE_FONT_WEIGHT_NORMAL);
        IDWriteTextFormat* tfHint  = ui::Format(11.0f, DWRITE_FONT_WEIGHT_NORMAL, false, DWRITE_TEXT_ALIGNMENT_TRAILING);

        br->SetColor(dark ? D2D1::ColorF(1, 1, 1, 0.95f) : D2D1::ColorF(0, 0, 0, 0.88f));
        std::wstring hdr = L"Histórico da Área de Transferência";
        if (tfTitle) rt->DrawTextW(hdr.c_str(), (UINT32)hdr.size(), tfTitle, D2D1::RectF(16, 11, fw - 16, 32), br);

        br->SetColor(dark ? D2D1::ColorF(1, 1, 1, 0.10f) : D2D1::ColorF(0, 0, 0, 0.08f));
        rt->DrawLine(D2D1::Point2F(12, (float)kHeaderH), D2D1::Point2F(fw - 12, (float)kHeaderH), br, 1.0f);

        if (g_items.empty()) {
            br->SetColor(dark ? D2D1::ColorF(1, 1, 1, 0.45f) : D2D1::ColorF(0, 0, 0, 0.45f));
            std::wstring empty = L"Nenhum texto copiado ainda.";
            if (tfRow) rt->DrawTextW(empty.c_str(), (UINT32)empty.size(), tfRow, D2D1::RectF(16, 60, fw - 16, 90), br);
        } else {
            int maxVis = (int)((fh - kHeaderH - 12.0f) / kRowH);
            int total = (int)g_items.size();
            g_scroll = std::clamp(g_scroll, 0, std::max(0, total - maxVis));
            for (int i = 0; i < maxVis && g_scroll + i < total; i++) {
                int idx = g_scroll + i;
                float y = kHeaderH + 6.0f + i * kRowH;
                D2D1_RECT_F rr = D2D1::RectF(10, y, fw - 10, y + kRowH - 4.0f);
                if (idx == g_sel) {
                    br->SetColor(ui::Accent());
                    rt->FillRoundedRectangle(D2D1::RoundedRect(rr, 10.0f, 10.0f), br);
                } else if (idx == g_hover) {
                    br->SetColor(dark ? D2D1::ColorF(1, 1, 1, 0.08f) : D2D1::ColorF(0, 0, 0, 0.06f));
                    rt->FillRoundedRectangle(D2D1::RoundedRect(rr, 10.0f, 10.0f), br);
                }
                std::wstring preview = OneLinePreview(g_items[idx]);
                br->SetColor(idx == g_sel ? D2D1::ColorF(1, 1, 1, 0.98f) : (dark ? D2D1::ColorF(1, 1, 1, 0.88f) : D2D1::ColorF(0, 0, 0, 0.85f)));
                if (tfRow) rt->DrawTextW(preview.c_str(), (UINT32)preview.size(), tfRow, D2D1::RectF(20, y + 10, fw - 44, y + kRowH - 6), br);
                if (idx < 9 && tfHint) {
                    std::wstring num = std::to_wstring(idx + 1);
                    br->SetColor(idx == g_sel ? D2D1::ColorF(1, 1, 1, 0.75f) : (dark ? D2D1::ColorF(1, 1, 1, 0.35f) : D2D1::ColorF(0, 0, 0, 0.35f)));
                    rt->DrawTextW(num.c_str(), (UINT32)num.size(), tfHint, D2D1::RectF(fw - 40, y + 12, fw - 18, y + kRowH - 6), br);
                }
            }
        }
        br->Release();
    }
    ui::End(g_surf, true, { wr.left, wr.top });
}

void Close() {
    g_open = false;
    if (g_wnd) ShowWindow(g_wnd, SW_HIDE);
}

void PasteIndex(int idx) {
    if (idx < 0 || idx >= (int)g_items.size()) return;
    std::wstring text = g_items[idx];
    Close();

    if (OpenClipboard(g_wnd)) {
        g_ignoreNextClip = true;
        EmptyClipboard();
        size_t bytes = (text.size() + 1) * sizeof(wchar_t);
        HGLOBAL hg = GlobalAlloc(GMEM_MOVEABLE, bytes);
        if (hg) {
            void* p = GlobalLock(hg);
            if (p) { memcpy(p, text.c_str(), bytes); GlobalUnlock(hg); }
            SetClipboardData(CF_UNICODETEXT, hg);
        }
        CloseClipboard();
    }
    if (g_prevFg && IsWindow(g_prevFg)) {
        SetForegroundWindow(g_prevFg);
        Sleep(40);
        INPUT inp[4]{};
        inp[0].type = INPUT_KEYBOARD; inp[0].ki.wVk = VK_CONTROL;
        inp[1].type = INPUT_KEYBOARD; inp[1].ki.wVk = 'V';
        inp[2].type = INPUT_KEYBOARD; inp[2].ki.wVk = 'V'; inp[2].ki.dwFlags = KEYEVENTF_KEYUP;
        inp[3].type = INPUT_KEYBOARD; inp[3].ki.wVk = VK_CONTROL; inp[3].ki.dwFlags = KEYEVENTF_KEYUP;
        SendInput(4, inp, sizeof(INPUT));
    }
}

int HitRow(int py) {
    float sc = ui::Scale(g_wnd);
    float y = py / sc - (kHeaderH + 6.0f);
    if (y < 0) return -1;
    int idx = g_scroll + (int)(y / kRowH);
    return (idx >= 0 && idx < (int)g_items.size()) ? idx : -1;
}

LRESULT CALLBACK Proc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == WM_CLIPBOARDUPDATE) {
        CaptureClipboard();
        if (g_open) Paint();
        return 0;
    }
    if (m == WM_ACTIVATE && LOWORD(w) == WA_INACTIVE) { Close(); return 0; }
    if (m == WM_MOUSEMOVE) {
        int r = HitRow((short)HIWORD(l));
        if (r != g_hover) { g_hover = r; Paint(); }
        return 0;
    }
    if (m == WM_LBUTTONUP) {
        int r = HitRow((short)HIWORD(l));
        if (r >= 0) PasteIndex(r);
        return 0;
    }
    if (m == WM_MOUSEWHEEL) {
        int d = GET_WHEEL_DELTA_WPARAM(w) > 0 ? -1 : 1;
        g_scroll = std::max(0, g_scroll + d);
        Paint();
        return 0;
    }
    if (m == WM_KEYDOWN) {
        if (w == VK_ESCAPE) { Close(); return 0; }
        if (w == VK_RETURN) { PasteIndex(g_sel); return 0; }
        if (w == VK_UP && g_sel > 0) { g_sel--; if (g_sel < g_scroll) g_scroll = g_sel; Paint(); return 0; }
        if (w == VK_DOWN && g_sel + 1 < (int)g_items.size()) { g_sel++; Paint(); return 0; }
        if (w >= '1' && w <= '9') { PasteIndex((int)(w - '1')); return 0; }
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
    wc.lpszClassName = L"WacOSCopiados";
    RegisterClassW(&wc);
    g_wnd = CreateWindowExW(WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_TOPMOST, L"WacOSCopiados", L"", WS_POPUP, 0, 0, kPanelW, kPanelH, nullptr, nullptr, hi, nullptr);
    if (!g_wnd) return;
    apps::ours.push_back(g_wnd);
    AddClipboardFormatListener(g_wnd);
    CaptureClipboard();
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
    g_sel = 0; g_hover = -1; g_scroll = 0; g_open = true;
    SetWindowPos(g_wnd, HWND_TOPMOST, x, y, w, h, SWP_SHOWWINDOW);
    SetForegroundWindow(g_wnd);
    Paint();
}

void Stop() {
    if (g_wnd) {
        RemoveClipboardFormatListener(g_wnd);
        ui::Free(g_surf);
        auto& ours = apps::ours;
        ours.erase(std::remove(ours.begin(), ours.end(), g_wnd), ours.end());
        DestroyWindow(g_wnd);
        g_wnd = nullptr;
    }
}

}  // namespace copiados
