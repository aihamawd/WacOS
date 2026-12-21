// Reversible "Hide Windows UI" HKCU registry tweaks (esconder_telas_windows) +
// Mac crash reporting toggle (crash_mac -> WER\DontShowUI=1) + sndvol.exe Volume Mixer interception.
// Every modified HKCU value has its prior value saved in ajustes.txt as antes_<id> ("x" if absent)
// and is restored cleanly on toggle-off or shell exit.
#include "shell.h"
#include <atomic>
#include <cwctype>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>

namespace sem_windows {
namespace {

struct RegEntry {
    const wchar_t* id;
    const wchar_t* key;
    const wchar_t* name;
    DWORD value;
};

constexpr wchar_t kAdv[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\Advanced";

const RegEntry kTelas[] = {
    { L"snap_flyout",      kAdv, L"EnableSnapAssistFlyout", 0 },
    { L"snap_bar",         kAdv, L"EnableSnapBar", 0 },
    { L"gamebar_captura",  L"Software\\Microsoft\\Windows\\CurrentVersion\\GameDVR", L"AppCaptureEnabled", 0 },
    { L"gamebar_dvr",      L"System\\GameConfigStore", L"GameDVR_Enabled", 0 },
    { L"gamebar_controle", L"Software\\Microsoft\\GameBar", L"UseNexusForGameBarEnabled", 0 },
    { L"widgets_botao",    kAdv, L"TaskbarDa", 0 },
    { L"copilot_politica", L"Software\\Policies\\Microsoft\\Windows\\WindowsCopilot", L"TurnOffWindowsCopilot", 1 },
    { L"copilot_botao",    kAdv, L"ShowCopilotButton", 0 },
    { L"prtsc_recorte",    L"Control Panel\\Keyboard", L"PrintScreenKeyForSnippingEnabled", 0 },
};

const RegEntry kCrash[] = {
    { L"wer_dontshowui", L"Software\\Microsoft\\Windows\\Windows Error Reporting", L"DontShowUI", 1 },
};

std::atomic<bool> g_esconder{ false };
HWINEVENTHOOK g_sndHook = nullptr;
std::mutex g_pidMu;
std::unordered_map<DWORD, bool> g_pidCache;

bool ReadDword(const wchar_t* subkey, const wchar_t* name, DWORD& out) {
    DWORD cb = sizeof(DWORD);
    return RegGetValueW(HKEY_CURRENT_USER, subkey, name, RRF_RT_REG_DWORD, nullptr, &out, &cb) == ERROR_SUCCESS;
}

bool WriteDword(const wchar_t* subkey, const wchar_t* name, DWORD val) {
    return RegSetKeyValueW(HKEY_CURRENT_USER, subkey, name, REG_DWORD, &val, sizeof(DWORD)) == ERROR_SUCCESS;
}

void DeleteVal(const wchar_t* subkey, const wchar_t* name) {
    RegDeleteKeyValueW(HKEY_CURRENT_USER, subkey, name);
}

bool RestoreValue(const RegEntry& r, const std::wstring& prev) {
    if (prev.empty()) return false;
    if (prev == L"x") {
        DeleteVal(r.key, r.name);
        return true;
    }
    DWORD v = (DWORD)_wtol(prev.c_str());
    WriteDword(r.key, r.name, v);
    return true;
}

template <size_t N>
bool ApplyList(const RegEntry (&list)[N], bool on) {
    bool changed = false;
    for (const auto& r : list) {
        std::wstring bkKey = std::wstring(L"antes_") + r.id;
        std::wstring prev = shell::Setting(bkKey.c_str(), L"");
        if (on) {
            DWORD cur = 0;
            bool had = ReadDword(r.key, r.name, cur);
            if (had && cur == r.value) continue;
            if (WriteDword(r.key, r.name, r.value)) {
                if (prev.empty()) {
                    shell::SetSetting(bkKey.c_str(), had ? std::to_wstring(cur) : L"x");
                }
                Log(L"sem_windows: %ls\\%ls = %lu", r.key, r.name, (unsigned long)r.value);
                changed = true;
            }
        } else if (RestoreValue(r, prev)) {
            shell::SetSetting(bkKey.c_str(), L"");
            Log(L"sem_windows: restored %ls\\%ls (%ls)", r.key, r.name, prev.c_str());
            changed = true;
        }
    }
    return changed;
}

void BroadcastSettingsChange() {
    static const wchar_t* kAreas[] = { L"TraySettings", L"Policy", L"WindowsThemeElement" };
    for (const wchar_t* a : kAreas) {
        DWORD_PTR res = 0;
        SendMessageTimeoutW(HWND_BROADCAST, WM_SETTINGCHANGE, 0, (LPARAM)a, SMTO_ABORTIFHUNG, 1500, &res);
    }
}

bool IsSndVolPid(DWORD pid) {
    {
        std::lock_guard<std::mutex> lk(g_pidMu);
        auto it = g_pidCache.find(pid);
        if (it != g_pidCache.end()) return it->second;
    }
    bool match = false;
    HANDLE hp = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (hp) {
        wchar_t buf[MAX_PATH]{};
        DWORD sz = MAX_PATH;
        if (QueryFullProcessImageNameW(hp, 0, buf, &sz)) {
            std::wstring p(buf, sz);
            for (auto& c : p) c = (wchar_t)towlower(c);
            if (p.size() >= 11 && p.compare(p.size() - 11, 11, L"\\sndvol.exe") == 0) match = true;
        }
        CloseHandle(hp);
    }
    std::lock_guard<std::mutex> lk(g_pidMu);
    if (g_pidCache.size() > 256) g_pidCache.clear();
    g_pidCache[pid] = match;
    return match;
}

void CALLBACK OnWindowShow(HWINEVENTHOOK, DWORD, HWND h, LONG obj, LONG child, DWORD, DWORD) {
    if (obj != OBJID_WINDOW || child != 0 || !h || !g_esconder.load(std::memory_order_relaxed)) return;
    if (GetAncestor(h, GA_ROOT) != h || GetWindow(h, GW_OWNER) != nullptr) return;
    DWORD pid = 0;
    GetWindowThreadProcessId(h, &pid);
    if (!pid || !IsSndVolPid(pid)) return;

    SetWindowPos(h, nullptr, -32000, -32000, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_ASYNCWINDOWPOS);
    PostMessageW(h, WM_CLOSE, 0, 0);
    Log(L"sem_windows: intercepted sndvol.exe; opening WacOS Sound");
    if (!som::IsOpen()) {
        MONITORINFO mi{ sizeof(mi) };
        GetMonitorInfoW(MonitorFromWindow(h, MONITOR_DEFAULTTOPRIMARY), &mi);
        RECT r{ mi.rcMonitor.right - 220, mi.rcMonitor.top, mi.rcMonitor.right - 180, mi.rcMonitor.top + menubar::Height() };
        som::Toggle(r);
    }
}

}  // namespace

bool EsconderLigado() {
    return shell::Setting(L"esconder_telas_windows", L"0") == L"1";
}

bool CrashLigado() {
    return shell::Setting(L"crash_mac", L"1") == L"1";
}

bool Esconder() {
    return g_esconder.load(std::memory_order_relaxed);
}

void Sync() {
    bool esc = EsconderLigado();
    g_esconder.store(esc, std::memory_order_relaxed);
    bool a = ApplyList(kTelas, esc);
    ApplyList(kCrash, CrashLigado());
    if (a) {
        std::thread(BroadcastSettingsChange).detach();
    }
}

void DevolverTudo() {
    if (g_sndHook) {
        UnhookWinEvent(g_sndHook);
        g_sndHook = nullptr;
    }
    bool a = ApplyList(kTelas, false);
    bool b = ApplyList(kCrash, false);
    if (a || b) BroadcastSettingsChange();
}

void Iniciar() {
    Sync();
    if (!g_sndHook) {
        g_sndHook = SetWinEventHook(EVENT_OBJECT_SHOW, EVENT_OBJECT_SHOW, nullptr, OnWindowShow, 0, 0,
                                    WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
    }
}

}  // namespace sem_windows
