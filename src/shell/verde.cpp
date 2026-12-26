// Menu do botão verde (macOS Sequoia): parar o ponteiro sobre o botão verde de uma janela abre um menu para
// encaixar a janela (metades, quartos, centralizar, preencher). Quem percebe o ponteiro parado é a
// WacOSWindow.dll (janelas com a nossa barra) ou o próprio app nosso; eles mandam "ShellMenuVerde" com a
// janela e o ponto da tela. Os encaixes respeitam a área livre (sem passar da barra de menus nem do Dock).
#include "shell.h"
#include "display-policy-local.h"
#include "green-layout-local.h"
#include "split-picker-local.h"
#include <shobjidl.h>
#include <windowsx.h>
#include "../menu/context_menu.h"
#include <dwmapi.h>
#include <algorithm>

namespace {

HWND g_owner;
DWORD g_targetPid=0;
bool SameTarget(HWND h,DWORD pid){DWORD actual=0;return h&&pid&&IsWindow(h)&&GetWindowThreadProcessId(h,&actual)&&actual==pid;}
bool TileEligible(HWND h){
    if(!h||!IsWindow(h)||IsIconic(h)||IsHungAppWindow(h)||!apps::IsAppWindow(h)||mesas::Managed(h)||GetWindow(h,GW_OWNER))return false;
    return (GetWindowLongPtrW(h,GWL_STYLE)&WS_THICKFRAME)!=0;
}

LRESULT CALLBACK OwnerProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    LRESULT r = 0;
    if (ctxmenu::ForwardOwnerMsg(m, w, l, &r)) return r;
    return DefWindowProcW(h, m, w, l);
}

// o retângulo visível (sem a borda invisível de redimensionar; com a nossa barra, a região da janela)
RECT Visible(HWND h, RECT& wr) {
    if(!GetWindowRect(h,&wr))return RECT{};
    RECT vis = wr, box;
    if (FAILED(DwmGetWindowAttribute(h, DWMWA_EXTENDED_FRAME_BOUNDS, &vis, sizeof(vis)))) vis = wr;
    if (GetPropW(h, L"MacJanela") && GetWindowRgnBox(h, &box) != ERROR && box.right > box.left)
        vis = { wr.left + box.left, wr.top + box.top, wr.left + box.right, wr.top + box.bottom };
    return vis;
}

bool Place(HWND h,RECT want){
    if(!TileEligible(h)||!displaypolicy::Valid(want))return false;
    if(GetPropW(h,L"MacJanela")){
        if(!greenlayout::Encodable(want))return false;
        static UINT tile=RegisterWindowMessageW(L"MacJanelaEncaixar");
        return tile&&PostMessageW(h,tile,MAKEWPARAM((WORD)(short)want.right,(WORD)(short)want.bottom),
            MAKELPARAM((WORD)(short)want.left,(WORD)(short)want.top));
    }
    // Keep window placement asynchronous; a foreign GUI thread must not block the Shell.
    RECT wr{},vis=Visible(h,wr);
    if(!displaypolicy::Valid(wr)||!displaypolicy::Valid(vis))return false;
    RECT r{want.left-(vis.left-wr.left),want.top-(vis.top-wr.top),
        want.right+(wr.right-vis.right),want.bottom+(wr.bottom-vis.bottom)};
    if(IsZoomed(h)){
        WINDOWPLACEMENT wp{sizeof(wp)};MONITORINFO mi{sizeof(mi)};
        if(!GetWindowPlacement(h,&wp)||!GetMonitorInfoW(MonitorFromRect(&r,MONITOR_DEFAULTTONEAREST),&mi))return false;
        // WINDOWPLACEMENT uses workspace coordinates for ordinary top-level windows.
        if(!(GetWindowLongPtrW(h,GWL_EXSTYLE)&WS_EX_TOOLWINDOW))
            OffsetRect(&r,mi.rcMonitor.left-mi.rcWork.left,mi.rcMonitor.top-mi.rcWork.top);
        wp.rcNormalPosition=r;wp.showCmd=SW_SHOWNORMAL;wp.flags=WPF_ASYNCWINDOWPLACEMENT;
        return SetWindowPlacement(h,&wp)!=FALSE;
    }
    return SetWindowPos(h,nullptr,r.left,r.top,r.right-r.left,r.bottom-r.top,
        SWP_NOZORDER|SWP_NOACTIVATE|SWP_ASYNCWINDOWPOS)!=FALSE;
}

