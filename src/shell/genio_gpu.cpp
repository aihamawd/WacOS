// D3D11 4x MSAA + DirectComposition GPU Genie engine with SDF rounded corners & drop shadow.
// Dynamically loads D3DCompile from d3dcompiler_47.dll (cached once via background prewarm).
#include "shell.h"
#include <d3d11.h>
#include <dcomp.h>
#include <dxgi1_2.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <thread>
#include <vector>

namespace genio {
extern const float kDuration;
void StripAtPublic(float p, float v0, float v1, float& L, float& R, float& ya, float& yb);
float GenieFade(float p);
void RealBackPublic();
void HideCapPublic();
void EndCommonPublic();
bool CaptureRawPublic(HWND h, bool showCap, std::vector<uint32_t>& px, int& w, int& hh, float& radius);
void ScheduleHideCapPost(HWND target, UINT msg, WPARAM gen);
}

namespace genio_gpu {
void Watchdog();
void Finish();
namespace {

constexpr int kRows = 64;
constexpr UINT_PTR kTimerGuard = 30;
constexpr UINT_PTR kTimerRelease = 31;
constexpr UINT WM_GG_FRAME = WM_APP + 195;
constexpr UINT WM_GG_HIDE_CAP = WM_APP + 196;

struct Vertex {
    float pos[2];
    float uv[2];
};

struct Consts {
    float size[2];
    float alpha;
    float radius;
    float win[2];
    float sigma;
    float shadow;
    float drop;
    float _pad[3];
};

const char kShader[] = R"(
cbuffer C : register(b0) {
    float2 size;
    float alpha;
    float radius;
    float2 win;
    float sigma;
    float shadow;
    float drop;
    float3 _pad;
};
struct V {
    float2 pos : POSITION;
    float2 uv  : TEXCOORD;
};
struct P {
    float4 pos : SV_POSITION;
    float2 uv  : TEXCOORD;
};
P vs(V v) {
    P o;
    o.pos = float4(v.pos.x / size.x * 2.0 - 1.0, 1.0 - v.pos.y / size.y * 2.0, 0.0, 1.0);
    o.uv = v.uv;
    return o;
}
Texture2D tex : register(t0);
SamplerState smp : register(s0);
float rbox(float2 p, float2 half_, float r) {
    float2 q = abs(p) - half_ + r;
    return length(max(q, 0.0)) + min(max(q.x, q.y), 0.0) - r;
}
float4 ps(P p) : SV_TARGET {
    float2 px = p.uv * win;
    float2 half_ = win * 0.5;
    float d = rbox(px - half_, half_, radius);
    float inside = saturate(0.5 - d / max(fwidth(d), 1e-4));
    float3 c = tex.Sample(smp, saturate(p.uv)).rgb;
    float sh = 0.0;
    if (shadow > 0.001) {
        float ds = rbox(px - half_ - float2(0.0, drop), half_, radius);
        sh = shadow * (0.5 - 0.5 * tanh(0.8 * ds / max(sigma, 1.0)));
    }
    return float4(c * inside, inside + (1.0 - inside) * sh) * alpha;
}
)";

struct ShaderPair {
    std::vector<uint8_t> vs;
    std::vector<uint8_t> ps;
    bool ok = false;
};

std::mutex g_shaderMu;
ShaderPair g_shaderCache;
std::atomic<bool> g_prewarmStarted{ false };
std::atomic<bool> g_activeFlag{ false };

using D3DCompileFn = HRESULT(WINAPI*)(
    LPCVOID, SIZE_T, LPCSTR, const D3D_SHADER_MACRO*, ID3DInclude*,
    LPCSTR, LPCSTR, UINT, UINT, ID3DBlob**, ID3DBlob**);

bool CompileHlsl(const char* entry, const char* target, std::vector<uint8_t>& out) {
    HMODULE mod = LoadLibraryW(L"d3dcompiler_47.dll");
    if (!mod) return false;
    auto fn = (D3DCompileFn)GetProcAddress(mod, "D3DCompile");
    if (!fn) return false;
    ID3DBlob* code = nullptr;
    ID3DBlob* errs = nullptr;
    HRESULT hr = fn(kShader, sizeof(kShader) - 1, nullptr, nullptr, nullptr, entry, target, 0, 0, &code, &errs);
    if (errs) errs->Release();
    if (FAILED(hr) || !code) {
        if (code) code->Release();
        return false;
    }
    const auto* ptr = (const uint8_t*)code->GetBufferPointer();
    out.assign(ptr, ptr + code->GetBufferSize());
    code->Release();
    return !out.empty();
}

bool GetCompiledShaders(std::vector<uint8_t>& vs, std::vector<uint8_t>& ps) {
    {
        std::lock_guard<std::mutex> lk(g_shaderMu);
        if (g_shaderCache.ok) {
            vs = g_shaderCache.vs;
            ps = g_shaderCache.ps;
            return true;
        }
    }
    std::vector<uint8_t> v, p;
    if (!CompileHlsl("vs", "vs_4_0", v) || !CompileHlsl("ps", "ps_4_0", p)) return false;
    std::lock_guard<std::mutex> lk(g_shaderMu);
    if (!g_shaderCache.ok) {
        g_shaderCache.vs = v;
        g_shaderCache.ps = p;
        g_shaderCache.ok = true;
    }
    vs = g_shaderCache.vs;
    ps = g_shaderCache.ps;
    return true;
}

template <class T>
void SafeRelease(T*& p) {
    if (p) { p->Release(); p = nullptr; }
}

struct State {
    HWND hwnd = nullptr;
    UINT hideGen = 0;
    float duration = 0.58f;
    bool raised = false;
    bool ok = false;
    bool active = false;
    bool restore = false;
    HWND targetHwnd = nullptr;
    double t0 = 0.0;
    float ovLeft = 0.0f, ovTop = 0.0f;
    UINT ovW = 8, ovH = 8;
    float winW = 1.0f, winH = 1.0f;
    float cornerR = 8.0f;
    float margin = 28.0f;
    float shadow = 0.34f;
    float sigma = 14.0f;
    float drop = 8.0f;

