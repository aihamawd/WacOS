// Mac-style crash alert ("<App> quit unexpectedly.") replacing Windows' "X has stopped working"
// when crash_mac=1 (paired with sem_windows WER\DontShowUI=1).
// Watches WerFault.exe via Toolhelp every 1.5s, reads the crashed PID via NtQueryInformationProcess,
// filters to GUI apps with a visible top-level window, and shows a native WacOS alert with Reopen/Ignore.
#include "shell.h"
#include <tlhelp32.h>
#include <atomic>
#include <chrono>
#include <cwctype>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <unordered_set>
#include <vector>

namespace sem_windows {
bool CrashLigado();
}

namespace falhas {
namespace {

std::atomic<bool> g_running{ false };
std::mutex g_seenMu;
std::vector<std::pair<DWORD, std::chrono::steady_clock::time_point>> g_seenPids;

bool FirstTimePid(DWORD pid) {
    auto now = std::chrono::steady_clock::now();
    std::lock_guard<std::mutex> lk(g_seenMu);
    g_seenPids.erase(std::remove_if(g_seenPids.begin(), g_seenPids.end(), [&](const auto& kv) {
        return std::chrono::duration_cast<std::chrono::seconds>(now - kv.second).count() >= 60;
    }), g_seenPids.end());
    for (const auto& kv : g_seenPids) if (kv.first == pid) return false;
    g_seenPids.push_back({ pid, now });
    return true;
}

std::wstring ReadCommandLine(DWORD pid) {
    using NqipFn = LONG(NTAPI*)(HANDLE, ULONG, PVOID, ULONG, PULONG);
    static auto fn = (NqipFn)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtQueryInformationProcess");
    if (!fn) return {};
    HANDLE hp = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!hp) return {};
    std::vector<BYTE> buf(4096);
    ULONG retLen = 0;
    LONG st = fn(hp, 60 /*ProcessCommandLineInformation*/, buf.data(), (ULONG)buf.size(), &retLen);
    CloseHandle(hp);
    if (st < 0 || buf.size() < 16) return {};
    USHORT byteLen = *(const USHORT*)buf.data();
    const wchar_t* ptr = *(const wchar_t* const*)(buf.data() + 8);
    if (!ptr || byteLen == 0) return {};
    return std::wstring(ptr, byteLen / 2);
}

DWORD ParseCrashPid(const std::wstring& cmd) {
    std::wistringstream iss(cmd);
    std::vector<std::wstring> parts;
    std::wstring tok;
    while (iss >> tok) parts.push_back(tok);
    for (const auto& p : parts) {
        if (_wcsicmp(p.c_str(), L"/h") == 0 || _wcsicmp(p.c_str(), L"-h") == 0) return 0;  // skip hang dialogs
    }
    for (size_t i = 0; i + 1 < parts.size(); i++) {
        if (_wcsicmp(parts[i].c_str(), L"-p") == 0) {
            return (DWORD)_wtol(parts[i + 1].c_str());
        }
    }
    return 0;
}

bool HasVisibleWindow(DWORD pid) {
    struct Ctx { DWORD pid; bool found; } ctx{ pid, false };
    EnumWindows([](HWND h, LPARAM lp) -> BOOL {
        auto* c = (Ctx*)lp;
        DWORD p = 0;
        GetWindowThreadProcessId(h, &p);
        if (p == c->pid && IsWindowVisible(h) && GetWindow(h, GW_OWNER) == nullptr) {
            c->found = true;
            return FALSE;
        }
        return TRUE;
    }, (LPARAM)&ctx);
    return ctx.found;
}

std::wstring ExePathOfPid(DWORD pid) {
    HANDLE hp = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!hp) return {};
    wchar_t buf[MAX_PATH]{};
    DWORD sz = MAX_PATH;
    std::wstring out;
    if (QueryFullProcessImageNameW(hp, 0, buf, &sz)) out.assign(buf, sz);
    CloseHandle(hp);
    return out;
}

std::vector<DWORD> FindWerFaultPids() {
    std::vector<DWORD> out;
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return out;
    PROCESSENTRY32W pe{ sizeof(pe) };
    if (Process32FirstW(snap, &pe)) {
        do {
            if (_wcsicmp(pe.szExeFile, L"WerFault.exe") == 0) out.push_back(pe.th32ProcessID);
        } while (Process32NextW(snap, &pe));
    }
    CloseHandle(snap);
    return out;
}

void WatchLoop() {
    DWORD selfPid = GetCurrentProcessId();
    std::unordered_set<DWORD> seenWf;
    for (DWORD p : FindWerFaultPids()) seenWf.insert(p);

    while (g_running.load(std::memory_order_relaxed) && sem_windows::CrashLigado()) {
        std::this_thread::sleep_for(std::chrono::milliseconds(1500));
        if (!g_running.load(std::memory_order_relaxed)) break;

        auto nowWf = FindWerFaultPids();
        std::unordered_set<DWORD> activeSet(nowWf.begin(), nowWf.end());
        for (auto it = seenWf.begin(); it != seenWf.end(); ) {
            if (!activeSet.count(*it)) it = seenWf.erase(it);
            else ++it;
        }

        for (DWORD wf : nowWf) {
            if (!seenWf.insert(wf).second) continue;
            std::wstring cmd = ReadCommandLine(wf);
            DWORD pid = ParseCrashPid(cmd);
            if (!pid || pid == selfPid || !FirstTimePid(pid)) continue;
            if (!HasVisibleWindow(pid)) continue;
            std::wstring exe = ExePathOfPid(pid);
            if (exe.empty()) continue;

            std::wstring name = exe;
            size_t slash = name.find_last_of(L"\\/");
            if (slash != std::wstring::npos) name = name.substr(slash + 1);
            if (name.size() > 4 && _wcsicmp(name.c_str() + name.size() - 4, L".exe") == 0) {
                name = name.substr(0, name.size() - 4);
            }

            std::wstring title = name + L" fechou inesperadamente.";
            std::wstring info = L"Clique em Reabrir para abrir o aplicativo novamente.";
            Log(L"falhas: detected crash of %ls (pid=%lu)", exe.c_str(), (unsigned long)pid);

            std::wstring exeCopy = exe;
            alertas::Confirm(
                title, info, L"Reabrir",
                [exeCopy]() {
                    Log(L"falhas: reopening %ls", exeCopy.c_str());
                    ShellExecuteW(nullptr, L"open", exeCopy.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
                },
                exeCopy, L"Ignorar");
        }
    }
    g_running.store(false, std::memory_order_relaxed);
}

}  // namespace

void Sync() {
    if (sem_windows::CrashLigado()) {
        if (!g_running.exchange(true, std::memory_order_relaxed)) {
            std::thread(WatchLoop).detach();
        }
    } else {
        g_running.store(false, std::memory_order_relaxed);
    }
}

void Stop() {
    g_running.store(false, std::memory_order_relaxed);
}

}  // namespace falhas