// ================= Tahoe: o menu de tiling do macOS 26 (guia macOS26-Theme-Reference, seção 46, medido)
// Janela de vidro de 264 × 218, 13 de margem dos lados: "Mover e Redimensionar" (24) → 4 ícones de 54 × 44 →
// separador (11) → "Preencher e Organizar" (24) → 4 ícones → separador → "Tela Cheia ›" (24, com submenu).
// Com ⌥ as paletas trocam (quartos; Centralizar, Direita e Esquerda...). Aparece sem animação e some na hora.
namespace tiling {
const float W = 264, H = 218, M = 13, CELL_W = 54, CELL_H = 44, R = 12;
const float Y_H1 = 6, Y_P1 = 32, Y_S1 = 80, Y_H2 = 91, Y_P2 = 117, Y_S2 = 165, Y_FS = 182;
const UINT_PTR T_ALT = 1;
HWND g_wnd, g_back, g_target, g_subWnd;
POINT g_anchor{}; ULONGLONG g_outsideAt=0; bool g_down=false,g_escape=false; int g_subHover=-1,g_pressed=-1;
constexpr float SUB_W=208.f,SUB_ROW=28.f,SUB_PAD=6.f;
ui::GpuSurface g_subSurface;
bool g_glass, g_alt, g_sub;
int g_hover = -1;  // 0..3 paleta 1, 4..7 paleta 2, 8 Tela Cheia
ui::GpuSurface g_s;

// área ocupada de cada ícone: retângulos em frações da tela (x0, y0, x1, y1); até 4 por ícone (Organizar)
struct Ico { const wchar_t* name; int id; float r[4][4]; int n; };
const Ico MOVE[4] = { { L"Esquerda", 10, { { 0, 0, .5f, 1 } }, 1 }, { L"Direita", 11, { { .5f, 0, 1, 1 } }, 1 },
                      { L"Superior", 12, { { 0, 0, 1, .5f } }, 1 }, { L"Inferior", 13, { { 0, .5f, 1, 1 } }, 1 } };
const Ico MOVE_ALT[4] = { { L"Superior Esquerda", 20, { { 0, 0, .5f, .5f } }, 1 }, { L"Superior Direita", 21, { { .5f, 0, 1, .5f } }, 1 },
                          { L"Inferior Esquerda", 22, { { 0, .5f, .5f, 1 } }, 1 }, { L"Inferior Direita", 23, { { .5f, .5f, 1, 1 } }, 1 } };
const Ico FILL[4] = { { L"Preencher", 1, { { 0, 0, 1, 1 } }, 1 },
                      { L"Esquerda e Direita", 30, { { 0, 0, .5f, 1 }, { .5f, 0, 1, 1 } }, 2 },
                      { L"Esquerda e Quartos", 31, { { 0, 0, .5f, 1 }, { .5f, 0, 1, .5f }, { .5f, .5f, 1, 1 } }, 3 },
                      { L"Quartos", 32, { { 0, 0, .5f, .5f }, { .5f, 0, 1, .5f }, { 0, .5f, .5f, 1 }, { .5f, .5f, 1, 1 } }, 4 } };
const Ico FILL_ALT[4] = { { L"Centralizar", 2, { { .2f, .15f, .8f, .85f } }, 1 },
                          { L"Direita e Esquerda", 33, { { .5f, 0, 1, 1 }, { 0, 0, .5f, 1 } }, 2 },
                          { L"Direita e Quartos", 34, { { .5f, 0, 1, 1 }, { 0, 0, .5f, .5f }, { 0, .5f, .5f, 1 } }, 3 },
                          { L"Quartos", 32, { { 0, 0, .5f, .5f }, { .5f, 0, 1, .5f }, { 0, .5f, .5f, 1 }, { .5f, .5f, 1, 1 } }, 4 } };

const Ico& IcoAt(int k) { return k < 4 ? (g_alt ? MOVE_ALT : MOVE)[k] : (g_alt ? FILL_ALT : FILL)[k - 4]; }
D2D1_RECT_F CellRect(int k) {
    float gap = (W - 2 * M - 4 * CELL_W) / 3, y = k < 4 ? Y_P1 : Y_P2;
    float x = M + (k % 4) * (CELL_W + gap);
    return D2D1::RectF(x, y, x + CELL_W, y + CELL_H);
}
D2D1_RECT_F FsRect() { return D2D1::RectF(5, Y_FS, W - 5, Y_FS + 24); }

void Paint() {
    if (!g_wnd || !IsWindowVisible(g_wnd)) return;
    float sc = ui::Scale(g_wnd);
    int wpx = (int)std::lround(W * sc), hpx = (int)std::lround(H * sc);
    auto* dc = ui::GpuBegin(g_s, wpx, hpx, sc);
    if (!dc) return;
    bool dark = ui::Dark();
    D2D1_COLOR_F text = dark ? D2D1::ColorF(1, 1, 1, 0.92f) : D2D1::ColorF(0, 0, 0, 0.88f);
    D2D1_COLOR_F text2 = dark ? D2D1::ColorF(1, 1, 1, 0.55f) : D2D1::ColorF(0, 0, 0, 0.50f);
    D2D1_COLOR_F accent = D2D1::ColorF(0.0f, 0.39f, 0.88f, 1);  // selectedContentBackground
    ID2D1SolidColorBrush* br = nullptr;
    dc->CreateSolidColorBrush(text, &br);
    if (!br) { ui::GpuEnd(g_s); return; }
    D2D1_RECT_F all = D2D1::RectF(0, 0, W, H);
    if (!g_glass) { br->SetColor(dark ? D2D1::ColorF(0.17f, 0.17f, 0.18f, 0.95f) : D2D1::ColorF(0.96f, 0.96f, 0.965f, 0.95f)); dc->FillRoundedRectangle(D2D1::RoundedRect(all, R, R), br); }
    liquid::Rim(dc, all, R, dark);
    IDWriteTextFormat* tf = ui::Format(13, DWRITE_FONT_WEIGHT_NORMAL);
    IDWriteTextFormat* th = ui::Format(13, DWRITE_FONT_WEIGHT_SEMI_BOLD);
    for (auto* f : { tf, th }) if (f) { f->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER); f->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP); }
    auto txt = [&](const std::wstring& s, IDWriteTextFormat* f, D2D1_RECT_F r, D2D1_COLOR_F c) {
        if (!f) return;
        br->SetColor(c);
        dc->DrawTextW(s.c_str(), (UINT32)s.size(), f, r, br, D2D1_DRAW_TEXT_OPTIONS_CLIP);
    };
    // cabeçalhos: com o ponteiro num ícone, o nome dele aparece no lugar do título da seção (como no Mac)
    std::wstring h1 = g_hover >= 0 && g_hover < 4 ? Tr(IcoAt(g_hover).name) : Tr(L"Mover e Redimensionar");
    std::wstring h2 = g_hover >= 4 && g_hover < 8 ? Tr(IcoAt(g_hover).name) : Tr(L"Preencher e Organizar");
    txt(h1, th, D2D1::RectF(M + 1, Y_H1, W - M, Y_H1 + 24), text2);
    txt(h2, th, D2D1::RectF(M + 1, Y_H2, W - M, Y_H2 + 24), text2);
    for (int k = 0; k < 8; k++) {
        D2D1_RECT_F c = CellRect(k);
        bool hot = g_hover == k;
        if (hot) { br->SetColor(dark ? D2D1::ColorF(1, 1, 1, 0.12f) : D2D1::ColorF(0, 0, 0, 0.07f)); dc->FillRoundedRectangle(D2D1::RoundedRect(c, 9, 9), br); }
        // a tela: retângulo arredondado de 34 × 24 no meio da célula, com a área ocupada cheia
        float cx = (c.left + c.right) / 2, cy = (c.top + c.bottom) / 2, sw = 34, sh = 24;
        D2D1_RECT_F s = D2D1::RectF(cx - sw / 2, cy - sh / 2, cx + sw / 2, cy + sh / 2);
        const Ico& ic = IcoAt(k);
        for (int i = 0; i < ic.n; i++) {
            const float* q = ic.r[i];
            D2D1_RECT_F a = D2D1::RectF(s.left + 2.5f + (sw - 5) * q[0], s.top + 2.5f + (sh - 5) * q[1], s.left + 2.5f + (sw - 5) * q[2], s.top + 2.5f + (sh - 5) * q[3]);
            a.left += 0.75f; a.top += 0.75f; a.right -= 0.75f; a.bottom -= 0.75f;
            br->SetColor(hot ? accent : (i == 0 ? text : text2));
            dc->FillRoundedRectangle(D2D1::RoundedRect(a, 2, 2), br);
        }
        br->SetColor(hot ? accent : text2);
        dc->DrawRoundedRectangle(D2D1::RoundedRect(s, 5, 5), br, 1.2f);
    }
    auto sep = [&](float y) {
        br->SetColor(dark ? D2D1::ColorF(1, 1, 1, 0.10f) : D2D1::ColorF(0, 0, 0, 0.10f));
        dc->FillRectangle(D2D1::RectF(M, y + 5, W - M, y + 5 + 1 / sc), br);
    };
    sep(Y_S1); sep(Y_S2);
    D2D1_RECT_F fs = FsRect();
    bool fhot = g_hover == 8 || g_sub;
    if (fhot) { br->SetColor(accent); dc->FillRoundedRectangle(D2D1::RoundedRect(fs, 8, 8), br); }
    txt(Tr(L"Tela Cheia"), tf, D2D1::RectF(M + 1, fs.top, W - M, fs.bottom), fhot ? D2D1::ColorF(1, 1, 1, 1) : text);
    {   // seta ›
        float x = W - M - 6, y = (fs.top + fs.bottom) / 2;
        br->SetColor(fhot ? D2D1::ColorF(1, 1, 1, 1) : text);
        dc->DrawLine({ x - 2, y - 4 }, { x + 2, y }, br, 1.5f);
        dc->DrawLine({ x + 2, y }, { x - 2, y + 4 }, br, 1.5f);
    }
    for (auto* f : { tf, th }) if (f) f->Release();
    br->Release();
    ui::GpuEnd(g_s);
    if (g_glass) {
        D2D1_COLOR_F tint = dark ? D2D1::ColorF(0.165f, 0.165f, 0.172f, 0.85f) : D2D1::ColorF(0.96f, 0.96f, 0.965f, 0.77f);  // vidro dos menus (seção 52)
        // é um menu: vidro fosco que não segue o controle de transparência (no mínimo ele sumia e o texto de trás aparecia)
        if (liquid::On()) {
            tint = dark ? D2D1::ColorF(0.17f, 0.165f, 0.165f, 0.90f) : D2D1::ColorF(0.95f, 0.945f, 0.94f, 0.86f);
            backdrop::SetPieces(g_back, (float)wpx, (float)hpx, { { D2D1::RectF(0, 0, (float)wpx, (float)hpx), R * sc } }, tint, 24.f);
        } else
        backdrop::Set(g_back, (float)wpx, (float)hpx, R * sc, tint);
        backdrop::Fade(g_back, 1, 1, 0, 0);
    }
}

