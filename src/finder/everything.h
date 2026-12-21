#pragma once
// Optional Voidtools Everything IPC client (QUERY2W via WM_COPYDATA) for instant Finder search.
// Zero external dependencies; falls back cleanly to Windows Search when Everything is not running.
#include <windows.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <functional>
#include <string>
#include <vector>

namespace everything_ipc {

constexpr ULONG_PTR kQuery2W = 18;
constexpr WPARAM kIsNtfsDriveIndexed = 400;
constexpr WPARAM kIsDbLoaded = 401;
constexpr uint32_t kFullPathAndName = 4;
constexpr uint32_t kSortNameAsc = 1;
constexpr uint32_t kPageSize = 256;
constexpr uint32_t kSendTimeoutMs = 120;
constexpr size_t kMaxReplyBytes = 17 * 1024 * 1024;

struct PendingReply {
    HWND provider = nullptr;
    uint32_t id = 0;
    uint32_t expectedOffset = 0;
    bool received = false;
    bool ok = false;
    uint32_t total = 0;
    uint32_t nextOffset = 0;
    std::vector<std::wstring> paths;
};

inline thread_local PendingReply* g_pending = nullptr;
inline std::atomic<uint32_t> g_replyId{ 1 };

inline bool ReadU32(const uint8_t* p, size_t len, size_t off, uint32_t& out) {
    if (off + 4 > len) return false;
    std::memcpy(&out, p + off, 4);
    return true;
}

inline LRESULT CALLBACK ReplyProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == WM_COPYDATA && l && g_pending && !g_pending->received) {
        const auto* cds = (const COPYDATASTRUCT*)l;
        if (cds->dwData == g_pending->id && (!w || (HWND)w == g_pending->provider)) {
            g_pending->received = true;
            const auto* bytes = (const uint8_t*)cds->lpData;
            size_t len = cds->cbData;
            uint32_t total = 0, count = 0, off = 0, flags = 0;
            if (bytes && len >= 20 && len <= kMaxReplyBytes &&
                ReadU32(bytes, len, 0, total) &&
                ReadU32(bytes, len, 4, count) &&
                ReadU32(bytes, len, 8, off) &&
                ReadU32(bytes, len, 12, flags) &&
                off == g_pending->expectedOffset &&
                flags == kFullPathAndName &&
                count <= kPageSize) {
                size_t tableEnd = 20 + (size_t)count * 8;
                if (tableEnd <= len) {
                    g_pending->total = total;
                    g_pending->nextOffset = off + count;
                    g_pending->paths.reserve(count);
                    bool good = true;
                    for (uint32_t i = 0; i < count; i++) {
                        uint32_t strOff = 0, units = 0;
                        if (!ReadU32(bytes, len, 24 + (size_t)i * 8, strOff) || strOff < tableEnd ||
                            !ReadU32(bytes, len, strOff, units) || units == 0 || units > 32767) {
                            good = false; break;
                        }
                        size_t dataStart = (size_t)strOff + 4;
                        size_t dataEnd = dataStart + (size_t)units * 2;
                        if (dataEnd + 2 > len) { good = false; break; }
                        std::wstring path((const wchar_t*)(bytes + dataStart), units);
                        g_pending->paths.push_back(std::move(path));
                    }
                    g_pending->ok = good;
                }
            }
            return 1;
        }
    }
    return DefWindowProcW(h, m, w, l);
}

inline bool SendT(HWND target, UINT msg, WPARAM w, LPARAM l, DWORD timeoutMs, DWORD_PTR& res) {
    res = 0;
    return SendMessageTimeoutW(target, msg, w, l, SMTO_ABORTIFHUNG | SMTO_ERRORONEXIT, timeoutMs, &res) != 0;
}

inline HWND FindProvider() {
    HWND h = FindWindowW(L"EVERYTHING_TASKBAR_NOTIFICATION", nullptr);
    if (!h) return nullptr;
    DWORD_PTR res = 0;
    if (!SendT(h, WM_USER, kIsDbLoaded, 0, kSendTimeoutMs, res) || res != 1) return nullptr;
    return h;
}

inline int Search(const std::wstring& query, const std::wstring& folder, int maxResults,
                  const std::function<bool(const std::wstring&)>& onPath) {
    HWND provider = FindProvider();
    if (!provider) return -1;

    if (!folder.empty() && folder.size() >= 2 && folder[1] == L':') {
        wchar_t drv = (wchar_t)towupper(folder[0]);
        if (drv >= L'A' && drv <= L'Z') {
            DWORD_PTR idx = 0;
            if (!SendT(provider, WM_USER, kIsNtfsDriveIndexed, (LPARAM)(drv - L'A'), kSendTimeoutMs, idx) || idx != 1)
                return -1;
        }
    }

    HINSTANCE hi = GetModuleHandleW(nullptr);
    static bool reg = false;
    if (!reg) {
        WNDCLASSW wc{};
        wc.lpfnWndProc = ReplyProc;
        wc.hInstance = hi;
        wc.lpszClassName = L"WacOSFinderEverythingReply";
        RegisterClassW(&wc);
        reg = true;
    }
    HWND recv = CreateWindowExW(0, L"WacOSFinderEverythingReply", L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, hi, nullptr);
    if (!recv) return -1;

    std::wstring fullQ = query;
    if (!folder.empty()) {
        std::wstring f = folder;
        if (f.back() != L'\\') f.push_back(L'\\');
        fullQ = L"\"" + f + L"\" " + query;
    }

    int countOut = 0;
    uint32_t offset = 0;
    auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(600);

    while (countOut < maxResults && std::chrono::steady_clock::now() < deadline) {
        uint32_t id = g_replyId.fetch_add(1, std::memory_order_relaxed);
        std::vector<uint8_t> payload(28 + (fullQ.size() + 1) * 2, 0);
        uint32_t hdr[7] = {
            (uint32_t)(uintptr_t)recv,
            id,
            0,
            offset,
            std::min<uint32_t>(kPageSize, (uint32_t)(maxResults - countOut)),
            kFullPathAndName,
            kSortNameAsc
        };
        std::memcpy(payload.data(), hdr, sizeof(hdr));
        std::memcpy(payload.data() + 28, fullQ.c_str(), (fullQ.size() + 1) * 2);

        COPYDATASTRUCT cds{};
        cds.dwData = kQuery2W;
        cds.cbData = (DWORD)payload.size();
        cds.lpData = payload.data();

        PendingReply pending{};
        pending.provider = provider;
        pending.id = id;
        pending.expectedOffset = offset;
        g_pending = &pending;

        DWORD_PTR accepted = 0;
        bool sent = SendT(provider, WM_COPYDATA, (WPARAM)recv, (LPARAM)&cds, kSendTimeoutMs, accepted) && accepted == 1;
        if (sent) {
            while (!pending.received && std::chrono::steady_clock::now() < deadline) {
                MSG msg;
                while (PeekMessageW(&msg, recv, 0, 0, PM_REMOVE)) {
                    DispatchMessageW(&msg);
                }
                if (!pending.received) Sleep(4);
            }
        }
        g_pending = nullptr;
        if (!pending.received || !pending.ok) {
            DestroyWindow(recv);
            return countOut > 0 ? countOut : -1;
        }
        for (const auto& p : pending.paths) {
            countOut++;
            if (!onPath(p) || countOut >= maxResults) {
                DestroyWindow(recv);
                return countOut;
            }
        }
        if (pending.nextOffset <= offset || pending.nextOffset >= pending.total) break;
        offset = pending.nextOffset;
    }

    DestroyWindow(recv);
    return countOut;
}

}  // namespace everything_ipc
