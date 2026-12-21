// Native C++20 WacOS Photo Booth app using Media Foundation live webcam capture (IMFSourceReader),
// 3-2-1 countdown + white flash shutter, PNG capture saved to Pictures\Photo Booth\.
#include "../comum/app2d.h"
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <mferror.h>
#include <shlobj.h>
#include <wincodec.h>
#include <atomic>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
#pragma comment(lib, "mfplat.lib")
#pragma comment(lib, "mf.lib")
#pragma comment(lib, "mfreadwrite.lib")
#pragma comment(lib, "mfuuid.lib")

using namespace app2d;

namespace {

constexpr UINT WM_CAM_FRAME = WM_APP + 20;
constexpr UINT_PTR kTimerCountdown = 10;
constexpr UINT_PTR kTimerFlash = 11;

std::atomic<bool> g_camRun{ false };
std::mutex g_frameMu;
std::vector<BYTE> g_frameBgra;
UINT g_frameW = 0, g_frameH = 0;
ID2D1Bitmap* g_camBmp = nullptr;
std::wstring g_camStatus = L"Iniciando câmera...";
int g_countdown = 0;
bool g_flash = false;
std::wstring g_lastSaved;

IDWriteTextFormat* g_tfTitle = nullptr;
IDWriteTextFormat* g_tfBig = nullptr;
IDWriteTextFormat* g_tfSub = nullptr;

std::wstring PhotoBoothFolder() {
    PWSTR pic = nullptr;
    std::wstring dir = L"C:\\Users\\Public\\Pictures\\Photo Booth";
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Pictures, 0, nullptr, &pic)) && pic) {
        dir = std::wstring(pic) + L"\\Photo Booth";
        CoTaskMemFree(pic);
    }
    CreateDirectoryW(dir.c_str(), nullptr);
    return dir;
}

bool SaveBgraPng(const std::wstring& path, UINT w, UINT h, const std::vector<BYTE>& bgra) {
    if (!w || !h || bgra.size() < (size_t)w * h * 4) return false;
    IWICImagingFactory* fac = nullptr;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&fac))) || !fac) return false;
    IWICStream* st = nullptr;
    IWICBitmapEncoder* enc = nullptr;
    IWICBitmapFrameEncode* frm = nullptr;
    bool ok = false;
    if (SUCCEEDED(fac->CreateStream(&st)) &&
        SUCCEEDED(st->InitializeFromFilename(path.c_str(), GENERIC_WRITE)) &&
        SUCCEEDED(fac->CreateEncoder(GUID_ContainerFormatPng, nullptr, &enc)) &&
        SUCCEEDED(enc->Initialize(st, WICBitmapEncoderNoCache)) &&
        SUCCEEDED(enc->CreateNewFrame(&frm, nullptr)) &&
        SUCCEEDED(frm->Initialize(nullptr)) &&
        SUCCEEDED(frm->SetSize(w, h))) {
        WICPixelFormatGUID pf = GUID_WICPixelFormat32bppBGRA;
        if (SUCCEEDED(frm->SetPixelFormat(&pf)) &&
            SUCCEEDED(frm->WritePixels(h, w * 4, (UINT)bgra.size(), const_cast<BYTE*>(bgra.data()))) &&
            SUCCEEDED(frm->Commit()) &&
            SUCCEEDED(enc->Commit())) {
            ok = true;
        }
    }
    if (frm) frm->Release();
    if (enc) enc->Release();
    if (st) st->Release();
    fac->Release();
    return ok;
}