    ID3D11Device* dev = nullptr;
    ID3D11DeviceContext* ctx = nullptr;
    IDXGISwapChain1* swap = nullptr;
    IDCompositionDevice* dcomp = nullptr;
    IDCompositionTarget* dcompTarget = nullptr;
    IDCompositionVisual* visual = nullptr;
    ID3D11VertexShader* vs = nullptr;
    ID3D11PixelShader* ps = nullptr;
    ID3D11InputLayout* layout = nullptr;
    ID3D11Buffer* vbuf = nullptr;
    ID3D11Buffer* cbuf = nullptr;
    ID3D11SamplerState* sampler = nullptr;
    ID3D11RasterizerState* raster = nullptr;
    ID3D11BlendState* blend = nullptr;
    ID3D11Texture2D* msaaTex = nullptr;
    ID3D11RenderTargetView* msaaRtv = nullptr;
    bool msaaSupported = false;
    UINT msaaSamples = 1;
    ID3D11ShaderResourceView* texSrv = nullptr;
};

State g;

float ShadowStrength(float p, float baseShadow) {
    float t = std::clamp((p - 0.65f) / 0.35f, 0.0f, 1.0f);
    float fade = 1.0f - t * t * (3.0f - 2.0f * t);
    return baseShadow * fade;
}

UINT TargetSamples(UINT w, UINT h, bool supportsMsaa) {
    constexpr uint64_t kBudget = 256ull * 1024ull * 1024ull;
    if (w < 8 || w > 16384 || h < 8 || h > 16384) return 0;
    uint64_t bytes = (uint64_t)w * (uint64_t)h * 4ull;
    if (supportsMsaa && bytes * 6ull <= kBudget) return 4;
    if (bytes * 3ull <= kBudget) return 1;
    return 0;
}

void ReleaseTargets() {
    SafeRelease(g.msaaRtv);
    SafeRelease(g.msaaTex);
    if (g.swap) {
        g.swap->ResizeBuffers(2, 8, 8, DXGI_FORMAT_B8G8R8A8_UNORM, 0);
    }
    g.ovW = 8;
    g.ovH = 8;
}

void Reset() {
    HWND h = g.hwnd;
    g.hwnd = nullptr;
    g.ok = false;
    g.active = false;
    g_activeFlag.store(false, std::memory_order_relaxed);
    SafeRelease(g.texSrv);
    SafeRelease(g.msaaRtv);
    SafeRelease(g.msaaTex);
    SafeRelease(g.blend);
    SafeRelease(g.raster);
    SafeRelease(g.sampler);
    SafeRelease(g.cbuf);
    SafeRelease(g.vbuf);
    SafeRelease(g.layout);
    SafeRelease(g.ps);
    SafeRelease(g.vs);
    SafeRelease(g.visual);
    SafeRelease(g.dcompTarget);
    SafeRelease(g.dcomp);
    SafeRelease(g.swap);
    SafeRelease(g.ctx);
    SafeRelease(g.dev);
    if (h) {
        ui::FrameClock(h, WM_GG_FRAME, false);
        auto& ours = apps::ours;
        ours.erase(std::remove(ours.begin(), ours.end(), h), ours.end());
        DestroyWindow(h);
    }
}

void TickFrame();

LRESULT CALLBACK GpuProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == WM_NCHITTEST) return HTTRANSPARENT;
    if (m == WM_MOUSEACTIVATE) return MA_NOACTIVATE;
    if (m == WM_TIMER && w == kTimerGuard) {
        genio_gpu::Watchdog();
        return 0;
    }
    if (m == WM_TIMER && w == kTimerRelease) {
        KillTimer(h, kTimerRelease);
        if (!g.active) ReleaseTargets();
        return 0;
    }
    if (m == WM_GG_FRAME) {
        ui::FrameAck(h, WM_GG_FRAME);
        TickFrame();
        return 0;
    }
    if (m == WM_GG_HIDE_CAP) {
        if (g.active && w == (WPARAM)g.hideGen) {
            genio::HideCapPublic();
        }
        return 0;
    }
    return DefWindowProcW(h, m, w, l);
}

