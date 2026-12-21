// Native C++20 WacOS Maps app using OpenStreetMap slippy tiles (WinHttp + WIC + Direct2D),
// smooth pan/zoom, dark-mode tinting, and Mac titlebar chrome via app2d.h.
#include "../comum/app2d.h"
#include <winhttp.h>
#include <wincodec.h>
#include <cmath>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>
#pragma comment(lib, "winhttp.lib")

using namespace app2d;

namespace {

constexpr UINT WM_TILE_READY = WM_APP + 10;
constexpr double kPi = 3.14159265358979323846;

struct TileKey {
    int z, x, y;
    bool operator<(const TileKey& o) const {
        if (z != o.z) return z < o.z;
        if (x != o.x) return x < o.x;
        return y < o.y;
    }
};

struct TileBitmap {
    std::vector<BYTE> bgra;
    UINT w = 0, h = 0;
    ID2D1Bitmap* bmp = nullptr;
};

double g_lat = 30.0444, g_lon = 31.2357;
int g_zoom = 12;
bool g_dragging = false;
POINT g_dragStart{};
double g_dragLat = 0, g_dragLon = 0;
std::wstring g_status = L"Arraste para mover • Roda do mouse para zoom • +/-";

std::mutex g_mu;
std::map<TileKey, TileBitmap> g_tiles;
std::set<TileKey> g_inflight;
IDWriteTextFormat* g_tfTitle = nullptr;
IDWriteTextFormat* g_tfSub = nullptr;

double LonToTileX(double lon, int z) { return (lon + 180.0) / 360.0 * (1 << z); }
double LatToTileY(double lat, int z) {
    double rad = lat * kPi / 180.0;
    return (1.0 - std::log(std::tan(rad) + 1.0 / std::cos(rad)) / kPi) / 2.0 * (1 << z);
}
double TileXToLon(double x, int z) { return x / (1 << z) * 360.0 - 180.0; }
double TileYToLat(double y, int z) {
    double n = kPi - 2.0 * kPi * y / (1 << z);
    return 180.0 / kPi * std::atan(0.5 * (std::exp(n) - std::exp(-n)));
}

bool HttpGetBytes(const wchar_t* host, const std::wstring& path, std::vector<BYTE>& out) {
    HINTERNET hSess = WinHttpOpen(L"WacOSMaps/3.0 (Windows NT 10.0)", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, nullptr, nullptr, 0);
    if (!hSess) return false;
    HINTERNET hConn = WinHttpConnect(hSess, host, INTERNET_DEFAULT_HTTPS_PORT, 0);
    if (!hConn) { WinHttpCloseHandle(hSess); return false; }
    HINTERNET hReq = WinHttpOpenRequest(hConn, L"GET", path.c_str(), nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE);
    bool ok = false;
    if (hReq && WinHttpSendRequest(hReq, WINHTTP_NO_ADDITIONAL_HEADERS, 0, nullptr, 0, 0, 0) && WinHttpReceiveResponse(hReq, nullptr)) {
        DWORD status = 0, sz = sizeof(status);
        WinHttpQueryHeaders(hReq, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, nullptr, &status, &sz, nullptr);
        if (status == 200) {
            BYTE buf[8192];
            DWORD read = 0;
            while (WinHttpReadData(hReq, buf, sizeof(buf), &read) && read > 0) {
                out.insert(out.end(), buf, buf + read);
                if (out.size() > 4 * 1024 * 1024) break;
            }
            ok = !out.empty();
        }
    }
    if (hReq) WinHttpCloseHandle(hReq);
    WinHttpCloseHandle(hConn);
    WinHttpCloseHandle(hSess);
    return ok;
}

bool DecodePngToBgra(const std::vector<BYTE>& png, UINT& w, UINT& h, std::vector<BYTE>& bgra) {
    IWICImagingFactory* fac = nullptr;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&fac))) || !fac) return false;
    IWICStream* st = nullptr;
    IWICBitmapDecoder* dec = nullptr;
    IWICBitmapFrameDecode* frm = nullptr;
    IWICFormatConverter* conv = nullptr;
    bool ok = false;
    if (SUCCEEDED(fac->CreateStream(&st)) &&
        SUCCEEDED(st->InitializeFromMemory(const_cast<BYTE*>(png.data()), (DWORD)png.size())) &&
        SUCCEEDED(fac->CreateDecoderFromStream(st, nullptr, WICDecodeMetadataCacheOnDemand, &dec)) &&
        SUCCEEDED(dec->GetFrame(0, &frm)) &&
        SUCCEEDED(fac->CreateFormatConverter(&conv)) &&
        SUCCEEDED(conv->Initialize(frm, GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom))) {
        conv->GetSize(&w, &h);
        if (w > 0 && h > 0 && w <= 1024 && h <= 1024) {
            bgra.resize((size_t)w * h * 4);
            ok = SUCCEEDED(conv->CopyPixels(nullptr, w * 4, (UINT)bgra.size(), bgra.data()));
        }
    }
    if (conv) conv->Release();
    if (frm) frm->Release();
    if (dec) dec->Release();
    if (st) st->Release();
    fac->Release();
    return ok;
}