void CloseSub(){if(g_subWnd)ShowWindow(g_subWnd,SW_HIDE);g_sub=false;g_subHover=-1;}
void Hide() {
    if (!g_wnd) return;
    CloseSub();g_outsideAt=0;g_pressed=-1;
    KillTimer(g_wnd, T_ALT);
    ShowWindow(g_wnd, SW_HIDE);
    ShowWindow(g_back, SW_HIDE);
    g_hover = -1; g_sub = false;
}

int HitAt(D2D1_POINT_2F p) {
    for (int k = 0; k < 8; k++) { auto c = CellRect(k); if (p.x >= c.left && p.x < c.right && p.y >= c.top && p.y < c.bottom) return k; }
    auto f = FsRect();
    if (p.x >= f.left && p.x < f.right && p.y >= f.top && p.y < f.bottom) return 8;
    return -1;
}

void Do(int id);
void FullScreenSub();
int SubCount(){return mesas::SplitMember(g_target)?1:3;}
int SubId(int k){return mesas::SplitMember(g_target)?43:40+k;}
bool SubEnabled(int k){return k>=0&&k<SubCount()&&(SubId(k)==40||SubId(k)==43||mesas::SplitEnabled());}
int SubHit(POINT p){
    if(!g_sub||!g_subWnd||!IsWindowVisible(g_subWnd))return -1;
    RECT r{};GetWindowRect(g_subWnd,&r);if(!PtInRect(&r,p))return -1;
    float sc=ui::Scale(g_subWnd);int k=(int)std::floor(((p.y-r.top)/sc-SUB_PAD)/SUB_ROW);
    return k>=0&&k<SubCount()?k:-1;
}
bool InMenu(POINT p){
    RECT a{},b{};GetWindowRect(g_wnd,&a);
    if(PtInRect(&a,p))return true;
    const int pad=(int)std::ceil(12*ui::Scale(g_wnd));
    RECT anchor{g_anchor.x-pad,g_anchor.y-pad,g_anchor.x+pad+1,g_anchor.y+pad+1};
    if(PtInRect(&anchor,p))return true;
    // Allow the short gap from the green traffic light into the popup.
    RECT bridge{std::max(a.left,g_anchor.x-pad),std::min(a.top,anchor.top),
                std::min(a.right,g_anchor.x+pad+1),std::max(a.top,anchor.bottom)};
    if(PtInRect(&bridge,p))return true;
    if(g_sub&&g_subWnd&&IsWindowVisible(g_subWnd)){
        GetWindowRect(g_subWnd,&b);if(PtInRect(&b,p))return true;
        RECT row{a.left,a.top+(LONG)(Y_FS*ui::Scale(g_wnd)),a.right,a.top+(LONG)((Y_FS+24)*ui::Scale(g_wnd))};
        // Include the diagonal travel corridor between the two windows.
        RECT c{std::min(row.right,b.right),std::min(row.top,b.top),std::max(row.left,b.left),std::max(row.bottom,b.bottom)};
        if(c.left>c.right)std::swap(c.left,c.right);
        InflateRect(&c,pad/2,pad/2);
        if(PtInRect(&c,p))return true;
    }
    return false;
}
void PaintSub(){
    if(!g_sub||!g_subWnd||!IsWindowVisible(g_subWnd))return;
    float sc=ui::Scale(g_subWnd),hh=2*SUB_PAD+SubCount()*SUB_ROW;
    auto* dc=ui::GpuBegin(g_subSurface,(int)std::lround(SUB_W*sc),(int)std::lround(hh*sc),sc);
    if(!dc)return;
    bool dark=ui::Dark();ID2D1SolidColorBrush* br=nullptr;
    dc->CreateSolidColorBrush(dark?D2D1::ColorF(.17f,.17f,.18f,.98f):D2D1::ColorF(.96f,.96f,.97f,.98f),&br);
    if(br){
        auto all=D2D1::RectF(0,0,SUB_W,hh);dc->FillRoundedRectangle(D2D1::RoundedRect(all,10,10),br);
        liquid::Rim(dc,all,10,dark);
        auto* f=ui::Format(13,DWRITE_FONT_WEIGHT_NORMAL);
        if(f){f->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);f->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);}
        for(int k=0;k<SubCount();++k){
            bool en=SubEnabled(k),hot=k==g_subHover&&en;
            auto r=D2D1::RectF(5,SUB_PAD+k*SUB_ROW,SUB_W-5,SUB_PAD+(k+1)*SUB_ROW);
            if(hot){br->SetColor(D2D1::ColorF(0,.39f,.88f));dc->FillRoundedRectangle(D2D1::RoundedRect(r,6,6),br);}
            std::wstring label=SubId(k)==43?TrPick(L"Sair da Tela Dividida",L"Exit Split View"):k==0?Tr(L"Tela Inteira"):k==1?Tr(L"Esquerda da Tela"):Tr(L"Direita da Tela");
            br->SetColor(hot?D2D1::ColorF(1,1,1):dark?D2D1::ColorF(1,1,1,en?.92f:.35f):D2D1::ColorF(0,0,0,en?.88f:.35f));
            r.left+=9;if(f)dc->DrawTextW(label.c_str(),(UINT32)label.size(),f,r,br,D2D1_DRAW_TEXT_OPTIONS_CLIP);
        }
        if(f)f->Release();br->Release();
    }
    ui::GpuEnd(g_subSurface);
}
LRESULT CALLBACK SubProc(HWND h,UINT m,WPARAM w,LPARAM l){
    switch(m){
    case WM_MOUSEACTIVATE:return MA_NOACTIVATE;
    case WM_PAINT:{PAINTSTRUCT ps;BeginPaint(h,&ps);EndPaint(h,&ps);PaintSub();return 0;}
    case WM_MOUSEMOVE:{POINT p{GET_X_LPARAM(l),GET_Y_LPARAM(l)};ClientToScreen(h,&p);int k=SubHit(p);if(k!=g_subHover){g_subHover=k;PaintSub();}return 0;}
    case WM_LBUTTONDOWN:{POINT p{GET_X_LPARAM(l),GET_Y_LPARAM(l)};ClientToScreen(h,&p);g_pressed=100+SubHit(p);return 0;}
    case WM_LBUTTONUP:{POINT p{GET_X_LPARAM(l),GET_Y_LPARAM(l)};ClientToScreen(h,&p);int k=SubHit(p);if(SubEnabled(k)&&(g_pressed==100+k||g_pressed<0)){int id=SubId(k);Hide();Do(id);}g_pressed=-1;return 0;}
    }
    return DefWindowProcW(h,m,w,l);
}