bool Initialize(HINSTANCE hi) {
    // Dedicated D3D11 device so GPU Genie never mutates ui::D3D()'s shared immediate context (owned by Direct2D).
    const D3D_FEATURE_LEVEL fls[] = { D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_1, D3D_FEATURE_LEVEL_10_0 };
    ID3D11Device* d3d = nullptr;
    HRESULT dhr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr,
        D3D11_CREATE_DEVICE_BGRA_SUPPORT, fls, (UINT)std::size(fls), D3D11_SDK_VERSION, &d3d, nullptr, &g.ctx);
    if (FAILED(dhr) || !d3d || !g.ctx) {
        if (d3d) { d3d->Release(); d3d = nullptr; }
        SafeRelease(g.ctx);
        dhr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr,
            D3D11_CREATE_DEVICE_BGRA_SUPPORT, fls, (UINT)std::size(fls), D3D11_SDK_VERSION, &d3d, nullptr, &g.ctx);
        if (FAILED(dhr) || !d3d || !g.ctx) return false;
    }
    g.dev = d3d;

    IDXGIDevice* dxgi = nullptr;
    IDXGIAdapter* adapter = nullptr;
    IDXGIFactory2* factory = nullptr;
    if (FAILED(d3d->QueryInterface(IID_PPV_ARGS(&dxgi))) || !dxgi) return false;
    if (FAILED(dxgi->GetAdapter(&adapter)) || !adapter) { dxgi->Release(); return false; }
    if (FAILED(adapter->GetParent(IID_PPV_ARGS(&factory))) || !factory) { adapter->Release(); dxgi->Release(); return false; }

    WNDCLASSW wc{};
    wc.lpfnWndProc = GpuProc;
    wc.hInstance = hi;
    wc.lpszClassName = L"ShellGenioGpu";
    RegisterClassW(&wc);

    g.hwnd = CreateWindowExW(
        WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_NOREDIRECTIONBITMAP | WS_EX_TRANSPARENT,
        L"ShellGenioGpu", L"", WS_POPUP, 0, 0, 8, 8, nullptr, nullptr, hi, nullptr);
    if (!g.hwnd) { factory->Release(); adapter->Release(); dxgi->Release(); return false; }
    apps::ours.push_back(g.hwnd);

    DXGI_SWAP_CHAIN_DESC1 sc{};
    sc.Width = 8;
    sc.Height = 8;
    sc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    sc.SampleDesc = { 1, 0 };
    sc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sc.BufferCount = 2;
    sc.Scaling = DXGI_SCALING_STRETCH;
    sc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
    sc.AlphaMode = DXGI_ALPHA_MODE_PREMULTIPLIED;
    HRESULT hr = factory->CreateSwapChainForComposition(d3d, &sc, nullptr, &g.swap);
    factory->Release();
    adapter->Release();
    if (FAILED(hr) || !g.swap) { dxgi->Release(); return false; }

    hr = DCompositionCreateDevice(dxgi, IID_PPV_ARGS(&g.dcomp));
    dxgi->Release();
    if (FAILED(hr) || !g.dcomp) return false;
    if (FAILED(g.dcomp->CreateTargetForHwnd(g.hwnd, TRUE, &g.dcompTarget)) ||
        FAILED(g.dcomp->CreateVisual(&g.visual)) ||
        FAILED(g.visual->SetContent(g.swap)) ||
        FAILED(g.dcompTarget->SetRoot(g.visual)) ||
        FAILED(g.dcomp->Commit())) return false;

    std::vector<uint8_t> vsb, psb;
    if (!GetCompiledShaders(vsb, psb)) {
        Log(L"genio_gpu: shader compile failed");
        return false;
    }
    if (FAILED(d3d->CreateVertexShader(vsb.data(), vsb.size(), nullptr, &g.vs)) ||
        FAILED(d3d->CreatePixelShader(psb.data(), psb.size(), nullptr, &g.ps))) return false;

    D3D11_INPUT_ELEMENT_DESC elems[2]{};
    elems[0].SemanticName = "POSITION";
    elems[0].Format = DXGI_FORMAT_R32G32_FLOAT;
    elems[0].AlignedByteOffset = 0;
    elems[0].InputSlotClass = D3D11_INPUT_PER_VERTEX_DATA;
    elems[1].SemanticName = "TEXCOORD";
    elems[1].Format = DXGI_FORMAT_R32G32_FLOAT;
    elems[1].AlignedByteOffset = 8;
    elems[1].InputSlotClass = D3D11_INPUT_PER_VERTEX_DATA;
    if (FAILED(d3d->CreateInputLayout(elems, 2, vsb.data(), vsb.size(), &g.layout))) return false;

    D3D11_BUFFER_DESC vbd{};
    vbd.ByteWidth = (UINT)((kRows + 1) * 2 * sizeof(Vertex));
    vbd.Usage = D3D11_USAGE_DYNAMIC;
    vbd.BindFlags = D3D11_BIND_VERTEX_BUFFER;
    vbd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    if (FAILED(d3d->CreateBuffer(&vbd, nullptr, &g.vbuf))) return false;

    D3D11_BUFFER_DESC cbd{};
    cbd.ByteWidth = (UINT)sizeof(Consts);
    cbd.Usage = D3D11_USAGE_DYNAMIC;
    cbd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    cbd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    if (FAILED(d3d->CreateBuffer(&cbd, nullptr, &g.cbuf))) return false;

    D3D11_SAMPLER_DESC sd{};
    sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    sd.AddressU = D3D11_TEXTURE_ADDRESS_CLAMP;
    sd.AddressV = D3D11_TEXTURE_ADDRESS_CLAMP;
    sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    sd.ComparisonFunc = D3D11_COMPARISON_NEVER;
    sd.MaxLOD = D3D11_FLOAT32_MAX;
    if (FAILED(d3d->CreateSamplerState(&sd, &g.sampler))) return false;

    D3D11_RASTERIZER_DESC rd{};
    rd.FillMode = D3D11_FILL_SOLID;
    rd.CullMode = D3D11_CULL_NONE;
    rd.MultisampleEnable = TRUE;
    if (FAILED(d3d->CreateRasterizerState(&rd, &g.raster))) return false;

    D3D11_BLEND_DESC bd{};
    bd.RenderTarget[0].BlendEnable = TRUE;
    bd.RenderTarget[0].SrcBlend = D3D11_BLEND_ONE;
    bd.RenderTarget[0].DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
    bd.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
    bd.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE;
    bd.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
    bd.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
    bd.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
    if (FAILED(d3d->CreateBlendState(&bd, &g.blend))) return false;

    UINT q4 = 0;
    g.msaaSupported = SUCCEEDED(d3d->CheckMultisampleQualityLevels(DXGI_FORMAT_B8G8R8A8_UNORM, 4, &q4)) && q4 > 0;
    g.ok = true;
    Log(L"genio_gpu: ready (4x MSAA=%d)", g.msaaSupported ? 1 : 0);
    return true;
}