void RequestTile(TileKey tk) {
    {
        std::lock_guard<std::mutex> lk(g_mu);
        if (g_tiles.count(tk) || g_inflight.count(tk)) return;
        g_inflight.insert(tk);
    }
    HWND hwnd = wnd;
    std::thread([tk, hwnd]() {
        CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        std::wstring path = L"/" + std::to_wstring(tk.z) + L"/" + std::to_wstring(tk.x) + L"/" + std::to_wstring(tk.y) + L".png";
        std::vector<BYTE> png, bgra;
        UINT w = 0, h = 0;
        if (HttpGetBytes(L"tile.openstreetmap.org", path, png) && DecodePngToBgra(png, w, h, bgra)) {
            std::lock_guard<std::mutex> lk(g_mu);
            g_inflight.erase(tk);
            if (g_tiles.size() > 160) {
                auto it = g_tiles.begin();
                if (it->second.bmp) it->second.bmp->Release();
                g_tiles.erase(it);
            }
            TileBitmap tb{};
            tb.bgra = std::move(bgra);
            tb.w = w; tb.h = h;
            g_tiles[tk] = std::move(tb);
            PostMessageW(hwnd, WM_TILE_READY, 0, 0);
        } else {
            std::lock_guard<std::mutex> lk(g_mu);
            g_inflight.erase(tk);
        }
        CoUninitialize();
    }).detach();
}

