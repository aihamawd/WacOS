// Mission Control: as janelas da mesa atual espalhadas sem se sobrepor (miniaturas vivas do DWM,
// perto de onde já estavam), a barra de Mesas no topo e o Dock por cima, como no macOS Sequoia.
// As Mesas são as áreas de trabalho virtuais do Windows (trocar e criar com Win+Ctrl+setas/D).
// Abrir e fechar são feitos pelo compositor do Windows (DirectComposition): o papel de parede e o
// escurecer são camadas paradas, e as janelas viram fotos (foto.cpp) que a mola leva sozinha, na placa de
// vídeo, sem quadros do Shell. Quando assentam, as fotos dão lugar às miniaturas vivas do DWM.
// Ajuste: mc_motor=composicao (padrão) ou antigo (quadro a quadro, como antes).
#include "shell.h"
#include <thread>
#include <mutex>
#include <map>
#include <dwmapi.h>
#include <dcomp.h>
#include <d2d1effects.h>
#include <cmath>
#include <shobjidl.h>
#include <algorithm>
#include "../comum/idioma.h"
#include "tahoe-layout-local.h"
#ifndef WDA_EXCLUDEFROMCAPTURE
#define WDA_EXCLUDEFROMCAPTURE 0x00000011
#endif

namespace {

const UINT WM_MC_FRAME = WM_APP + 60;
const float ANIM_MS = 300;
// mola suave do Mac (sem quique) para as janelas e a barra; o relógio é o de alta precisão (anim.cpp)
const float RESPONSE = 0.40f, DAMPING = 0.92f;
float g_durMs = 450;
const ULONG_PTR KEY_MARK = 0x53484C4C;  // teclas injetadas pelo shell (o gancho deixa passar)

struct Win {
    HWND h;
    HTHUMBNAIL th = nullptr;
    HTHUMBNAIL mini = nullptr;  // miniatura dentro da Mesa atual, na barra aberta
    RECT frame{};        // onde a janela está na tela (px, sem a borda invisível)
    RECT src{};          // parte da janela mostrada (sem a borda invisível)
    D2D1_RECT_F from{}, to{};
    std::wstring title;
    // compositor: a foto da janela
    IDCompositionSurface* snap = nullptr;
    IDCompositionVisual* sv = nullptr;
    IDCompositionScaleTransform* ss = nullptr;
    UINT sw = 0, sh = 0;
};

HWND g_wnd;
ui::GpuSurface g_s;
bool g_open, g_closing;
double g_animAt;         // início da animação atual (abrir, barra crescer, fechar), em ms de anim::Now
double g_openAt;         // quando abriu (o fundo escurece junto)
std::vector<Win> g_wins;
int g_hover = -1;
HWND g_pick;             // janela escolhida: vai para a frente depois de fechar
ID2D1Bitmap* g_wall;
// papel de parede das miniaturas das Mesas (na faixa de cima): sempre carregado, também no modo compositor
// (lá o fundo é outra camada e g_wall fica vazio: as miniaturas saíam sem fundo). Lido numa thread.
ID2D1Bitmap* g_deskWall;
std::mutex g_deskMx;
std::vector<BYTE> g_deskPx; UINT g_deskW, g_deskH; bool g_deskReady; int g_deskGen;
RECT g_mon{};
float g_bar = 0, g_barFrom = 0, g_barTo = 0;  // 0 = barra fina (só nomes), 1 = aberta (miniaturas)
IDWriteTextFormat *g_tfDesk, *g_tfTitle, *g_tfPlus;

// Arrastar uma janela até uma Mesa da faixa de cima leva a janela para lá (como no Mac). A janela segue o
// ponteiro e encolhe chegando perto da faixa; solta na Mesa, ela voa até a miniatura e some dali.
int g_drag = -1;            // janela pressionada
bool g_lDown;               // o botão esquerdo desceu nesta janela (um "subir" vindo de fora não é clique, issue #99)
bool g_dragging;            // já mexeu (senão é um clique)
D2D1_POINT_2F g_dragStart{}, g_dragGrab{};  // onde apertou; ponto da janela sob o ponteiro (0..1)
D2D1_RECT_F g_dragBase{};   // tamanho da janela quando começou a arrastar (px)
int g_dropDesk = -1;        // Mesa sob o ponteiro, arrastando
struct Fly { HWND h; HTHUMBNAIL th; RECT src; D2D1_RECT_F from, to; double t0; };
std::vector<Fly> g_fly;     // janelas indo para outra Mesa
const double FLY_MS = 380;

struct Desk { std::wstring name; GUID id{}; bool isAppSpace = false; std::wstring wallPath; D2D1_RECT_F fromRect{}, toRect{}; bool hasAnimRect = false; };
struct OtherMini {int desk;HTHUMBNAIL thumb;RECT frame;std::wstring label;ID2D1Bitmap* cached=nullptr;};
std::vector<OtherMini> g_otherMinis;
void ClearOtherMinis(){for(auto& x:g_otherMinis){if(x.thumb)DwmUnregisterThumbnail(x.thumb);if(x.cached)x.cached->Release();}g_otherMinis.clear();}
std::vector<Desk> g_desks;
int g_cur = 0;

struct WallCacheEntry { std::wstring path; ID2D1Bitmap* bmp = nullptr; std::vector<BYTE> px; UINT w = 0, h = 0; bool loading = false, failed = false; };
std::map<std::wstring, WallCacheEntry> g_wallCache;
std::mutex g_wallCacheMx;
void Paint();
void ClearWallCache() {
    std::lock_guard<std::mutex> lk(g_wallCacheMx);
    for (auto& kv : g_wallCache) {
        if (kv.second.bmp) { kv.second.bmp->Release(); kv.second.bmp = nullptr; }
        kv.second.px.clear(); kv.second.px.shrink_to_fit();
        kv.second.loading = false; kv.second.failed = false;
    }
    g_wallCache.clear();
}
ID2D1Bitmap* DeskWallBitmap(const std::wstring& path) {
    if (path.empty()) return g_deskWall ? g_deskWall : g_wall;
    bool needSpawn = false;
    {
        std::lock_guard<std::mutex> lk(g_wallCacheMx);
        auto& e = g_wallCache[path];
        e.path = path;
        if (e.bmp) return e.bmp;
        if (!e.px.empty()) {
            e.bmp = ui::Bitmap(ui::Gpu(), e.w, e.h, e.px);
            e.px.clear(); e.px.shrink_to_fit();
            if (e.bmp) return e.bmp;
            e.failed = true;
        }
        if (!e.loading && !e.failed) { e.loading = true; needSpawn = true; }
    }
    if (needSpawn) {
        std::wstring wp = path;
        std::thread([wp] {
            SetThreadPriority(GetCurrentThread(), THREAD_MODE_BACKGROUND_BEGIN);
            HRESULT ci = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
            UINT ww = 0, wh = 0; std::vector<BYTE> px;
            bool ok = ui::LoadPng(wp, ww, wh, px);
            if (ok) { ui::Downscale(ww, wh, px, 1024); px.shrink_to_fit(); }
            if (SUCCEEDED(ci)) CoUninitialize();
            SetThreadPriority(GetCurrentThread(), THREAD_MODE_BACKGROUND_END);
            {
                std::lock_guard<std::mutex> lk(g_wallCacheMx);
                auto it = g_wallCache.find(wp);
                if (it != g_wallCache.end()) {
                    it->second.loading = false;
                    if (ok) { it->second.px = std::move(px); it->second.w = ww; it->second.h = wh; }
                    else it->second.failed = true;
                }
            }
            shell::NaInterface([] { if (g_open && !g_closing) Paint(); });
        }).detach();
    }
    return g_deskWall ? g_deskWall : g_wall;
}

double g_stripAnimAt = 0;
constexpr float STRIP_ANIM_MS = 220.f;
float StripProgress() {
    if (!g_stripAnimAt || anim::reduceMotion) return 1.f;
    return anim::EaseOut(std::clamp((float)((anim::Now() - g_stripAnimAt) / STRIP_ANIM_MS), 0.f, 1.f));
}
struct RemovingDesk { D2D1_RECT_F from{}, to{}; double at = 0; ID2D1Bitmap* wall = nullptr; bool active = false; };
RemovingDesk g_removingDesk;

int g_deskDrag = -1;
bool g_deskDragging = false;
int g_deskDropIdx = -1;
float g_deskDragStartX = 0, g_deskDragCurX = 0;

ID2D1Bitmap* g_mcSlideOut = nullptr;
int g_mcSlideDir = 0;
double g_mcSlideAt = 0;
constexpr float MC_SLIDE_MS = 260.f;
float McSlideProgress() {
    if (!g_mcSlideDir || anim::reduceMotion) return 1.f;
    return std::clamp((float)((anim::Now() - g_mcSlideAt) / MC_SLIDE_MS), 0.f, 1.f);
}
float McSlideOffsetPx() {
    if (!g_mcSlideDir || McSlideProgress() >= 1.f) return 0.f;
    float t = anim::EaseOut(McSlideProgress());
    return g_mcSlideDir * (float)(g_mon.right - g_mon.left) * (t - 1.f);
}
double g_insertAt=0; int g_insertIndex=-1;
D2D1_RECT_F g_insertFrom{};
constexpr float INSERT_MS=340.f;
float g_addFrom=0,g_addTo=0;
double g_addAt=0;
constexpr float ADD_PREVIEW_MS=180.f; // provisional, not measured Apple timing
float AddPreviewProgress() {
    if(anim::reduceMotion)return 1.f;
    return std::clamp((float)((anim::Now()-g_addAt)/ADD_PREVIEW_MS),0.f,1.f);
}
float AddPreviewAmount() {
    return g_addFrom+(g_addTo-g_addFrom)*anim::EaseOut(AddPreviewProgress());
}
void SetAddPreview(bool show) {
    float target=show?1.f:0.f;
    if(target==g_addTo)return;
    g_addFrom=AddPreviewAmount();g_addTo=target;g_addAt=anim::Now();
    ui::FrameClock(g_wnd,WM_MC_FRAME,true);
}
float InsertProgress(){
    if(g_insertIndex<0||anim::reduceMotion)return 1.f;
    return anim::EaseOut(std::clamp((float)((anim::Now()-g_insertAt)/INSERT_MS),0.f,1.f));
}
std::wstring g_appId, g_appName;  // Exposé do app: só as janelas deste app (vazio = Mission Control)
bool g_appNext;  // ToggleApp pediu: a abertura que vem é o Exposé do app
// a faixa de Mesas (no Exposé do app ela não existe; no Leopard também não: o Exposé do 10.5 só espalha as janelas)
bool Bar() { return g_appId.empty() && !liquid::Leopard(); }
int g_hoverDesk = -1;     // Mesa sob o mouse na barra aberta (mostra o X)
bool g_hoverX = false;    // mouse em cima do X
HWND g_xWnd, g_xFor, g_xPending;  // X de fechar a janela sob o mouse (mais abaixo)
bool g_xHot;

// ---- compositor
const UINT_PTR T_COMP = 7;
IDCompositionDevice* g_cd;
IDCompositionTarget* g_ct;         // por baixo da superfície da barra (que é a de cima)
IDCompositionVisual *g_croot, *g_cblack, *g_cwall, *g_cwins;
IDCompositionEffectGroup *g_wallFx, *g_barFx;
IDCompositionScaleTransform* g_blackSc;
IDCompositionSurface* g_wallSurf;
std::wstring g_wallKey;
bool g_comp;                       // esta abertura usa o compositor
bool g_compAnim;                   // as fotos estão andando (miniaturas vivas escondidas)
std::vector<HWND> g_liveHs;        // a ordem das capturas abertas
foto::Live* g_live;                // capturas abertas enquanto o Mission Control está na tela (fechar sem espera)

float Ease(float t) { t = std::clamp(t, 0.f, 1.f); return 1 - (1 - t) * (1 - t) * (1 - t); }
// Tahoe (guia macOS26-Theme-Reference, seções 38 e 44, medido no WindowServer): entrar = 0,17 s numa mola de
// resposta 0,36 e amortecimento 0,66 (quase linear de tão rápida); sair = 0,28 s, ease-in-out de ~0,24 s
float Curve(float s) {
    if (anim::reduceMotion) return 1;  // Reduzir Movimento: as janelas vão direto para o lugar (o fundo ainda faz fade)
    if (liquid::On()) return g_closing ? anim::EaseInOut(std::min(1.f, s / 0.24f)) : anim::Spring(s, 0.36f, 0.66f);
    return anim::Spring(s, RESPONSE, DAMPING);
}
float Progress() { return std::min(1.f, Curve((float)((anim::Now() - g_animAt) / 1000.0))); }
float W() { return (float)(g_mon.right - g_mon.left); }
float H() { return (float)(g_mon.bottom - g_mon.top); }
float Sc() { return ui::Scale(g_wnd); }

D2D1_RECT_F Lerp(const D2D1_RECT_F& a, const D2D1_RECT_F& b, float t) {
    return { a.left + (b.left - a.left) * t, a.top + (b.top - a.top) * t, a.right + (b.right - a.right) * t, a.bottom + (b.bottom - a.bottom) * t };
}
D2D1_RECT_F Current(const Win& w) { return Lerp(w.from, w.to, Progress()); }
float BarNow() { return g_barFrom + (g_barTo - g_barFrom) * Progress(); }
D2D1_RECT_F FrameF(const Win& w) {
    return { (float)(w.frame.left - g_mon.left), (float)(w.frame.top - g_mon.top), (float)(w.frame.right - g_mon.left), (float)(w.frame.bottom - g_mon.top) };
}

// ---- Mesas (áreas de trabalho virtuais): lidas do registro do Explorer
void LoadDesks() {
    g_desks.clear();
    g_cur = 0;
    const wchar_t* key = L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\VirtualDesktops";
    BYTE ids[16 * 32]; DWORD cb = sizeof(ids);
    BYTE cur[16]; DWORD cc = sizeof(cur);
    bool hasCur = RegGetValueW(HKEY_CURRENT_USER, key, L"CurrentVirtualDesktop", RRF_RT_REG_BINARY, nullptr, cur, &cc) == ERROR_SUCCESS && cc == 16;
    int deskNum = 1;
    if (RegGetValueW(HKEY_CURRENT_USER, key, L"VirtualDesktopIDs", RRF_RT_REG_BINARY, nullptr, ids, &cb) == ERROR_SUCCESS && cb >= 16) {
        for (DWORD i = 0; i + 16 <= cb; i += 16) {
            GUID g; memcpy(&g, ids + i, 16);
            wchar_t gs[64]; StringFromGUID2(g, gs, 64);
            std::wstring sub = std::wstring(key) + L"\\Desktops\\" + gs;
            bool isApp = mesas::IsAppSpace(g);
            wchar_t name[128] = {}; DWORD nb = sizeof(name);
            bool hasCustom = RegGetValueW(HKEY_CURRENT_USER, sub.c_str(), L"Name", RRF_RT_REG_SZ, nullptr, name, &nb) == ERROR_SUCCESS && name[0];
            bool isDefaultName = !hasCustom;
            if (!isApp && hasCustom) {
                std::wstring s(name);
                if (s.rfind(L"Desktop ", 0) == 0 || s.rfind(L"Mesa ", 0) == 0) isDefaultName = true;
            }
            std::wstring n = isApp ? (hasCustom ? std::wstring(name) : Tr(L"App Space"))
                                   : (isDefaultName ? (Tr(L"Mesa ") + std::to_wstring(deskNum++)) : std::wstring(name));
            if (hasCur && !memcmp(cur, ids + i, 16)) g_cur = (int)g_desks.size();
            Desk d{};
            d.name = n;
            d.id = g;
            d.isAppSpace = isApp;
            d.wallPath = mesas::WallpaperForDesktop(g);
            g_desks.push_back(std::move(d));
        }
    }
    if (g_desks.empty()) g_desks.push_back({ Tr(L"Mesa 1") });
}

void Key(WORD vk, bool up) {
    INPUT in{}; in.type = INPUT_KEYBOARD; in.ki.wVk = vk; in.ki.dwExtraInfo = KEY_MARK;
    in.ki.dwFlags = (up ? KEYEVENTF_KEYUP : 0) | (vk == VK_LEFT || vk == VK_RIGHT ? KEYEVENTF_EXTENDEDKEY : 0);
    SendInput(1, &in, sizeof(in));
}
void WinCtrl(WORD vk) {  // Win+Ctrl+tecla: o Windows troca ou cria a área de trabalho virtual
    Key(VK_LWIN, false); Key(VK_LCONTROL, false); Key(vk, false); Key(vk, true); Key(VK_LCONTROL, true); Key(VK_LWIN, true);
}

// ---- Janelas da mesa atual
bool Wanted(HWND h, IVirtualDesktopManager* vdm) {
    if (!IsWindowVisible(h) || IsIconic(h) || apps::IsShellWindow(h)) return false;
    LONG ex = GetWindowLongW(h, GWL_EXSTYLE);
    if ((ex & WS_EX_TOOLWINDOW) && !(ex & WS_EX_APPWINDOW)) return false;
    bool lone = GetWindow(h, GW_OWNER) && !(ex & WS_EX_APPWINDOW) && apps::LoneOwned(h);
    if (GetWindow(h, GW_OWNER) && !(ex & WS_EX_APPWINDOW) && !lone) return false;
    DWORD cloaked = 0;
    DwmGetWindowAttribute(h, DWMWA_CLOAKED, &cloaked, sizeof(cloaked));
    if (cloaked) return false;
    if (GetWindowTextLengthW(h) == 0 && !lone) return false;
    wchar_t cls[64]; GetClassNameW(h, cls, 64);
    if (mesa::IsDeskClass(cls) || !wcscmp(cls, L"Shell_TrayWnd")) return false;
    BOOL on = TRUE;
    if (vdm && SUCCEEDED(vdm->IsWindowOnCurrentVirtualDesktop(h, &on)) && !on) return false;
    RECT r;
    if (FAILED(DwmGetWindowAttribute(h, DWMWA_EXTENDED_FRAME_BOUNDS, &r, sizeof(r)))) GetWindowRect(h, &r);
    if (r.right - r.left < 60 || r.bottom - r.top < 40) return false;
    RECT x;
    return IntersectRect(&x, &r, &g_mon) != FALSE;
}

void CollectOtherMinis(){
    ClearOtherMinis();
    if(!Bar()||mesa::Standalone())return;
    IVirtualDesktopManager* vdm=nullptr;
    if(FAILED(CoCreateInstance(CLSID_VirtualDesktopManager,nullptr,CLSCTX_ALL,IID_PPV_ARGS(&vdm)))||!vdm)return;
    for(HWND h=GetTopWindow(nullptr);h&&g_otherMinis.size()<48;h=GetWindow(h,GW_HWNDNEXT)){
        DWORD cloak=0;DwmGetWindowAttribute(h,DWMWA_CLOAKED,&cloak,sizeof(cloak));
        if((!IsWindowVisible(h)&&!(cloak&2))||IsIconic(h)||apps::IsShellWindow(h)||shell::Nossa(h)||GetWindow(h,GW_OWNER)||!GetWindowTextLengthW(h))continue;
        if(GetWindowLongPtrW(h,GWL_EXSTYLE)&(WS_EX_TOOLWINDOW|WS_EX_NOACTIVATE))continue;
        GUID id{};if(FAILED(vdm->GetWindowDesktopId(h,&id)))continue;
        int index=-1;for(int i=0;i<(int)g_desks.size();++i)if(IsEqualGUID(id,g_desks[i].id)){index=i;break;}
        if(index<0||index==g_cur)continue;
        RECT r{};if(FAILED(DwmGetWindowAttribute(h,DWMWA_EXTENDED_FRAME_BOUNDS,&r,sizeof(r))))GetWindowRect(h,&r);
        RECT clip{};if(!IntersectRect(&clip,&r,&g_mon)||r.right-r.left<60||r.bottom-r.top<40)continue;
        HTHUMBNAIL th=nullptr;std::vector<BYTE> px;UINT w=0,height=0;ID2D1Bitmap* cached=nullptr;
        if(mesas::Preview(h,px,w,height))cached=ui::Bitmap(ui::Gpu(),w,height,px);
        // Cloaked off-desktop windows do not have reliable DWM content. Use cached pixels or a visible card.
        std::wstring label=g_desks[index].name;if(auto* app=apps::OfWindow(h);app&&!app->name.empty())label=app->name;
        g_otherMinis.push_back({index,th,r,label,cached});
    }
    vdm->Release();
}
float BarHeightPx(float bar);
struct AppBadge{HWND overlay=nullptr;int size=0;};
std::map<HWND,AppBadge> g_appBadges;
bool TahoeBadges(){return liquid::On()&&!liquid::Golden()&&Bar();}
void ClearAppBadges(){
    for(auto& kv:g_appBadges)if(kv.second.overlay)DestroyWindow(kv.second.overlay);
    g_appBadges.clear();
}
bool BuildAppBadge(HWND source,AppBadge& badge,float sc){
    UINT w=0,h=0;std::vector<BYTE> pixels;bool mac=false;
    if(auto* a=apps::OfWindow(source)){
        apps::EnsureIcon(*a,128);w=a->iw;h=a->ih;pixels=a->icon;mac=a->mac;
    }
    if(!w||!h||pixels.empty()){
        auto id=apps::IdOfWindow(source);
        if(id.rfind(L"aumid:",0)==0)id=L"shell:AppsFolder\\"+id.substr(6);
        if(id.empty()||!ui::ShellImage(id,128,w,h,pixels,true))return false;
    }
    if(!w||!h||pixels.size()!=size_t(w)*h*4)return false;
    // Use the existing themed icon pixels (including personal icon overrides).
    float visible=32.f*sc,full=mac?visible/.805f:visible;
    int n=std::max(16,int(std::ceil(full+6*sc)));
    float k=full/std::max(w,h),dw=w*k,dh=h*k;
    std::vector<BYTE> rgba(size_t(n)*n*4,0);
    // Bilinear sampling of premultiplied pixels; done once per overview.
    for(int y=0;y<n;++y)for(int x=0;x<n;++x){
        float sx=(x+.5f-(n-dw)*.5f)/k-.5f,sy=(y+.5f-(n-dh)*.5f)/k-.5f;
        if(sx<-.5f||sy<-.5f||sx>w-.5f||sy>h-.5f)continue;
        sx=std::clamp(sx,0.f,float(w-1));sy=std::clamp(sy,0.f,float(h-1));
        UINT x0=UINT(sx),y0=UINT(sy),x1=std::min(x0+1,w-1),y1=std::min(y0+1,h-1);
        float u=sx-x0,v=sy-y0;
        auto dest=(size_t(y)*n+x)*4;
        for(int c=0;c<4;++c)rgba[dest+c]=BYTE(std::clamp((1-v)*((1-u)*pixels[(size_t(y0)*w+x0)*4+c]+u*pixels[(size_t(y0)*w+x1)*4+c])+v*((1-u)*pixels[(size_t(y1)*w+x0)*4+c]+u*pixels[(size_t(y1)*w+x1)*4+c]),0.f,255.f));
    }
    // Under-icon soft shadow from the source alpha, preserving transparent edges.
    std::vector<BYTE> out(rgba);
    for(int y=0;y<n;++y)for(int x=0;x<n;++x){
        float a=0,weight=0;for(int yy=-2;yy<=2;++yy)for(int xx=-2;xx<=2;++xx){
            int sx=x+xx,sy=y+yy-2;if(sx<0||sy<0||sx>=n||sy>=n)continue;
            float wt=1.f/(1+xx*xx+yy*yy);a+=rgba[(size_t(sy)*n+sx)*4+3]*wt;weight+=wt;
        }
        size_t i=(size_t(y)*n+x)*4;
        if(weight>0)out[i+3]=BYTE(std::min(255.f,float(rgba[i+3])+a/weight*.24f*(1-rgba[i+3]/255.f)));
    }
    HWND overlay=CreateWindowExW(WS_EX_LAYERED|WS_EX_TRANSPARENT|WS_EX_TOOLWINDOW|WS_EX_NOACTIVATE,
        L"STATIC",L"",WS_POPUP,0,0,n,n,g_wnd,nullptr,GetModuleHandleW(nullptr),nullptr);
    if(!overlay)return false;
    BITMAPINFO bi{};bi.bmiHeader={sizeof(BITMAPINFOHEADER),n,-n,1,32,BI_RGB};
    void* bits=nullptr;HDC mem=CreateCompatibleDC(nullptr);
    HBITMAP dib=mem?CreateDIBSection(mem,&bi,DIB_RGB_COLORS,&bits,nullptr,0):nullptr;
    bool ok=false;
    if(dib&&bits){memcpy(bits,out.data(),out.size());auto old=SelectObject(mem,dib);
        POINT src{0,0};SIZE size{n,n};BLENDFUNCTION blend{AC_SRC_OVER,0,255,AC_SRC_ALPHA};
        ok=UpdateLayeredWindow(overlay,nullptr,nullptr,&size,mem,&src,0,&blend,ULW_ALPHA)!=FALSE;
        SelectObject(mem,old);}
    if(dib)DeleteObject(dib);if(mem)DeleteDC(mem);
    if(!ok){DestroyWindow(overlay);return false;}
    badge={overlay,n};return true;
}
void PlaceAppBadges(){
    if(!TahoeBadges()||!g_open||g_closing||!IsWindowVisible(g_wnd)){
        for(auto& kv:g_appBadges)if(kv.second.overlay)ShowWindow(kv.second.overlay,SW_HIDE);
        return;
    }
    for(auto it=g_appBadges.begin();it!=g_appBadges.end();){
        if(std::none_of(g_wins.begin(),g_wins.end(),[&](const Win& w){return w.h==it->first;})){
            if(it->second.overlay)DestroyWindow(it->second.overlay);it=g_appBadges.erase(it);
        }else ++it;
    }
    // Delay first exposure until overview opening has nearly settled.
    if(anim::Now()-g_openAt<180&&!anim::reduceMotion)return;
    float sc=Sc();
    for(auto& w:g_wins){
        auto it=g_appBadges.find(w.h);
        if(it==g_appBadges.end()){AppBadge b{};BuildAppBadge(w.h,b,sc);it=g_appBadges.emplace(w.h,b).first;}
        auto& badge=it->second;if(!badge.overlay)continue;
        auto r=Current(w);
        float off=McSlideOffsetPx();
        int x=g_mon.left+int(std::lround((r.left+r.right)*.5f+off))-badge.size/2;
        int y=g_mon.top+int(std::lround(r.bottom+1.f*sc))-badge.size/2;
        if(r.right-r.left<30*sc||r.bottom<BarHeightPx(BarNow())||y+badge.size>g_mon.bottom||r.right+off<0||r.left+off>W()){
            ShowWindow(badge.overlay,SW_HIDE);continue;
        }
        SetWindowPos(badge.overlay,HWND_TOPMOST,x,y,badge.size,badge.size,SWP_NOACTIVATE|SWP_SHOWWINDOW);
    }
}
void Collect() {
    ClearAppBadges();
    for (auto& w : g_wins) { if (w.th) DwmUnregisterThumbnail(w.th); if (w.mini) DwmUnregisterThumbnail(w.mini); }
    g_wins.clear();
    IVirtualDesktopManager* vdm = nullptr;
    if (!mesa::Standalone())  // sem o Explorador não há mesas virtuais (a interface é dele)
        CoCreateInstance(CLSID_VirtualDesktopManager, nullptr, CLSCTX_ALL, IID_PPV_ARGS(&vdm));
    std::vector<HWND> hs;
    for (HWND h = GetTopWindow(nullptr); h; h = GetWindow(h, GW_HWNDNEXT))
        if (Wanted(h, vdm) && (Bar() || apps::IdOfWindow(h) == g_appId)) hs.push_back(h);
    if (vdm) vdm->Release();
    // registra de baixo para cima: a miniatura registrada por último fica por cima
    for (auto it = hs.rbegin(); it != hs.rend(); ++it) {
        Win w; w.h = *it;
        RECT wr; GetWindowRect(w.h, &wr);
        if (FAILED(DwmGetWindowAttribute(w.h, DWMWA_EXTENDED_FRAME_BOUNDS, &w.frame, sizeof(w.frame)))) w.frame = wr;
        w.src = { w.frame.left - wr.left, w.frame.top - wr.top, w.frame.right - wr.left, w.frame.bottom - wr.top };
        wchar_t t[256]; GetWindowTextW(w.h, t, 256); w.title = t;
        if (FAILED(DwmRegisterThumbnail(g_wnd, w.h, &w.th))) continue;
        DwmRegisterThumbnail(g_wnd, w.h, &w.mini);
        wchar_t cls[64]; GetClassNameW(w.h, cls, 64);
        Log(L"mission control: janela \"%ls\" (%ls) %dx%d ex=%08X", w.title.c_str(), cls, w.frame.right - w.frame.left, w.frame.bottom - w.frame.top,
            (unsigned)GetWindowLongW(w.h, GWL_EXSTYLE));
        g_wins.push_back(w);
    }
}

// Topo da área das janelas: abaixo da barra de Mesas (fina ou aberta)
float BarHeightPx(float bar) { return Bar() ? (54 + (190 - 54) * bar) * Sc() : 64 * Sc(); }  // Exposé do app: só o nome em cima

// Arrumação como a do Mac: as janelas em linhas, na ordem em que estão na tela (de cima para baixo,
// da esquerda para a direita). Testa de 1 a n linhas e fica com a que deixa as janelas maiores.
void Layout(float bar) {
    size_t n = g_wins.size();
    if (!n) return;
    float top = BarHeightPx(bar) + 14 * Sc();
    // o Dock embaixo tira espaço de baixo; à esquerda ou à direita, daquele lado (Ajustes > Posição na tela)
    int dpos = dock::Posicao();
    float dockB = dpos == 0 ? (float)dock::ReservedHeight() : 0.f, dockL = dpos == 1 ? (float)dock::ReservedHeight() : 0.f, dockR = dpos == 2 ? (float)dock::ReservedHeight() : 0.f;
    float bottom = H() - dockB - 18 * Sc();
    D2D1_RECT_F area = { dockL + 28 * Sc(), top, W() - dockR - 28 * Sc(), bottom };
    if (liquid::On()) {  // Tahoe (guia, seção 38, medido): 20 dos lados, de y 80 até ~104 da borda de baixo
        area.left = dockL + 20 * Sc(); area.right = W() - dockR - 20 * Sc();
        area.top = std::max(top, 80 * Sc());
        area.bottom = H() - (dpos == 0 ? 104 * Sc() : 24 * Sc());
    }
    float aw = area.right - area.left, ah = area.bottom - area.top, gap = 34 * Sc();
    std::vector<size_t> order(n);
    for (size_t i = 0; i < n; i++) order[i] = i;
    auto cy = [&](size_t i) { return (g_wins[i].frame.top + g_wins[i].frame.bottom) / 2.f; };
    auto cx = [&](size_t i) { return (g_wins[i].frame.left + g_wins[i].frame.right) / 2.f; };
    std::stable_sort(order.begin(), order.end(), [&](size_t x, size_t y) { return cy(x) < cy(y); });
    auto ww = [&](size_t i) { return (float)(g_wins[i].frame.right - g_wins[i].frame.left); };
    auto wh = [&](size_t i) { return (float)(g_wins[i].frame.bottom - g_wins[i].frame.top); };
    if(liquid::On()&&!liquid::Golden()&&Bar()&&aw>0&&ah>0&&n<=128){
        // Preserve the natural relative size of each window. Optimize the common scale
        // over variable-width rows; do not constrain every thumbnail to an equal cell.
        std::vector<tahoe_layout::Size> sizes;
        for(auto i:order)sizes.push_back({ww(i),wh(i)});
        auto packed=tahoe_layout::Pack(sizes,aw,ah,gap);
        if(packed.size()==n){
            for(size_t i=0;i<n;++i){auto q=packed[i];
                g_wins[order[i]].to={area.left+q.l,area.top+q.t,area.left+q.r,area.top+q.b};
            }
            return;
        }
    }
    int bestRows = 1; float bestScore = -1;
    for (int rows = 1; rows <= (int)n; rows++) {
        int cols = (int)((n + rows - 1) / rows);
        float cw = (aw - gap * (cols - 1)) / cols, ch = (ah - gap * (rows - 1)) / rows;
        if (cw <= 0 || ch <= 0) continue;
        float score = 0;
        for (size_t i = 0; i < n; i++) { float k = std::min({ cw / ww(i), ch / wh(i), 0.86f }); score += ww(i) * wh(i) * k * k; }
        if (score > bestScore * 1.02f) { bestScore = score; bestRows = rows; }
    }
    int rows = bestRows, cols = (int)((n + rows - 1) / rows);
    float cw = (aw - gap * (cols - 1)) / cols, ch = (ah - gap * (rows - 1)) / rows;
    for (int r = 0; r < rows; r++) {
        size_t a = (size_t)r * cols, b = std::min(n, a + cols);
        if (a >= n) break;
        std::vector<size_t> row(order.begin() + a, order.begin() + b);
        std::stable_sort(row.begin(), row.end(), [&](size_t x, size_t y) { return cx(x) < cx(y); });
        // largura real da linha (janelas encolhidas) para centralizar a linha incompleta
        std::vector<float> ks(row.size());
        float total = 0;
        for (size_t j = 0; j < row.size(); j++) { ks[j] = std::min({ cw / ww(row[j]), ch / wh(row[j]), 0.86f }); total += ww(row[j]) * ks[j]; }
        total += gap * (row.size() - 1);
        float x = area.left + (aw - total) / 2;
        float yc = area.top + r * (ch + gap) + ch / 2;
        for (size_t j = 0; j < row.size(); j++) {
            float w2 = ww(row[j]) * ks[j], h2 = wh(row[j]) * ks[j];
            g_wins[row[j]].to = { x, yc - h2 / 2, x + w2, yc + h2 / 2 };
            x += w2 + gap;
        }
    }
    // trava: tudo dentro da área (nada cortado na borda nem por baixo do Dock)
    D2D1_RECT_F bb = g_wins[0].to;
    for (auto& w : g_wins) { bb.left = std::min(bb.left, w.to.left); bb.top = std::min(bb.top, w.to.top); bb.right = std::max(bb.right, w.to.right); bb.bottom = std::max(bb.bottom, w.to.bottom); }
    float k = std::min({ 1.f, aw / std::max(1.f, bb.right - bb.left), ah / std::max(1.f, bb.bottom - bb.top) });
    if (k < 0.999f || bb.left < area.left - 0.5f || bb.top < area.top - 0.5f || bb.right > area.right + 0.5f || bb.bottom > area.bottom + 0.5f) {
        Log(L"mission control: arrumação passou da área (%.0f,%.0f,%.0f,%.0f em %.0f,%.0f,%.0f,%.0f); encolhendo", bb.left, bb.top, bb.right, bb.bottom, area.left, area.top, area.right, area.bottom);
        float bcx = (bb.left + bb.right) / 2, bcy = (bb.top + bb.bottom) / 2, acx = (area.left + area.right) / 2, acy = (area.top + area.bottom) / 2;
        for (auto& w : g_wins) {
            auto f = [&](float v, float c0, float c1) { return c1 + (v - c0) * k; };
            w.to = { f(w.to.left, bcx, acx), f(w.to.top, bcy, acy), f(w.to.right, bcx, acx), f(w.to.bottom, bcy, acy) };
        }
    }
}

void CompStop();
void Retarget(float bar) {  // nova posição a partir de onde estão agora (barra cresceu/encolheu)
    for (auto& w : g_wins) w.from = Current(w);
    CompStop();
    g_barFrom = BarNow();
    g_barTo = bar;
    Layout(bar);
    g_animAt = anim::Now();
    ui::FrameClock(g_wnd, WM_MC_FRAME, true);
}

D2D1_RECT_F DeskThumbRect(int i, float sc);

void UpdateFly() {
    double now = anim::Now();
    for (auto& f : g_fly) {
        float u = (float)std::min(1.0, (now - f.t0) / FLY_MS), e = 1 - (1 - u) * (1 - u) * (1 - u);
        D2D1_RECT_F c = Lerp(f.from, f.to, e);
        DWM_THUMBNAIL_PROPERTIES p{};
        p.dwFlags = DWM_TNP_RECTDESTINATION | DWM_TNP_RECTSOURCE | DWM_TNP_VISIBLE | DWM_TNP_OPACITY | DWM_TNP_SOURCECLIENTAREAONLY;
        p.rcDestination = { (LONG)std::lround(c.left), (LONG)std::lround(c.top), (LONG)std::lround(c.right), (LONG)std::lround(c.bottom) };
        p.rcSource = f.src;
        p.fVisible = TRUE;
        p.opacity = (BYTE)std::lround(255 * (1 - 0.6f * u));
        DwmUpdateThumbnailProperties(f.th, &p);
    }
    for (size_t i = 0; i < g_fly.size();)
        if (now - g_fly[i].t0 > FLY_MS + 40) { DwmUnregisterThumbnail(g_fly[i].th); g_fly.erase(g_fly.begin() + i); }
        else i++;
}

void UpdateThumbs() {
    UpdateFly();
    float bar = BarNow(), a = std::clamp(bar * 2 - 1, 0.f, 1.f), sc = Sc();
    D2D1_RECT_F dr = DeskThumbRect(g_cur, sc);
    for (auto& w : g_wins) {
        if (!w.mini) continue;
        DWM_THUMBNAIL_PROPERTIES p{};
        p.dwFlags = DWM_TNP_RECTDESTINATION | DWM_TNP_RECTSOURCE | DWM_TNP_VISIBLE | DWM_TNP_OPACITY | DWM_TNP_SOURCECLIENTAREAONLY;
        float kx = (dr.right - dr.left) * sc / W(), ky = (dr.bottom - dr.top) * sc / H();
        D2D1_RECT_F f = FrameF(w);
        p.rcDestination = { (LONG)std::lround(dr.left * sc + f.left * kx), (LONG)std::lround(dr.top * sc + f.top * ky),
                            (LONG)std::lround(dr.left * sc + f.right * kx), (LONG)std::lround(dr.top * sc + f.bottom * ky) };
        p.rcSource = w.src;
        p.fVisible = a > 0.01f && !g_closing;
        p.opacity = (BYTE)std::lround(255 * a);
        p.fSourceClientAreaOnly = FALSE;
        DwmUpdateThumbnailProperties(w.mini, &p);
    }
    float slideOff = McSlideOffsetPx();
    for (auto& w : g_wins) {
        D2D1_RECT_F c = Current(w);
        DWM_THUMBNAIL_PROPERTIES p{};
        p.dwFlags = DWM_TNP_RECTDESTINATION | DWM_TNP_RECTSOURCE | DWM_TNP_VISIBLE | DWM_TNP_OPACITY | DWM_TNP_SOURCECLIENTAREAONLY;
        p.rcDestination = { (LONG)std::lround(c.left + slideOff), (LONG)std::lround(c.top), (LONG)std::lround(c.right + slideOff), (LONG)std::lround(c.bottom) };
        p.rcSource = w.src;
        p.fVisible = !g_compAnim;
        p.opacity = 255;
        p.fSourceClientAreaOnly = FALSE;
        DwmUpdateThumbnailProperties(w.th, &p);
    }
}

// ---- Barra de Mesas
D2D1_RECT_F DeskLabelRect(int i, float sc) {  // barra fina: nomes centralizados
    float w = 0;
    for (auto& d : g_desks) w += ui::TextWidth(g_tfDesk, d.name) + 28;
    float x = W() / sc / 2 - w / 2;
    for (int k = 0; k < i; k++) x += ui::TextWidth(g_tfDesk, g_desks[k].name) + 28;
    return { x, 10, x + ui::TextWidth(g_tfDesk, g_desks[i].name) + 24, 38 };
}
// A single layout for painting, thumbnails, and hit testing.
float DeskWidth(int count,float sc){
    return std::clamp((W()/sc-148.f-24.f*std::max(0,count-1))/std::max(1,count),48.f,180.f);
}
D2D1_RECT_F DeskSlot(int i,int count,float sc){
    float tw=DeskWidth(count,sc),th=tw*H()/W(),gap=24;
    float total=count*tw+(count-1)*gap;
    float x=W()/sc/2-total/2+i*(tw+gap);
    return {x,26,x+tw,26+th};
}
D2D1_RECT_F PlusRect(float sc) { return { W() / sc - 58, 8, W() / sc - 18, 48 }; }
struct StripSnapshot { std::vector<std::pair<GUID, D2D1_RECT_F>> rects; };
StripSnapshot CaptureStripSnapshot(float sc);
void ApplyStripSnapshot(const StripSnapshot& snap, float sc, int newIdx = -1, const D2D1_RECT_F& newFrom = {});

D2D1_RECT_F DeskThumbRect(int i, float sc) {
    int count=(int)g_desks.size();
    auto target=DeskSlot(i,count,sc);
    if (g_deskDrag >= 0 && g_deskDragging && count > 1) {
        if (i == g_deskDrag) {
            float halfW = (target.right - target.left) * 0.5f;
            float cx = std::clamp(g_deskDragCurX, halfW + 16.f, W() / sc - halfW - 16.f);
            return { cx - halfW, target.top - 4.f, cx + halfW, target.bottom - 4.f };
        }
        int vis = i;
        if (g_deskDrag < g_deskDropIdx && i > g_deskDrag && i <= g_deskDropIdx) vis = i - 1;
        else if (g_deskDrag > g_deskDropIdx && i >= g_deskDropIdx && i < g_deskDrag) vis = i + 1;
        return DeskSlot(vis, count, sc);
    }
    float st = StripProgress();
    if (st < 1.f && i >= 0 && i < count && g_desks[i].hasAnimRect) {
        return Lerp(g_desks[i].fromRect, target, st);
    }
    if(g_insertIndex<0||g_insertIndex!=count-1)return target;
    float t=InsertProgress();
    return Lerp(i==g_insertIndex?g_insertFrom:DeskSlot(i,count-1,sc),target,t);
}
StripSnapshot CaptureStripSnapshot(float sc) {
    StripSnapshot snap;
    for (int i = 0; i < (int)g_desks.size(); i++) snap.rects.push_back({ g_desks[i].id, DeskThumbRect(i, sc) });
    return snap;
}
void ApplyStripSnapshot(const StripSnapshot& snap, float sc, int newIdx, const D2D1_RECT_F& newFrom) {
    int count = (int)g_desks.size();
    for (int i = 0; i < count; i++) {
        g_desks[i].toRect = DeskSlot(i, count, sc);
        bool found = false;
        for (const auto& kv : snap.rects) {
            if (IsEqualGUID(kv.first, g_desks[i].id)) {
                g_desks[i].fromRect = kv.second;
                g_desks[i].hasAnimRect = true;
                found = true;
                break;
            }
        }
        if (!found && i == newIdx) {
            g_desks[i].fromRect = newFrom;
            g_desks[i].hasAnimRect = true;
        }
    }
    g_stripAnimAt = anim::Now();
    ui::FrameClock(g_wnd, WM_MC_FRAME, true);
}
D2D1_POINT_2F CloseCenter(int i, float sc) { D2D1_RECT_F r = DeskThumbRect(i, sc); return { r.left + 3, r.top + 3 }; }
bool OverClose(int i, D2D1_POINT_2F d, float sc) {
    D2D1_POINT_2F c = CloseCenter(i, sc);
    return (d.x - c.x) * (d.x - c.x) + (d.y - c.y) * (d.y - c.y) <= 13 * 13;
}
int HitDesk(D2D1_POINT_2F d, float sc) {  // barra aberta: miniatura (com o nome embaixo) ou o X dela
    for (int i = 0; i < (int)g_desks.size(); i++) {
        D2D1_RECT_F r = DeskThumbRect(i, sc);
        if ((d.x >= r.left - 12 && d.x < r.right && d.y >= r.top - 12 && d.y < r.bottom + 30) || OverClose(i, d, sc)) return i;
    }
    return -1;
}

void PlaceX();

// Mission Control is a full-width frosted strip, not a Liquid Glass lens.
void SpacesMaterial(ID2D1DeviceContext* dc,ID2D1SolidColorBrush* br,float wd,float bh,float bar,float reveal,float dim){
    const auto& st=backdrop::Current();
    const bool dark=ui::Dark(), tahoe=liquid::On()&&!liquid::Golden();
    auto r=D2D1::RectF(0,0,wd,bh);
    dc->PushAxisAlignedClip(r,D2D1_ANTIALIAS_MODE_ALIASED);
    bool blurred=false;
    ID2D1Effect *wall=nullptr,*blur=nullptr;
    if(g_wall&&!st.reduce){
        if(SUCCEEDED(dc->CreateEffect(CLSID_D2D12DAffineTransform,&wall))&&
           SUCCEEDED(dc->CreateEffect(CLSID_D2D1GaussianBlur,&blur))){
            auto z=g_wall->GetSize();
            float hd=H()/Sc(),k=std::max(wd/z.width,hd/z.height);
            wall->SetInput(0,g_wall);
            wall->SetValue(D2D1_2DAFFINETRANSFORM_PROP_TRANSFORM_MATRIX,D2D1::Matrix3x2F::Scale(k,k)*D2D1::Matrix3x2F::Translation((wd-z.width*k)/2,(hd-z.height*k)/2));
            blur->SetInputEffect(0,wall);
            blur->SetValue(D2D1_GAUSSIANBLUR_PROP_STANDARD_DEVIATION,48.f);
            blur->SetValue(D2D1_GAUSSIANBLUR_PROP_BORDER_MODE,D2D1_BORDER_MODE_HARD);
            dc->DrawImage(blur,D2D1::Point2F(0,0),r);
            blurred=true;
        }
    }
    br->SetColor(dark?D2D1::ColorF(.12f,.13f,.15f,blurred?.42f:.97f):D2D1::ColorF(.84f,.87f,.90f,blurred?.48f:.97f));
    dc->FillRectangle(r,br);
    dc->PopAxisAlignedClip();
    if(tahoe&&reveal>.001f){
        // The screenshot establishes a soft strip shadow. A separate,
        // restrained wallpaper-only diffusion is provisional: ramp it with
        // expansion instead of blurring the entire Mission Control workspace.
        float expansion=std::clamp((bar-.5f)*2.f,0.f,1.f);
        if(blurred&&expansion>.001f){
            D2D1_MATRIX_3X2_F tr{};dc->GetTransform(&tr);
            float edge=bh+tr._32, depth=72.f;
            auto band=D2D1::RectF(0,edge,wd,edge+depth);
            dc->SetTransform(D2D1::Matrix3x2F::Identity());
            D2D1_GRADIENT_STOP stops[]={{0,D2D1::ColorF(1,1,1,.26f*expansion*reveal)},{.45f,D2D1::ColorF(1,1,1,.12f*expansion*reveal)},{1,D2D1::ColorF(1,1,1,0)}};
            ID2D1GradientStopCollection* gs=nullptr;ID2D1LinearGradientBrush* fade=nullptr;
            if(SUCCEEDED(dc->CreateGradientStopCollection(stops,3,&gs))&&
               SUCCEEDED(dc->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties({0,edge},{0,edge+depth}),gs,&fade))){
                dc->PushLayer(D2D1::LayerParameters1(band,nullptr,D2D1_ANTIALIAS_MODE_PER_PRIMITIVE,D2D1::IdentityMatrix(),1.f,fade),nullptr);
                dc->DrawImage(blur,{0,edge},band);
                br->SetColor(D2D1::ColorF(0,0,0,.22f*dim));dc->FillRectangle(band,br);
                dc->PopLayer();
            }
            if(fade)fade->Release();if(gs)gs->Release();
            dc->SetTransform(tr);
        }
        // Full-width, soft downward shadow; follows the moving strip.
        const float depth=22.f+10.f*bar;
        const float a=(dark?.29f:.21f)*reveal;
        D2D1_GRADIENT_STOP stops[]={{0,D2D1::ColorF(0,0,0,a)},{.20f,D2D1::ColorF(0,0,0,a*.64f)},{.55f,D2D1::ColorF(0,0,0,a*.18f)},{1,D2D1::ColorF(0,0,0,0)}};
        ID2D1GradientStopCollection* gs=nullptr;ID2D1LinearGradientBrush* shadow=nullptr;
        if(SUCCEEDED(dc->CreateGradientStopCollection(stops,4,&gs))&&
           SUCCEEDED(dc->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties({0,bh},{0,bh+depth}),gs,&shadow)))
            dc->FillRectangle(D2D1::RectF(0,bh,wd,bh+depth),shadow);
        if(shadow)shadow->Release();if(gs)gs->Release();
    }
    if(blur)blur->Release();if(wall)wall->Release();
}
void Paint() {
    if (!g_wnd || !g_open) return;
    float sc = Sc();
    auto* dc = ui::GpuBegin(g_s, (int)W(), (int)H(), sc);
    if (!dc) return;
    float Wd = W() / sc, Hd = H() / sc;
    // fundo: o papel de parede, escurecendo um pouco (no fechar, clareia de volta)
    float dim = g_closing ? 1 - Progress() : anim::EaseOut((float)((anim::Now() - g_openAt) / ANIM_MS));
    if (g_comp) dim = 1;
    float mcSlideT = McSlideProgress();
    bool mcSliding = g_mcSlideDir != 0 && mcSlideT < 1.f && !g_closing;
    float mcSlideE = mcSliding ? anim::EaseOut(mcSlideT) : 1.f;
    float mcDxIn = mcSliding ? g_mcSlideDir * Wd * (mcSlideE - 1.f) : 0.f;
    float mcDxOut = mcSliding ? g_mcSlideDir * Wd * mcSlideE : 0.f;
    if (mcSlideT >= 1.f && g_mcSlideDir != 0) {
        if (g_mcSlideOut) { g_mcSlideOut->Release(); g_mcSlideOut = nullptr; }
        g_mcSlideDir = 0;
    }
    if (g_comp) {
    } else if (g_wall) {
        auto s = g_wall->GetSize();
        float k = std::max(Wd / s.width, Hd / s.height);
        D2D1_RECT_F wr{ (Wd - s.width * k) / 2 + mcDxIn, (Hd - s.height * k) / 2, (Wd + s.width * k) / 2 + mcDxIn, (Hd + s.height * k) / 2 };
        dc->DrawBitmap(g_wall, wr, 1, D2D1_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC);
    } else dc->Clear(D2D1::ColorF(0.08f, 0.12f, 0.28f, 1));
    ID2D1SolidColorBrush* br = nullptr;
    if(FAILED(dc->CreateSolidColorBrush(D2D1::ColorF(0, 0, 0, (liquid::Leopard() ? 0.45f : 0.22f) * dim), &br))||!br){ui::GpuEnd(g_s);return;}  // Leopard: escurece mais (cinza, sem desfoque)
    if (!g_comp) dc->FillRectangle(D2D1::RectF(0, 0, Wd, Hd), br);
    if (mcSliding && g_mcSlideOut) {
        float bhTop = Bar() ? BarHeightPx(BarNow()) / sc : 0.f;
        dc->DrawBitmap(g_mcSlideOut, D2D1::RectF(mcDxOut, bhTop, mcDxOut + Wd, Hd), 1, D2D1_INTERPOLATION_MODE_LINEAR);
    }

    if (!Bar()) {  // Exposé do app: o nome do app no alto, no lugar da faixa de Mesas
        D2D1_LAYER_PARAMETERS lpa = D2D1::LayerParameters(D2D1::InfiniteRect(), nullptr, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE, D2D1::IdentityMatrix(), dim);
        ID2D1Layer* la = nullptr; dc->CreateLayer(nullptr, &la);
        dc->PushLayer(lpa, la);
        br->SetColor(D2D1::ColorF(1, 1, 1, 0.92f));
        if (!g_appId.empty()) dc->DrawTextW(g_appName.c_str(), (UINT32)g_appName.size(), g_tfDesk, D2D1::RectF(0, 18, Wd, 50), br);
        dc->PopLayer(); if(la)la->Release();
        goto windows;
    }
    {
    // barra de Mesas
    float bar = BarNow();
    float bh = BarHeightPx(bar) / sc;
    if(liquid::On()){
        float reveal=g_closing?1-Progress():anim::EaseOut(std::clamp((float)((anim::Now()-g_openAt)/ANIM_MS),0.f,1.f));
        float dy=-(bh+2)*(1-reveal);
        dc->SetTransform(D2D1::Matrix3x2F::Translation(0,dy));
        SpacesMaterial(dc,br,Wd,bh,bar,reveal,dim);
        dc->SetTransform(D2D1::Matrix3x2F::Identity());
    }
    else{
        br->SetColor(D2D1::ColorF(0, 0, 0, (0.10f + 0.12f * bar) * dim));
        dc->FillRectangle(D2D1::RectF(0, 0, Wd, bh), br);
    }
    if(liquid::On())dc->SetTransform(D2D1::Matrix3x2F::Translation(0,-(bh+2)*(1-(g_closing?1-Progress():anim::EaseOut(std::clamp((float)((anim::Now()-g_openAt)/ANIM_MS),0.f,1.f))))));
    D2D1_LAYER_PARAMETERS lp = D2D1::LayerParameters(D2D1::InfiniteRect(), nullptr, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE, D2D1::IdentityMatrix(), dim);
    ID2D1Layer* layer = nullptr;
    dc->CreateLayer(nullptr, &layer);
    dc->PushLayer(lp, layer);
    const bool lightStrip=liquid::On()&&!ui::Dark();
    const auto stripInk=[&](float a){return lightStrip?D2D1::ColorF(.12f,.14f,.17f,a):D2D1::ColorF(1,1,1,a);};
    if (bar < 0.5f) {
        float a = 1 - bar * 2;
        for (int i = 0; i < (int)g_desks.size(); i++) {
            D2D1_RECT_F r = DeskLabelRect(i, sc);
            if (i == g_cur) { br->SetColor(stripInk(0.16f * a)); dc->FillRoundedRectangle(D2D1::RoundedRect(r, 7, 7), br); }
            br->SetColor(stripInk(.92f*a));
            dc->DrawTextW(g_desks[i].name.c_str(), (UINT32)g_desks[i].name.size(), g_tfDesk, r, br);
        }
    } else {
        float stripAlpha = bar * 2 - 1;
        if (!g_deskWall) {
            std::lock_guard<std::mutex> lk(g_deskMx);
            if (g_deskReady && !g_deskPx.empty()) { g_deskWall = ui::Bitmap(ui::Gpu(), g_deskW, g_deskH, g_deskPx); g_deskPx.clear(); g_deskPx.shrink_to_fit(); }
        }
        if (g_removingDesk.active) {
            float rt = anim::reduceMotion ? 1.f : std::clamp((float)((anim::Now() - g_removingDesk.at) / STRIP_ANIM_MS), 0.f, 1.f);
            if (rt >= 1.f) {
                g_removingDesk.active = false;
            } else {
                float re = anim::EaseOut(rt);
                D2D1_RECT_F rr = Lerp(g_removingDesk.from, g_removingDesk.to, re);
                float ra = stripAlpha * (1.f - re);
                ID2D1Bitmap* rbmp = g_removingDesk.wall ? g_removingDesk.wall : (g_deskWall ? g_deskWall : g_wall);
                if (rbmp && rr.right > rr.left + 1.f && rr.bottom > rr.top + 1.f) {
                    dc->DrawBitmap(rbmp, rr, ra, D2D1_INTERPOLATION_MODE_LINEAR);
                }
            }
        }
        auto drawDesk = [&](int i) {
            float a = stripAlpha * (i == g_insertIndex ? InsertProgress() : 1.f);
            D2D1_RECT_F r = DeskThumbRect(i, sc);
            ID2D1Bitmap* deskBmp = DeskWallBitmap(g_desks[i].wallPath);
            if (!deskBmp) {
                br->SetColor(D2D1::ColorF(0.18f, 0.18f, 0.20f, 0.85f * a));
                dc->FillRoundedRectangle(D2D1::RoundedRect(r, 6, 6), br);
            }
            if (deskBmp) {
                ID2D1RoundedRectangleGeometry* rg = nullptr;
                ID2D1Factory* f = nullptr; dc->GetFactory(&f);
                if (f) f->CreateRoundedRectangleGeometry(D2D1::RoundedRect(r, 6, 6), &rg);
                ID2D1Layer* l2 = nullptr; dc->CreateLayer(nullptr, &l2);
                if (rg && l2) {
                    dc->PushLayer(D2D1::LayerParameters(D2D1::InfiniteRect(), rg, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE, D2D1::IdentityMatrix(), a), l2);
                    dc->DrawBitmap(deskBmp, r, 1, D2D1_INTERPOLATION_MODE_LINEAR);
                    dc->PopLayer();
                } else {
                    dc->DrawBitmap(deskBmp, r, a, D2D1_INTERPOLATION_MODE_LINEAR);
                }
                if (l2) l2->Release(); if (rg) rg->Release(); if (f) f->Release();
            }
            if (i != g_cur) {
                for (auto it = g_otherMinis.rbegin(); it != g_otherMinis.rend(); ++it) {
                    auto& x = *it; if (x.desk != i) continue;
                    RECT clip{}; if (!IntersectRect(&clip, &x.frame, &g_mon)) continue;
                    float kx = (r.right - r.left) / W(), ky = (r.bottom - r.top) / H();
                    auto card = D2D1::RectF(r.left + (clip.left - g_mon.left) * kx, r.top + (clip.top - g_mon.top) * ky,
                        r.left + (clip.right - g_mon.left) * kx, r.top + (clip.bottom - g_mon.top) * ky);
                    if (x.cached) {
                        auto z = x.cached->GetSize();
                        float fw = float(x.frame.right - x.frame.left), fh = float(x.frame.bottom - x.frame.top);
                        auto source = D2D1::RectF((clip.left - x.frame.left) * z.width / fw, (clip.top - x.frame.top) * z.height / fh,
                            (clip.right - x.frame.left) * z.width / fw, (clip.bottom - x.frame.top) * z.height / fh);
                        dc->DrawBitmap(x.cached, card, a, D2D1_INTERPOLATION_MODE_LINEAR, source);
                    } else {
                        br->SetColor(D2D1::ColorF(.12f, .13f, .16f, .9f * a));
                        dc->FillRoundedRectangle(D2D1::RoundedRect(card, 4, 4), br);
                        br->SetColor(D2D1::ColorF(.75f, .76f, .79f, .9f * a));
                        dc->DrawRoundedRectangle(D2D1::RoundedRect(card, 4, 4), br, 1);
                        if (card.right - card.left > 28 && card.bottom - card.top > 16) {
                            br->SetColor(D2D1::ColorF(1, 1, 1, .94f * a));
                            dc->DrawTextW(x.label.c_str(), (UINT32)x.label.size(), g_tfDesk, card, br, D2D1_DRAW_TEXT_OPTIONS_CLIP);
                        }
                    }
                }
            }
            if (i == g_cur && !(g_deskDragging && i == g_deskDrag)) {
                br->SetColor(D2D1::ColorF(0.23f, 0.55f, 1, a));
                dc->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(r.left - 2.5f, r.top - 2.5f, r.right + 2.5f, r.bottom + 2.5f), 8, 8), br, liquid::On() && !liquid::Golden() ? 2.f : 3.f);
            }
            br->SetColor(stripInk(.92f * a));
            dc->DrawTextW(g_desks[i].name.c_str(), (UINT32)g_desks[i].name.size(), g_tfDesk, D2D1::RectF(r.left - 20, r.bottom + 6, r.right + 20, r.bottom + 30), br);
        };
        for (int i = 0; i < (int)g_desks.size(); i++) if (!(g_deskDragging && i == g_deskDrag)) drawDesk(i);
        if (g_deskDragging && g_deskDrag >= 0 && g_deskDrag < (int)g_desks.size()) drawDesk(g_deskDrag);
        float a = stripAlpha;
        // Light circular X close badge on hover (macOS style)
        if (!g_deskDragging && g_hoverDesk >= 0 && g_hoverDesk < (int)g_desks.size() && g_desks.size() > 1 && !g_closing) {
            D2D1_POINT_2F c = CloseCenter(g_hoverDesk, sc);
            br->SetColor(D2D1::ColorF(0, 0, 0, 0.18f * a));
            dc->FillEllipse(D2D1::Ellipse({ c.x, c.y + 0.8f }, 10.5f, 10.5f), br);
            br->SetColor(g_hoverX ? D2D1::ColorF(0.82f, 0.82f, 0.84f, a) : D2D1::ColorF(0.92f, 0.92f, 0.94f, 0.96f * a));
            dc->FillEllipse(D2D1::Ellipse(c, 10, 10), br);
            br->SetColor(D2D1::ColorF(0, 0, 0, 0.12f * a));
            dc->DrawEllipse(D2D1::Ellipse(c, 9.6f, 9.6f), br, 0.9f);
            br->SetColor(D2D1::ColorF(0.24f, 0.24f, 0.26f, a));
            float k = 3.5f;
            dc->DrawLine({ c.x - k, c.y - k }, { c.x + k, c.y + k }, br, 1.7f);
            dc->DrawLine({ c.x - k, c.y + k }, { c.x + k, c.y - k }, br, 1.7f);
        }
    }
    D2D1_RECT_F pr = PlusRect(sc);  // bare "+" over peeking wallpaper card (no circle behind +)
    float px = (pr.left + pr.right) / 2, py = (pr.top + pr.bottom) / 2 + bar * 50;
    if(liquid::On()&&!liquid::Golden()&&bar>0.5f&&!g_closing) {
        const float reveal=AddPreviewAmount();
        if(reveal>0.001f){
            const float tw=DeskWidth((int)g_desks.size()+1,sc),th=tw*H()/W();
            const float x=Wd-tw*.52f*reveal;
            const D2D1_RECT_F ghost{x,26.f,x+tw,26.f+th};
            std::wstring defWall=shell::Setting(L"default_new_space_wallpaper",L"");
            ID2D1Bitmap* bmp=DeskWallBitmap(defWall);
            ID2D1RoundedRectangleGeometry* geo=nullptr;
            ID2D1Factory* factory=nullptr;dc->GetFactory(&factory);
            if(factory)factory->CreateRoundedRectangleGeometry(D2D1::RoundedRect(ghost,6,6),&geo);
            if(geo&&bmp){
                dc->PushLayer(D2D1::LayerParameters(D2D1::InfiniteRect(),geo,D2D1_ANTIALIAS_MODE_PER_PRIMITIVE,D2D1::IdentityMatrix(),reveal),nullptr);
                dc->DrawBitmap(bmp,ghost,1,D2D1_INTERPOLATION_MODE_LINEAR);
                dc->PopLayer();
            }else{
                br->SetColor(D2D1::ColorF(.35f,.38f,.42f,.6f*reveal));
                dc->FillRoundedRectangle(D2D1::RoundedRect(ghost,6,6),br);
            }
            if(geo)geo->Release();if(factory)factory->Release();
        }
    }
    if (bar > 0.01f && !liquid::On()) {
        auto button=D2D1::RectF(px-22,py-22,px+22,py+22);
        br->SetColor(D2D1::ColorF(1,1,1,.14f*bar));dc->FillRoundedRectangle(D2D1::RoundedRect(button,8,8),br);
    }
    br->SetColor(stripInk(.90f));
    dc->DrawLine({ px - 9, py }, { px + 9, py }, br, 2);
    dc->DrawLine({ px, py - 9 }, { px, py + 9 }, br, 2);
    dc->PopLayer();
    if(layer)layer->Release();
    dc->SetTransform(D2D1::Matrix3x2F::Identity());
    }