bool EnsureInit(HINSTANCE hi) {
    if (g.ok && g.dev == ui::D3D()) return true;
    if (g.ok) Reset();
    if (Initialize(hi)) return true;
    Reset();
    return false;
}

bool EnsureTargets(UINT w, UINT h, UINT samples) {
    if (g.ovW == w && g.ovH == h && g.msaaSamples == samples && g.msaaRtv) return true;
    if (!g.dev || !g.swap) return false;
    SafeRelease(g.msaaRtv);
    SafeRelease(g.msaaTex);
    if (FAILED(g.swap->ResizeBuffers(2, w, h, DXGI_FORMAT_B8G8R8A8_UNORM, 0))) return false;

    D3D11_TEXTURE2D_DESC td{};
    td.Width = w;
    td.Height = h;
    td.MipLevels = 1;
    td.ArraySize = 1;
    td.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    td.SampleDesc = { samples, 0 };
    td.Usage = D3D11_USAGE_DEFAULT;
    td.BindFlags = D3D11_BIND_RENDER_TARGET;
    if (FAILED(g.dev->CreateTexture2D(&td, nullptr, &g.msaaTex)) || !g.msaaTex) return false;
    if (FAILED(g.dev->CreateRenderTargetView(g.msaaTex, nullptr, &g.msaaRtv)) || !g.msaaRtv) return false;
    g.msaaSamples = samples;
    g.ovW = w;
    g.ovH = h;
    return g.dcomp && SUCCEEDED(g.dcomp->Commit());
}