LRESULT CALLBACK Proc(HWND h, UINT m, WPARAM w, LPARAM l) {
    switch (m) {
    case WM_PAINT: { PAINTSTRUCT ps; BeginPaint(h, &ps); EndPaint(h, &ps); Paint(); return 0; }
    case WM_TIMER:
        if (w == T_ALT) {  // ⌥ apertado troca as paletas (como no Mac)
            bool alt = (GetAsyncKeyState(VK_MENU) & 0x8000) != 0;
            if (alt != g_alt) { g_alt = alt; Paint(); }
            if(!SameTarget(g_target,g_targetPid)||!IsWindowVisible(g_target)||IsIconic(g_target)||bloqueio::Active()||jogo::Ativo()){Hide();return 0;}
            POINT p{};GetCursorPos(&p);
            bool inside=InMenu(p),down=(GetAsyncKeyState(VK_LBUTTON)&0x8000)||(GetAsyncKeyState(VK_RBUTTON)&0x8000);
            bool escape=(GetAsyncKeyState(VK_ESCAPE)&0x8000)!=0;
            HWND fg=GetAncestor(GetForegroundWindow(),GA_ROOT);
            if((escape&&!g_escape)||(down&&!g_down&&!inside)||(!inside&&fg&&fg!=g_target&&fg!=g_wnd&&fg!=g_subWnd&&!apps::IsShellWindow(fg))){Hide();return 0;}
            g_down=down;g_escape=escape;
            if(inside)g_outsideAt=0;
            else if(!g_outsideAt)g_outsideAt=GetTickCount64();
            else if(GetTickCount64()-g_outsideAt>450){Hide();return 0;}
        }
        return 0;
    case WM_MOUSEMOVE: {
        float sc = ui::Scale(h);
        TRACKMOUSEEVENT tme{ sizeof(tme), TME_LEAVE, h, 0 }; TrackMouseEvent(&tme);
        int hv = HitAt({ (short)LOWORD(l) / sc, (short)HIWORD(l) / sc });
        if (hv != g_hover) { g_hover = hv; if(hv>=0&&hv<8)CloseSub(); Paint(); if (hv == 8) FullScreenSub(); }
        return 0;
    }
    case WM_MOUSELEAVE: if (g_hover != -1 && !g_sub) { g_hover = -1; Paint(); } return 0;
    case WM_MOUSEACTIVATE:return MA_NOACTIVATE;
    case WM_LBUTTONDOWN:{float sc=ui::Scale(h);g_pressed=HitAt({GET_X_LPARAM(l)/sc,GET_Y_LPARAM(l)/sc});return 0;}
    case WM_LBUTTONUP: {
        float sc = ui::Scale(h);
        int k = HitAt({ (short)LOWORD(l) / sc, (short)HIWORD(l) / sc });
        if (k == 8) { FullScreenSub(); return 0; }
        if (k >= 0 && (g_pressed == k || g_pressed < 0)) { int id = IcoAt(k).id; Hide(); Do(id); } g_pressed=-1;
        return 0;
    }
    case WM_KEYDOWN: if (w == VK_ESCAPE) Hide(); return 0;
    case WM_SYSKEYDOWN: case WM_SYSKEYUP: {
        bool alt = m == WM_SYSKEYDOWN;
        if (w == VK_MENU && alt != g_alt) { g_alt = alt; Paint(); }
        return 0;
    }
    case WM_ACTIVATE:return 0; // Hover popups do not own keyboard focus.
    }
    return DefWindowProcW(h, m, w, l);
}

LRESULT CALLBACK BackProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == WM_MOUSEACTIVATE) return MA_NOACTIVATE;
    return DefWindowProcW(h, m, w, l);
}