windows:

    // janela sob o mouse: contorno azul e o título embaixo
    if (g_hover >= 0 && g_hover < (int)g_wins.size() && !g_closing && !g_compAnim) {
        D2D1_RECT_F c = Current(g_wins[g_hover]);
        D2D1_RECT_F d = { c.left / sc, c.top / sc, c.right / sc, c.bottom / sc };
        if (liquid::Leopard()) {  // Leopard: a janela clareia um pouco e o título vem numa pílula escura no meio dela
            br->SetColor(D2D1::ColorF(1, 1, 1, 0.10f));
            dc->FillRectangle(d, br);
            std::wstring t2 = g_wins[g_hover].title;
            float tw = std::min(ui::TextWidth(g_tfTitle, t2) + 30, d.right - d.left + 60), cx = (d.left + d.right) / 2, cy = (d.top + d.bottom) / 2;
            D2D1_RECT_F tr = { cx - tw / 2, cy - 13, cx + tw / 2, cy + 13 };
            br->SetColor(D2D1::ColorF(0, 0, 0, 0.70f));
            dc->FillRoundedRectangle(D2D1::RoundedRect(tr, 13, 13), br);
            br->SetColor(D2D1::ColorF(1, 1, 1, 0.95f));
            dc->DrawTextW(t2.c_str(), (UINT32)t2.size(), g_tfTitle, D2D1::RectF(tr.left + 15, tr.top, tr.right - 15, tr.bottom), br);
            goto hoverDone;
        }
        br->SetColor(D2D1::ColorF(0.04f, 0.52f, 1, 1));
        dc->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(d.left - 3, d.top - 3, d.right + 3, d.bottom + 3), 10, 10), br, 3.5f);
        std::wstring t2 = g_wins[g_hover].title;
        float tw = std::min(ui::TextWidth(g_tfTitle, t2) + 24, d.right - d.left + 80);
        float cx = (d.left + d.right) / 2;
        float badgeOffset=TahoeBadges()?23.f:10.f;
        D2D1_RECT_F tr = { cx - tw / 2, d.bottom + badgeOffset, cx + tw / 2, d.bottom + badgeOffset+26.f };
        if (tr.bottom > Hd - (dock::Posicao() == 0 ? dock::ReservedHeight() : 0) / sc) { tr.top = d.bottom - 34; tr.bottom = d.bottom - 8; }
        br->SetColor(D2D1::ColorF(0.12f, 0.12f, 0.13f, 0.82f));
        dc->FillRoundedRectangle(D2D1::RoundedRect(tr, 8, 8), br);
        br->SetColor(D2D1::ColorF(1, 1, 1, 0.95f));
        dc->DrawTextW(t2.c_str(), (UINT32)t2.size(), g_tfTitle, D2D1::RectF(tr.left + 12, tr.top, tr.right - 12, tr.bottom), br);
    }
