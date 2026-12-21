// Direct2D sobre DirectComposition: swap chain com alfa pré-multiplicado ligada à janela
// (WS_EX_NOREDIRECTIONBITMAP). É o caminho do WinUI 3; evita o "quadro em branco" que o
// HwndRenderTarget tinha sobre o acrílico.
#include "finder.h"
#include <d3d11.h>
#include "../comum/gpu.h"
#include <dxgi1_2.h>
#include <dcomp.h>
#include <algorithm>

IDWriteFactory* gfx::dw;

namespace {
HWND g_hwnd = nullptr;
bool g_recovering = false;
ID3D11Device* d3d;
IDXGIDevice* dxgiDev;
ID2D1Factory1* d2d;
ID2D1Device* d2dDev;
ID2D1DeviceContext* dc;
IDXGISwapChain1* swap;
IDCompositionDevice* dcomp;
IDCompositionTarget* target;
IDCompositionVisual* visual;
ID2D1Bitmap1* backbuffer;
bool frameHealthy = true;

void BindBackbuffer() {
    IDXGISurface* surface = nullptr;
    if (FAILED(swap->GetBuffer(0, IID_PPV_ARGS(&surface)))) return;
    auto props = D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW,
                                         D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
    dc->CreateBitmapFromDxgiSurface(surface, &props, &backbuffer);
    surface->Release();
    dc->SetTarget(backbuffer);
    frameHealthy = backbuffer != nullptr;
}
void ReleaseAll() {
    tahoe::SceneReset();
    if (dc) dc->SetTarget(nullptr);
    if (backbuffer) { backbuffer->Release(); backbuffer = nullptr; }
    if (dc) { dc->Release(); dc = nullptr; }
    if (d2dDev) { d2dDev->Release(); d2dDev = nullptr; }
    if (d2d) { d2d->Release(); d2d = nullptr; }
    if (visual) { visual->Release(); visual = nullptr; }
    if (target) { target->Release(); target = nullptr; }
    if (dcomp) { dcomp->Release(); dcomp = nullptr; }
    if (swap) { swap->Release(); swap = nullptr; }
    if (dxgiDev) { dxgiDev->Release(); dxgiDev = nullptr; }
    if (d3d) { d3d->Release(); d3d = nullptr; }
}

bool Recover() {
    if (g_recovering || !g_hwnd || !IsWindow(g_hwnd) || IsIconic(g_hwnd)) return false;
    g_recovering = true;
    Log(L"gfx::Recover: recreating D3D/D2D/DComp after device loss");
    ReleaseAll();
    bool ok = gfx::Init(g_hwnd);
    g_recovering = false;
    if (ok) InvalidateRect(g_hwnd, nullptr, FALSE);
    return ok;
}
}  // namespace

bool gfx::Init(HWND hwnd) {
    g_hwnd = hwnd;
    // VIDEO_SUPPORT: o Quick Look toca vídeo neste mesmo dispositivo (Media Foundation)
    // na placa que liga a tela (a do DWM): em notebook com GPU híbrida o padrão pode ser a dedicada (comum/gpu.h, issue #33)
    HRESULT hr = gpu::CriarNaTela(D3D11CreateDevice, D3D11_CREATE_DEVICE_BGRA_SUPPORT | D3D11_CREATE_DEVICE_VIDEO_SUPPORT, &d3d, nullptr);
    if (FAILED(hr))
        hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT,
                               nullptr, 0, D3D11_SDK_VERSION, &d3d, nullptr, nullptr);
    if (FAILED(hr))  // sem GPU utilizável (VM, área remota): renderizador por software
        hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT,
                               nullptr, 0, D3D11_SDK_VERSION, &d3d, nullptr, nullptr);
    if (FAILED(hr)) { Log(L"erro: D3D11CreateDevice 0x%08X", (unsigned)hr); return false; }
    d3d->QueryInterface(IID_PPV_ARGS(&dxgiDev));

    D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, __uuidof(ID2D1Factory1), nullptr, (void**)&d2d);
    d2d->CreateDevice(dxgiDev, &d2dDev);
    d2dDev->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, &dc);
    dc->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);  // ClearType não combina com fundo transparente
    if (!dw) DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), (IUnknown**)&dw);

    RECT rc; GetClientRect(hwnd, &rc);
    IDXGIFactory2* factory = nullptr;
    CreateDXGIFactory2(0, IID_PPV_ARGS(&factory));
    DXGI_SWAP_CHAIN_DESC1 desc{};
    desc.Width = std::max<LONG>(rc.right, 1);
    desc.Height = std::max<LONG>(rc.bottom, 1);
    desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    desc.BufferCount = 2;
    desc.Scaling = DXGI_SCALING_STRETCH;
    desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
    desc.AlphaMode = DXGI_ALPHA_MODE_PREMULTIPLIED;
    hr = factory->CreateSwapChainForComposition(d3d, &desc, nullptr, &swap);
    factory->Release();
    if (FAILED(hr)) { Log(L"erro: CreateSwapChainForComposition 0x%08X", (unsigned)hr); return false; }

    hr = DCompositionCreateDevice(dxgiDev, IID_PPV_ARGS(&dcomp));
    if (FAILED(hr)) { Log(L"erro: DCompositionCreateDevice 0x%08X", (unsigned)hr); return false; }
    dcomp->CreateTargetForHwnd(hwnd, TRUE, &target);
    dcomp->CreateVisual(&visual);
    visual->SetContent(swap);
    target->SetRoot(visual);
    dcomp->Commit();
    BindBackbuffer();
    return true;
}

