// macOS-style mouse button shortcuts (Middle / X1 / X2 -> Mission Control, Launchpad, Spotlight, Show Desktop)
// via WH_MOUSE_LL. Only installs the hook when at least one button action is configured; auto-bypassed in games.
#include "shell.h"
#include <atomic>
#include <string>

namespace mouse_atalhos {
namespace {

constexpr UINT WM_MOUSE_ACT = WM_APP + 196;

HHOOK g_hook = nullptr;
HWND g_wnd = nullptr;
bool g_classReg = false;
std::atomic<uint32_t> g_actMid{ 0 };
std::atomic<uint32_t> g_actX1{ 0 };
std::atomic<uint32_t> g_actX2{ 0 };
std::atomic<uint32_t> g_eatMask{ 0 };

uint32_t ParseAction(const std::wstring& s) {
    if (s == L"mission") return 1;
    if (s == L"launchpad") return 2;
    if (s == L"spotlight") return 3;
    if (s == L"mesa") return 4;
    return 0;
}

void RunAction(uint32_t code) {
    switch (code) {
        case 1: missioncontrol::Toggle(); break;
        case 2: launchpad::Toggle(); break;
        case 3: spotlight::Toggle(); break;
        case 4: {
            INPUT inp[4]{};
            inp[0].type = INPUT_KEYBOARD; inp[0].ki.wVk = VK_LWIN;
            inp[1].type = INPUT_KEYBOARD; inp[1].ki.wVk = 'D';
            inp[2].type = INPUT_KEYBOARD; inp[2].ki.wVk = 'D'; inp[2].ki.dwFlags = KEYEVENTF_KEYUP;
            inp[3].type = INPUT_KEYBOARD; inp[3].ki.wVk = VK_LWIN; inp[3].ki.dwFlags = KEYEVENTF_KEYUP;
            SendInput(4, inp, sizeof(INPUT));
            break;
        }
        default: break;
    }
}

LRESULT CALLBACK MsgProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == WM_MOUSE_ACT) {
        RunAction((uint32_t)w);
        return 0;
    }
    return DefWindowProcW(h, m, w, l);
}

LRESULT CALLBACK LowLevelMouseProc(int code, WPARAM w, LPARAM l) {
    if (code != HC_ACTION || jogo::Ativo()) return CallNextHookEx(g_hook, code, w, l);
    const auto* ms = (const MSLLHOOKSTRUCT*)l;
    if (ms->flags & LLMHF_INJECTED) return CallNextHookEx(g_hook, code, w, l);

    if (w == WM_MBUTTONDOWN) {
        uint32_t act = g_actMid.load(std::memory_order_relaxed);
        if (act && g_wnd) {
            g_eatMask.fetch_or(1, std::memory_order_relaxed);
            PostMessageW(g_wnd, WM_MOUSE_ACT, act, 0);
            return 1;
        }
    } else if (w == WM_MBUTTONUP) {
        if (g_eatMask.fetch_and(~1u, std::memory_order_relaxed) & 1) return 1;
    } else if (w == WM_XBUTTONDOWN) {
        WORD btn = HIWORD(ms->mouseData);
        uint32_t act = (btn == 1) ? g_actX1.load(std::memory_order_relaxed) : (btn == 2 ? g_actX2.load(std::memory_order_relaxed) : 0);
        uint32_t bit = (btn == 1) ? 2u : (btn == 2 ? 4u : 0u);
        if (act && g_wnd) {
            g_eatMask.fetch_or(bit, std::memory_order_relaxed);
            PostMessageW(g_wnd, WM_MOUSE_ACT, act, 0);
            return 1;
        }
    } else if (w == WM_XBUTTONUP) {
        WORD btn = HIWORD(ms->mouseData);
        uint32_t bit = (btn == 1) ? 2u : (btn == 2 ? 4u : 0u);
        if (bit && (g_eatMask.fetch_and(~bit, std::memory_order_relaxed) & bit)) return 1;
    }
    return CallNextHookEx(g_hook, code, w, l);
}

}  // namespace

void Sync() {
    uint32_t m = ParseAction(shell::Setting(L"mouse_meio", L"nenhum"));
    uint32_t x1 = ParseAction(shell::Setting(L"mouse_x1", L"nenhum"));
    uint32_t x2 = ParseAction(shell::Setting(L"mouse_x2", L"nenhum"));
    g_actMid.store(m, std::memory_order_relaxed);
    g_actX1.store(x1, std::memory_order_relaxed);
    g_actX2.store(x2, std::memory_order_relaxed);

    bool need = (m || x1 || x2);
    if (need && !g_hook) {
        HINSTANCE hi = GetModuleHandleW(nullptr);
        if (!g_classReg) {
            WNDCLASSW wc{};
            wc.lpfnWndProc = MsgProc;
            wc.hInstance = hi;
            wc.lpszClassName = L"WacOSMouseAtalhos";
            RegisterClassW(&wc);
            g_classReg = true;
        }
        if (!g_wnd) g_wnd = CreateWindowExW(0, L"WacOSMouseAtalhos", L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, hi, nullptr);
        g_hook = SetWindowsHookExW(WH_MOUSE_LL, LowLevelMouseProc, hi, 0);
        Log(L"mouse_atalhos: hook installed (mid=%u x1=%u x2=%u)", m, x1, x2);
    } else if (!need && g_hook) {
        UnhookWindowsHookEx(g_hook);
        g_hook = nullptr;
        g_eatMask.store(0, std::memory_order_relaxed);
    }
}

void Stop() {
    if (g_hook) { UnhookWindowsHookEx(g_hook); g_hook = nullptr; }
    if (g_wnd) { DestroyWindow(g_wnd); g_wnd = nullptr; }
}

}  // namespace mouse_atalhos