hoverDone:
    br->Release();
    ui::GpuEnd(g_s);
    UpdateThumbs();
    PlaceAppBadges();
    PlaceX();
}

int HitWindow(D2D1_POINT_2F px) {
    for (int i = (int)g_wins.size() - 1; i >= 0; i--) {  // a de cima primeiro
        D2D1_RECT_F c = Current(g_wins[i]);
        if (px.x >= c.left && px.x < c.right && px.y >= c.top && px.y < c.bottom) return i;
    }
    return -1;
}

// ---- compositor
// papel de parede das miniaturas das Mesas: lido numa thread, guardado entre aberturas (só relê se mudou)
std::wstring g_deskKey;
void LoadDeskWall(const std::wstring& path) {
    WIN32_FILE_ATTRIBUTE_DATA fa{};
    std::wstring key = path;
    if (!path.empty() && GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &fa)) key += L"|" + std::to_wstring(fa.ftLastWriteTime.dwLowDateTime);
    if (key == g_deskKey && (g_deskWall || g_deskReady)) return;  // já pronto (ou chegando)
    g_deskKey = key;
    if (g_deskWall) { g_deskWall->Release(); g_deskWall = nullptr; }
    std::lock_guard<std::mutex> lk(g_deskMx);
    g_deskReady = false; g_deskPx.clear();
    int gen = ++g_deskGen;
    std::wstring wp = path;
    std::thread([wp, gen] {
        CoInitializeEx(nullptr, COINIT_MULTITHREADED);  // WIC
        UINT ww = 0, wh = 0; std::vector<BYTE> px;
        bool ok = !wp.empty() && ui::LoadPng(wp, ww, wh, px);
        CoUninitialize();
        // só as miniaturas das Mesas (~200 px de largura) usam: o papel de parede inteiro (4096x2160 = 34 MB) ficava na
        // memória desde a partida até a primeira vez que o Mission Control abria, e depois como bitmap da GPU do mesmo tamanho
        if (ok) { SetThreadPriority(GetCurrentThread(), THREAD_MODE_BACKGROUND_BEGIN); ui::Downscale(ww, wh, px, 1024); px.shrink_to_fit(); }
        std::lock_guard<std::mutex> lk2(g_deskMx);
        if (gen != g_deskGen) return;
        if (ok) { g_deskPx = std::move(px); g_deskW = ww; g_deskH = wh; }
        g_deskReady = true;
    }).detach();
}