bool Make() {
    if (g_wnd) return true;
    WNDCLASSW wc{}; wc.lpfnWndProc = Proc; wc.hInstance = shell::inst; wc.lpszClassName = L"ShellMenuVerdeTahoe"; wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    RegisterClassW(&wc);
    WNDCLASSW bc{}; bc.lpfnWndProc = BackProc; bc.hInstance = shell::inst; bc.lpszClassName = L"ShellMenuVerdeFundo";
    RegisterClassW(&bc);
    g_wnd = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_NOREDIRECTIONBITMAP, wc.lpszClassName, L"", WS_POPUP, 0, 0, 10, 10, nullptr, nullptr, shell::inst, nullptr);
    g_back = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TRANSPARENT | WS_EX_NOREDIRECTIONBITMAP, bc.lpszClassName, L"", WS_POPUP, 0, 0, 10, 10, nullptr, nullptr, shell::inst, nullptr);
    if (!g_wnd || !g_back) return false;
    g_glass = backdrop::Attach(g_back);
    DWORD c1 = 1; COLORREF none = 0xFFFFFFFE;
    for (HWND x : { g_wnd, g_back }) { DwmSetWindowAttribute(x, 33, &c1, sizeof(c1)); DwmSetWindowAttribute(x, 34, &none, sizeof(none)); }
    g_s.hwnd = g_wnd;
    apps::ours.push_back(g_wnd);
    apps::ours.push_back(g_back);
    return true;
}

void Show(HWND target, POINT pt) {
    if(!Make())return;
    if(IsWindowVisible(g_wnd)&&g_target==target&&SameTarget(target,g_targetPid))return;
    if(IsWindowVisible(g_wnd))Hide();
    g_anchor=pt;g_anchor.y-=(LONG)std::lround(14*ui::Scale(g_wnd));g_outsideAt=0;
    g_down=(GetAsyncKeyState(VK_LBUTTON)&0x8000)||(GetAsyncKeyState(VK_RBUTTON)&0x8000);g_escape=(GetAsyncKeyState(VK_ESCAPE)&0x8000)!=0;
    g_target = target; GetWindowThreadProcessId(target,&g_targetPid); g_hover = -1; g_sub = false;
    g_alt = (GetAsyncKeyState(VK_MENU) & 0x8000) != 0;
    float sc = ui::Scale(g_wnd);
    int wpx = (int)std::lround(W * sc), hpx = (int)std::lround(H * sc);
    MONITORINFO mi{ sizeof(mi) };
    if(!GetMonitorInfoW(MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST), &mi))return;
    // ~15 abaixo do topo do botão verde e ~33 à esquerda dele (o ponto é o ponteiro, no meio do botão de 14)
    int x = pt.x - (int)std::lround(40 * sc), y = pt.y + (int)std::lround(8 * sc);
    x=std::clamp(x,(int)mi.rcWork.left+4,std::max((int)mi.rcWork.left+4,(int)mi.rcWork.right-wpx-4));
    y=std::clamp(y,(int)mi.rcWork.top+4,std::max((int)mi.rcWork.top+4,(int)mi.rcWork.bottom-hpx-4));
    SetWindowPos(g_back, HWND_TOPMOST, x, y, wpx, hpx, SWP_NOACTIVATE | SWP_SHOWWINDOW);
    SetWindowPos(g_wnd, HWND_TOPMOST, x, y, wpx, hpx, SWP_NOACTIVATE|SWP_SHOWWINDOW);
    SetTimer(g_wnd, T_ALT, 50, nullptr);
    Paint();
}
}  // namespace tiling

// as outras janelas na ordem da tela (de cima para baixo), para "Organizar" (Esquerda e Direita, Quartos...)
std::vector<HWND> Outras(HWND target, size_t n) {
    std::vector<HWND> v;
    auto mon=MonitorFromWindow(target,MONITOR_DEFAULTTONEAREST);
    for (HWND h = GetTopWindow(nullptr); h && v.size() < n; h = GetWindow(h, GW_HWNDNEXT)) {
        if(h==target||!TileEligible(h)||MonitorFromWindow(h,MONITOR_DEFAULTTONEAREST)!=mon)continue;
        LONG ex = GetWindowLongW(h, GWL_EXSTYLE);
        if (ex & (WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE)) continue;
        if (!(GetWindowLongW(h, GWL_STYLE) & WS_CAPTION) || GetWindowTextLengthW(h) == 0) continue;
        DWORD pid = 0; GetWindowThreadProcessId(h, &pid);
        if (pid == GetCurrentProcessId()) continue;
        BOOL cloaked = FALSE; DwmGetWindowAttribute(h, 14 /*DWMWA_CLOAKED*/, &cloaked, sizeof(cloaked));
        if (cloaked) continue;
        v.push_back(h);
    }
    return v;
}