void Paint() {
    if (!BeginPaint()) return;
    auto sz = Size();
    float w = sz.width, h = sz.height;
    bool dark = Dark();
    rt->Clear(dark ? Rgb(28, 30, 34) : Rgb(232, 236, 240));

    float topBar = 52.0f;
    float mapW = w, mapH = h - topBar;
    double cx = LonToTileX(g_lon, g_zoom);
    double cy = LatToTileY(g_lat, g_zoom);
    int n = 1 << g_zoom;

    int minTx = (int)std::floor(cx - (mapW * 0.5) / 256.0) - 1;
    int maxTx = (int)std::floor(cx + (mapW * 0.5) / 256.0) + 1;
    int minTy = std::max(0, (int)std::floor(cy - (mapH * 0.5) / 256.0) - 1);
    int maxTy = std::min(n - 1, (int)std::floor(cy + (mapH * 0.5) / 256.0) + 1);

    rt->PushAxisAlignedClip(D2D1::RectF(0, topBar, w, h), D2D1_ANTIALIAS_MODE_ALIASED);
    for (int ty = minTy; ty <= maxTy; ty++) {
        for (int tx = minTx; tx <= maxTx; tx++) {
            int wx = ((tx % n) + n) % n;
            TileKey tk{ g_zoom, wx, ty };
            float dx = (float)(mapW * 0.5 + (tx - cx) * 256.0);
            float dy = (float)(topBar + mapH * 0.5 + (ty - cy) * 256.0);
            ID2D1Bitmap* bmp = nullptr;
            {
                std::lock_guard<std::mutex> lk(g_mu);
                auto it = g_tiles.find(tk);
                if (it != g_tiles.end()) {
                    if (!it->second.bmp && !it->second.bgra.empty()) {
                        D2D1_BITMAP_PROPERTIES bp = D2D1::BitmapProperties(D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
                        rt->CreateBitmap(D2D1::SizeU(it->second.w, it->second.h), it->second.bgra.data(), it->second.w * 4, &bp, &it->second.bmp);
                    }
                    bmp = it->second.bmp;
                }
            }
            if (bmp) rt->DrawBitmap(bmp, D2D1::RectF(dx, dy, dx + 256.5f, dy + 256.5f));
            else RequestTile(tk);
        }
    }
    if (dark) {
        ID2D1SolidColorBrush* tint = nullptr;
        if (SUCCEEDED(rt->CreateSolidColorBrush(D2D1::ColorF(0.05f, 0.07f, 0.12f, 0.28f), &tint)) && tint) {
            rt->FillRectangle(D2D1::RectF(0, topBar, w, h), tint);
            tint->Release();
        }
    }
    rt->PopAxisAlignedClip();

    ID2D1SolidColorBrush* br = nullptr;
    if (SUCCEEDED(rt->CreateSolidColorBrush(dark ? Rgb(30, 30, 34, 0.94f) : Rgb(246, 246, 248, 0.95f), &br)) && br) {
        rt->FillRectangle(D2D1::RectF(0, 0, w, topBar), br);
        br->SetColor(dark ? Rgb(255, 255, 255, 0.10f) : Rgb(0, 0, 0, 0.10f));
        rt->DrawLine(D2D1::Point2F(0, topBar), D2D1::Point2F(w, topBar), br, 1.0f);

        br->SetColor(dark ? Rgb(255, 255, 255, 0.92f) : Rgb(20, 20, 22, 0.90f));
        std::wstring title = L"Mapas";
        if (g_tfTitle) rt->DrawTextW(title.c_str(), (UINT32)title.size(), g_tfTitle, D2D1::RectF(84, 15, 220, 38), br);

        wchar_t info[160];
        swprintf_s(info, L"Zoom %d  •  %.4f, %.4f  •  %ls", g_zoom, g_lat, g_lon, g_status.c_str());
        br->SetColor(dark ? Rgb(255, 255, 255, 0.58f) : Rgb(20, 20, 22, 0.55f));
        if (g_tfSub) rt->DrawTextW(info, (UINT32)wcslen(info), g_tfSub, D2D1::RectF(170, 17, w - 16, 38), br);
        br->Release();
    }
    EndPaint();
}

LRESULT CALLBACK Proc(HWND h, UINT m, WPARAM w, LPARAM l) {
    switch (m) {
    case WM_PAINT: { PAINTSTRUCT ps; ::BeginPaint(h, &ps); Paint(); ::EndPaint(h, &ps); return 0; }
    case WM_ERASEBKGND: return 1;
    case WM_SIZE: OnSize(l); return 0;
    case WM_DPICHANGED: OnDpi(w, l); return 0;
    case WM_SETTINGCHANGE: InvalidateRect(h, nullptr, FALSE); return 0;
    case WM_TILE_READY: InvalidateRect(h, nullptr, FALSE); return 0;
    case WM_LBUTTONDOWN: {
        int y = (short)HIWORD(l);
        if (y > (int)(52 * Sc())) {
            g_dragging = true;
            g_dragStart = { (short)LOWORD(l), (short)HIWORD(l) };
            g_dragLat = g_lat; g_dragLon = g_lon;
            SetCapture(h);
        }
        return 0;
    }
    case WM_MOUSEMOVE:
        if (g_dragging) {
            float sc = Sc();
            double dx = ((short)LOWORD(l) - g_dragStart.x) / (256.0 * sc);
            double dy = ((short)HIWORD(l) - g_dragStart.y) / (256.0 * sc);
            g_lon = TileXToLon(LonToTileX(g_dragLon, g_zoom) - dx, g_zoom);
            g_lat = std::clamp(TileYToLat(LatToTileY(g_dragLat, g_zoom) - dy, g_zoom), -85.0, 85.0);
            InvalidateRect(h, nullptr, FALSE);
        }
        return 0;
    case WM_LBUTTONUP:
        if (g_dragging) { g_dragging = false; ReleaseCapture(); }
        return 0;
    case WM_MOUSEWHEEL: {
        int d = GET_WHEEL_DELTA_WPARAM(w) > 0 ? 1 : -1;
        g_zoom = std::clamp(g_zoom + d, 2, 18);
        InvalidateRect(h, nullptr, FALSE);
        return 0;
    }
    case WM_KEYDOWN:
        if (w == VK_OEM_PLUS || w == VK_ADD) { g_zoom = std::clamp(g_zoom + 1, 2, 18); InvalidateRect(h, nullptr, FALSE); return 0; }
        if (w == VK_OEM_MINUS || w == VK_SUBTRACT) { g_zoom = std::clamp(g_zoom - 1, 2, 18); InvalidateRect(h, nullptr, FALSE); return 0; }
        if ((GetKeyState(VK_CONTROL) < 0) && w == 'W') { DestroyWindow(h); return 0; }
        return 0;
    case WM_DESTROY: PostQuitMessage(0); return 0;
    }
    return DefWindowProcW(h, m, w, l);
}

}  // namespace

int WINAPI wWinMain(HINSTANCE hi, HINSTANCE, PWSTR, int show) {
    if (!Init()) return 1;
    g_tfTitle = Fmt(15, DWRITE_FONT_WEIGHT_SEMI_BOLD);
    g_tfSub   = Fmt(12, DWRITE_FONT_WEIGHT_NORMAL);
    barWanted = 52;
    if (!CreateMain(hi, L"WacOSMapsJanela", L"Mapas", Proc, 1040, 700)) return 1;
    ShowWindow(wnd, show);
    return Run();
}