bool CompInit() {
    if (g_ct) return true;
    g_cd = ui::Comp();
    if (!g_cd || FAILED(g_cd->CreateTargetForHwnd(g_wnd, FALSE, &g_ct))) { Log(L"mission control: sem compositor"); return false; }
    g_cd->CreateVisual(&g_croot); g_cd->CreateVisual(&g_cblack); g_cd->CreateVisual(&g_cwall); g_cd->CreateVisual(&g_cwins);
    g_cd->CreateEffectGroup(&g_wallFx); g_cd->CreateEffectGroup(&g_barFx);
    g_cd->CreateScaleTransform(&g_blackSc);
    if (!g_croot || !g_cblack || !g_cwall || !g_cwins || !g_wallFx || !g_barFx || !g_blackSc) return false;
    if (IDCompositionSurface* b = ui::CompSurface(1, 1, [](ID2D1DeviceContext* dc) { dc->Clear(D2D1::ColorF(0, 0, 0, 1)); })) {
        g_cblack->SetContent(b); b->Release();
    }
    g_cblack->SetTransform(g_blackSc);
    g_cwall->SetEffect(g_wallFx);
    g_croot->SetBitmapInterpolationMode(DCOMPOSITION_BITMAP_INTERPOLATION_MODE_LINEAR);
    g_croot->AddVisual(g_cblack, FALSE, nullptr);
    g_croot->AddVisual(g_cwall, TRUE, g_cblack);
    g_croot->AddVisual(g_cwins, TRUE, g_cwall);
    g_ct->SetRoot(g_croot);
    return true;
}