// Nonmodal companion picker. No windows are moved until an explicit choice.
namespace picker {
struct Entry {HWND h;DWORD pid;std::wstring title;HTHUMBNAIL thumb=nullptr;};
HWND wnd=nullptr,target=nullptr;DWORD pid=0;HMONITOR monitor=nullptr;
int side=41,page=0,selected=-1;std::vector<Entry> entries;
splitpicker::Click click;
bool open=false,closing=false;GUID desktop{};
bool CurrentDesktop(HWND h,GUID& id){
 IVirtualDesktopManager* mgr=nullptr;
 if(FAILED(CoCreateInstance(CLSID_VirtualDesktopManager,nullptr,CLSCTX_ALL,IID_PPV_ARGS(&mgr))))return false;
 BOOL current=FALSE;
 bool ok=SUCCEEDED(mgr->IsWindowOnCurrentVirtualDesktop(h,&current))&&current&&SUCCEEDED(mgr->GetWindowDesktopId(h,&id));
 mgr->Release();return ok;
}
bool Eligible(HWND h,DWORD p){
 if(!SameTarget(h,p)||!TileEligible(h)||!IsWindowVisible(h)||IsZoomed(h)||GetPropW(h,L"MacJanelaAmpliada")||
    MonitorFromWindow(h,MONITOR_DEFAULTTONULL)!=monitor||palco::Estacionada(h))return false;
 LONG_PTR ex=GetWindowLongPtrW(h,GWL_EXSTYLE);if(ex&(WS_EX_TOPMOST|WS_EX_TOOLWINDOW|WS_EX_NOACTIVATE))return false;
 DWORD cloak=0;DwmGetWindowAttribute(h,DWMWA_CLOAKED,&cloak,sizeof(cloak));return !cloak;
}
bool SourceValid(){
 GUID id{};return Eligible(target,pid)&&CurrentDesktop(target,id)&&IsEqualGUID(id,desktop);
}
void FreeThumbs(){for(auto& e:entries)if(e.thumb){DwmUnregisterThumbnail(e.thumb);e.thumb=nullptr;}}
void Close(){
 if(!open||closing)return;closing=true;open=false;
 click.Cancel();if(GetCapture()==wnd)ReleaseCapture();
 FreeThumbs();KillTimer(wnd,1);ShowWindow(wnd,SW_HIDE);
 entries.clear();target=nullptr;pid=0;monitor=nullptr;selected=-1;closing=false;
}
RECT Area(){RECT r{};GetClientRect(wnd,&r);return {16,72,r.right-16,r.bottom-58};}
RECT Card(int slot){
 auto r=splitpicker::Cell(Area(),slot);InflateRect(&r,-8,-8);return r;
}
RECT Preview(int slot){auto r=Card(slot);InflateRect(&r,-10,-10);r.bottom-=34;return r;}
RECT Footer(int i){RECT r{};GetClientRect(wnd,&r);LONG x=r.right/2+(i-1)*100;return {x-46,r.bottom-46,x+46,r.bottom-12};}
void Thumbs(){
 FreeThumbs();
 for(int i=0;i<splitpicker::Count((int)entries.size(),page);i++){
  auto& e=entries[splitpicker::Index((int)entries.size(),page,i)];DWORD affinity=0;
  if(!Eligible(e.h,e.pid)||(GetWindowDisplayAffinity(e.h,&affinity)&&affinity))continue;
  if(FAILED(DwmRegisterThumbnail(wnd,e.h,&e.thumb))||!e.thumb){e.thumb=nullptr;continue;}
  SIZE size{};RECT r=Preview(i);
  if(FAILED(DwmQueryThumbnailSourceSize(e.thumb,&size))||size.cx<=0||size.cy<=0||r.right<=r.left||r.bottom<=r.top){DwmUnregisterThumbnail(e.thumb);e.thumb=nullptr;continue;}
  double sc=std::min(double(r.right-r.left)/size.cx,double(r.bottom-r.top)/size.cy);
  LONG w=std::max<LONG>(1,(LONG)(size.cx*sc)),h=std::max<LONG>(1,(LONG)(size.cy*sc));
  LONG x=r.left+(r.right-r.left-w)/2,y=r.top+(r.bottom-r.top-h)/2;
  DWM_THUMBNAIL_PROPERTIES t{};t.dwFlags=DWM_TNP_RECTDESTINATION|DWM_TNP_VISIBLE|DWM_TNP_OPACITY;
  t.rcDestination={x,y,x+w,y+h};t.fVisible=TRUE;t.opacity=255;
  if(FAILED(DwmUpdateThumbnailProperties(e.thumb,&t))){DwmUnregisterThumbnail(e.thumb);e.thumb=nullptr;}
 }
}
void Paint(HWND h){
 PAINTSTRUCT ps{};HDC dc=BeginPaint(h,&ps);RECT r{};GetClientRect(h,&r);
 bool dark=ui::Dark();
 COLORREF bg=dark?RGB(35,36,40):RGB(235,237,241),card=dark?RGB(56,58,63):RGB(255,255,255);
 COLORREF fg=dark?RGB(240,242,245):RGB(29,31,35),muted=dark?RGB(179,183,191):RGB(94,98,108);
 auto fill=[&](RECT box,COLORREF color){HBRUSH br=CreateSolidBrush(color);if(br){FillRect(dc,&box,br);DeleteObject(br);}};
 HFONT font=CreateFontW(-18,0,0,0,FW_NORMAL,0,0,0,DEFAULT_CHARSET,OUT_DEFAULT_PRECIS,CLIP_DEFAULT_PRECIS,CLEARTYPE_QUALITY,DEFAULT_PITCH,L"Segoe UI");
 HGDIOBJ old=font?SelectObject(dc,font):nullptr;SetBkMode(dc,TRANSPARENT);
 auto txt=[&](std::wstring text,RECT box,COLORREF color,UINT format){SetTextColor(dc,color);DrawTextW(dc,text.c_str(),-1,&box,format|DT_SINGLELINE|DT_VCENTER|DT_END_ELLIPSIS|DT_NOPREFIX);};
 fill(r,bg);
 txt(TrPick(L"Escolha outro aplicativo",L"Choose another application"),{20,12,r.right-20,44},fg,DT_CENTER);
 txt(TrPick(L"Selecione uma janela para a Tela Dividida",L"Select a window for Split View"),{20,44,r.right-20,68},muted,DT_CENTER);
 for(int i=0;i<splitpicker::Count((int)entries.size(),page);i++){
  int k=splitpicker::Index((int)entries.size(),page,i);auto& e=entries[k];RECT box=Card(i);
  fill(box,k==selected?RGB(44,112,212):card);InflateRect(&box,-3,-3);fill(box,card);
  auto prev=Preview(i);fill(prev,dark?RGB(28,30,34):RGB(218,222,229));
  if(!e.thumb)txt(TrPick(L"Janela",L"Window"),prev,muted,DT_CENTER);
  txt(e.title,{box.left+8,prev.bottom+3,box.right-8,box.bottom-3},fg,DT_CENTER);
 }
 for(int i=0;i<3;i++){auto box=Footer(i);fill(box,card);std::wstring label=i==0?L"<":i==2?L">":TrPick(L"Cancelar",L"Cancel");txt(label,box,fg,DT_CENTER);}
 auto status=std::to_wstring(page+1)+L" / "+std::to_wstring(splitpicker::Pages((int)entries.size()));
 txt(status,{16,r.bottom-46,120,r.bottom-12},muted,DT_LEFT);
 if(old)SelectObject(dc,old);if(font)DeleteObject(font);EndPaint(h,&ps);
}
int Action(long x,long y){
 for(int i=0;i<3;i++)if(splitpicker::Contains(Footer(i),x,y))return 100+i;
 int k=splitpicker::Hit(Area(),(int)entries.size(),page,x,y);
 if(k>=0&&!splitpicker::Contains(Card(k%splitpicker::PageSize),x,y))return -1;
 return k;
}
void Page(int delta){
 click.Cancel();if(GetCapture()==wnd)ReleaseCapture();
 int next=std::clamp(page+delta,0,std::max(0,splitpicker::Pages((int)entries.size())-1));
 if(next!=page){page=next;selected=page*splitpicker::PageSize;Thumbs();InvalidateRect(wnd,nullptr,FALSE);}
}
void Choose(int k){
 if(k<0||k>=(int)entries.size()||!SourceValid()||!Eligible(entries[k].h,entries[k].pid)){Close();return;}
 auto e=entries[k];GUID id{};
 if(!CurrentDesktop(e.h,id)||!IsEqualGUID(id,desktop)){Close();return;}
 HWND first=target;int dir=side;Close();
 mesas::StartSplit(dir==41?first:e.h,dir==41?e.h:first);
}
LRESULT CALLBACK Proc(HWND h,UINT m,WPARAM w,LPARAM l){
 switch(m){
 case WM_PAINT:Paint(h);return 0;
 case WM_ERASEBKGND:return 1;
 case WM_ACTIVATE:if(LOWORD(w)==WA_INACTIVE)Close();return 0;
 case WM_CLOSE:Close();return 0;
 case WM_TIMER:
  if(!open)return 0;
  if(bloqueio::Active()||jogo::Ativo()||missioncontrol::IsOpen()||!SourceValid()){Close();return 0;}
  // If any source changed identity or visibility, cancel rather than selecting stale content.
  for(auto& e:entries){
   if(!Eligible(e.h,e.pid)){Close();return 0;}
   DWORD affinity=0;if(e.thumb&&GetWindowDisplayAffinity(e.h,&affinity)&&affinity){DwmUnregisterThumbnail(e.thumb);e.thumb=nullptr;InvalidateRect(h,nullptr,FALSE);}
  }
  return 0;
 case WM_MOUSEMOVE:{
  int k=splitpicker::Hit(Area(),(int)entries.size(),page,GET_X_LPARAM(l),GET_Y_LPARAM(l));
  if(k>=0&&k!=selected){selected=k;InvalidateRect(h,nullptr,FALSE);}return 0;}
 case WM_LBUTTONDOWN:
  if(open){click.Begin(Action(GET_X_LPARAM(l),GET_Y_LPARAM(l)));if(click.pressed>=0)SetCapture(h);}return 0;
 case WM_LBUTTONUP:{
  if(!open)return 0;
  int k=click.End(Action(GET_X_LPARAM(l),GET_Y_LPARAM(l)));
  if(GetCapture()==h)ReleaseCapture();
  if(k==101)Close();else if(k==100||k==102)Page(k==100?-1:1);else if(k>=0)Choose(k);
  return 0;}
 case WM_CAPTURECHANGED:case WM_CANCELMODE:click.Cancel();return 0;
 case WM_MOUSEWHEEL:Page(GET_WHEEL_DELTA_WPARAM(w)>0?-1:1);return 0;
 case WM_KEYDOWN:
  if(!open||entries.empty())return 0;
  if(w==VK_ESCAPE){Close();return 0;}
  if(w==VK_RETURN){Choose(selected);return 0;}
  if(w==VK_PRIOR||w==VK_NEXT){Page(w==VK_PRIOR?-1:1);return 0;}
  if(w==VK_LEFT||w==VK_RIGHT||w==VK_UP||w==VK_DOWN||w==VK_TAB){
   int step=w==VK_LEFT?-1:w==VK_RIGHT||w==VK_TAB?1:w==VK_UP?-3:3;
   int n=std::clamp(selected+step,0,(int)entries.size()-1);
   int pg=n/splitpicker::PageSize;if(pg!=page){page=pg;Thumbs();}selected=n;InvalidateRect(h,nullptr,FALSE);return 0;
  }return 0;
 }
 return DefWindowProcW(h,m,w,l);
}
bool Show(HWND first,int direction){
 if(open||!mesas::SplitEnabled()||mesas::Busy()||mesas::SplitInProgress())return false;
 target=first;GetWindowThreadProcessId(target,&pid);monitor=MonitorFromWindow(target,MONITOR_DEFAULTTONULL);
 if(!monitor||!Eligible(target,pid)||!CurrentDesktop(target,desktop))return false;
 side=direction;page=0;selected=0;entries.clear();
 for(auto h:Outras(first,32)){
  DWORD p=0;GetWindowThreadProcessId(h,&p);
  GUID id{};wchar_t title[160]{};
  if(!Eligible(h,p)||!CurrentDesktop(h,id)||!IsEqualGUID(id,desktop)||!GetWindowTextW(h,title,160))continue;
  entries.push_back({h,p,title,nullptr});
 }
 if(entries.empty())return false;
 MONITORINFO mi{sizeof(mi)};if(!GetMonitorInfoW(monitor,&mi)){entries.clear();return false;}
 if(!wnd){
  WNDCLASSW wc{};wc.lpfnWndProc=Proc;wc.hInstance=shell::inst;wc.lpszClassName=L"ShellSplitPickerLocal";wc.hCursor=LoadCursorW(nullptr,IDC_ARROW);
  RegisterClassW(&wc);
  wnd=CreateWindowExW(WS_EX_TOOLWINDOW|WS_EX_TOPMOST,wc.lpszClassName,L"Split View",WS_POPUP,0,0,0,0,nullptr,nullptr,shell::inst,nullptr);
  if(!wnd){entries.clear();return false;}
  apps::ours.push_back(wnd);DWORD corner=2;DwmSetWindowAttribute(wnd,33,&corner,sizeof(corner));
 }
 auto a=displaypolicy::Work(mi.rcMonitor,shell::WorkAreaFor(monitor));
 LONG width=std::min<LONG>(920,a.right-a.left-32),height=std::min<LONG>(600,a.bottom-a.top-32);
 if(width<420||height<320){entries.clear();return false;}
 click.Cancel();open=true;
 SetWindowPos(wnd,HWND_TOPMOST,a.left+(a.right-a.left-width)/2,a.top+(a.bottom-a.top-height)/2,width,height,SWP_SHOWWINDOW);
 SetForegroundWindow(wnd);
 if(GetForegroundWindow()!=wnd){Close();return false;}
 SetFocus(wnd);Thumbs();InvalidateRect(wnd,nullptr,FALSE);SetTimer(wnd,1,500,nullptr);return true;
}
} // namespace picker

}  // namespace