void SnapPhoto() {
    std::vector<BYTE> px;
    UINT w = 0, h = 0;
    {
        std::lock_guard<std::mutex> lk(g_frameMu);
        px = g_frameBgra; w = g_frameW; h = g_frameH;
    }
    if (!w || !h) return;
    SYSTEMTIME st{}; GetLocalTime(&st);
    wchar_t fn[128];
    swprintf_s(fn, L"Photo-%04d%02d%02d-%02d%02d%02d.png", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
    std::wstring full = PhotoBoothFolder() + L"\\" + fn;
    if (SaveBgraPng(full, w, h, px)) {
        g_lastSaved = fn;
        g_camStatus = L"Salvo em Pictures\\Photo Booth\\" + g_lastSaved;
    }
}

void CameraThread(HWND hwnd) {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    MFStartup(MF_VERSION);

    IMFAttributes* attr = nullptr;
    IMFActivate** devs = nullptr;
    UINT32 count = 0;
    IMFMediaSource* src = nullptr;
    IMFSourceReader* reader = nullptr;

    if (SUCCEEDED(MFCreateAttributes(&attr, 1)) &&
        SUCCEEDED(attr->SetGUID(MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE, MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_GUID)) &&
        SUCCEEDED(MFEnumDeviceSources(attr, &devs, &count)) && count > 0 &&
        SUCCEEDED(devs[0]->ActivateObject(IID_PPV_ARGS(&src)))) {

        IMFAttributes* rAttr = nullptr;
        MFCreateAttributes(&rAttr, 1);
        if (rAttr) rAttr->SetUINT32(MF_SOURCE_READER_ENABLE_VIDEO_PROCESSING, TRUE);
        if (SUCCEEDED(MFCreateSourceReaderFromMediaSource(src, rAttr, &reader)) && reader) {
            IMFMediaType* mt = nullptr;
            MFCreateMediaType(&mt);
            mt->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
            mt->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_RGB32);
            reader->SetCurrentMediaType(MF_SOURCE_READER_FIRST_VIDEO_STREAM, nullptr, mt);
            mt->Release();

            IMFMediaType* cur = nullptr;
            UINT32 w = 640, h = 480;
            if (SUCCEEDED(reader->GetCurrentMediaType(MF_SOURCE_READER_FIRST_VIDEO_STREAM, &cur)) && cur) {
                MFGetAttributeSize(cur, MF_MT_FRAME_SIZE, &w, &h);
                cur->Release();
            }
            {
                std::lock_guard<std::mutex> lk(g_frameMu);
                g_camStatus = L"Clique no botão vermelho ou pressione Espaço para fotografar";
            }

            while (g_camRun.load(std::memory_order_relaxed)) {
                DWORD streamIdx = 0, flags = 0;
                LONGLONG ts = 0;
                IMFSample* sample = nullptr;
                HRESULT hr = reader->ReadSample(MF_SOURCE_READER_FIRST_VIDEO_STREAM, 0, &streamIdx, &flags, &ts, &sample);
                if (FAILED(hr)) break;
                if (sample) {
                    IMFMediaBuffer* buf = nullptr;
                    if (SUCCEEDED(sample->ConvertToContiguousBuffer(&buf)) && buf) {
                        BYTE* data = nullptr;
                        DWORD maxLen = 0, curLen = 0;
                        if (SUCCEEDED(buf->Lock(&data, &maxLen, &curLen)) && data && curLen >= w * h * 4) {
                            std::lock_guard<std::mutex> lk(g_frameMu);
                            g_frameW = w; g_frameH = h;
                            g_frameBgra.resize((size_t)w * h * 4);
                            for (UINT y = 0; y < h; y++) {
                                const uint32_t* sRow = (const uint32_t*)(data + (size_t)y * w * 4);
                                uint32_t* dRow = (uint32_t*)(g_frameBgra.data() + (size_t)y * w * 4);
                                for (UINT x = 0; x < w; x++) dRow[x] = sRow[w - 1 - x] | 0xFF000000u;
                            }
                            buf->Unlock();
                            PostMessageW(hwnd, WM_CAM_FRAME, 0, 0);
                        }
                        buf->Release();
                    }
                    sample->Release();
                }
            }
        }
        if (rAttr) rAttr->Release();
    } else {
        std::lock_guard<std::mutex> lk(g_frameMu);
        g_camStatus = L"Nenhuma câmera detectada neste PC.";
        PostMessageW(hwnd, WM_CAM_FRAME, 0, 0);
    }

    if (reader) reader->Release();
    if (src) { src->Shutdown(); src->Release(); }
    if (devs) { for (UINT32 i = 0; i < count; i++) devs[i]->Release(); CoTaskMemFree(devs); }
    if (attr) attr->Release();
    MFShutdown();
    CoUninitialize();
}

D2D1_RECT_F ShutterRect(float w, float h) {
    float cx = w * 0.5f, cy = h - 44.0f;
    return D2D1::RectF(cx - 28.0f, cy - 28.0f, cx + 28.0f, cy + 28.0f);
}