// pixels do papel de parede lidos numa thread pelo Warm (o LoadPng na interface parou o Shell 15 e 21 s com o disco
// ocupado; pilhas de 22/11/2026 20:02 e 20:11, issue #32). O CompWall usa e solta.
std::mutex g_wcMx; std::wstring g_wcPath; UINT g_wcW, g_wcH; std::vector<BYTE> g_wcPx;

// papel de parede (cobrindo a tela) numa superfície parada: desenhado uma vez por papel e tamanho
void CompWall(const std::wstring& path) {
    g_blackSc->SetScaleX(W()); g_blackSc->SetScaleY(H());
    std::wstring key = path + L"|" + std::to_wstring((int)W()) + L"x" + std::to_wstring((int)H());
    if (g_wallSurf && key == g_wallKey) return;
    if (g_wallSurf) { g_wallSurf->Release(); g_wallSurf = nullptr; }
    g_wallSurf = ui::CompSurface((int)W(), (int)H(), [&](ID2D1DeviceContext* dc) {
        ID2D1Bitmap* wall = nullptr;
        UINT ww = 0, wh = 0; std::vector<BYTE> px;
        {
            std::lock_guard<std::mutex> lk(g_wcMx);
            if (g_wcPath == path && !g_wcPx.empty()) { wall = ui::Bitmap(dc, g_wcW, g_wcH, g_wcPx); g_wcPx.clear(); g_wcPx.shrink_to_fit(); g_wcPath.clear(); }
        }
        if (!wall && !path.empty() && ui::LoadPng(path, ww, wh, px)) wall = ui::Bitmap(dc, ww, wh, px);
        if (wall) {
            auto s = wall->GetSize();
            float k = std::max(W() / s.width, H() / s.height);
            dc->DrawBitmap(wall, D2D1::RectF((W() - s.width * k) / 2, (H() - s.height * k) / 2, (W() + s.width * k) / 2, (H() + s.height * k) / 2), 1,
                           D2D1_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC);
            wall->Release();
        } else dc->Clear(D2D1::ColorF(0.08f, 0.12f, 0.28f, 1));
    });
    g_wallKey = key;
    g_cwall->SetContent(g_wallSurf);
}

void FreeSnap(Win& w) {
    if (w.sv) { w.sv->Release(); w.sv = nullptr; }
    if (w.ss) { w.ss->Release(); w.ss = nullptr; }
    if (w.snap) { w.snap->Release(); w.snap = nullptr; }
}

bool AttachSnap(Win& w, IDCompositionSurface* surf, UINT sw, UINT sh);
bool SnapWin(Win& w) {
    std::vector<BYTE> px; UINT sw = 0, sh = 0;
    UINT dpi = GetDpiForWindow(w.h); if (!dpi) dpi = 96;
    float corner = IsZoomed(w.h) ? 0.f : 8.f * dpi / 96;
    if (!foto::Window(w.h, w.src, corner, px, sw, sh)) return false;
    IDCompositionSurface* surf = ui::CompSurface((int)sw, (int)sh, [&](ID2D1DeviceContext* dc) {
        if (ID2D1Bitmap* b = ui::Bitmap(dc, sw, sh, px)) { dc->DrawBitmap(b, D2D1::RectF(0, 0, (float)sw, (float)sh)); b->Release(); }
    });
    return AttachSnap(w, surf, sw, sh);
}