bool UploadTexture(UINT w, UINT h, const std::vector<uint32_t>& px) {
    if (!g.dev || w < 4 || h < 4 || w > 16384 || h > 16384 || (size_t)w * (size_t)h != px.size()) return false;
    SafeRelease(g.texSrv);
    D3D11_TEXTURE2D_DESC td{};
    td.Width = w;
    td.Height = h;
    td.MipLevels = 1;
    td.ArraySize = 1;
    td.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    td.SampleDesc = { 1, 0 };
    td.Usage = D3D11_USAGE_IMMUTABLE;
    td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    D3D11_SUBRESOURCE_DATA init{ px.data(), w * 4, 0 };
    ID3D11Texture2D* tex = nullptr;
    if (FAILED(g.dev->CreateTexture2D(&td, &init, &tex)) || !tex) return false;
    HRESULT hr = g.dev->CreateShaderResourceView(tex, nullptr, &g.texSrv);
    tex->Release();
    return SUCCEEDED(hr) && g.texSrv != nullptr;
}

bool RenderAt(float p) {
    if (!g.ctx || !g.swap || !g.msaaRtv || !g.msaaTex || !g.texSrv || !g.vbuf || !g.cbuf) return false;

    std::array<Vertex, (kRows + 1) * 2> verts{};
    float ww = std::max(1.0f, g.winW);
    float wh = std::max(1.0f, g.winH);
    float vMin = -g.margin / wh;
    float vMax = 1.0f + g.margin / wh;
    float L0, R0, y0, yb0, L1, R1, y1, yb1;
    genio::StripAtPublic(p, 0.0f, 0.0f, L0, R0, y0, yb0);
    genio::StripAtPublic(p, 1.0f, 1.0f, L1, R1, y1, yb1);
    float spanY = std::max(1.0f, y1 - y0);
    float uMargin = g.margin / ww;

    for (int r = 0; r <= kRows; r++) {
        float frac = (float)r / (float)kRows;
        float vUv = vMin + (vMax - vMin) * frac;
        float vClamp = std::clamp(vUv, 0.0f, 1.0f);
        float L, R, yBase, yb;
        genio::StripAtPublic(p, vClamp, vClamp, L, R, yBase, yb);
        float y = (vUv < 0.0f) ? (y0 + vUv * spanY) : (vUv > 1.0f ? (y1 + (vUv - 1.0f) * spanY) : yBase);
        float sx = std::clamp((R - L) / ww, 0.02f, 2.0f);
        float mX = g.margin * sx;
        verts[2 * r]     = { { L - mX - g.ovLeft, y - g.ovTop }, { -uMargin, vUv } };
        verts[2 * r + 1] = { { R + mX - g.ovLeft, y - g.ovTop }, { 1.0f + uMargin, vUv } };
    }

    Consts c{};
    c.size[0] = (float)g.ovW;
    c.size[1] = (float)g.ovH;
    c.alpha = genio::GenieFade(p);
    c.radius = g.cornerR;
    c.win[0] = g.winW;
    c.win[1] = g.winH;
    c.sigma = g.sigma;
    c.shadow = ShadowStrength(p, g.shadow);
    c.drop = g.drop;

    D3D11_MAPPED_SUBRESOURCE map{};
    if (FAILED(g.ctx->Map(g.vbuf, 0, D3D11_MAP_WRITE_DISCARD, 0, &map))) return false;
    std::memcpy(map.pData, verts.data(), sizeof(verts));
    g.ctx->Unmap(g.vbuf, 0);

    if (FAILED(g.ctx->Map(g.cbuf, 0, D3D11_MAP_WRITE_DISCARD, 0, &map))) return false;
    std::memcpy(map.pData, &c, sizeof(c));
    g.ctx->Unmap(g.cbuf, 0);

    const float clear[4] = { 0, 0, 0, 0 };
    g.ctx->ClearRenderTargetView(g.msaaRtv, clear);
    g.ctx->OMSetRenderTargets(1, &g.msaaRtv, nullptr);
    D3D11_VIEWPORT vp{ 0, 0, (float)g.ovW, (float)g.ovH, 0.0f, 1.0f };
    g.ctx->RSSetViewports(1, &vp);
    g.ctx->RSSetState(g.raster);
    const float bf[4] = { 0, 0, 0, 0 };
    g.ctx->OMSetBlendState(g.blend, bf, 0xFFFFFFFFu);
    g.ctx->IASetInputLayout(g.layout);
    g.ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
    UINT stride = sizeof(Vertex), offset = 0;
    g.ctx->IASetVertexBuffers(0, 1, &g.vbuf, &stride, &offset);
    g.ctx->VSSetShader(g.vs, nullptr, 0);
    g.ctx->VSSetConstantBuffers(0, 1, &g.cbuf);
    g.ctx->PSSetShader(g.ps, nullptr, 0);
    g.ctx->PSSetConstantBuffers(0, 1, &g.cbuf);
    g.ctx->PSSetShaderResources(0, 1, &g.texSrv);
    g.ctx->PSSetSamplers(0, 1, &g.sampler);
    g.ctx->Draw((UINT)verts.size(), 0);
    ID3D11ShaderResourceView* nullSrv = nullptr;
    g.ctx->PSSetShaderResources(0, 1, &nullSrv);
    ID3D11RenderTargetView* nullRtv = nullptr;
    g.ctx->OMSetRenderTargets(1, &nullRtv, nullptr);

    ID3D11Texture2D* back = nullptr;
    if (FAILED(g.swap->GetBuffer(0, IID_PPV_ARGS(&back))) || !back) return false;
    if (g.msaaSamples > 1) {
        g.ctx->ResolveSubresource(back, 0, g.msaaTex, 0, DXGI_FORMAT_B8G8R8A8_UNORM);
    } else {
        g.ctx->CopyResource(back, g.msaaTex);
    }
    back->Release();
    return SUCCEEDED(g.swap->Present(0, 0));
}