void Paint() {
    if (!BeginPaint()) return;
    auto sz = Size();
    float w = sz.width, h = sz.height;
    bool dark = Dark();
    rt->Clear(dark ? Rgb(22, 22, 24) : Rgb(242, 242, 245));

    float top = 48.0f, bottom = 88.0f;
    D2D1_RECT_F view = D2D1::RectF(16, top, w - 16, h - bottom);

    ID2D1SolidColorBrush* br = nullptr;
    if (SUCCEEDED(rt->CreateSolidColorBrush(Rgb(10, 10, 12), &br)) && br) {
        rt->FillRoundedRectangle(D2D1::RoundedRect(view, 14, 14), br);

        std::lock_guard<std::mutex> lk(g_frameMu);
        if (g_frameW > 0 && g_frameH > 0 && !g_frameBgra.empty()) {
            if (!g_camBmp || g_camBmp->GetPixelSize().width != g_frameW || g_camBmp->GetPixelSize().height != g_frameH) {
                if (g_camBmp) { g_camBmp->Release(); g_camBmp = nullptr; }
                D2D1_BITMAP_PROPERTIES bp = D2D1::BitmapProperties(D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
                rt->CreateBitmap(D2D1::SizeU(g_frameW, g_frameH), g_frameBgra.data(), g_frameW * 4, &bp, &g_camBmp);
            } else {
                D2D1_RECT_U u{ 0, 0, g_frameW, g_frameH };
                g_camBmp->CopyFromMemory(&u, g_frameBgra.data(), g_frameW * 4);
            }
            if (g_camBmp) {
                float vw = view.right - view.left, vh = view.bottom - view.top;
                float aspect = (float)g_frameW / (float)g_frameH;
                float dw = vw, dh = vw / aspect;
                if (dh > vh) { dh = vh; dw = vh * aspect; }
                float dx = view.left + (vw - dw) * 0.5f, dy = view.top + (vh - dh) * 0.5f;
                rt->DrawBitmap(g_camBmp, D2D1::RectF(dx, dy, dx + dw, dy + dh));
            }
        } else if (g_tfSub) {
            br->SetColor(Rgb(255, 255, 255, 0.72f));
            rt->DrawTextW(g_camStatus.c_str(), (UINT32)g_camStatus.size(), g_tfSub, D2D1::RectF(view.left + 20, (view.top + view.bottom) * 0.5f - 12, view.right - 20, view.bottom), br);
        }

        if (g_countdown > 0 && g_tfBig) {
            std::wstring num = std::to_wstring(g_countdown);
            br->SetColor(D2D1::ColorF(1, 1, 1, 0.95f));
            rt->DrawTextW(num.c_str(), (UINT32)num.size(), g_tfBig, view, br);
        }
        if (g_flash) {
            br->SetColor(D2D1::ColorF(1, 1, 1, 0.92f));
            rt->FillRectangle(D2D1::RectF(0, 0, w, h), br);
        }

        br->SetColor(dark ? Rgb(255, 255, 255, 0.92f) : Rgb(20, 20, 22, 0.90f));
        std::wstring title = L"Photo Booth";
        if (g_tfTitle) rt->DrawTextW(title.c_str(), (UINT32)title.size(), g_tfTitle, D2D1::RectF(84, 14, 240, 36), br);
        br->SetColor(dark ? Rgb(255, 255, 255, 0.58f) : Rgb(20, 20, 22, 0.55f));
        if (g_tfSub) rt->DrawTextW(g_camStatus.c_str(), (UINT32)g_camStatus.size(), g_tfSub, D2D1::RectF(210, 16, w - 16, 36), br);

        D2D1_RECT_F sr = ShutterRect(w, h);
        float cx = (sr.left + sr.right) * 0.5f, cy = (sr.top + sr.bottom) * 0.5f;
        br->SetColor(Rgb(255, 59, 48));
        rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), 26, 26), br);
        br->SetColor(D2D1::ColorF(1, 1, 1, 0.85f));
        rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), 28, 28), br, 2.0f);
        br->Release();
    }
    EndPaint();
}

void StartCountdown(HWND h) {
    if (g_countdown > 0) return;
    g_countdown = 3;
    SetTimer(h, kTimerCountdown, 1000, nullptr);
    InvalidateRect(h, nullptr, FALSE);
}

LRESULT CALLBACK Proc(HWND h, UINT m, WPARAM w, LPARAM l) {
    switch (m) {
    case WM_PAINT: { PAINTSTRUCT ps; ::BeginPaint(h, &ps); Paint(); ::EndPaint(h, &ps); return 0; }
    case WM_ERASEBKGND: return 1;
    case WM_SIZE: OnSize(l); return 0;
    case WM_DPICHANGED: OnDpi(w, l); return 0;
    case WM_SETTINGCHANGE: InvalidateRect(h, nullptr, FALSE); return 0;
    case WM_CAM_FRAME: InvalidateRect(h, nullptr, FALSE); return 0;
    case WM_TIMER:
        if (w == kTimerCountdown) {
            g_countdown--;
            if (g_countdown <= 0) {
                KillTimer(h, kTimerCountdown);
                g_flash = true;
                SnapPhoto();
                SetTimer(h, kTimerFlash, 180, nullptr);
            }
            InvalidateRect(h, nullptr, FALSE);
            return 0;
        }
        if (w == kTimerFlash) {
            KillTimer(h, kTimerFlash);
            g_flash = false;
            InvalidateRect(h, nullptr, FALSE);
            return 0;
        }
        break;
    case WM_LBUTTONUP: {
        float sc = Sc();
        float x = (short)LOWORD(l) / sc, y = (short)HIWORD(l) / sc;
        auto sz = Size();
        D2D1_RECT_F sr = ShutterRect(sz.width, sz.height);
        if (x >= sr.left && x <= sr.right && y >= sr.top && y <= sr.bottom) StartCountdown(h);
        return 0;
    }
    case WM_KEYDOWN:
        if (w == VK_SPACE) { StartCountdown(h); return 0; }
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
    g_tfBig   = Fmt(72, DWRITE_FONT_WEIGHT_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER);
    barWanted = 52;
    if (!CreateMain(hi, L"WacOSPhotoBoothJanela", L"Photo Booth", Proc, 820, 620)) return 1;
    g_camRun.store(true);
    std::thread(CameraThread, wnd).detach();
    ShowWindow(wnd, show);
    int r = Run();
    g_camRun.store(false);
    Sleep(80);
    if (g_camBmp) { g_camBmp->Release(); g_camBmp = nullptr; }
    return r;
}