// a foto (superfície pronta) entra no visual da janela
bool AttachSnap(Win& w, IDCompositionSurface* surf, UINT sw, UINT sh) {
    if (!surf) return false;
    if (w.snap) w.snap->Release();
    w.snap = surf; w.sw = sw; w.sh = sh;
    if (!w.sv && FAILED(g_cd->CreateVisual(&w.sv))) return false;
    if (!w.ss && FAILED(g_cd->CreateScaleTransform(&w.ss))) return false;
    w.sv->SetContent(w.snap);
    w.ss->SetCenterX(0.f); w.ss->SetCenterY(0.f);
    w.sv->SetTransform(w.ss);
    return true;
}

bool SnapAll() {
    if(g_wins.empty())return true; // never start an empty capture session
    double t0 = anim::Now();
    // todas de uma vez pela placa de vídeo; a que falhar, pela CPU
    std::vector<HWND> hs; std::vector<RECT> srcs;
    for (auto& w : g_wins) { hs.push_back(w.h); srcs.push_back(w.src); }
    if (!g_live) { g_live = foto::Start(hs, srcs); g_liveHs = hs; }
    auto got = foto::Grab(g_live);
    std::vector<foto::Gpu> gpu(g_wins.size());  // na ordem de agora (a escolhida pode ter ido para cima)
    for (size_t k = 0; k < got.size() && k < g_liveHs.size(); k++) {
        auto it = std::find(hs.begin(), hs.end(), g_liveHs[k]);
        if (it != hs.end()) gpu[it - hs.begin()] = got[k];
        else if (got[k].surf) got[k].surf->Release();
    }
    int byGpu = 0;
    for (size_t i = 0; i < g_wins.size(); i++) {
        Win& w = g_wins[i];
        if (i < gpu.size() && gpu[i].surf) {
            if (AttachSnap(w, gpu[i].surf, gpu[i].w, gpu[i].h)) { byGpu++; continue; }
        }
        if (!SnapWin(w)) {
            for (size_t k = i + 1; k < gpu.size(); k++) if (gpu[k].surf) gpu[k].surf->Release();
            Log(L"mission control: sem foto de \"%ls\"; quadro a quadro", w.title.c_str());
            return false;
        }
    }
    Log(L"mission control: %zu fotos (%d pela GPU) em %.1f ms", g_wins.size(), byGpu, anim::Now() - t0);
    return true;
}

// as fotos andam de `from` a `to` pela mola (o mesmo caminho do Current()); fundo e barra junto
void CompAnimate() {
    const int K = 32;
    float D = g_durMs / 1000.f;
    std::vector<float> p(K);
    for (int k = 0; k < K; k++) p[k] = std::min(1.f, Curve(D * k / (K - 1)));
    p[K - 1] = 1;
    g_cwins->RemoveAllVisuals();
    IDCompositionVisual* prev = nullptr;  // cada uma acima da anterior (g_wins vai de baixo para cima)
    for (auto& w : g_wins) {
        if (!w.sv || !w.sw || !w.sh) continue;
        std::vector<float> ox(K), oy(K), sx(K), sy(K);
        for (int k = 0; k < K; k++) {
            D2D1_RECT_F r = Lerp(w.from, w.to, p[k]);
            ox[k] = r.left; oy[k] = r.top; sx[k] = (r.right - r.left) / w.sw; sy[k] = (r.bottom - r.top) / w.sh;
        }
        if (auto* a = ui::CompCurve(ox, D)) { w.sv->SetOffsetX(a); a->Release(); }
        if (auto* a = ui::CompCurve(oy, D)) { w.sv->SetOffsetY(a); a->Release(); }
        if (auto* a = ui::CompCurve(sx, D)) { w.ss->SetScaleX(a); a->Release(); }
        if (auto* a = ui::CompCurve(sy, D)) { w.ss->SetScaleY(a); a->Release(); }
        g_cwins->AddVisual(w.sv, TRUE, prev);
        prev = w.sv;
    }
    // escurecer do fundo e a barra: abrindo, em 300 ms (ease-out); fechando, junto com a mola
    float Dd = g_closing ? D : ANIM_MS / 1000.f;
    std::vector<float> wall(K), bar(K);
    for (int k = 0; k < K; k++) {
        float dim = g_closing ? 1 - p[k] : anim::EaseOut((float)k / (K - 1));
        wall[k] = 1 - 0.22f * dim; bar[k] = dim;
    }
    if (auto* a = ui::CompCurve(wall, Dd)) { g_wallFx->SetOpacity(a); a->Release(); }
    if (auto* a = ui::CompCurve(bar, Dd)) { g_barFx->SetOpacity(a); a->Release(); }
    g_compAnim = true;
    g_cd->Commit();
    SetTimer(g_wnd, T_COMP, (UINT)g_durMs + 20, nullptr);
}

// a barra mexeu no meio da abertura: as miniaturas vivas (quadro a quadro) seguem de onde as fotos estão
void CompStop() {
    if (!g_compAnim) return;
    KillTimer(g_wnd, T_COMP);
    g_compAnim = false;
    g_wallFx->SetOpacity(0.78f); g_barFx->SetOpacity(1.f);
    g_cwins->RemoveAllVisuals();
    g_cd->Commit();
}

// as fotos assentaram: as miniaturas vivas entram no mesmo lugar e as fotos saem
void CompSettle() {
    KillTimer(g_wnd, T_COMP);
    if (!g_compAnim) return;
    g_compAnim = false;
    g_animAt = anim::Now() - g_durMs - 100;  // Progress() = 1
    g_wallFx->SetOpacity(0.78f); g_barFx->SetOpacity(1.f);
    Paint();          // miniaturas vivas visíveis (e o contorno, se o mouse estiver em cima)
    DwmFlush();
    g_cwins->RemoveAllVisuals();
    g_cd->Commit();
}

void Close(HWND pick) {
    if (!g_open || g_closing) return;
    g_closing = true;
    g_pick = pick;
    g_hover = -1;
    for (auto& w : g_wins) { w.from = Current(w); w.to = FrameF(w); }
    // a escolhida volta por cima das outras
    if (pick)
        for (size_t i = 0; i < g_wins.size(); i++)
            if (g_wins[i].h == pick && i + 1 < g_wins.size()) {
                Win w = g_wins[i];
                DwmUnregisterThumbnail(w.th);
                DwmRegisterThumbnail(g_wnd, w.h, &w.th);
                g_wins.erase(g_wins.begin() + i);
                g_wins.push_back(w);
                break;
            }
    g_barFrom = BarNow(); g_barTo = 0;
    g_animAt = anim::Now();
    if (liquid::On()) g_durMs = 260;  // Tahoe: sair em ~0,28 s
    if (g_comp) {
        bool ok = g_compAnim || SnapAll();  // abrindo ainda: as fotos de agora servem
        if (ok) {
            ui::FrameClock(g_wnd, WM_MC_FRAME, false);
            CompAnimate();
            Paint();      // esconde as miniaturas vivas (as fotos já estão no lugar delas)
            return;
        }
        g_comp = false; g_compAnim = false;   // sem foto: o jeito antigo
        g_cwins->RemoveAllVisuals(); g_wallFx->SetOpacity(0.78f); g_barFx->SetOpacity(1.f); g_cd->Commit();
        if (!g_wall) {  // o fundo agora é desenhado pelo Paint
            wchar_t path[MAX_PATH] = {}; SystemParametersInfoW(SPI_GETDESKWALLPAPER, MAX_PATH, path, 0);
            UINT ww = 0, wh = 0; std::vector<BYTE> px;
            if (path[0] && ui::LoadPng(path, ww, wh, px)) g_wall = ui::Bitmap(ui::Gpu(), ww, wh, px);
        }
    }
    ui::FrameClock(g_wnd, WM_MC_FRAME, true);
}

void Finish() {
    ClearAppBadges();
    ClearOtherMinis();
    ui::FrameClock(g_wnd, WM_MC_FRAME, false);
    KillTimer(g_wnd, T_COMP);
    g_compAnim = false;
    if (g_live) { foto::Stop(g_live); g_live = nullptr; g_liveHs.clear(); }
    for (auto& w : g_wins) { if (w.th) DwmUnregisterThumbnail(w.th); if (w.mini) DwmUnregisterThumbnail(w.mini); FreeSnap(w); }
    g_wins.clear();
    for (auto& f : g_fly) DwmUnregisterThumbnail(f.th);
    g_fly.clear();
    g_drag = -1; g_dragging = false; g_dropDesk = -1;
    g_deskDrag = -1; g_deskDragging = false; g_deskDropIdx = -1;
    g_stripAnimAt = 0; g_removingDesk = {};
    if (g_mcSlideOut) { g_mcSlideOut->Release(); g_mcSlideOut = nullptr; }
    g_mcSlideDir = 0; g_mcSlideAt = 0;
    ClearWallCache();
    g_open = g_closing = false; g_insertIndex=-1;
    ShowWindow(g_wnd, SW_HIDE);
    if (g_xWnd) ShowWindow(g_xWnd, SW_HIDE);
    g_xFor = nullptr; g_xHot = false;
    if (g_cd && g_cwins) { g_cwins->RemoveAllVisuals(); g_wallFx->SetOpacity(1.f); g_barFx->SetOpacity(1.f); g_cd->Commit(); }
    if (g_pick) {
        shell::TrazPraFrente(g_pick);
        g_pick = nullptr;
    }
    if (g_wall) { g_wall->Release(); g_wall = nullptr; }
}

D2D1_POINT_2F Px(LPARAM l) { return { (float)(short)LOWORD(l), (float)(short)HIWORD(l) }; }

// ---- X para fechar a janela sob o mouse (como no Mac: no canto de cima à esquerda da miniatura).
// É uma janela própria por cima de tudo: as miniaturas do DWM ficam acima do desenho do Mission Control.
const UINT_PTR T_XCHECK = 8;
const float X_D = 36;  // DIPs

void DrawX() {
    if (!g_xWnd) return;
    float sc = Sc();
    int n = (int)std::ceil(X_D * sc);
    BITMAPINFO bi{}; bi.bmiHeader = { sizeof(BITMAPINFOHEADER), n, -n, 1, 32, BI_RGB };
    void* bits = nullptr;
    HDC mem = CreateCompatibleDC(nullptr);
    HBITMAP dib = CreateDIBSection(mem, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    HGDIOBJ old = SelectObject(mem, dib);
    static ID2D1Factory* f = nullptr;
    if (!f) D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, &f);
    ID2D1DCRenderTarget* rt = nullptr;
    auto props = D2D1::RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_DEFAULT, D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96, 96);
    if (f && SUCCEEDED(f->CreateDCRenderTarget(&props, &rt))) {
        RECT rc{ 0, 0, n, n };
        rt->BindDC(mem, &rc);
        rt->BeginDraw();
        rt->Clear(D2D1::ColorF(0, 0, 0, 0));
        ID2D1SolidColorBrush* br = nullptr;
        rt->CreateSolidColorBrush(D2D1::ColorF(0, 0, 0, 0), &br);
        if (br) {
            // cinza da Apple (systemGray5/4 no claro) com o X cinza-escuro, um pouco mais escuro com o mouse em cima
            float c = n / 2.f, r = c - 2.f * sc, k = 5.2f * sc;
            br->SetColor(D2D1::ColorF(0, 0, 0, 0.18f));  // sombra leve
            rt->FillEllipse(D2D1::Ellipse({ c, c + 1.f * sc }, r + 0.5f * sc, r + 0.5f * sc), br);
            br->SetColor(g_xHot ? D2D1::ColorF(0.82f, 0.82f, 0.84f, 1) : D2D1::ColorF(0.90f, 0.90f, 0.92f, 0.96f));
            rt->FillEllipse(D2D1::Ellipse({ c, c }, r, r), br);
            br->SetColor(D2D1::ColorF(0, 0, 0, 0.10f));
            rt->DrawEllipse(D2D1::Ellipse({ c, c }, r - 0.5f, r - 0.5f), br, 1);
            br->SetColor(D2D1::ColorF(0.24f, 0.24f, 0.26f, 1));
            ID2D1StrokeStyle* round = nullptr;
            f->CreateStrokeStyle(D2D1::StrokeStyleProperties(D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND), nullptr, 0, &round);
            rt->DrawLine({ c - k, c - k }, { c + k, c + k }, br, 2.2f * sc, round);
            rt->DrawLine({ c - k, c + k }, { c + k, c - k }, br, 2.2f * sc, round);
            if (round) round->Release();
            br->Release();
        }
        rt->EndDraw();
        rt->Release();
    }
    POINT src{ 0, 0 }; SIZE sz{ n, n }; BLENDFUNCTION bf{ AC_SRC_OVER, 0, 255, AC_SRC_ALPHA };
    UpdateLayeredWindow(g_xWnd, nullptr, nullptr, &sz, mem, &src, 0, &bf, ULW_ALPHA);
    SelectObject(mem, old); DeleteObject(dib); DeleteDC(mem);
}

void PlaceX() {
    if (!g_xWnd) return;
    bool show = g_open && !g_closing && !g_compAnim && g_hover >= 0 && g_hover < (int)g_wins.size();
    if (!show) { if (IsWindowVisible(g_xWnd)) ShowWindow(g_xWnd, SW_HIDE); g_xFor = nullptr; g_xHot = false; return; }
    D2D1_RECT_F c = Current(g_wins[g_hover]);
    float sc = Sc();
    int n = (int)std::ceil(X_D * sc);
    int x = g_mon.left + (int)std::lround(c.left + 6 * sc) - n / 2, y = g_mon.top + (int)std::lround(c.top + 6 * sc) - n / 2;
    bool fresh = g_xFor != g_wins[g_hover].h || !IsWindowVisible(g_xWnd);
    g_xFor = g_wins[g_hover].h;
    if (fresh) DrawX();
    SetWindowPos(g_xWnd, HWND_TOPMOST, x, y, n, n, SWP_NOACTIVATE | SWP_SHOWWINDOW);
}

// Clicou no X: pede para a janela fechar e ela sai do Mission Control (as outras se rearrumam). Se ela não
// fechar (pergunta se quer salvar), o Mission Control fecha com ela na frente para responder.
void CloseHovered() {
    HWND t = g_xFor;
    if (!t || g_closing) return;
    Log(L"mission control: fechando janela pelo X");
    PostMessageW(t, WM_CLOSE, 0, 0);
    for (size_t i = 0; i < g_wins.size(); i++)
        if (g_wins[i].h == t) {
            Win& w = g_wins[i];
            if (w.th) DwmUnregisterThumbnail(w.th);
            if (w.mini) DwmUnregisterThumbnail(w.mini);
            FreeSnap(w);
            g_wins.erase(g_wins.begin() + i);
            break;
        }
    g_hover = -1; g_xFor = nullptr; g_xHot = false;
    ShowWindow(g_xWnd, SW_HIDE);
    if (!g_wins.empty()) Retarget(g_barTo); else Paint();
    g_xPending = t;
    SetTimer(g_wnd, T_XCHECK, 500, nullptr);
}