void TickFrame() {
    if (!g.active) return;
    float elapsed = (float)((anim::Now() - g.t0) / 1000.0);
    float u = std::clamp(elapsed / std::max(0.05f, g.duration), 0.0f, 1.0f);
    if (g.restore && !g.raised && u >= 0.45f) {
        g.raised = true;
        genio::RealBackPublic();
        SetWindowPos(g.hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        dock::Raise();
    }
    float p = g.restore ? (1.0f - u) : u;
    if (!RenderAt(p)) {
        genio_gpu::Finish();
        Reset();
    } else if (u >= 1.0f) {
        genio_gpu::Finish();
    }
}

}  // namespace

void PrewarmShaders() {
    if (!g_prewarmStarted.exchange(true, std::memory_order_relaxed)) {
        std::thread([]() {
            std::vector<uint8_t> v, p;
            GetCompiledShaders(v, p);
        }).detach();
    }
}

bool Busy(HWND h) {
    return g_activeFlag.load(std::memory_order_relaxed) && (!h || g.targetHwnd == h);
}

int Phase(HWND h) {
    return Busy(h) ? (g.restore ? 2 : 1) : 0;
}

bool IsActive() {
    return g_activeFlag.load(std::memory_order_relaxed);
}

void Watchdog() {
    if (g.active && anim::Now() - g.t0 > (double)g.duration * 1000.0 + 500.0) {
        Finish();
    }
}