void Executar(HWND target, int id);

void tiling::Do(int id) { if(SameTarget(g_target,g_targetPid))Executar(g_target,id); }
void tiling::FullScreenSub() {
    if(g_sub||!g_wnd||!SameTarget(g_target,g_targetPid))return;
    if(!g_subWnd){
        WNDCLASSW wc{};wc.lpfnWndProc=SubProc;wc.hInstance=shell::inst;wc.lpszClassName=L"ShellMenuVerdeFullScreen";wc.hCursor=LoadCursorW(nullptr,IDC_ARROW);
        RegisterClassW(&wc);
        g_subWnd=CreateWindowExW(WS_EX_TOPMOST|WS_EX_TOOLWINDOW|WS_EX_NOACTIVATE|WS_EX_NOREDIRECTIONBITMAP,wc.lpszClassName,L"",WS_POPUP,0,0,10,10,g_wnd,nullptr,shell::inst,nullptr);
        if(!g_subWnd)return;
        g_subSurface.hwnd=g_subWnd;apps::ours.push_back(g_subWnd);
        DWORD c=1;COLORREF none=0xFFFFFFFE;DwmSetWindowAttribute(g_subWnd,33,&c,sizeof(c));DwmSetWindowAttribute(g_subWnd,34,&none,sizeof(none));
    }
    RECT wr{};GetWindowRect(g_wnd,&wr);
    MONITORINFO mi{sizeof(mi)};if(!GetMonitorInfoW(MonitorFromWindow(g_wnd,MONITOR_DEFAULTTONEAREST),&mi))return;
    float sc=ui::Scale(g_wnd);
    int sw=(int)std::lround(SUB_W*sc),sh=(int)std::lround((2*SUB_PAD+SubCount()*SUB_ROW)*sc);
    int x=wr.right-2,y=wr.top+(int)std::lround((Y_FS-5)*sc);
    if(x+sw>mi.rcWork.right)x=wr.left-sw+2;
    x=std::clamp(x,(int)mi.rcWork.left,std::max((int)mi.rcWork.left,(int)mi.rcWork.right-sw));
    y=std::clamp(y,(int)mi.rcWork.top,std::max((int)mi.rcWork.top,(int)mi.rcWork.bottom-sh));
    g_sub=true;g_subHover=-1;g_outsideAt=0;
    SetWindowPos(g_subWnd,HWND_TOPMOST,x,y,sw,sh,SWP_NOACTIVATE|SWP_SHOWWINDOW);
    Paint();PaintSub();
}