void gfx::Resize(UINT w, UINT h) {
    if (!w || !h) return;
    if (!swap || !dc || !d3d) { Recover(); return; }
    dc->SetTarget(nullptr);
    if (backbuffer) { backbuffer->Release(); backbuffer = nullptr; }
    HRESULT hr = swap->ResizeBuffers(2, w, h, DXGI_FORMAT_UNKNOWN, 0);
    if (hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET || hr == D2DERR_RECREATE_TARGET) {
        Recover();
        return;
    }
    if (FAILED(hr)) Log(L"erro: ResizeBuffers 0x%08X", (unsigned)hr);
    BindBackbuffer();
}

ID2D1DeviceContext* gfx::Begin(float dpi) {
    if ((!dc || !backbuffer) && !Recover()) { frameHealthy = false; return nullptr; }
    if (!dc || !backbuffer) { frameHealthy = false; return nullptr; }
    dc->SetDpi(dpi, dpi);
    dc->BeginDraw();
    return dc;
}

void gfx::End(double* ms) {
    if (!dc || !swap) { frameHealthy = false; return; }
    LARGE_INTEGER f, a, b, c; QueryPerformanceFrequency(&f); QueryPerformanceCounter(&a);
    HRESULT hr = dc->EndDraw();
    QueryPerformanceCounter(&b);
    frameHealthy = SUCCEEDED(hr);
    HRESULT presented = S_OK;
    if (FAILED(hr)) Log(L"erro: EndDraw 0x%08X", (unsigned)hr);
    else {
        presented = swap->Present(1, 0);
        frameHealthy = SUCCEEDED(presented);
        if (FAILED(presented)) Log(L"erro: Present 0x%08X", (unsigned)presented);
    }
    QueryPerformanceCounter(&c);
    if (ms) { ms[0] += (b.QuadPart - a.QuadPart) * 1000.0 / f.QuadPart; ms[1] += (c.QuadPart - b.QuadPart) * 1000.0 / f.QuadPart; }
    if (hr == D2DERR_RECREATE_TARGET || presented == DXGI_ERROR_DEVICE_REMOVED || presented == DXGI_ERROR_DEVICE_RESET || presented == D2DERR_RECREATE_TARGET)
        Recover();
}

ID2D1Bitmap* gfx::CreateBitmapBGRA(UINT w, UINT h, const void* pixels, UINT stride) {
    ID2D1Bitmap* bmp = nullptr;
    auto props = D2D1::BitmapProperties(D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96, 96);
    if (dc) dc->CreateBitmap(D2D1::SizeU(w, h), pixels, stride, props, &bmp);
    return bmp;
}

bool gfx::FrameHealthy() {
    return frameHealthy && d3d && dc && backbuffer && swap && SUCCEEDED(d3d->GetDeviceRemovedReason());
}

bool gfx::ReserveReady() {
    // A hidden reserve may retain a lost D2D target across display/RDP changes.
    // Do not hand that stale graphics device to the user's first window.
    if (!FrameHealthy()) return false;
    dc->BeginDraw();
    dc->Clear(D2D1::ColorF(0.f,0.f,0.f,0.f));
    HRESULT hr = dc->EndDraw();
    frameHealthy = SUCCEEDED(hr);
    if (FAILED(hr)) Log(L"reserve graphics probe failed: 0x%08X", (unsigned)hr);
    return FrameHealthy();
}

IUnknown* gfx::Device() { return d3d; }

ID2D1Bitmap* gfx::BitmapFromTexture(IUnknown* texture) {
    IDXGISurface* surface = nullptr;
    if (!dc || FAILED(texture->QueryInterface(IID_PPV_ARGS(&surface)))) return nullptr;
    auto props = D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_NONE, D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE));
    ID2D1Bitmap1* b = nullptr;
    HRESULT hr = dc->CreateBitmapFromDxgiSurface(surface, &props, &b);
    surface->Release();
    if (FAILED(hr)) Log(L"erro: bitmap do vídeo 0x%08X", (unsigned)hr);
    return b;
}