void Finish() {
    if (!g.active) return;
    g.active = false;
    g.hideGen++;
    g_activeFlag.store(false, std::memory_order_relaxed);
    ui::FrameClock(g.hwnd, WM_GG_FRAME, false);
    KillTimer(g.hwnd, kTimerGuard);
    ShowWindow(g.hwnd, SW_HIDE);
    bool releaseNow = (SetTimer(g.hwnd, kTimerRelease, 2000, nullptr) == 0);
    SafeRelease(g.texSrv);
    if (releaseNow) ReleaseTargets();
    genio::HideCapPublic();
    genio::EndCommonPublic();
}

bool Start(HINSTANCE hi, HWND targetH, RECT ovRect, bool restore) {
    if (g_activeFlag.load(std::memory_order_relaxed)) Finish();
    if (!EnsureInit(hi)) return false;
    UINT ovW = (ovRect.right > ovRect.left) ? (UINT)(ovRect.right - ovRect.left) : 0;
    UINT ovH = (ovRect.bottom > ovRect.top) ? (UINT)(ovRect.bottom - ovRect.top) : 0;
    UINT samples = TargetSamples(ovW, ovH, g.msaaSupported);
    if (!samples) return false;

    std::vector<uint32_t> px;
    int w = 0, h = 0;
    float radius = 8.0f;
    if (!genio::CaptureRawPublic(targetH, !restore, px, w, h, radius)) return false;

    if (!EnsureTargets(ovW, ovH, samples) || !UploadTexture((UINT)w, (UINT)h, px)) {
        genio::HideCapPublic();
        Reset();
        return false;
    }

    g.raised = false;
    g.duration = genio::kDuration * anim::Velocidade();
    g.restore = restore;
    g.targetHwnd = targetH;
    g.ovLeft = (float)ovRect.left;
    g.ovTop = (float)ovRect.top;
    g.winW = (float)w;
    g.winH = (float)h;
    g.cornerR = radius;
    g.shadow = radius > 0.0f ? 0.34f : 0.0f;

    if (!RenderAt(restore ? 1.0f : 0.0f)) {
        genio::HideCapPublic();
        Reset();
        return false;
    }

    g.t0 = anim::Now();
    KillTimer(g.hwnd, kTimerRelease);
    if (SetTimer(g.hwnd, kTimerGuard, 250, nullptr) == 0 ||
        !SetWindowPos(g.hwnd, HWND_TOPMOST, ovRect.left, ovRect.top, (int)ovW, (int)ovH, SWP_NOACTIVATE | SWP_SHOWWINDOW)) {
        genio::HideCapPublic();
        Reset();
        return false;
    }
    g.active = true;
    g_activeFlag.store(true, std::memory_order_relaxed);
    dock::Raise();
    if (!restore) {
        g.hideGen++;
        genio::ScheduleHideCapPost(g.hwnd, WM_GG_HIDE_CAP, (WPARAM)g.hideGen);
    }
    ui::FrameClock(g.hwnd, WM_GG_FRAME, true);
    dock::Update();
    return true;
}

}  // namespace genio_gpu