void verde::Show(HWND target, POINT pt) {
    if (picker::open||!IsWindow(target)||IsHungAppWindow(target)) return;
    DWORD pid=0;GetWindowThreadProcessId(target,&pid);
    if (liquid::On()) { tiling::Show(target, pt); return; }
    if (!g_owner) {
        WNDCLASSW wc{}; wc.lpfnWndProc = OwnerProc; wc.hInstance = shell::inst; wc.lpszClassName = L"ShellMenuVerde";
        RegisterClassW(&wc);
        g_owner = CreateWindowExW(WS_EX_TOOLWINDOW, wc.lpszClassName, L"", WS_POPUP, 0, 0, 0, 0, nullptr, nullptr, shell::inst, nullptr);
        apps::ours.push_back(g_owner);
    }
    auto MI = [](const std::wstring& l, int id) { ctxmenu::Item i; i.label = l; i.id = id; return i; };
    ctxmenu::Item sep; sep.separator = true;
    std::vector<ctxmenu::Item> m = {
        MI(Tr(L"Preencher"), 1), MI(Tr(L"Centralizar"), 2), sep,
        MI(Tr(L"Esquerda"), 10), MI(Tr(L"Direita"), 11), MI(Tr(L"Parte de Cima"), 12), MI(Tr(L"Parte de Baixo"), 13), sep,
        MI(Tr(L"Superior Esquerdo"), 20), MI(Tr(L"Superior Direito"), 21), MI(Tr(L"Inferior Esquerdo"), 22), MI(Tr(L"Inferior Direito"), 23),
    };
    if(mesas::SplitMember(target)){m.clear();m.push_back(MI(TrPick(L"Sair da Tela Dividida",L"Exit Split View"),43));}
    else if(mesas::SplitEnabled()){
        m.push_back(sep);m.push_back(MI(Tr(L"Tela Inteira"),40));
        m.push_back(MI(Tr(L"Esquerda da Tela"),41));m.push_back(MI(Tr(L"Direita da Tela"),42));
    }
    ctxmenu::PlainNext();
    SetForegroundWindow(g_owner);
    int id = ctxmenu::ShowItems(g_owner, pt, m);
    if(id&&SameTarget(target,pid))Executar(target,id);
}

void Executar(HWND target,int id){
    if(!id||!IsWindow(target)||IsHungAppWindow(target)||bloqueio::Active()||jogo::Ativo())return;
    if(id==43){mesas::EndSplit();return;}
    if(id==41||id==42){
        if(!mesas::SplitEnabled()||!TileEligible(target)||mesas::Busy())return;
        picker::Show(target,id);return;
    }
    if(id==40){
        HWND curFg = GetForegroundWindow();
        DWORD ft = curFg ? GetWindowThreadProcessId(curFg, nullptr) : 0, tt = GetWindowThreadProcessId(target, nullptr), me = GetCurrentThreadId();
        bool a1 = ft && ft != me && AttachThreadInput(me, ft, TRUE);
        bool a2 = tt && tt != me && tt != ft && AttachThreadInput(me, tt, TRUE);
        SetForegroundWindow(target);
        if (a2) AttachThreadInput(me, tt, FALSE);
        if (a1) AttachThreadInput(me, ft, FALSE);
        if(mesas::QueueZoom(target))return;
        if(!mesas::Managed(target))ShowWindowAsync(target,SW_MAXIMIZE);
        return;
    }
    if(!TileEligible(target)||mesas::Busy())return;
    HMONITOR hm=MonitorFromWindow(target,MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{sizeof(mi)};if(!GetMonitorInfoW(hm,&mi))return;
    RECT a=displaypolicy::Work(mi.rcMonitor,shell::WorkAreaFor(hm));
    if(id==2){
        RECT wr{},v=Visible(target,wr);if(!displaypolicy::Valid(v))return;
        LONG w=std::min(v.right-v.left,a.right-a.left),hh=std::min(v.bottom-v.top,a.bottom-a.top);
        LONG x=a.left+(a.right-a.left-w)/2,y=a.top+(a.bottom-a.top-hh)/2;
        Place(target,{x,y,x+w,y+hh});SetForegroundWindow(target);return;
    }
    auto plan=greenlayout::Layout(a,id);
    if(!plan.count)return;
    auto others=Outras(target,plan.count-1);
    // No implicit cross-display moves. If fewer apps qualify, leave remaining slots empty.
    if(!Place(target,plan.rects[0]))return;
    for(size_t i=0;i<others.size();++i)Place(others[i],plan.rects[i+1]);
    SetForegroundWindow(target);
    Log(L"menu verde: layout %d requested on same display",id);
}