LRESULT CALLBACK XProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    switch (m) {
    case WM_MOUSEACTIVATE: return MA_NOACTIVATE;  // o Mission Control continua ativo (perder o foco o fecharia)
    case WM_MOUSEMOVE:
        if (!g_xHot) { g_xHot = true; DrawX(); TRACKMOUSEEVENT t{ sizeof(t), TME_LEAVE, h, 0 }; TrackMouseEvent(&t); }
        return 0;
    case WM_MOUSELEAVE: g_xHot = false; DrawX(); return 0;
    case WM_LBUTTONDOWN: return 0;
    case WM_LBUTTONUP: CloseHovered(); return 0;
    case WM_SETCURSOR: SetCursor(LoadCursorW(nullptr, IDC_ARROW)); return TRUE;
    }
    return DefWindowProcW(h, m, w, l);
}

LRESULT CALLBACK Proc(HWND h, UINT m, WPARAM w, LPARAM l) {
    switch (m) {
    case WM_PAINT: { PAINTSTRUCT ps; BeginPaint(h, &ps); EndPaint(h, &ps); Paint(); return 0; }
    case WM_TIMER:
        if (w == T_XCHECK) {  // a janela fechada pelo X ainda está aberta: ela está perguntando algo
            KillTimer(h, T_XCHECK);
            if (g_xPending && IsWindow(g_xPending) && IsWindowVisible(g_xPending) && g_open && !g_closing) Close(g_xPending);
            g_xPending = nullptr;
            return 0;
        }
        if (w == T_COMP) {
            KillTimer(h, T_COMP);
            if (g_closing) { if (g_compAnim) Finish(); }
            else CompSettle();
        }
        return 0;
    case WM_MC_FRAME: {
        ui::FrameAck(h,WM_MC_FRAME);
        bool insertionDone=InsertProgress()>=1.f;
        if(insertionDone)g_insertIndex=-1;
        bool stripDone=StripProgress()>=1.f;
        if(stripDone)g_stripAnimAt=0;
        bool remDone=!g_removingDesk.active||(anim::Now()-g_removingDesk.at>=STRIP_ANIM_MS);
        if(remDone)g_removingDesk.active=false;
        bool slideDone=McSlideProgress()>=1.f;
        if(slideDone&&g_mcSlideDir!=0){if(g_mcSlideOut){g_mcSlideOut->Release();g_mcSlideOut=nullptr;}g_mcSlideDir=0;}
        bool done = anim::Now() - g_animAt >= g_durMs + 20 && g_fly.empty() && insertionDone && stripDone && remDone && slideDone && AddPreviewProgress()>=1.f;
        if (g_closing && done) { Paint(); Finish(); return 0; }
        Paint();
        if (done) ui::FrameClock(h, WM_MC_FRAME, false);
        return 0;
    }
    case WM_LBUTTONDOWN: {
        if (g_closing || g_compAnim) return 0;
        g_lDown = true;
        D2D1_POINT_2F p = Px(l);
        float sc = Sc();
        D2D1_POINT_2F dp{ p.x / sc, p.y / sc };
        D2D1_RECT_F pr = PlusRect(sc);
        bool onPlus = Bar() && dp.x >= pr.left - 6 && dp.x < pr.right + 6 && dp.y >= pr.top && dp.y < pr.bottom + BarNow() * 50;
        if (Bar() && BarNow() >= 0.5f && p.y < BarHeightPx(BarNow()) && !onPlus) {
            int hd = HitDesk(dp, sc);
            if (hd >= 0 && !OverClose(hd, dp, sc) && g_desks.size() > 1) {
                g_deskDrag = hd; g_deskDragging = false; g_deskDropIdx = hd;
                g_deskDragStartX = dp.x; g_deskDragCurX = dp.x;
                SetCapture(h);
                return 0;
            }
        }
        g_drag = HitWindow(p); g_dragging = false;
        if (g_drag >= 0) {
            g_dragStart = p;
            D2D1_RECT_F c = Current(g_wins[g_drag]);
            g_dragBase = c;
            g_dragGrab = { (p.x - c.left) / std::max(1.f, c.right - c.left), (p.y - c.top) / std::max(1.f, c.bottom - c.top) };
            SetCapture(h);
        }
        return 0;
    }
    case WM_MOUSEMOVE: {
        if (g_closing) return 0;
        D2D1_POINT_2F p = Px(l);
        if (g_deskDrag >= 0 && (GetKeyState(VK_LBUTTON) & 0x8000)) {
            float sc = Sc();
            float dpx = p.x / sc;
            if (!g_deskDragging && std::abs(dpx - g_deskDragStartX) > 6.f) {
                g_deskDragging = true; g_hoverDesk = -1; g_hoverX = false;
            }
            if (g_deskDragging) {
                int count = (int)g_desks.size();
                float tw = DeskWidth(count, sc), gap = 24.f, step = tw + gap;
                float total = count * tw + (count - 1) * gap;
                float slot0Center = W() / sc / 2.f - total / 2.f + tw * 0.5f;
                D2D1_RECT_F orig = DeskSlot(g_deskDrag, count, sc);
                g_deskDragCurX = (orig.left + orig.right) * 0.5f + (dpx - g_deskDragStartX);
                g_deskDropIdx = std::clamp((int)std::lround((g_deskDragCurX - slot0Center) / std::max(1.f, step)), 0, count - 1);
                Paint();
                return 0;
            }
        }
        if (g_drag >= 0 && g_drag < (int)g_wins.size() && (GetKeyState(VK_LBUTTON) & 0x8000)) {
            if (!g_dragging && std::hypot(p.x - g_dragStart.x, p.y - g_dragStart.y) > 6) {
                g_dragging = true;
                Win& w = g_wins[g_drag];  // por cima das outras (a miniatura registrada por último fica em cima)
                if (w.th) { DwmUnregisterThumbnail(w.th); w.th = nullptr; DwmRegisterThumbnail(g_wnd, w.h, &w.th); }
                g_hover = -1;
            }
            if (g_dragging) {
                float sc = Sc();
                bool overBar = Bar() && p.y < BarHeightPx(g_barTo) + 4;
                if (overBar && g_barTo == 0) Retarget(1);  // a faixa abre para receber a janela
                // encolhe chegando perto da faixa (como no Mac), até uns 35%
                float bar = BarHeightPx(1);
                float k = 1 - 0.65f * std::clamp((bar + 220 * sc - p.y) / (220 * sc), 0.f, 1.f);
                float bw = (g_dragBase.right - g_dragBase.left) * k, bh = (g_dragBase.bottom - g_dragBase.top) * k;
                D2D1_RECT_F r{ p.x - g_dragGrab.x * bw, p.y - g_dragGrab.y * bh, p.x - g_dragGrab.x * bw + bw, p.y - g_dragGrab.y * bh + bh };
                Win& w = g_wins[g_drag];
                w.from = w.to = r;
                D2D1_POINT_2F d{ p.x / sc, p.y / sc };
                int dd = Bar() && g_barTo == 1 ? HitDesk(d, sc) : -1;
                if (dd != g_dropDesk) { g_dropDesk = dd; g_hoverDesk = dd; g_hoverX = false; }
                if (!g_open) return 0;
                ui::FrameClock(h, WM_MC_FRAME, true);
                Paint();
                return 0;
            }
        }
        if(liquid::On()&&!liquid::Golden()){
            const float sc=Sc();
            const bool previewHovered=Bar()&&!g_compAnim&&p.x/sc>W()/sc-100.f&&p.y>=0&&p.y<BarHeightPx(1);
            SetAddPreview(previewHovered);
        }
        int hv = g_compAnim ? -1 : HitWindow(p);
        if (hv != g_hover) { g_hover = hv; Paint(); }
        {
            float sc = Sc();
            D2D1_POINT_2F d{ p.x / sc, p.y / sc };
            int hd = Bar() && g_barTo == 1 ? HitDesk(d, sc) : -1;
            bool hx = hd >= 0 && OverClose(hd, d, sc);
            if (hd != g_hoverDesk || hx != g_hoverX) { g_hoverDesk = hd; g_hoverX = hx; Paint(); }
        }
        bool overBar = Bar() && p.y < BarHeightPx(g_barTo) + 4;
        if (overBar && g_barTo == 0) Retarget(1);
        else if (Bar() && !overBar && g_barTo == 1 && p.y > BarHeightPx(1) + 30) Retarget(0);
        TRACKMOUSEEVENT tme{ sizeof(tme), TME_LEAVE, h, 0 };
        TrackMouseEvent(&tme);
        return 0;
    }
    case WM_MOUSELEAVE: SetAddPreview(false); return 0;
    case WM_LBUTTONUP: {
        if (g_closing) return 0;
        // o botão desceu em outra janela (ex.: o clique na Central de Controle que abriu o Mission Control): sem este
        // filtro, o "subir" caía aqui e fechava na hora — só funcionava segurando o clique (issue #99)
        if (!g_lDown) return 0;
        g_lDown = false;
        D2D1_POINT_2F p = Px(l);
        float sc = Sc();
        if (GetCapture() == h) ReleaseCapture();
        if (g_dragging && g_drag >= 0 && g_drag < (int)g_wins.size()) {
            int dw = g_drag, desk = g_dropDesk;
            g_drag = -1; g_dragging = false; g_dropDesk = -1;
            Win& w = g_wins[dw];
            D2D1_RECT_F now = w.to;
            if (desk >= 0 && desk != g_cur && mesas::MoveWindow(w.h, desk)) {  // solta na outra Mesa: voa até a miniatura dela
                Log(L"mission control: \"%ls\" levada para a mesa %d", w.title.c_str(), desk + 1);
                D2D1_RECT_F dr = DeskThumbRect(desk, sc);
                float cx = (dr.left + dr.right) / 2 * sc, cy = (dr.top + dr.bottom) / 2 * sc;
                float tw = (dr.right - dr.left) * sc * 0.45f, th = tw * (now.bottom - now.top) / std::max(1.f, now.right - now.left);
                g_fly.push_back({ w.h, w.th, w.src, now, D2D1_RECT_F{ cx - tw / 2, cy - th / 2, cx + tw / 2, cy + th / 2 }, anim::Now() });
                if (w.mini) DwmUnregisterThumbnail(w.mini);
                FreeSnap(w);
                g_wins.erase(g_wins.begin() + dw);CollectOtherMinis();
                g_hover = -1;
                if (!g_wins.empty()) Retarget(g_barTo); else { g_animAt = anim::Now(); ui::FrameClock(h, WM_MC_FRAME, true); }
                return 0;
            }
            // solta em outro lugar: volta para o lugar dela na arrumação
            Retarget(g_barTo);
            if (dw < (int)g_wins.size()) g_wins[dw].from = now;
            return 0;
        }
        g_drag = -1;
        if (g_deskDrag >= 0) {
            bool wasDragging = g_deskDragging;
            int fromIdx = g_deskDrag, toIdx = g_deskDropIdx;
            g_deskDrag = -1; g_deskDragging = false; g_deskDropIdx = -1;
            if (wasDragging) {
                if (toIdx >= 0 && toIdx != fromIdx) {
                    auto snap = CaptureStripSnapshot(sc);
                    D2D1_RECT_F dr = DeskThumbRect(fromIdx, sc);
                    for (auto& kv : snap.rects) if (IsEqualGUID(kv.first, g_desks[fromIdx].id)) kv.second = dr;
                    if (mesas::MoveDesktop(fromIdx, toIdx)) {
                        LoadDesks(); CollectOtherMinis();
                        ApplyStripSnapshot(snap, sc);
                        Log(L"mission control: moved space %d -> %d", fromIdx + 1, toIdx + 1);
                    }
                }
                Paint();
                return 0;
            }
        }
        D2D1_POINT_2F d{ p.x / sc, p.y / sc };
        if (!Bar()) { int hit = HitWindow(p); Close(hit >= 0 ? g_wins[hit].h : nullptr); return 0; }  // Exposé do app: só janelas
        D2D1_RECT_F pr = PlusRect(sc);
        if (d.x >= pr.left - 6 && d.x < pr.right + 6 && d.y >= pr.top && d.y < pr.bottom + BarNow() * 50) {  // nova mesa
            if(InsertProgress()<1.f)return 0;
            SetAddPreview(false);
            Log(L"mission control: create requested, %zu desks",g_desks.size());
            auto snap = CaptureStripSnapshot(sc);
            if (mesas::Create()) {
                size_t old=g_desks.size(); LoadDesks();CollectOtherMinis();
                if(g_desks.size()==old+1){
                    g_insertAt=anim::Now();g_insertIndex=(int)old;
                    auto plus=PlusRect(sc);float x=(plus.left+plus.right)/2,y=(plus.top+plus.bottom)/2+BarNow()*50;
                    g_insertFrom={x-22,y-14,x+22,y+14};
                    ApplyStripSnapshot(snap, sc, (int)old, g_insertFrom);
                }
                Retarget(1); Paint(); Log(L"mission control: create returned, %zu desks",g_desks.size());
            }  // como no Mac: cria e continua aqui
            else { Close(nullptr); WinCtrl('D'); }
            return 0;
        }
        if (BarNow() >= 0.5f && g_desks.size() > 1)  // X: fecha a Mesa; as janelas dela vão para a vizinha
            for (int i = 0; i < (int)g_desks.size(); i++)
                if (OverClose(i, d, sc) && i == g_hoverDesk) {
                    bool cur = i == g_cur;
                    auto snap = CaptureStripSnapshot(sc);
                    D2D1_RECT_F deadR = DeskThumbRect(i, sc);
                    std::wstring deadWall = g_desks[i].wallPath;
                    if (mesas::Remove(i)) {
                        Log(L"mission control: mesa %d fechada", i + 1);
                        if (!cur) {
                            float dcx = (deadR.left + deadR.right) * 0.5f, dcy = (deadR.top + deadR.bottom) * 0.5f;
                            g_removingDesk = { deadR, { dcx, dcy, dcx, dcy }, anim::Now(), DeskWallBitmap(deadWall), true };
                        }
                        g_insertIndex=-1; LoadDesks();CollectOtherMinis(); g_hoverDesk = -1; g_hoverX = false;
                        ApplyStripSnapshot(snap, sc);
                        if (cur) {
                            std::wstring wp = (g_cur >= 0 && g_cur < (int)g_desks.size()) ? g_desks[g_cur].wallPath : L"";
                            if (!wp.empty()) {
                                mesa::WallpaperNow(wp);
                                if (g_comp) CompWall(wp);
                                else { if (g_wall) { g_wall->Release(); g_wall = nullptr; } UINT ww=0,wh=0; std::vector<BYTE> px; if (ui::LoadPng(wp,ww,wh,px)) g_wall = ui::Bitmap(ui::Gpu(),ww,wh,px); }
                            }
                            Collect(); Layout(BarNow());
                            for (auto& w : g_wins) w.from = w.to;
                        }
                        Paint();
                    } else {  // sem a interface interna: vai até a mesa e fecha com Win+Ctrl+F4
                        int delta = i - g_cur;
                        Close(nullptr);
                        for (int k = 0; k < std::abs(delta); k++) WinCtrl(delta > 0 ? VK_RIGHT : VK_LEFT);
                        WinCtrl(VK_F4);
                    }
                    return 0;
                }
        if (p.y < BarHeightPx(BarNow())) {  // trocar de mesa
            for (int i = 0; i < (int)g_desks.size(); i++) {
                D2D1_RECT_F r = BarNow() < 0.5f ? DeskLabelRect(i, sc) : DeskThumbRect(i, sc);
                r.bottom += BarNow() >= 0.5f ? 30 : 0;
                if (d.x >= r.left && d.x < r.right && d.y >= r.top && d.y < r.bottom) {
                    int delta = i - g_cur;
                    Close(nullptr);
                    if (delta && !mesas::Switch(i))  // direto para a mesa (sem passar pelas do meio)
                        for (int k = 0; k < std::abs(delta); k++) WinCtrl(delta > 0 ? VK_RIGHT : VK_LEFT);
                    return 0;
                }
            }
            return 0;
        }
        int hit = HitWindow(p);
        Close(hit >= 0 ? g_wins[hit].h : nullptr);  // clicar no vazio volta para a mesa
        return 0;
    }
    case WM_RBUTTONUP: Close(nullptr); return 0;
    case WM_KEYDOWN:
        if (w == VK_ESCAPE) Close(nullptr);
        if (w == VK_RETURN && g_hover >= 0 && g_hover < (int)g_wins.size()) Close(g_wins[g_hover].h);
        return 0;
    case WM_ACTIVATE: if (LOWORD(w) == WA_INACTIVE && g_open && !g_closing) Close(nullptr); return 0;
    case WM_MOUSEACTIVATE: return MA_ACTIVATE;
    }
    return DefWindowProcW(h, m, w, l);
}

}  // namespace

// Antes da primeira abertura (o Shell já pronto e parado): o fundo do compositor (o papel de parede no
// tamanho da tela) e o das miniaturas das Mesas. Antes, a primeira abertura lia e desenhava tudo na hora.
void missioncontrol::Warm() {
    if (g_open || !g_wnd) return;
    MONITORINFO mi{ sizeof(mi) };
    GetMonitorInfoW(MonitorFromPoint({ 0, 0 }, MONITOR_DEFAULTTOPRIMARY), &mi);
    g_mon = mi.rcMonitor;
    wchar_t path[MAX_PATH] = {};
    SystemParametersInfoW(SPI_GETDESKWALLPAPER, MAX_PATH, path, 0);
    double t0 = anim::Now();
    LoadDeskWall(path);
    if (shell::Setting(L"mc_motor", L"quadros") == L"composicao" && CompInit()) {
        std::wstring p = path;
        std::thread([p] {  // ler e decodificar o arquivo fora da interface; desenhar na superfície, nela
            SetThreadPriority(GetCurrentThread(), THREAD_MODE_BACKGROUND_BEGIN);
            HRESULT ci = CoInitializeEx(nullptr, COINIT_MULTITHREADED);  // WIC
            UINT ww = 0, wh = 0; std::vector<BYTE> px;
            double t1 = anim::Now();
            bool ok = !p.empty() && ui::LoadPng(p, ww, wh, px);
            if (SUCCEEDED(ci)) CoUninitialize();
            SetThreadPriority(GetCurrentThread(), THREAD_MODE_BACKGROUND_END);
            if (ok) { std::lock_guard<std::mutex> lk(g_wcMx); g_wcPath = p; g_wcW = ww; g_wcH = wh; g_wcPx = std::move(px); }
            double lido = anim::Now() - t1;
            shell::NaInterface([p, lido] {
                if (g_open) return;
                double t2 = anim::Now();
                CompWall(p);
                { std::lock_guard<std::mutex> lk(g_wcMx); g_wcPx.clear(); g_wcPx.shrink_to_fit(); g_wcPath.clear(); }  // já pronto: solta
                Log(L"mission control: papel de parede lido em %.0f ms (fora da interface), desenhado em %.1f ms", lido, anim::Now() - t2);
            });
        }).detach();
    }
    Log(L"mission control: preparado antes de abrir em %.1f ms", anim::Now() - t0);
}

bool missioncontrol::Create(HINSTANCE hi) {
    WNDCLASSW wc{}; wc.lpfnWndProc = Proc; wc.hInstance = hi; wc.lpszClassName = L"ShellMissionControl";
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    RegisterClassW(&wc);
    g_wnd = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOREDIRECTIONBITMAP | WS_EX_TRANSPARENT, wc.lpszClassName, L"Mission Control", WS_POPUP,
                            0, 0, 10, 10, nullptr, nullptr, hi, nullptr);
    if (!g_wnd) return false;
    // WS_EX_TRANSPARENT (sem WS_EX_LAYERED o clique continua chegando): apps feitos com Chromium (Chrome,
    // Discord...) param de desenhar quando se acham cobertos; janelas "transparentes" não contam como
    // cobertura para eles, então as miniaturas continuam vivas.
    apps::ours.push_back(g_wnd);
    g_s.hwnd = g_wnd;
    ui::GpuSoltarEscondida(g_s);  // escondido há 2 min: solta os buffers da tela cheia (ui.cpp)
    WNDCLASSW xc{}; xc.lpfnWndProc = XProc; xc.hInstance = hi; xc.lpszClassName = L"ShellMissionControlFechar"; xc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    RegisterClassW(&xc);
    g_xWnd = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_LAYERED, xc.lpszClassName, L"", WS_POPUP,
                             0, 0, 1, 1, g_wnd, nullptr, hi, nullptr);
    g_tfDesk = ui::Format(15, DWRITE_FONT_WEIGHT_MEDIUM, false, DWRITE_TEXT_ALIGNMENT_CENTER);
    g_tfTitle = ui::Format(13, DWRITE_FONT_WEIGHT_MEDIUM, false, DWRITE_TEXT_ALIGNMENT_CENTER);
    for (auto* tf : { g_tfDesk, g_tfTitle }) if (tf) tf->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    if (g_tfTitle) {  // títulos longos são cortados (uma linha só)
        DWRITE_TRIMMING tr{ DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0 };
        g_tfTitle->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        g_tfTitle->SetTrimming(&tr, nullptr);
    }
    return true;
}

bool missioncontrol::IsOpen() { return g_open && !g_closing; }

bool missioncontrol::StepSpace(int dir) {
    if (!g_open || g_closing || !Bar() || g_desks.size() < 2) return false;
    int step = dir > 0 ? 1 : -1;
    int next = g_cur + step;
    if (next < 0 || next >= (int)g_desks.size()) return true;
    float sc = Sc();
    int y0 = std::clamp((int)std::lround(BarHeightPx(BarNow())), 0, (int)H() - 1);
    int w = (int)W(), h = (int)H() - y0;
    if (g_mcSlideOut) { g_mcSlideOut->Release(); g_mcSlideOut = nullptr; }
    if (w > 0 && h > 0) {
        HWND dh = dock::Hwnd(), df = dock::Fundo();
        DWORD pah = 0, paf = 0; bool sh = false, sf = false;
        if (dh && IsWindow(dh) && GetWindowDisplayAffinity(dh, &pah)) sh = SetWindowDisplayAffinity(dh, WDA_EXCLUDEFROMCAPTURE) != FALSE;
        if (df && IsWindow(df) && GetWindowDisplayAffinity(df, &paf)) sf = SetWindowDisplayAffinity(df, WDA_EXCLUDEFROMCAPTURE) != FALSE;
        if (sh || sf) DwmFlush();
        HDC screen = GetDC(nullptr);
        HDC mem = screen ? CreateCompatibleDC(screen) : nullptr;
        BITMAPINFO bi{}; bi.bmiHeader = { sizeof(BITMAPINFOHEADER), w, -h, 1, 32, BI_RGB };
        void* bits = nullptr;
        HBITMAP bmp = mem ? CreateDIBSection(screen, &bi, DIB_RGB_COLORS, &bits, nullptr, 0) : nullptr;
        if (bmp && bits) {
            HGDIOBJ old = SelectObject(mem, bmp);
            if (old && old != HGDI_ERROR) {
                if (BitBlt(mem, 0, 0, w, h, screen, g_mon.left, g_mon.top + y0, SRCCOPY | CAPTUREBLT)) {
                    std::vector<BYTE> px((const BYTE*)bits, (const BYTE*)bits + (size_t)w * h * 4);
                    for (size_t i = 3; i < px.size(); i += 4) px[i] = 255;
                    g_mcSlideOut = ui::Bitmap(ui::Gpu(), w, h, px);
                }
                SelectObject(mem, old);
            }
            DeleteObject(bmp);
        }
        if (mem) DeleteDC(mem);
        if (screen) ReleaseDC(nullptr, screen);
        if (sh && IsWindow(dh)) SetWindowDisplayAffinity(dh, pah);
        if (sf && IsWindow(df)) SetWindowDisplayAffinity(df, paf);
    }
    CompStop();
    if (!mesas::SwitchSilent(next)) WinCtrl(step > 0 ? VK_RIGHT : VK_LEFT);
    g_cur = next;
    std::wstring nextWall = g_desks[g_cur].wallPath;
    if (!nextWall.empty()) {
        if (g_comp) CompWall(nextWall);
        else {
            if (g_wall) { g_wall->Release(); g_wall = nullptr; }
            UINT ww = 0, wh = 0; std::vector<BYTE> px;
            if (ui::LoadPng(nextWall, ww, wh, px)) g_wall = ui::Bitmap(ui::Gpu(), ww, wh, px);
        }
    }
    Collect();
    CollectOtherMinis();
    Layout(BarNow());
    for (auto& wn : g_wins) wn.from = wn.to;
    g_mcSlideDir = step > 0 ? -1 : 1;
    g_mcSlideAt = anim::Now();
    g_hover = -1;
    if (g_xWnd) ShowWindow(g_xWnd, SW_HIDE);
    dock::Raise();
    ui::FrameClock(g_wnd, WM_MC_FRAME, true);
    Paint();
    return true;
}

void missioncontrol::ToggleApp(const std::wstring& appId, const std::wstring& appName) {
    if (g_open && !g_closing) {
        bool same = g_appId == appId;
        Close(nullptr);
        if (same) return;
        Finish();
    }
    g_appId = appId; g_appName = appName;
    g_appNext = true;  // esta abertura é do app; a próxima (Win+Tab) volta a ser o Mission Control
    Toggle();
}

void missioncontrol::Toggle() {
    if (g_open) {
        if (!g_closing) { Close(nullptr); return; }
        Finish();  // Tab de novo enquanto fecha (Win seguro): abre outra vez na hora
    }
    if (!g_appNext) g_appId.clear();
    g_appNext = false;
    MONITORINFO mi{ sizeof(mi) };
    GetMonitorInfoW(MonitorFromPoint({ 0, 0 }, MONITOR_DEFAULTTOPRIMARY), &mi);
    g_mon = mi.rcMonitor;
    g_insertIndex=-1; g_addFrom=g_addTo=0; g_addAt=0;
    g_deskDrag = -1; g_deskDragging = false; g_deskDropIdx = -1;
    g_stripAnimAt = 0; g_removingDesk = {}; g_mcSlideDir = 0;
    LoadDesks();
    // papel de parede (o Mission Control mostra a mesa vazia por trás das janelas)
    std::wstring pathStr = (g_cur >= 0 && g_cur < (int)g_desks.size()) ? g_desks[g_cur].wallPath : L"";
    if (pathStr.empty()) {
        wchar_t pathBuf[MAX_PATH] = {};
        SystemParametersInfoW(SPI_GETDESKWALLPAPER, MAX_PATH, pathBuf, 0);
        pathStr = pathBuf;
    }
    const wchar_t* path = pathStr.c_str();
    if (g_wall) { g_wall->Release(); g_wall = nullptr; }
    LoadDeskWall(path);
    g_comp = shell::Setting(L"mc_motor", L"quadros") == L"composicao" && CompInit();
    if (!g_comp||liquid::On()) {
        UINT ww = 0, wh = 0; std::vector<BYTE> px;
        if (path[0] && ui::LoadPng(path, ww, wh, px)) g_wall = ui::Bitmap(ui::Gpu(), ww, wh, px);
    }
    SetWindowPos(g_wnd, HWND_TOPMOST, g_mon.left, g_mon.top, (int)W(), (int)H(), SWP_NOACTIVATE);
    Collect();
    CollectOtherMinis();
    for (auto& w : g_wins) w.from = FrameF(w);
    g_barFrom = g_barTo = 0;
    Layout(0);
    g_open = true; g_closing = false; g_hover = -1; g_pick = nullptr; g_hoverDesk = -1; g_hoverX = false; g_lDown = false;
    g_animAt = g_openAt = anim::Now();
    g_durMs = liquid::On() ? 300.f : std::min(550.f, anim::SpringDuration(RESPONSE, DAMPING) * 1000);
    g_compAnim = false;
    if (g_comp) {
        double t0 = anim::Now();
        CompWall(path);
        g_comp = SnapAll();
        if (!g_comp) {
            for (auto& w : g_wins) FreeSnap(w);
            g_wallFx->SetOpacity(1.f); g_cd->Commit();
            UINT ww = 0, wh = 0; std::vector<BYTE> px;
            if (path[0] && ui::LoadPng(path, ww, wh, px)) g_wall = ui::Bitmap(ui::Gpu(), ww, wh, px);
        }
        Log(L"mission control: preparo do compositor %.1f ms", anim::Now() - t0);
    }
    Paint();  // primeiro quadro pronto antes de aparecer: as miniaturas cobrem as janelas no mesmo lugar
    if (g_comp) {
        if (g_s.visual) g_s.visual->SetEffect(g_barFx);  // a barra aparece pela opacidade do compositor
        g_animAt = g_openAt = anim::Now();
        CompAnimate();
        Paint();  // as fotos no lugar das miniaturas vivas
    }
    ShowWindow(g_wnd, SW_SHOW);
    if(!SetForegroundWindow(g_wnd)){AllowSetForegroundWindow(GetCurrentProcessId());SetForegroundWindow(g_wnd);}
    SetFocus(g_wnd);
    dock::Raise();
    if (!g_comp) ui::FrameClock(g_wnd, WM_MC_FRAME, true);
    Log(L"mission control: %zu janelas, %zu mesas; compositor=%d", g_wins.size(), g_desks.size(),(int)g_comp);
}
