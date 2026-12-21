// Estilo Mac com Windows.UI.Composition: foto, nome, dica e pílula do PIN viram visuais do compositor presos à
// própria janela da tela de logon (DesktopWindowTarget por cima do DirectUI). As animações (subida com mola,
// pílula aparecendo, tremida só da pílula) rodam no compositor, fora do laço de pintura do DirectUI.
// O conteúdo de cada visual é desenhado com Direct2D em superfícies de composição.
#include <windows.h>
#include <timeapi.h>  // timeBeginPeriod: animações com passo fino
#pragma comment(lib, "winmm.lib")
#include <unknwn.h>
#include <d3d11.h>
#include <d2d1_1.h>
#include <d2d1effects.h>
#include <dwrite.h>
#include <wincodec.h>
#include <DispatcherQueue.h>
#include <windows.ui.composition.interop.h>
#include <windows.ui.composition.desktop.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Numerics.h>
#include <winrt/Windows.System.h>
#include <winrt/Windows.UI.h>
#include <winrt/Windows.UI.Composition.h>
#include <winrt/Windows.UI.Composition.Desktop.h>
#include <winrt/Windows.Graphics.DirectX.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <cmath>
#include <cwchar>
#include <string>
#include <vector>
#include <shlwapi.h>
#include <cstdio>
#include <share.h>
#include "macidioma.h"
#include "macsimbolo.h"
#include "maclayout-v14.h"
#pragma comment(lib, "shlwapi.lib")
#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "d2d1.lib")
#pragma comment(lib, "dwrite.lib")
#pragma comment(lib, "windowscodecs.lib")
#pragma comment(lib, "dxguid.lib")
#pragma comment(lib, "windowsapp.lib")
#pragma comment(lib, "CoreMessaging.lib")
#pragma comment(lib, "mfplat.lib")
#pragma comment(lib, "mfreadwrite.lib")
#pragma comment(lib, "mfuuid.lib")

namespace wuc = winrt::Windows::UI::Composition;
namespace wfn = winrt::Windows::Foundation::Numerics;
using winrt::com_ptr;

void MacCompLog(const wchar_t* msg);  // logonframe.cpp

// escala dos elementos para qualquer resolução: tamanho em pontos (DPI) como no Mac, ajustado de leve pela altura
// lógica da tela (1080 = 1; 768 -> 0,85; 1440 -> 1,15; 2160 lógico -> 1,25). Posições ficam em fração da altura.
static float MacEscala(int alturaPx, UINT dpi)
{
	float k = (dpi ? dpi : 96) / 96.f;
	// como no Mac: tamanhos fixos em pontos, só seguem o DPI (antes cresciam/encolhiam com a altura da tela;
	// em 1440x900 o relógio e a pílula ficavam menores que os do macOS 27)
	(void)alturaPx;
	return k;
}


void MacCompTryFadeIn(bool force);
namespace
{
	struct State
	{
		HWND host = nullptr;
		winrt::Windows::System::DispatcherQueueController queue{ nullptr };
		wuc::Compositor compositor{ nullptr };
		wuc::Desktop::DesktopWindowTarget target{ nullptr };
		wuc::CompositionGraphicsDevice gfx{ nullptr };
		com_ptr<ID2D1Factory1> d2d;
		com_ptr<ID2D1Device> d2dDevice;
		com_ptr<IDWriteFactory> dw;
		com_ptr<IWICImagingFactory> wic;
		wuc::ContainerVisual root{ nullptr };
		wuc::ContainerVisual block{ nullptr };  // foto + nome + dica + pílula: é ele que sobe
		wuc::SpriteVisual avatar{ nullptr }, name{ nullptr }, hint{ nullptr }, pill{ nullptr }, link{ nullptr };
		wuc::CompositionDrawingSurface avatarS{ nullptr }, nameS{ nullptr }, hintS{ nullptr }, pillS{ nullptr }, linkS{ nullptr };
		bool linkShown = false;
		std::wstring aviso;  // aviso no lugar do "esqueci o PIN" (ex.: muitas tentativas, espere)
		bool pin = true;  // o campo aberto é de PIN (senão é senha): muda a dica da pílula
		wuc::SpriteVisual caret{ nullptr };
		wuc::SpriteVisual black{ nullptr };  // desligar/reiniciar: a tela escurece como no Mac
		bool wantIn = true;      // falta o fade in de entrada (espera o 1º quadro do vídeo)
		int frames = 0;          // quadros do vídeo já desenhados
		UINT_PTR inTimer = 0;
		UINT_PTR caretTimer = 0;
		bool caretOn = true;
		RECT pillRc = {};       // pílula na posição final (cliente da janela)
		// vídeo de fundo (papel dinâmico) e a camada com relógio/data/ícones por cima dele
		wuc::SpriteVisual video{ nullptr }, top{ nullptr }, limpo{ nullptr };  // limpo: só o papel, para a saída
		wuc::CompositionDrawingSurface videoS{ nullptr }, topS{ nullptr }, limpoS{ nullptr };
		com_ptr<IMFSourceReader> reader;
		UINT vw = 0, vh = 0;
		LONGLONG vStart = 0;   // relógio do vídeo
		DWORD vTick0 = 0;
		DWORD vResumeMs = 0;
		UINT_PTR vTimer = 0;
		std::wstring videoPath;
		std::wstring aerialDir;
		std::wstring aerialMovPath;
		std::vector<BYTE> lastFrameBgra;
		UINT lastFrameW = 0, lastFrameH = 0;
		float visualH = 1080.f; // viewport height for presentation only
		float d = 1;            // escala do DPI
		float lift = 56;        // quanto o bloco fica mais baixo antes de abrir
		bool revealed = false, visible = false, ok = false;
		int dots = 0;
		// conferindo a senha: o "girador" da Apple (12 raios) no lugar da seta
		wuc::SpriteVisual spin{ nullptr };
		wuc::CompositionDrawingSurface spinS{ nullptr };
		UINT_PTR spinTimer = 0;
		int spinStep = 0;
		bool busy = false;
		std::wstring userName;
		com_ptr<ID2D1Bitmap> glassSrc;  // não usado entre dispositivos; o vidro vem em pixels
		BYTE* glassPix = nullptr; int glassW = 0, glassH = 0;  // fundo desfocado já pronto do pedaço da pílula
		BYTE* avatarPix = nullptr; int avatarSize = 0;
		// barra de baixo: Trocar Usuário, Repouso, Reiniciar, Desligar (ícone + nome, centrada)
		wuc::SpriteVisual bar{ nullptr };
		wuc::CompositionDrawingSurface barS{ nullptr };
		int barMask = -1;
		float barW = 0, barH = 0, barD = 0;
		RECT barOpts = {};  // ícones do Windows no canto de cima (o Trocar Usuário fica à esquerda deles)
		// menu de energia estilo Mac (no lugar do menu do Windows)
		wuc::SpriteVisual menu{ nullptr };
		wuc::CompositionDrawingSurface menuS{ nullptr };
		std::wstring menuItems[8];
		int menuCount = 0, menuSep = -1, menuHot = -1;
		RECT menuRc = {};          // na janela
		float menuRowY[8] = {};    // topo de cada linha, relativo ao menu
		float menuRowH = 0;
		// aviso estilo Mac (alerta no centro com dois botões)
		wuc::SpriteVisual alert{ nullptr };
		wuc::CompositionDrawingSurface alertS{ nullptr };
		bool alertOpen = false;
		RECT alertBtn[2] = {};  // 0 = Cancelar, 1 = confirmar (na janela)
		RECT barHit[4] = {};
	};
	State g;

	void Log(const wchar_t* fmt, ...)
	{
		wchar_t m[512];
		va_list a;
		va_start(a, fmt);
		_vsnwprintf_s(m, _TRUNCATE, fmt, a);
		va_end(a);
		MacCompLog(m);
	}

	wuc::CompositionDrawingSurface NewSurface(float w, float h)
	{
		return g.gfx.CreateDrawingSurface({ w, h }, winrt::Windows::Graphics::DirectX::DirectXPixelFormat::B8G8R8A8UIntNormalized,
			winrt::Windows::Graphics::DirectX::DirectXAlphaMode::Premultiplied);
	}

	template <class F> void Draw(wuc::CompositionDrawingSurface const& s, F&& fn)
	{
		auto interop = s.as<ABI::Windows::UI::Composition::ICompositionDrawingSurfaceInterop>();
		com_ptr<ID2D1DeviceContext> dc;
		POINT off{};
		if (FAILED(interop->BeginDraw(nullptr, __uuidof(ID2D1DeviceContext), dc.put_void(), &off)))
			return;
		dc->SetTransform(D2D1::Matrix3x2F::Translation((float)off.x, (float)off.y));
		dc->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
		dc->Clear(D2D1::ColorF(0, 0, 0, 0));
		fn(dc.get());
		interop->EndDraw();
	}

	com_ptr<IDWriteTextLayout> Layout(const wchar_t* s, const wchar_t* fam, float size, DWRITE_FONT_WEIGHT wt, float boxW)
	{
		com_ptr<IDWriteTextFormat> tf;
		if (FAILED(g.dw->CreateTextFormat(fam, nullptr, wt, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, size, MacIdiomaLocale(), tf.put())))
			return nullptr;
		tf->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
		tf->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
		com_ptr<IDWriteTextLayout> l;
		g.dw->CreateTextLayout(s, (UINT32)wcslen(s), tf.get(), boxW, 4000, l.put());
		return l;
	}

	// texto centrado em (cx, cy) pela tinta, com sombra leve
	void Text(ID2D1DeviceContext* dc, const wchar_t* s, const wchar_t* fam, float size, DWRITE_FONT_WEIGHT wt, float cx, float cy, float a, float boxW)
	{
		auto l = Layout(s, fam, size, wt, boxW);
		if (!l)
			return;
		DWRITE_OVERHANG_METRICS om{};
		DWRITE_TEXT_METRICS tm{};
		l->GetOverhangMetrics(&om);
		l->GetMetrics(&tm);
		float top = -om.top, bottom = tm.layoutHeight + om.bottom;
		D2D1_POINT_2F p{ cx - boxW / 2, cy - (top + bottom) / 2 };
		com_ptr<ID2D1SolidColorBrush> br;
		dc->CreateSolidColorBrush(D2D1::ColorF(0, 0, 0, 0.22f * a), br.put());
		dc->DrawTextLayout({ p.x, p.y + g.d }, l.get(), br.get());
		br->SetColor(D2D1::ColorF(1, 1, 1, 0.96f * a));
		dc->DrawTextLayout(p, l.get(), br.get());
	}

	wuc::SpriteVisual Sprite(wuc::CompositionDrawingSurface const& s, float w, float h)
	{
		auto v = g.compositor.CreateSpriteVisual();
		v.Size({ w, h });
		auto b = g.compositor.CreateSurfaceBrush(s);
		b.Stretch(wuc::CompositionStretch::None);
		v.Brush(b);
		return v;
	}

	bool InitDevice()
	{
		UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;
		com_ptr<ID3D11Device> d3d;
		// segurança: se a tela anterior caiu antes de funcionar (contador de falhas da dllmain.cpp: esta carga já
		// dividida, o LogonUI chegou a cair em sequência; sem a placa ele não caiu.
		int falhas = 0;
		if (FILE* f = _wfsopen(L"C:\\ProgramData\\AuthUX\\falhas", L"rb", _SH_DENYNO))
		{
			fscanf_s(f, "%d", &falhas);
			fscanf_s(f, "%d", &falhas);
			fclose(f);
		}
		HRESULT hr = falhas >= 2 ? E_ABORT : D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, flags, nullptr, 0, D3D11_SDK_VERSION, d3d.put(), nullptr, nullptr);
		const wchar_t* kind = L"GPU";
		if (FAILED(hr))
		{
			hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, flags, nullptr, 0, D3D11_SDK_VERSION, d3d.put(), nullptr, nullptr);
			kind = L"WARP (sem GPU)";
		}
		if (FAILED(hr))
			return false;
		Log(L"composição: Direct3D em %s", kind);
		if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, __uuidof(ID2D1Factory1), nullptr, g.d2d.put_void())))
			return false;
		auto dxgi = d3d.as<IDXGIDevice>();
		if (FAILED(g.d2d->CreateDevice(dxgi.get(), g.d2dDevice.put())))
			return false;
		auto interop = g.compositor.as<ABI::Windows::UI::Composition::ICompositorInterop>();
		winrt::com_ptr<ABI::Windows::UI::Composition::ICompositionGraphicsDevice> dev;
		if (FAILED(interop->CreateGraphicsDevice(g.d2dDevice.get(), dev.put())))
			return false;
		g.gfx = dev.as<wuc::CompositionGraphicsDevice>();
		return true;
	}

	void RedrawPill()
	{
		if (!g.pillS)
			return;
		float w = (float)(g.pillRc.right - g.pillRc.left), h = (float)(g.pillRc.bottom - g.pillRc.top);
		float d = g.d;
		int dots = g.dots;
		Draw(g.pillS, [&](ID2D1DeviceContext* dc) {
			float rad = h / 2;
			D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(D2D1::RectF(0, 0, w, h), rad, rad);
			com_ptr<ID2D1SolidColorBrush> br;
			dc->CreateSolidColorBrush(D2D1::ColorF(1, 1, 1, 1), br.put());
			if (g.glassPix)
			{
				com_ptr<ID2D1Bitmap> glass;
				dc->CreateBitmap(D2D1::SizeU(g.glassW, g.glassH), g.glassPix, g.glassW * 4,
					D2D1::BitmapProperties(D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED)), glass.put());
				if (glass)
				{
					com_ptr<ID2D1BitmapBrush> gb;
					dc->CreateBitmapBrush(glass.get(), gb.put());
					if (gb)
						dc->FillRoundedRectangle(rr, gb.get());
				}
			}
			// Clean borderless frosted translucent password pill (matching macOS lock screen — no neon border)
			br->SetColor(D2D1::ColorF(0, 0, 0, 0.14f));
			dc->FillRoundedRectangle(rr, br.get());
			br->SetColor(D2D1::ColorF(1, 1, 1, 0.24f));
			dc->FillRoundedRectangle(rr, br.get());
			float my = h / 2;
			if (dots == 0)
			{
				const wchar_t* hintIn = MacTxt(g.pin ? MT_DigitePin : MT_DigiteSenha);
				float fs = 12.5f * d;
				if (auto l = Layout(hintIn, L"SF Pro Text", fs, DWRITE_FONT_WEIGHT_REGULAR, 200 * d))
				{
					DWRITE_TEXT_METRICS tm{};
					l->GetMetrics(&tm);
					DWRITE_LINE_METRICS lm{};
					UINT32 lines = 0;
					l->GetLineMetrics(&lm, 1, &lines);
					// centro pela altura das maiúsculas (como o Mac): a perna do "g" não puxa o texto para cima
					float cap = 0.70f * fs;
					com_ptr<IDWriteFontCollection> fc;
					if (SUCCEEDED(g.dw->GetSystemFontCollection(fc.put())))
					{
						UINT32 idx = 0;
						BOOL exists = FALSE;
						com_ptr<IDWriteFontFamily> fam;
						com_ptr<IDWriteFont> font;
						if (SUCCEEDED(fc->FindFamilyName(L"SF Pro Text", &idx, &exists)) && exists
							&& SUCCEEDED(fc->GetFontFamily(idx, fam.put()))
							&& SUCCEEDED(fam->GetFirstMatchingFont(DWRITE_FONT_WEIGHT_REGULAR, DWRITE_FONT_STRETCH_NORMAL, DWRITE_FONT_STYLE_NORMAL, font.put())))
						{
							DWRITE_FONT_METRICS fm{};
							font->GetMetrics(&fm);
							if (fm.designUnitsPerEm)
								cap = fs * fm.capHeight / fm.designUnitsPerEm;
						}
					}
					br->SetColor(D2D1::ColorF(1, 1, 1, 0.72f));
					// Flush right next to the caret at 14.5*d (starting right at 'E')
					float left = 16.f * d;
					dc->DrawTextLayout({ left + tm.width / 2 - 100 * d, my + cap / 2 - lm.baseline }, l.get(), br.get());
				}
			}
			br->SetColor(D2D1::ColorF(1, 1, 1, 0.96f));
			for (int i = 0; i < dots && i < 16 && 16 * d + i * 9.5f * d < w - 30 * d; ++i)
				dc->FillEllipse(D2D1::Ellipse({ 16 * d + i * 9.5f * d, my }, 2.9f * d, 2.9f * d), br.get());
			if (dots == 0 || g.busy)
				return;  // seta só com algo digitado (e não enquanto confere: lá fica o girador)
			// Circular submit arrow button (matching macOS lock screen password capsule)
			{
				float acx = w - rad, acy = my, ar = rad - 3.5f * d;
				br->SetColor(D2D1::ColorF(1, 1, 1, 0.58f));
				dc->DrawEllipse(D2D1::Ellipse({ acx, acy }, ar, ar), br.get(), 1.1f * d);
				float aw = ar * 0.46f;
				br->SetColor(D2D1::ColorF(1, 1, 1, 0.88f));
				dc->DrawLine({ acx - aw, acy }, { acx + aw, acy }, br.get(), 1.35f * d);
				dc->DrawLine({ acx + aw * 0.15f, acy - aw * 0.75f }, { acx + aw, acy }, br.get(), 1.35f * d);
				dc->DrawLine({ acx + aw * 0.15f, acy + aw * 0.75f }, { acx + aw, acy }, br.get(), 1.35f * d);
			}
		});
	}

    float V14AvatarSize(){return v14layout::Selected(0,g.visualH).avatarDiameter;}
    float V14AvatarSurface(){return V14AvatarSize()+4*g.d;}
    float V14NameHeight(){return v14layout::Selected(0,g.visualH).nameSize*2+4*g.d;}
    void RedrawStatic()
    {
        float d=g.d;
        float aw=V14AvatarSize();
        Draw(g.avatarS,[&](ID2D1DeviceContext* dc){
            com_ptr<ID2D1SolidColorBrush> br;
            if(FAILED(dc->CreateSolidColorBrush(D2D1::ColorF(.56f,.56f,.60f,1),br.put())))return;
            float c=V14AvatarSurface()/2,r=aw/2;
            D2D1_ELLIPSE circle=D2D1::Ellipse({c,c},r,r);
            com_ptr<ID2D1Bitmap> bmp;
            if(g.avatarPix&&g.avatarSize>0)
                dc->CreateBitmap(D2D1::SizeU(g.avatarSize,g.avatarSize),g.avatarPix,g.avatarSize*4,
                    D2D1::BitmapProperties(D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM,D2D1_ALPHA_MODE_PREMULTIPLIED)),bmp.put());
            if(bmp){
                com_ptr<ID2D1BitmapBrush> ab;
                if(SUCCEEDED(dc->CreateBitmapBrush(bmp.get(),ab.put()))){
                    float k=aw/g.avatarSize;
                    ab->SetTransform(D2D1::Matrix3x2F::Scale(k,k)*D2D1::Matrix3x2F::Translation(c-r,c-r));
                    dc->FillEllipse(circle,ab.get());return;
                }
            }
            dc->FillEllipse(circle,br.get());
        });
		Draw(g.nameS, [&](ID2D1DeviceContext* dc) {
			Text(dc, g.userName.c_str(), L"SF Pro Text", v14layout::Selected(0,g.visualH).nameSize, DWRITE_FONT_WEIGHT_BOLD, 200 * d, V14NameHeight()/2, 1.f, 400 * d);
		});
		Draw(g.linkS, [&](ID2D1DeviceContext* dc) {
			if (!g.aviso.empty())
				Text(dc, g.aviso.c_str(), L"SF Pro Text", 11 * d, DWRITE_FONT_WEIGHT_SEMI_BOLD, 200 * d, 14 * d, 0.9f, 400 * d);
			else if (g.linkShown)
				Text(dc, MacTxt(MT_EsqueciPin), L"SF Pro Text", 11 * d, DWRITE_FONT_WEIGHT_SEMI_BOLD, 200 * d, 14 * d, 0.8f, 400 * d);
			else
			{
				const wchar_t* line1 = MacIdioma() == ML_en ? L"Your password is required to" : MacTxt(g.pin ? MT_DigitePin : MT_DigiteSenha);
				const wchar_t* line2 = MacIdioma() == ML_en ? L"log in" : L"";
				Text(dc, line1, L"SF Pro Text", 10.5f * d, DWRITE_FONT_WEIGHT_MEDIUM, 200 * d, 11 * d, 0.90f, 400 * d);
				if (*line2)
					Text(dc, line2, L"SF Pro Text", 10.5f * d, DWRITE_FONT_WEIGHT_MEDIUM, 200 * d, 25 * d, 0.90f, 400 * d);
			}
		});
		Draw(g.hintS, [&](ID2D1DeviceContext* dc) {
			const wchar_t* h = MacTxt(g.pin ? MT_DigitePin : MT_DigiteSenha);
			Text(dc, h, L"SF Pro Text", 11 * d, DWRITE_FONT_WEIGHT_SEMI_BOLD, 200 * d, 14 * d, 0.85f, 400 * d);
		});
	}

	// posições (relativas ao bloco, cuja origem é o canto da pílula final)
	void Place()
	{
		float d = g.d;
		float pw = (float)(g.pillRc.right - g.pillRc.left), ph = (float)(g.pillRc.bottom - g.pillRc.top);
		g.block.Offset({ (float)g.pillRc.left, (float)g.pillRc.top + (g.revealed ? 0.f : g.lift), 0 });
        // Preserve the existing field anchor; only account decoration moves.
        const auto v=v14layout::Selected(0,g.visualH);
        const float aw=V14AvatarSurface(), nh=V14NameHeight();
        g.avatar.Offset({pw/2-aw/2,v.avatarCy-v.fieldTop-aw/2,0});
        g.name.Offset({pw/2-200*d,v.nameInkTop-v.fieldTop+v.nameSize*.35f-nh/2,0});
		g.hint.Offset({ pw / 2 - 200 * d, 17 * d - 14 * d, 0 });
		g.link.Offset({ pw / 2 - 200 * d, ph + 5 * d, 0 });
		g.pill.Offset({ 0, 0, 0 });
		g.pill.Size({ pw, ph });
	}
}

void MacCompBusy(bool busy);

// ---------------------------------------------------------------- API para o resto do AuthUX
bool MacCompInit(HWND host)
{
	if (g.ok || g.host)
		return g.ok;
	g.host = host;
	try
	{
		if (!winrt::Windows::System::DispatcherQueue::GetForCurrentThread())
		{
			DispatcherQueueOptions o{ sizeof(o), DQTYPE_THREAD_CURRENT, DQTAT_COM_STA };
			ABI::Windows::System::IDispatcherQueueController* c = nullptr;
			if (SUCCEEDED(CreateDispatcherQueueController(o, &c)))
				winrt::attach_abi(g.queue, c);
		}
		g.compositor = wuc::Compositor();
		auto interop = g.compositor.as<ABI::Windows::UI::Composition::Desktop::ICompositorDesktopInterop>();
		winrt::com_ptr<ABI::Windows::UI::Composition::Desktop::IDesktopWindowTarget> t;
		winrt::check_hresult(interop->CreateDesktopWindowTarget(host, TRUE, t.put()));
		g.target = t.as<wuc::Desktop::DesktopWindowTarget>();
		winrt::check_hresult(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), (IUnknown**)g.dw.put()));
		if (!InitDevice())
		{
			Log(L"composição: falhou o dispositivo gráfico");
			return false;
		}
		UINT dpi = GetDpiForWindow(host);
		RECT hrc;
		GetClientRect(host, &hrc);
		g.visualH=(float)(hrc.bottom > 0 ? hrc.bottom : 1080);
		g.d = MacEscala(hrc.bottom > 0 ? hrc.bottom : 1080, dpi);
		g.lift = 0.f;
		g.root = g.compositor.CreateContainerVisual();
		g.root.RelativeSizeAdjustment({ 1, 1 });  // a raiz tem o tamanho da janela (o preto usa tamanho relativo)
		g.target.Root(g.root);
		g.block = g.compositor.CreateContainerVisual();
		{
			RECT hrc2;
			GetClientRect(host, &hrc2);
			float W = (float)hrc2.right, H = (float)hrc2.bottom;
			g.videoS = NewSurface(W, H);
			g.video = Sprite(g.videoS, W, H);
			g.video.Opacity(0.f);
			g.topS = NewSurface(W, H);
			g.top = Sprite(g.topS, W, H);
			g.top.Opacity(0.f);
			g.root.Children().InsertAtBottom(g.top);
			g.root.Children().InsertAtBottom(g.video);
			// por cima do fundo e embaixo do bloco do usuário: o papel sem relógio/data, que aparece na saída
			g.limpoS = NewSurface(W, H);
			g.limpo = Sprite(g.limpoS, W, H);
			g.limpo.Opacity(0.f);
			g.root.Children().InsertAbove(g.limpo, g.top);
		}
		g.root.Children().InsertAtTop(g.block);
		g.black = g.compositor.CreateSpriteVisual();
		g.black.Brush(g.compositor.CreateColorBrush(winrt::Windows::UI::ColorHelper::FromArgb(255, 0, 0, 0)));
		{
			RECT hb;
			GetClientRect(host, &hb);
			g.black.Size({ (float)(hb.right > 0 ? hb.right : 8192), (float)(hb.bottom > 0 ? hb.bottom : 8192) });
		}
		g.black.Opacity(1.f);
		g.root.Children().InsertAtTop(g.black);
		float d = g.d;
		g.avatarS = NewSurface(V14AvatarSurface(),V14AvatarSurface());
		g.nameS = NewSurface(400*d,V14NameHeight());
		g.hintS = NewSurface(400 * d, 28 * d);
		g.pillS = NewSurface(155 * d, 26 * d);
		g.linkS = NewSurface(400 * d, 42 * d);
		g.avatar = Sprite(g.avatarS,V14AvatarSurface(),V14AvatarSurface());
		g.name = Sprite(g.nameS,400*d,V14NameHeight());
		g.hint = Sprite(g.hintS, 400 * d, 28 * d);
		g.pill = Sprite(g.pillS, 155 * d, 26 * d);
		g.link = Sprite(g.linkS, 400 * d, 42 * d);
		g.link.Opacity(1.f);
		g.hint.Opacity(0.f);
		g.caret = g.compositor.CreateSpriteVisual();
		g.caret.Brush(g.compositor.CreateColorBrush(winrt::Windows::UI::ColorHelper::FromArgb(235, 255, 255, 255)));
		g.caret.Size({ 1.6f * d, 15 * d });
		g.caret.Opacity(0.f);
		g.pill.Opacity(1.f);
		for (auto v : { (wuc::Visual)g.avatar, (wuc::Visual)g.name, (wuc::Visual)g.hint, (wuc::Visual)g.pill, (wuc::Visual)g.link })
			g.block.Children().InsertAtTop(v);
		g.pill.Children().InsertAtTop(g.caret);
		g.block.Opacity(0.f);
		g.ok = true;
		Log(L"composição pronta (DPI %u)", dpi);
	}
	catch (winrt::hresult_error const& e)
	{
		Log(L"composição: erro 0x%08X %s", (unsigned)e.code(), e.message().c_str());
		g.ok = false;
	}
	return g.ok;
}

void MacCompSetUser(const wchar_t* name, const BYTE* avatarPbgra, int avatarSize)
{
	if (name && *name)
		g.userName = name;
	if (avatarPbgra && avatarSize > 0)
	{
		free(g.avatarPix);
		g.avatarPix = (BYTE*)malloc((size_t)avatarSize * avatarSize * 4);
		if (g.avatarPix)
		{
			memcpy(g.avatarPix, avatarPbgra, (size_t)avatarSize * avatarSize * 4);
			g.avatarSize = avatarSize;
		}
	}
	if (g.ok)
		RedrawStatic();
}

// campo de PIN ou de senha: refaz as dicas ("Digite o PIN" / "Digite a Senha")
void MacCompSetPin(bool pin)
{
	if (!g.ok || pin == g.pin)
		return;
	g.pin = pin;
	RedrawStatic();
	RedrawPill();
}

// pedaço do fundo (já desfocado) atrás da pílula, PBGRA de cima para baixo
void MacCompSetGlass(const BYTE* pbgra, int w, int h)
{
	free(g.glassPix);
	g.glassPix = (BYTE*)malloc((size_t)w * h * 4);
	if (!g.glassPix)
		return;
	memcpy(g.glassPix, pbgra, (size_t)w * h * 4);
	g.glassW = w;
	g.glassH = h;
	if (g.ok)
		RedrawPill();
}

// resolução mudou: refaz as superfícies do bloco no tamanho novo
static void Rescale()
{
	RECT hrc;
	GetClientRect(g.host, &hrc);
	if (hrc.bottom <= 0)
		return;
	float d = MacEscala(hrc.bottom, GetDpiForWindow(g.host));
	if (fabsf(d-g.d)<.01f && fabsf(g.visualH-hrc.bottom)<1.f)return;
	g.visualH=(float)hrc.bottom;
	Log(L"escala %.2f -> %.2f (%dx%d)", g.d, d, (int)hrc.right, (int)hrc.bottom);
	g.d = d;
	g.lift = 0.f;
	auto remake = [&](wuc::SpriteVisual& v, wuc::CompositionDrawingSurface& srf, float w, float h) {
		srf = NewSurface(w, h);
		v.Brush(g.compositor.CreateSurfaceBrush(srf));
		v.Size({ w, h });
	};
	remake(g.avatar,g.avatarS,V14AvatarSurface(),V14AvatarSurface());
	remake(g.name,g.nameS,400*d,V14NameHeight());
	remake(g.hint, g.hintS, 400 * d, 28 * d);
	remake(g.pill, g.pillS, 155 * d, 26 * d);
	remake(g.link, g.linkS, 400 * d, 28 * d);
	g.caret.Size({ 1.6f * d, 15 * d });
}

void MacCompLayout(RECT pillClient, bool visible)
{
	if (!g.ok)
		return;
	if (!visible)  // só esconde: não refaz nada (quem esconde pode não ter a posição, ex.: na lista de usuários)
	{
		g.visible = false;
		MacCompBusy(false);
		g.block.Opacity(0.f);  // sempre: outra parte pode ter mostrado o bloco no meio tempo
		return;
	}
	float before=g.d,beforeH=g.visualH;
	Rescale();
	bool changed = !EqualRect(&pillClient, &g.pillRc) || before != g.d || beforeH!=g.visualH;
	g.pillRc = pillClient;
	if (changed)
	{
		RedrawStatic();
		RedrawPill();
		Place();
		// o cursor fica no meio da altura da pílula: se ele foi posto antes de o campo ter tamanho (altura 0, no
		// logon depois de escolher a conta), ficava 7 px acima da pílula até a primeira tecla
		void MacCompCaret(bool restart);
		MacCompCaret(false);
	}
	if (visible != g.visible)
	{
		g.visible = visible;
		g.block.Opacity(visible ? 1.f : 0.f);
	}
	else if (visible && g.block.Opacity() < 0.99f)
	{
		g.block.Opacity(1.f);
	}
}

void MacCompDots(int n)
{
	if (!g.ok || n == g.dots)
		return;
	g.dots = n;
	RedrawPill();
	void MacCompCaret(bool restart);
	MacCompCaret(true);
}

// ---- animações por quadro (a área segura do logon não roda as animações do compositor)
namespace
{
	enum Prop { BlockY, AvatarScale, HintOpacity, PillOpacity, PillScale, PillX, NameOpacity, BlackOpacity, BlockOpacity, LimpoOpacity };
	struct Tween { bool on; Prop prop; float from, to; DWORD start, dur; int ease; };
	Tween g_tw[16] = {};
	UINT_PTR g_twTimer = 0;
	const float* g_shakeKeys = nullptr;

	float Ease(int kind, float u)
	{
		u = u < 0 ? 0 : (u > 1 ? 1 : u);
		switch (kind)
		{
		case 1: return 1 - powf(1 - u, 4);                          // sai rápido e assenta (ease-out quart)
		case 2: return u < 0.5f ? 4 * u * u * u : 1 - powf(-2 * u + 2, 3) / 2;  // in-out cúbico
		default: return u;
		}
	}

	void SetProp(Prop p, float v)
	{
		switch (p)
		{
		case BlockY: g.block.Offset({ (float)g.pillRc.left, (float)g.pillRc.top + v, 0 }); break;
		case AvatarScale: g.avatar.Scale({ v, v, 1 }); break;
		case HintOpacity: g.hint.Opacity(v); break;
		case PillOpacity: g.pill.Opacity(v); break;
		case PillScale: g.pill.Scale({ v, v, 1 }); break;
		case PillX: g.pill.Offset({ v, 0, 0 }); break;
		case NameOpacity: g.name.Opacity(v); break;
		case BlackOpacity: g.black.Opacity(v); break;
		case BlockOpacity: g.block.Opacity(v); break;
		case LimpoOpacity: if (g.limpo) g.limpo.Opacity(v); break;
		}
	}

	// tremida: amplitude que cai, 3 idas e voltas
	float ShakeAt(float u)
	{
		const float k[] = { 0, -1.f, 0.85f, -0.62f, 0.4f, -0.2f, 0 };
		const float t[] = { 0, 0.12f, 0.30f, 0.48f, 0.64f, 0.80f, 1.f };
		for (int i = 0; i < 6; ++i)
			if (u <= t[i + 1])
			{
				float f = Ease(2, (u - t[i]) / (t[i + 1] - t[i]));
				return k[i] + (k[i + 1] - k[i]) * f;
			}
		return 0;
	}

	// relógio fino (QPC): o GetTickCount anda de 15,6 em 15,6 ms e o SetTimer também, então os quadros saíam
	// com 16 ou 31 ms, irregulares — no PC (3440x1440) o fade de entrada dava trancos. Durante as animações o
	// timer do sistema fica em 1 ms (timeBeginPeriod) e o passo é de ~10 ms.
	DWORD AgoraMs()
	{
		static LARGE_INTEGER f = {};
		if (!f.QuadPart)
			QueryPerformanceFrequency(&f);
		LARGE_INTEGER c;
		QueryPerformanceCounter(&c);
		return (DWORD)(c.QuadPart * 1000 / f.QuadPart);
	}
	DWORD g_quadroAnt = 0, g_maiorPasso = 0, g_quadros = 0;

	VOID CALLBACK TweenTick(HWND, UINT, UINT_PTR, DWORD)
	{
		DWORD now = AgoraMs();
		if (g_quadroAnt && now - g_quadroAnt > g_maiorPasso)
			g_maiorPasso = now - g_quadroAnt;
		g_quadroAnt = now;
		++g_quadros;
		bool any = false;
		for (auto& t : g_tw)
		{
			if (!t.on)
				continue;
			// com sinal: um atraso (start no futuro) dá u < 0 e espera; sem sinal virava um número enorme e a animação
			// pulava direto para o fim (o dissolver da saída, que começa 60 ms depois, nunca aparecia)
			float u = t.dur ? (LONG)(now - t.start) / (float)t.dur : 1.f;
			if (u < 0)
			{
				any = true;
				continue;
			}
			if (t.ease == 9)  // tremida
				SetProp(t.prop, u >= 1 ? 0.f : ShakeAt(u) * t.to);
			else
				SetProp(t.prop, t.from + (t.to - t.from) * Ease(t.ease, u));
			if (u >= 1)
			{
				t.on = false;
				if (t.prop == BlackOpacity && t.to == 0.f)
					Log(L"fade de entrada: %lu quadros em %lu ms, maior intervalo %lu ms", g_quadros, t.dur, g_maiorPasso);
			}
			else
				any = true;
		}
		if (!any && g_twTimer)
		{
			KillTimer(nullptr, g_twTimer);
			g_twTimer = 0;
			timeEndPeriod(1);
		}
	}

	void Animate(Prop p, float from, float to, int delayMs, int durMs, int ease)
	{
		for (auto& t : g_tw)
			if (t.on && t.prop == p)
				t.on = false;
		for (auto& t : g_tw)
			if (!t.on)
			{
				t = { true, p, from, to, AgoraMs() + delayMs, (DWORD)durMs, ease };
				break;
			}
		SetProp(p, from);
		if (p == BlackOpacity)
			g_quadros = 0, g_maiorPasso = 0, g_quadroAnt = 0;
		if (!g_twTimer)
		{
			timeBeginPeriod(1);
			g_twTimer = SetTimer(nullptr, 0, USER_TIMER_MINIMUM, TweenTick);
		}
	}

	void StopAll()
	{
		for (auto& t : g_tw)
			t.on = false;
	}
}

// abrir (como no Mac): o bloco sobe desacelerando (~0,55 s), a foto cresce um pouco, a dica some e a pílula
// surge esticando de leve; fechar: volta sem animação
void MacCompReveal(bool reveal)
{
	if (!g.ok || reveal == g.revealed)
		return;
	g.revealed = reveal;
	float pw = (float)(g.pillRc.right - g.pillRc.left), ph = (float)(g.pillRc.bottom - g.pillRc.top);
	g.pill.CenterPoint({ pw / 2, ph / 2, 0 });
	float aw=V14AvatarSurface();
	g.avatar.CenterPoint({ aw / 2, aw / 2, 0 });
	StopAll();
	if (!reveal)
	{
		MacCompBusy(false);
		Place();
		g.block.Opacity(g.visible ? 1.f : 0.f);
		g.pill.Opacity(1.f);
		g.pill.Scale({ 1, 1, 1 });
		g.pill.Offset({ 0, 0, 0 });
		g.avatar.Scale({ 1, 1, 1 });
		g.hint.Opacity(0.f);
		g.link.Opacity(1.f);
		g.name.Opacity(1.f);
		void MacCompCaret(bool restart);
		MacCompCaret(false);
		return;
	}
	if (g.visible)
		g.block.Opacity(1.f);
	Place();
	g.avatar.Scale({ 1, 1, 1 });
	g.hint.Opacity(0.f);
	g.pill.Opacity(1.f);
	g.pill.Scale({ 1, 1, 1 });
	g.pill.Offset({ 0, 0, 0 });
	g.link.Opacity(1.f);
	void MacCompCaret(bool restart);
	MacCompCaret(true);
}

// PIN errado: só a pílula balança (jiggle) — ~0,75 s, 3 idas e voltas perdendo força
void MacCompShake()
{
	if (!g.ok || !g.visible)
		return;
	MacCompBusy(false);  // errou: o girador para
	g.block.Opacity(1.f);
	Animate(PillOpacity, g.pill.Opacity(), 1, 0, 150, 2);
	Animate(PillX, 0, 14 * g.d, 0, 750, 9);
}

// girador da Apple: 12 raios, o mais forte gira um passo a cada 83 ms (uma volta por segundo)
namespace
{
	void DrawSpin()
	{
		float d = g.d, s = 16 * d;
		int step = g.spinStep;
		Draw(g.spinS, [&](ID2D1DeviceContext* dc) {
			com_ptr<ID2D1SolidColorBrush> br;
			dc->CreateSolidColorBrush(D2D1::ColorF(1, 1, 1, 1), br.put());
			com_ptr<ID2D1StrokeStyle> round;
			com_ptr<ID2D1Factory> f;
			dc->GetFactory(f.put());
			f->CreateStrokeStyle(D2D1::StrokeStyleProperties(D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND), nullptr, 0, round.put());
			float c = s / 2, r0 = s * 0.24f, r1 = s * 0.46f;
			for (int i = 0; i < 12; ++i)
			{
				int age = (step - i + 12) % 12;  // 0 = o raio da vez
				br->SetOpacity(0.95f - age * 0.065f);
				float a = i * 3.14159265f / 6 - 3.14159265f / 2;
				dc->DrawLine({ c + cosf(a) * r0, c + sinf(a) * r0 }, { c + cosf(a) * r1, c + sinf(a) * r1 }, br.get(), 1.6f * d, round.get());
			}
		});
	}
	VOID CALLBACK SpinTick(HWND, UINT, UINT_PTR, DWORD)
	{
		g.spinStep = (g.spinStep + 1) % 12;
		DrawSpin();
	}
	void ShowSpin(bool on)
	{
		if (on == (g.spinTimer != 0))
			return;
		float d = g.d, s = 16 * d;
		if (on)
		{
			if (!g.spin)
			{
				g.spinS = NewSurface(s, s);
				g.spin = Sprite(g.spinS, s, s);
				g.pill.Children().InsertAtTop(g.spin);
			}
			float h = (float)(g.pillRc.bottom - g.pillRc.top), w = (float)(g.pillRc.right - g.pillRc.left);
			g.spin.Offset({ w - h / 2 - s / 2, h / 2 - s / 2, 0 });  // no lugar da seta
			DrawSpin();
			g.spin.Opacity(1.f);
			g.spinTimer = SetTimer(nullptr, 0, 83, SpinTick);
		}
		else
		{
			KillTimer(nullptr, g.spinTimer);
			g.spinTimer = 0;
			if (g.spin)
				g.spin.Opacity(0.f);
		}
	}
}

// conferindo o PIN/senha: a pílula fica um pouco apagada e o girador roda no lugar da seta (some no erro ou
// quando a tela muda)
void MacCompBusy(bool busy)
{
	if (!g.ok)
		return;
	if (busy != g.busy)
	{
		g.busy = busy;
		RedrawPill();
	}
	ShowSpin(busy && g.revealed && g.visible);
	if (!g.revealed)
		return;
	Animate(PillOpacity, g.pill.Opacity(), busy ? 0.8f : 1.f, 0, 180, 2);
}
void MacCompLeave() { MacCompBusy(true); }

// "esqueci o PIN" (desenhado pela camada) aparece a partir do 3º erro e some numa tela nova
void MacCompShowLink(bool show)
{
	if (!g.ok || show == g.linkShown)
		return;
	g.linkShown = show;
	RedrawStatic();
	g.link.Opacity((g.revealed || g.linkShown || !g.aviso.empty()) ? 1.f : 0.f);
}

// aviso embaixo da pílula, como o macOS faz depois de muitas tentativas erradas ("tente de novo em…"). Fica no
// lugar do "esqueci o PIN"; nullptr ou "" tira o aviso e o link volta ao que era.
void MacCompAviso(const wchar_t* texto)
{
	if (!g.ok)
		return;
	std::wstring novo = texto ? texto : L"";
		return;
	g.aviso = novo;
	RedrawStatic();
	g.link.Opacity((g.revealed || !g.aviso.empty() || g.linkShown) ? 1.f : 0.f);
}

// o clique caiu no "esqueci o PIN"? (coordenadas da janela)
// o clique caiu no "esqueci o PIN"? (coordenadas da janela)
bool MacCompLinkHit(POINT pt)
{
	if (!g.ok || !g.linkShown || !g.revealed || !g.aviso.empty())
		return false;
	float d = g.d;
	float cx = (g.pillRc.left + g.pillRc.right) / 2.f, cy = g.pillRc.bottom + 16 * d;
	return fabsf(pt.x - cx) < 70 * d && fabsf(pt.y - cy) < 11 * d;
}

bool MacCompProfileHit(POINT pt)
{
	if (!g.ok || !g.visible || g.visualH <= 0.f)
		return false;
	float d = g.d;
	float pw = (float)(g.pillRc.right - g.pillRc.left);
	float blockLeft = (float)g.pillRc.left;
	float blockTop = (float)g.pillRc.top + (g.revealed ? 0.f : g.lift);
	const auto v = v14layout::Selected(0, g.visualH);
	const float aw = V14AvatarSurface(), nh = V14NameHeight();

	float avCx = blockLeft + pw / 2.f;
	float avCy = blockTop + (v.avatarCy - v.fieldTop);
	float avR = aw / 2.f + 4.f * d;
	float dx = pt.x - avCx, dy = pt.y - avCy;
	if (dx * dx + dy * dy <= avR * avR)
		return true;

	float nameTop = blockTop + (v.nameInkTop - v.fieldTop + v.nameSize * 0.35f - nh / 2.f);
	RECT nameRc = {
		(LONG)(avCx - 115.f * d),
		(LONG)(nameTop - 2.f * d),
		(LONG)(avCx + 115.f * d),
		(LONG)(nameTop + nh + 2.f * d)
	};
	return PtInRect(&nameRc, pt) != FALSE;
}

// Trocar Usuário no canto de cima, como no Mac: um ícone sem texto à esquerda dos ícones do Windows
// (teclado, acessibilidade, energia). Repouso/Reiniciar/Desligar ficam no botão de energia de lá.
// mask: bit 0 Trocar Usuário; 0 esconde. options: onde estão os ícones do Windows. Só redesenha se mudar.
void MacCompBar(int mask, RECT options)
{
	if (!g.ok)
		return;
	RECT rc;
	GetClientRect(g.host, &rc);
	float W = (float)rc.right, H = (float)rc.bottom;
	if (W <= 0 || H <= 0)
		return;
	if (mask == g.barMask && W == g.barW && H == g.barH && g.d == g.barD && EqualRect(&options, &g.barOpts))
		return;
	g.barMask = mask;
	g.barW = W;
	g.barH = H;
	g.barD = g.d;
	g.barOpts = options;
	for (auto& r : g.barHit)
		SetRectEmpty(&r);
	if (!g.bar)
	{
		g.bar = g.compositor.CreateSpriteVisual();
		g.root.Children().InsertAbove(g.bar, g.top);  // em cima do fundo/relógio, embaixo do bloco e do preto
	}
	if (!(mask & 1))
	{
		g.bar.Opacity(0.f);
		return;
	}
	const float u = min(2.f, max(0.65f, H / 889.f));
	float box = 28.f * u;
	float cx = W - 126.f * u, cy = 12.f * u;
	g.barS = NewSurface(box, box);
	g.bar.Brush(g.compositor.CreateSurfaceBrush(g.barS));
	g.bar.Size({ box, box });
	g.bar.Offset({ cx - box / 2, cy - box / 2, 0 });
	Draw(g.barS, [&](ID2D1DeviceContext* dc) {
		{ auto s = MacSimbolo(g.dw.get(), L"\xDBC0\xDE6B"); Text(dc, s.texto, s.familia, 12.f * u, DWRITE_FONT_WEIGHT_REGULAR, box / 2, box / 2, 0.94f, box); }
	});
	g.barHit[0] = { (LONG)(cx - 14.f * u), 0, (LONG)(cx + 14.f * u), (LONG)(28.f * u) };
	g.bar.Opacity(1.f);
	Log(L"trocar usuário no canto: %d,%d", (int)cx, (int)cy);
}

// ---------------------------------------------------------------- Ctrl+Alt+Del estilo Mac (estado)
// A tela usa o estado do menu (itens, destaque, contagem): o logonframe.cpp a trata como o menu
namespace
{
	struct SecScreen
	{
		bool on = false;
		std::wstring glyph[8];
		std::wstring name;
		BYTE* photo = nullptr;   // BGRA opaco, de cima para baixo
		int photoW = 0, photoH = 0;
		RECT hit[8] = {};        // botões (janela); o último é o Cancelar
	} sec;
	void DrawSecurity();
}

// ---------------------------------------------------------------- menu de energia estilo Mac
// Vidro escuro com cantos de 10 pt, borda fina, sombra; itens em SF Pro 13; o item sob o mouse ganha a pílula
// azul do Mac. Não é modal: o gancho do mouse/teclado do logonframe.cpp encaminha cliques, movimento e teclas.
namespace
{
	void DrawMenu()
	{
		float d = g.d, W = (float)(g.menuRc.right - g.menuRc.left), H = (float)(g.menuRc.bottom - g.menuRc.top);
		float pad = 12 * d;  // margem da sombra em volta
		Draw(g.menuS, [&](ID2D1DeviceContext* dc) {
			com_ptr<ID2D1SolidColorBrush> br;
			dc->CreateSolidColorBrush(D2D1::ColorF(0, 0, 0, 0.18f), br.put());
			float r = 10 * d;
			// sombra suave (camadas)
			for (int i = 6; i >= 1; --i)
			{
				float s = i * 1.6f * d;
				br->SetColor(D2D1::ColorF(0, 0, 0, 0.035f));
				dc->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(pad - s, pad - s + 3 * d, pad + W + s, pad + H + s + 3 * d), r + s, r + s), br.get());
			}
			D2D1_ROUNDED_RECT box = D2D1::RoundedRect(D2D1::RectF(pad, pad, pad + W, pad + H), r, r);
			br->SetColor(D2D1::ColorF(0.13f, 0.13f, 0.15f, 0.86f));  // vidro escuro (vibrancy do Mac)
			dc->FillRoundedRectangle(box, br.get());
			br->SetColor(D2D1::ColorF(1, 1, 1, 0.16f));
			dc->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(pad + 0.5f, pad + 0.5f, pad + W - 0.5f, pad + H - 0.5f), r - 0.5f, r - 0.5f), br.get(), 1.f);
			for (int i = 0; i < g.menuCount; ++i)
			{
				float y = pad + g.menuRowY[i];
				if (i == g.menuHot)
				{
					br->SetColor(D2D1::ColorF(0.04f, 0.47f, 1.f, 1));  // azul de destaque do Mac
					dc->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(pad + 5 * d, y, pad + W - 5 * d, y + g.menuRowH), 5 * d, 5 * d), br.get());
				}
				if (auto l = Layout(g.menuItems[i].c_str(), L"SF Pro Text", 13 * d, DWRITE_FONT_WEIGHT_REGULAR, W))
				{
					l->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
					DWRITE_LINE_METRICS lm{};
					UINT32 n = 0;
					l->GetLineMetrics(&lm, 1, &n);
					br->SetColor(D2D1::ColorF(1, 1, 1, 0.92f));
					dc->DrawTextLayout({ pad + 14 * d, y + (g.menuRowH - lm.height) / 2 }, l.get(), br.get());
				}
				if (i == g.menuSep)
				{
					br->SetColor(D2D1::ColorF(1, 1, 1, 0.14f));
					float sy = y + g.menuRowH + 4.5f * d;
					dc->DrawLine({ pad + 14 * d, sy }, { pad + W - 14 * d, sy }, br.get(), 1.f);
				}
			}
		});
	}
}

// abre o menu com o canto de cima à direita em 'anchor' (janela). sepAfter: separador depois desse item (-1 nenhum)
void MacCompMenu(const wchar_t* const* items, int n, int sepAfter, POINT anchor, bool centerX)
{
	if (!g.ok || n <= 0)
		return;
	sec.on = false;
	float d = g.d;
	g.menuCount = (std::min)(n, 8);
	g.menuSep = sepAfter;
	g.menuHot = -1;
	float wmax = 0;
	for (int i = 0; i < g.menuCount; ++i)
	{
		g.menuItems[i] = items[i];
		if (auto l = Layout(items[i], L"SF Pro Text", 13 * d, DWRITE_FONT_WEIGHT_REGULAR, 600 * d))
		{
			DWRITE_TEXT_METRICS tm{};
			l->GetMetrics(&tm);
			wmax = (std::max)(wmax, tm.width);
		}
	}
	g.menuRowH = 22 * d;
	float y = 5 * d;
	for (int i = 0; i < g.menuCount; ++i)
	{
		g.menuRowY[i] = y;
		y += g.menuRowH + (i == sepAfter ? 9 * d : 0);
	}
	float W = (std::max)(150 * d, wmax + 28 * d + 20 * d), H = y + 5 * d;
	RECT rc;
	GetClientRect(g.host, &rc);
	// centerX: centrado em anchor.x com o topo em anchor.y (Ctrl+Alt+Del); senão o canto de cima à direita em anchor
	LONG left = centerX ? (LONG)(anchor.x - W / 2) : (std::max)(8L, (std::min)((LONG)(anchor.x - W), rc.right - (LONG)W - 8));
	LONG top = centerX ? anchor.y : anchor.y + (LONG)(6 * d);
	g.menuRc = { left, top, left + (LONG)W, top + (LONG)H };
	float pad = 12 * d;
	g.menuS = NewSurface(W + 2 * pad, H + 2 * pad);
	if (!g.menu)
	{
		g.menu = g.compositor.CreateSpriteVisual();
		g.root.Children().InsertAtTop(g.menu);  // por cima de tudo
	}
	g.menu.Brush(g.compositor.CreateSurfaceBrush(g.menuS));
	g.menu.Size({ W + 2 * pad, H + 2 * pad });
	g.menu.Offset({ g.menuRc.left - pad, g.menuRc.top - pad, 0 });
	DrawMenu();
	g.menu.Opacity(1.f);
	Log(L"menu de energia aberto (%d itens)", g.menuCount);
}

bool MacCompMenuOpen() { return g.ok && g.menuCount > 0; }

void MacCompMenuClose()
{
	if (!g.ok || !g.menuCount)
		return;
	g.menuCount = 0;
	g.menuHot = -1;
	sec.on = false;
	if (g.menu)
		g.menu.Opacity(0.f);
}

// item sob o ponto (janela): 0..n-1, -1 dentro do menu mas fora de um item, -2 fora do menu
int MacCompMenuHit(POINT pt)
{
	if (!MacCompMenuOpen())
		return -2;
	if (sec.on)
	{
		for (int i = 0; i < g.menuCount; ++i)
			if (PtInRect(&sec.hit[i], pt))
				return i;
		return -2;
	}
	if (!PtInRect(&g.menuRc, pt))
		return -2;
	float y = (float)(pt.y - g.menuRc.top);
	for (int i = 0; i < g.menuCount; ++i)
		if (y >= g.menuRowY[i] && y < g.menuRowY[i] + g.menuRowH)
			return i;
	return -1;
}

void MacCompMenuSetHot(int i)
{
	if (!MacCompMenuOpen() || i == g.menuHot)
		return;
	g.menuHot = i;
	if (sec.on)
		DrawSecurity();
	else
		DrawMenu();
}

int MacCompMenuHot() { return MacCompMenuOpen() ? g.menuHot : -1; }
int MacCompMenuCount() { return MacCompMenuOpen() ? g.menuCount : 0; }

// ---------------------------------------------------------------- Ctrl+Alt+Del estilo Mac (tela)
// Tela inteira no lugar do menu do Windows: véu escuro por cima do papel (relógio e data continuam), foto e nome de
// quem está na sessão no centro, uma fileira de botões redondos de vidro com o SF Symbol de cada ação e o nome
// embaixo (como Repouso/Reiniciar/Desligar na janela de login do Mac) e o Cancelar em cápsula. Medidas em pt (d).
namespace
{
	struct SecGeo
	{
		float W, H, cx, avY, avR, nameY, rowY, r, step, labY, canY, canW, canH;
		int nb;
	};

	SecGeo SecLayout()
	{
		RECT rc;
		GetClientRect(g.host, &rc);
		float d = g.d;
		SecGeo k{};
		k.W = (float)rc.right;
		k.H = (float)rc.bottom;
		k.cx = k.W / 2;
		k.nb = g.menuCount - 1;  // o último é o Cancelar
		k.avR = 38 * d;
		k.avY = k.H * 0.43f;
		k.nameY = k.avY + k.avR + 20 * d;
		k.r = 27 * d;
		k.rowY = k.nameY + 34 * d + k.r;
		k.step = 124 * d;
		k.labY = k.rowY + k.r + 9 * d;
		k.canW = 112 * d;
		k.canH = 28 * d;
		k.canY = k.labY + 52 * d;
		return k;
	}

	com_ptr<IDWriteTextLayout> SecLabel(const wchar_t* s, float size, float boxW)
	{
		com_ptr<IDWriteTextFormat> tf;
		if (FAILED(g.dw->CreateTextFormat(L"SF Pro Text", nullptr, DWRITE_FONT_WEIGHT_MEDIUM, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, size, MacIdiomaLocale(), tf.put())))
			return nullptr;
		tf->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
		tf->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
		com_ptr<IDWriteTextLayout> l;
		g.dw->CreateTextLayout(s, (UINT32)wcslen(s), tf.get(), boxW, 4000, l.put());
		return l;
	}

	void DrawSecurity()
	{
		if (!g.menuS)
			return;
		SecGeo k = SecLayout();
		float d = g.d;
		Draw(g.menuS, [&](ID2D1DeviceContext* dc) {
			com_ptr<ID2D1SolidColorBrush> br;
			dc->CreateSolidColorBrush(D2D1::ColorF(0, 0, 0, 0.30f), br.put());
			dc->FillRectangle(D2D1::RectF(0, 0, k.W, k.H), br.get());  // véu

			// foto: a da sessão; senão a do bloco do usuário; senão o avatar cinza do Mac
			br->SetColor(D2D1::ColorF(0, 0, 0, 0.18f));
			dc->FillEllipse(D2D1::Ellipse({ k.cx, k.avY + 2 * d }, k.avR + 1 * d, k.avR + 1 * d), br.get());
			const BYTE* px = sec.photo;
			int pw = sec.photoW, ph = sec.photoH;
			if (!px && g.avatarPix)
			{
				px = g.avatarPix;
				pw = ph = g.avatarSize;
			}
			com_ptr<ID2D1Bitmap> bmp;
			if (px)
				dc->CreateBitmap(D2D1::SizeU(pw, ph), px, pw * 4,
					D2D1::BitmapProperties(D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED)), bmp.put());
			com_ptr<ID2D1BitmapBrush> bb;
			if (bmp)
				dc->CreateBitmapBrush(bmp.get(), D2D1::BitmapBrushProperties(D2D1_EXTEND_MODE_CLAMP, D2D1_EXTEND_MODE_CLAMP,
					D2D1_BITMAP_INTERPOLATION_MODE_LINEAR), bb.put());
			if (bb)
			{
				float side = (float)(std::min)(pw, ph), sc = 2 * k.avR / side;
				bb->SetTransform(D2D1::Matrix3x2F::Translation(-(pw - side) / 2, -(ph - side) / 2) *
					D2D1::Matrix3x2F::Scale(sc, sc) * D2D1::Matrix3x2F::Translation(k.cx - k.avR, k.avY - k.avR));
				dc->FillEllipse(D2D1::Ellipse({ k.cx, k.avY }, k.avR, k.avR), bb.get());
			}
			else
			{
				br->SetColor(D2D1::ColorF(0.62f, 0.62f, 0.66f, 1));
				dc->FillEllipse(D2D1::Ellipse({ k.cx, k.avY }, k.avR, k.avR), br.get());
				{ auto s = MacSimbolo(g.dw.get(), L"\xDBC0\xDE6A"); Text(dc, s.texto, s.familia, k.avR * 0.95f, DWRITE_FONT_WEIGHT_REGULAR, k.cx, k.avY + 2 * d, 0.95f, 4 * k.avR); }  // person.fill
			}
			if (!sec.name.empty())
				Text(dc, sec.name.c_str(), L"SF Pro Text", 15 * d, DWRITE_FONT_WEIGHT_BOLD, k.cx, k.nameY, 1.f, 600 * d);

			// fileira de botões redondos
			for (int i = 0; i < k.nb; ++i)
			{
				float x = k.cx + (i - (k.nb - 1) / 2.f) * k.step;
				bool hot = i == g.menuHot;
				br->SetColor(D2D1::ColorF(0, 0, 0, 0.10f));
				dc->FillEllipse(D2D1::Ellipse({ x, k.rowY + 1.5f * d }, k.r + 1 * d, k.r + 1 * d), br.get());
				br->SetColor(hot ? D2D1::ColorF(1, 1, 1, 0.36f) : D2D1::ColorF(0.10f, 0.10f, 0.12f, 0.34f));
				dc->FillEllipse(D2D1::Ellipse({ x, k.rowY }, k.r, k.r), br.get());
				br->SetColor(D2D1::ColorF(1, 1, 1, hot ? 0.10f : 0.14f));
				dc->FillEllipse(D2D1::Ellipse({ x, k.rowY }, k.r, k.r), br.get());
				br->SetColor(D2D1::ColorF(1, 1, 1, hot ? 0.45f : 0.20f));
				dc->DrawEllipse(D2D1::Ellipse({ x, k.rowY }, k.r - 0.5f, k.r - 0.5f), br.get(), 1.f);
				{ auto s = MacSimbolo(g.dw.get(), sec.glyph[i].c_str()); Text(dc, s.texto, s.familia, 21 * d, DWRITE_FONT_WEIGHT_REGULAR, x, k.rowY, 1.f, 4 * k.r); }
				if (auto l = SecLabel(g.menuItems[i].c_str(), 12 * d, k.step - 10 * d))
				{
					br->SetColor(D2D1::ColorF(0, 0, 0, 0.25f));
					dc->DrawTextLayout({ x - (k.step - 10 * d) / 2, k.labY + 1 * d }, l.get(), br.get());
					br->SetColor(D2D1::ColorF(1, 1, 1, hot ? 1.f : 0.90f));
					dc->DrawTextLayout({ x - (k.step - 10 * d) / 2, k.labY }, l.get(), br.get());
				}
			}

			// Cancelar
			int ci = g.menuCount - 1;
			D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(D2D1::RectF(k.cx - k.canW / 2, k.canY, k.cx + k.canW / 2, k.canY + k.canH), k.canH / 2, k.canH / 2);
			br->SetColor(ci == g.menuHot ? D2D1::ColorF(1, 1, 1, 0.34f) : D2D1::ColorF(0.10f, 0.10f, 0.12f, 0.30f));
			dc->FillRoundedRectangle(rr, br.get());
			br->SetColor(D2D1::ColorF(1, 1, 1, 0.14f));
			dc->FillRoundedRectangle(rr, br.get());
			br->SetColor(D2D1::ColorF(1, 1, 1, ci == g.menuHot ? 0.45f : 0.20f));
			dc->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(k.cx - k.canW / 2 + 0.5f, k.canY + 0.5f, k.cx + k.canW / 2 - 0.5f, k.canY + k.canH - 0.5f),
				k.canH / 2 - 0.5f, k.canH / 2 - 0.5f), br.get(), 1.f);
			Text(dc, g.menuItems[ci].c_str(), L"SF Pro Text", 13 * d, DWRITE_FONT_WEIGHT_MEDIUM, k.cx, k.canY + k.canH / 2, 1.f, k.canW * 2);
		});
	}
}

// abre a tela do Ctrl+Alt+Del: items[n-1] é o Cancelar; glyphs (SF Symbols) para os outros. photo: foto de quem está
// na sessão (pode ser nula: usa a do bloco do usuário ou o avatar cinza)
void MacCompSecurity(const wchar_t* const* items, const wchar_t* const* glyphs, int n, const wchar_t* name, HBITMAP photo)
{
	if (!g.ok || n <= 1)
		return;
	g.menuCount = (std::min)(n, 8);
	g.menuSep = -1;
	g.menuHot = -1;
	for (int i = 0; i < g.menuCount; ++i)
	{
		g.menuItems[i] = items[i];
		sec.glyph[i] = (i < g.menuCount - 1 && glyphs[i]) ? glyphs[i] : L"";
	}
	sec.name = name ? name : L"";
	free(sec.photo);
	sec.photo = nullptr;
	sec.photoW = sec.photoH = 0;
	BITMAP bm{};
	if (photo && GetObjectW(photo, sizeof(bm), &bm) && bm.bmWidth > 0 && bm.bmHeight > 0)
	{
		BITMAPINFO bi{};
		bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
		bi.bmiHeader.biWidth = bm.bmWidth;
		bi.bmiHeader.biHeight = -bm.bmHeight;
		bi.bmiHeader.biPlanes = 1;
		bi.bmiHeader.biBitCount = 32;
		bi.bmiHeader.biCompression = BI_RGB;
		sec.photo = (BYTE*)malloc((size_t)bm.bmWidth * bm.bmHeight * 4);
		HDC dcs = GetDC(nullptr);
		if (sec.photo && GetDIBits(dcs, photo, 0, bm.bmHeight, sec.photo, &bi, DIB_RGB_COLORS) == bm.bmHeight)
		{
			for (size_t i = 0; i < (size_t)bm.bmWidth * bm.bmHeight; ++i)
				sec.photo[i * 4 + 3] = 255;  // a foto da conta não tem alfa útil: opaca (o círculo recorta)
			sec.photoW = bm.bmWidth;
			sec.photoH = bm.bmHeight;
			// a foto padrão do Windows (pessoa cinza no fundo branco) vira o avatar cinza do Mac, como na tela de bloqueio
			int claro = 0, cor = 0, n = 0;
			for (int y = 0; y < 8; ++y)
				for (int x = 0; x < 8; ++x)
				{
					const BYTE* q = sec.photo + ((size_t)(bm.bmHeight * (2 * y + 1) / 16) * bm.bmWidth + bm.bmWidth * (2 * x + 1) / 16) * 4;
					int mx = (std::max)(q[0], (std::max)(q[1], q[2])), mn = (std::min)(q[0], (std::min)(q[1], q[2]));
					if (mx - mn > 18) ++cor;
					if (mn > 200) ++claro;
					++n;
				}
			if (cor == 0 && claro > n / 3)
			{
				free(sec.photo);
				sec.photo = nullptr;
				sec.photoW = sec.photoH = 0;
			}
		}
		else
		{
			free(sec.photo);
			sec.photo = nullptr;
		}
		ReleaseDC(nullptr, dcs);
	}
	SecGeo k = SecLayout();
	float d = g.d;
	for (int i = 0; i < k.nb; ++i)
	{
		float x = k.cx + (i - (k.nb - 1) / 2.f) * k.step;
		sec.hit[i] = { (LONG)(x - k.step / 2 + 4 * d), (LONG)(k.rowY - k.r - 4 * d), (LONG)(x + k.step / 2 - 4 * d), (LONG)(k.labY + 32 * d) };
	}
	sec.hit[g.menuCount - 1] = { (LONG)(k.cx - k.canW / 2), (LONG)k.canY, (LONG)(k.cx + k.canW / 2), (LONG)(k.canY + k.canH) };
	g.menuRc = { 0, 0, (LONG)k.W, (LONG)k.H };
	sec.on = true;
	g.menuS = NewSurface(k.W, k.H);
	if (!g.menu)
	{
		g.menu = g.compositor.CreateSpriteVisual();
		g.root.Children().InsertAtTop(g.menu);
	}
	g.menu.Brush(g.compositor.CreateSurfaceBrush(g.menuS));
	g.menu.Size({ k.W, k.H });
	g.menu.Offset({ 0, 0, 0 });
	DrawSecurity();
	g.menu.Opacity(1.f);
	Log(L"Ctrl+Alt+Del: tela Mac com %d botões (%s, foto %dx%d)", k.nb, sec.name.c_str(), sec.photoW, sec.photoH);
}

// ---------------------------------------------------------------- aviso estilo Mac
// Painel de vidro escuro (cantos 16 pt) no centro: símbolo ⚠ (SF Symbols), título em negrito, texto menor e dois
// botões em cápsula lado a lado (Cancelar cinza; o de confirmar em azul). Quem espera a resposta é o logonframe.
namespace
{
	com_ptr<IDWriteTextLayout> WrapLayout(const wchar_t* s, float size, DWRITE_FONT_WEIGHT wt, float boxW)
	{
		com_ptr<IDWriteTextFormat> tf;
		if (FAILED(g.dw->CreateTextFormat(L"SF Pro Text", nullptr, wt, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, size, MacIdiomaLocale(), tf.put())))
			return nullptr;
		tf->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
		tf->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
		com_ptr<IDWriteTextLayout> l;
		g.dw->CreateTextLayout(s, (UINT32)wcslen(s), tf.get(), boxW, 4000, l.put());
		return l;
	}
}

void MacCompAlert(const wchar_t* title, const wchar_t* msg, const wchar_t* cancel, const wchar_t* ok)
{
	if (!g.ok)
		return;
	float d = g.d, W = 260 * d, pad = 16 * d, sh = 24 * d;  // sh: margem para a sombra
	auto lt = WrapLayout(title, 13 * d, DWRITE_FONT_WEIGHT_BOLD, W - 2 * pad);
	auto lm = WrapLayout(msg, 11 * d, DWRITE_FONT_WEIGHT_REGULAR, W - 2 * pad);
	DWRITE_TEXT_METRICS mt{}, mm{};
	if (lt) lt->GetMetrics(&mt);
	if (lm) lm->GetMetrics(&mm);
	float icon = 44 * d, btnH = 28 * d;
	float yIcon = pad + 4 * d, yTitle = yIcon + icon + 12 * d, yMsg = yTitle + mt.height + 6 * d;
	float yBtn = yMsg + mm.height + 18 * d, H = yBtn + btnH + pad;
	RECT rc;
	GetClientRect(g.host, &rc);
	float left = (rc.right - W) / 2, top = (rc.bottom - H) / 2 - 40 * d;
	float bw = (W - 2 * pad - 8 * d) / 2;
	g.alertBtn[0] = { (LONG)(left + pad), (LONG)(top + yBtn), (LONG)(left + pad + bw), (LONG)(top + yBtn + btnH) };
	g.alertBtn[1] = { (LONG)(left + pad + bw + 8 * d), (LONG)(top + yBtn), (LONG)(left + W - pad), (LONG)(top + yBtn + btnH) };
	g.alertS = NewSurface(W + 2 * sh, H + 2 * sh);
	Draw(g.alertS, [&](ID2D1DeviceContext* dc) {
		com_ptr<ID2D1SolidColorBrush> br;
		dc->CreateSolidColorBrush(D2D1::ColorF(0, 0, 0, 0.04f), br.put());
		float r = 16 * d;
		for (int i = 10; i >= 1; --i)  // sombra
		{
			float s = i * 2.f * d;
			dc->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(sh - s, sh - s + 6 * d, sh + W + s, sh + H + s + 6 * d), r + s, r + s), br.get());
		}
		br->SetColor(D2D1::ColorF(0.15f, 0.15f, 0.17f, 0.9f));
		dc->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(sh, sh, sh + W, sh + H), r, r), br.get());
		br->SetColor(D2D1::ColorF(1, 1, 1, 0.16f));
		dc->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(sh + 0.5f, sh + 0.5f, sh + W - 0.5f, sh + H - 0.5f), r - 0.5f, r - 0.5f), br.get(), 1.f);
		// exclamationmark.triangle.fill em amarelo do Mac
		auto simbAviso = MacSimbolo(g.dw.get(), L"\xDBC0\xDDFF");
		if (auto li = Layout(simbAviso.texto, simbAviso.familia, 36 * d, DWRITE_FONT_WEIGHT_REGULAR, W))
		{
			DWRITE_TEXT_METRICS m{};
			li->GetMetrics(&m);
			br->SetColor(D2D1::ColorF(1.f, 0.8f, 0.04f, 1));
			dc->DrawTextLayout({ sh, sh + yIcon + (icon - m.height) / 2 }, li.get(), br.get());
		}
		br->SetColor(D2D1::ColorF(1, 1, 1, 0.95f));
		if (lt) dc->DrawTextLayout({ sh + pad, sh + yTitle }, lt.get(), br.get());
		br->SetColor(D2D1::ColorF(1, 1, 1, 0.78f));
		if (lm) dc->DrawTextLayout({ sh + pad, sh + yMsg }, lm.get(), br.get());
		const wchar_t* lbl[2] = { cancel, ok };
		for (int i = 0; i < 2; ++i)
		{
			float x0 = sh + pad + i * (bw + 8 * d), y0 = sh + yBtn;
			D2D1_ROUNDED_RECT b = D2D1::RoundedRect(D2D1::RectF(x0, y0, x0 + bw, y0 + btnH), btnH / 2, btnH / 2);
			br->SetColor(i == 1 ? D2D1::ColorF(0.04f, 0.47f, 1.f, 1) : D2D1::ColorF(1, 1, 1, 0.16f));
			dc->FillRoundedRectangle(b, br.get());
			if (auto l = Layout(lbl[i], L"SF Pro Text", 13 * d, i == 1 ? DWRITE_FONT_WEIGHT_SEMI_BOLD : DWRITE_FONT_WEIGHT_REGULAR, bw))
			{
				DWRITE_LINE_METRICS lmx{};
				UINT32 n = 0;
				l->GetLineMetrics(&lmx, 1, &n);
				br->SetColor(D2D1::ColorF(1, 1, 1, 0.96f));
				dc->DrawTextLayout({ x0, y0 + (btnH - lmx.height) / 2 }, l.get(), br.get());
			}
		}
	});
	if (!g.alert)
	{
		g.alert = g.compositor.CreateSpriteVisual();
		g.root.Children().InsertAtTop(g.alert);
	}
	g.alert.Brush(g.compositor.CreateSurfaceBrush(g.alertS));
	g.alert.Size({ W + 2 * sh, H + 2 * sh });
	g.alert.Offset({ left - sh, top - sh, 0 });
	g.alert.Opacity(1.f);
	g.alertOpen = true;
	Log(L"aviso aberto: %s", title);
}

bool MacCompAlertOpen() { return g.ok && g.alertOpen; }

void MacCompAlertClose()
{
	if (!g.ok || !g.alertOpen)
		return;
	g.alertOpen = false;
	if (g.alert)
		g.alert.Opacity(0.f);
}

// botão sob o ponto (janela): 0 Cancelar, 1 confirmar, -1 nenhum
int MacCompAlertHit(POINT pt)
{
	if (!MacCompAlertOpen())
		return -1;
	for (int i = 0; i < 2; ++i)
		if (PtInRect(&g.alertBtn[i], pt))
			return i;
	return -1;
}

// clique no Trocar Usuário do canto? (coordenadas da janela) -> 0 ou -1
int MacCompBarHit(POINT pt)
{
	if (!g.ok || g.barMask <= 0)
		return -1;
	for (int i = 0; i < 4; ++i)
		if (PtInRect(&g.barHit[i], pt))
			return i;
	return -1;
}

// ---------------------------------------------------------------- vídeo de fundo
namespace
{
	double ReadAerialResumeSec();
	bool VideoOpen(const wchar_t* path)
	{
		static bool mfStarted = false;
		if (!mfStarted)
		{
			if (FAILED(MFStartup(MF_VERSION, MFSTARTUP_LITE)))
				return false;
			mfStarted = true;
		}
		g.reader = nullptr;
		com_ptr<IMFAttributes> attr;
		MFCreateAttributes(attr.put(), 2);
		attr->SetUINT32(MF_SOURCE_READER_ENABLE_VIDEO_PROCESSING, TRUE);
		if (FAILED(MFCreateSourceReaderFromURL(path, attr.get(), g.reader.put())))
			return false;
		com_ptr<IMFMediaType> mt;
		MFCreateMediaType(mt.put());
		mt->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
		mt->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_RGB32);
		if (FAILED(g.reader->SetCurrentMediaType((DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM, nullptr, mt.get())))
			return false;
		com_ptr<IMFMediaType> cur;
		g.reader->GetCurrentMediaType((DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM, cur.put());
		MFGetAttributeSize(cur.get(), MF_MT_FRAME_SIZE, &g.vw, &g.vh);
		g.vResumeMs = 0;
		if (g.vw > 0 && g.vh > 0)
		{
			double rsec = ReadAerialResumeSec();
			if (rsec > 0.05)
			{
				PROPVARIANT pv;
				PropVariantInit(&pv);
				pv.vt = VT_I8;
				pv.hVal.QuadPart = (LONGLONG)(rsec * 10000000.0);
				if (SUCCEEDED(g.reader->SetCurrentPosition(GUID_NULL, pv)))
					g.vResumeMs = (DWORD)(rsec * 1000.0);
			}
			return true;
		}
		return false;
	}

	bool ResumePathMatches(const std::string& jsonStr)
	{
		if (g.aerialMovPath.empty()) return true;
		size_t k = jsonStr.find("\"videoPath\"");
		if (k == std::string::npos) return false;
		size_t q1 = jsonStr.find('"', jsonStr.find(':', k) + 1);
		size_t q2 = q1 != std::string::npos ? jsonStr.find('"', q1 + 1) : std::string::npos;
		if (q1 == std::string::npos || q2 == std::string::npos) return false;
		std::string raw = jsonStr.substr(q1 + 1, q2 - q1 - 1);
		std::string unesc;
		for (size_t i = 0; i < raw.size(); ++i)
		{
			if (raw[i] == '\\' && i + 1 < raw.size() && raw[i + 1] == '\\') ++i;
			unesc.push_back(raw[i]);
		}
		int wlen = MultiByteToWideChar(CP_UTF8, 0, unesc.c_str(), (int)unesc.size(), nullptr, 0);
		if (wlen <= 0) return false;
		std::wstring wpath(wlen, L'\0');
		MultiByteToWideChar(CP_UTF8, 0, unesc.c_str(), (int)unesc.size(), &wpath[0], wlen);
		return _wcsicmp(wpath.c_str(), g.aerialMovPath.c_str()) == 0;
	}

	double ReadAerialResumeSec()
	{
		FILE* fp = nullptr;
		if (_wfopen_s(&fp, L"F:\\WacOS-AuthUX\\state\\aerial-resume.json", L"rb") != 0 || !fp)
			return 0.0;
		char buf[4096];
		size_t rd = fread(buf, 1, sizeof(buf) - 1, fp);
		buf[rd] = '\0';
		fclose(fp);
		if (!ResumePathMatches(buf))
			return 0.0;
		const char* p = strstr(buf, "\"lastPtsSec\"");
		if (!p) return 0.0;
		const char* c = strchr(p + 12, ':');
		if (!c) return 0.0;
		double pts = strtod(c + 1, nullptr);
		double dur = 0.0;
		const char* pd = strstr(buf, "\"durationSec\"");
		if (pd)
		{
			const char* cd = strchr(pd + 13, ':');
			if (cd) dur = strtod(cd + 1, nullptr);
		}
		if (pts < 0.0) return 0.0;
		if (dur > 3.0 && pts >= dur - 1.5) return 0.0;
		if (dur > 3.0 && pts > dur - 2.0) pts = dur - 2.0;
		return pts;
	}

	void SaveAerialResumeSec(double pts)
	{
		if (pts < 0.0) pts = 0.0;
		FILE* fp = nullptr;
		if (_wfopen_s(&fp, L"F:\\WacOS-AuthUX\\state\\aerial-resume.json", L"rb") != 0 || !fp)
			return;
		char buf[4096];
		size_t rd = fread(buf, 1, sizeof(buf) - 1, fp);
		buf[rd] = '\0';
		fclose(fp);
		std::string s(buf);
		auto extractStr = [&](const char* key) -> std::string {
			size_t k = s.find(key);
			if (k == std::string::npos) return "";
			size_t q1 = s.find('"', s.find(':', k) + 1);
			size_t q2 = q1 != std::string::npos ? s.find('"', q1 + 1) : std::string::npos;
			return (q1 != std::string::npos && q2 != std::string::npos) ? s.substr(q1 + 1, q2 - q1 - 1) : "";
		};
		std::string vpath = extractStr("\"videoPath\"");
		std::string vhash = extractStr("\"videoHash\"");
		double dur = 0.0;
		if (!ResumePathMatches(s) && !g.aerialMovPath.empty())
		{
			int u8len = WideCharToMultiByte(CP_UTF8, 0, g.aerialMovPath.c_str(), (int)g.aerialMovPath.size(), nullptr, 0, nullptr, nullptr);
			std::string u8(u8len > 0 ? u8len : 0, '\0');
			if (u8len > 0) WideCharToMultiByte(CP_UTF8, 0, g.aerialMovPath.c_str(), (int)g.aerialMovPath.size(), &u8[0], u8len, nullptr, nullptr);
			vpath.clear();
			for (char ch : u8) { if (ch == '\\') vpath += "\\\\"; else vpath.push_back(ch); }
			vhash.clear();
		}
		else
		{
			size_t kd = s.find("\"durationSec\"");
			if (kd != std::string::npos) dur = strtod(s.c_str() + s.find(':', kd) + 1, nullptr);
		}
		if (vpath.empty()) return;
		if (dur > 3.0)
		{
			pts = fmod(pts, dur);
			if (pts >= dur - 1.5) pts = 0.0;
		}
		long long frm = (long long)(pts * 24.0 + 0.5);
		FILE* out = nullptr;
		if (_wfopen_s(&out, L"F:\\WacOS-AuthUX\\state\\aerial-resume.json.tmp", L"wb") == 0 && out)
		{
			fprintf(out, "{\r\n  \"videoPath\": \"%s\",\r\n  \"videoHash\": \"%s\",\r\n  \"lastPtsSec\": %.3f,\r\n  \"frameIndex\": %lld,\r\n  \"durationSec\": %.3f\r\n}\r\n",
				vpath.c_str(), vhash.c_str(), pts, frm, dur);
			fclose(out);
			MoveFileExW(L"F:\\WacOS-AuthUX\\state\\aerial-resume.json.tmp", L"F:\\WacOS-AuthUX\\state\\aerial-resume.json", MOVEFILE_REPLACE_EXISTING);
		}
	}

	void VideoRestart()
	{
		PROPVARIANT pv;
		PropVariantInit(&pv);
		pv.vt = VT_I8;
		pv.hVal.QuadPart = 0;
		g.reader->SetCurrentPosition(GUID_NULL, pv);
		g.vResumeMs = 0;
		g.vTick0 = GetTickCount();
	}

	// desenha um quadro (RGB32 de baixo para cima ou de cima para baixo) cobrindo a tela
	void VideoPresent(IMFSample* sample)
	{
		com_ptr<IMFMediaBuffer> buf;
		if (FAILED(sample->ConvertToContiguousBuffer(buf.put())))
			return;
		BYTE* data = nullptr;
		DWORD len = 0;
		if (FAILED(buf->Lock(&data, nullptr, &len)))
			return;
		UINT stride = g.vw * 4;
		if (len >= stride * g.vh)
		{
			g.lastFrameW = g.vw;
			g.lastFrameH = g.vh;
			g.lastFrameBgra.assign(data, data + (size_t)stride * g.vh);
			if ((g.frames % 3) == 0 && g.pillRc.right > g.pillRc.left && g.pillRc.bottom > g.pillRc.top)
			{
				int pw = g.pillRc.right - g.pillRc.left;
				int ph = g.pillRc.bottom - g.pillRc.top;
				if (pw > 0 && ph > 0 && pw <= 800 && ph <= 200)
				{
					auto sz = g.videoS.Size();
					float s = (std::max)(sz.Width / g.vw, sz.Height / g.vh);
					float ox = (sz.Width - g.vw * s) * 0.5f;
					float oy = (sz.Height - g.vh * s) * 0.5f;
					const int q = 4;
					int qw = (std::max)(8, (pw + q - 1) / q);
					int qh = (std::max)(4, (ph + q - 1) / q);
					std::vector<int> tmpR((size_t)qw * qh), tmpG((size_t)qw * qh), tmpB((size_t)qw * qh);
					for (int y = 0; y < qh; ++y)
					{
						float sy = (float)g.pillRc.top + (y + 0.5f) * ph / qh;
						int vy = (int)((sy - oy) / s);
						if (vy < 0) vy = 0; else if (vy >= (int)g.vh) vy = (int)g.vh - 1;
						for (int x = 0; x < qw; ++x)
						{
							float sx = (float)g.pillRc.left + (x + 0.5f) * pw / qw;
							int vx = (int)((sx - ox) / s);
							if (vx < 0) vx = 0; else if (vx >= (int)g.vw) vx = (int)g.vw - 1;
							const BYTE* px = data + (size_t)vy * stride + (size_t)vx * 4;
							size_t idx = (size_t)y * qw + x;
							tmpB[idx] = px[0]; tmpG[idx] = px[1]; tmpR[idx] = px[2];
						}
					}
					std::vector<int> hR((size_t)qw * qh), hG((size_t)qw * qh), hB((size_t)qw * qh);
					const int rad = 3;
					for (int y = 0; y < qh; ++y)
					{
						for (int x = 0; x < qw; ++x)
						{
							int sr = 0, sg = 0, sb = 0, cnt = 0;
							for (int k = -rad; k <= rad; ++k)
							{
								int xx = x + k;
								if (xx < 0) xx = 0; else if (xx >= qw) xx = qw - 1;
								size_t si = (size_t)y * qw + xx;
								sr += tmpR[si]; sg += tmpG[si]; sb += tmpB[si]; ++cnt;
							}
							size_t di = (size_t)y * qw + x;
							hR[di] = sr / cnt; hG[di] = sg / cnt; hB[di] = sb / cnt;
						}
					}
					for (int y = 0; y < qh; ++y)
					{
						for (int x = 0; x < qw; ++x)
						{
							int sr = 0, sg = 0, sb = 0, cnt = 0;
							for (int k = -rad; k <= rad; ++k)
							{
								int yy = y + k;
								if (yy < 0) yy = 0; else if (yy >= qh) yy = qh - 1;
								size_t si = (size_t)yy * qw + x;
								sr += hR[si]; sg += hG[si]; sb += hB[si]; ++cnt;
							}
							size_t di = (size_t)y * qw + x;
							tmpR[di] = sr / cnt; tmpG[di] = sg / cnt; tmpB[di] = sb / cnt;
						}
					}
					if (!g.glassPix || g.glassW != pw || g.glassH != ph)
					{
						free(g.glassPix);
						g.glassPix = (BYTE*)malloc((size_t)pw * ph * 4);
						g.glassW = pw; g.glassH = ph;
					}
					if (g.glassPix)
					{
						for (int y = 0; y < ph; ++y)
						{
							float fy = (y + 0.5f) * qh / ph - 0.5f;
							int y0 = (int)floorf(fy); float ty = fy - y0;
							if (y0 < 0) { y0 = 0; ty = 0; }
							int y1 = (std::min)(y0 + 1, qh - 1);
							for (int x = 0; x < pw; ++x)
							{
								float fx = (x + 0.5f) * qw / pw - 0.5f;
								int x0 = (int)floorf(fx); float tx = fx - x0;
								if (x0 < 0) { x0 = 0; tx = 0; }
								int x1 = (std::min)(x0 + 1, qw - 1);
								size_t i00 = (size_t)y0 * qw + x0, i10 = (size_t)y0 * qw + x1;
								size_t i01 = (size_t)y1 * qw + x0, i11 = (size_t)y1 * qw + x1;
								float w00 = (1 - tx) * (1 - ty), w10 = tx * (1 - ty), w01 = (1 - tx) * ty, w11 = tx * ty;
								BYTE* dp = g.glassPix + ((size_t)y * pw + x) * 4;
								dp[0] = (BYTE)(tmpB[i00] * w00 + tmpB[i10] * w10 + tmpB[i01] * w01 + tmpB[i11] * w11);
								dp[1] = (BYTE)(tmpG[i00] * w00 + tmpG[i10] * w10 + tmpG[i01] * w01 + tmpG[i11] * w11);
								dp[2] = (BYTE)(tmpR[i00] * w00 + tmpR[i10] * w10 + tmpR[i01] * w01 + tmpR[i11] * w11);
								dp[3] = 255;
							}
						}
						RedrawPill();
					}
				}
			}
			Draw(g.videoS, [&](ID2D1DeviceContext* dc) {
				com_ptr<ID2D1Bitmap> bmp;
				dc->CreateBitmap(D2D1::SizeU(g.vw, g.vh), data, stride,
					D2D1::BitmapProperties(D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE)), bmp.put());
				if (!bmp)
					return;
				auto sz = g.videoS.Size();
				float s = (std::max)(sz.Width / g.vw, sz.Height / g.vh);
				float w = g.vw * s, h = g.vh * s;
				dc->DrawBitmap(bmp.get(), D2D1::RectF((sz.Width - w) / 2, (sz.Height - h) / 2, (sz.Width + w) / 2, (sz.Height + h) / 2),
					1.f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
			});
		}
		buf->Unlock();
	}

	int g_vFrames = 0, g_vErr = 0, g_vHidden = 0;
	DWORD g_vLastLog = 0;
	HRESULT g_vLastHr = S_OK;
	VOID CALLBACK VideoTick(HWND, UINT, UINT_PTR, DWORD)
	{
		if (GetTickCount() - g_vLastLog > 5000)
		{
			g_vLastLog = GetTickCount();
			Log(L"vídeo: %d quadros, %d erros (último 0x%08X), %d ticks escondido", g_vFrames, g_vErr, (unsigned)g_vLastHr, g_vHidden);
		}
		if (!g.reader)
			return;
		if (!g.visible)
		{
			++g_vHidden;
			return;
		}
		// Smooth 700ms ease-in ramp from the settled handoff frame into steady playback.
		DWORD rawElapsed = GetTickCount() - g.vTick0;
		DWORD easedElapsed = rawElapsed < 700 ? (DWORD)((rawElapsed * rawElapsed) / 1400) : (rawElapsed - 350);
		LONGLONG now = (LONGLONG)(g.vResumeMs + easedElapsed) * 10000;  // 100 ns
		com_ptr<IMFSample> last;
		const int maxSteps = g.frames == 0 ? 32 : 4;  // catch up to exact resume frame on first visible tick
		for (int i = 0; i < maxSteps; ++i)
		{
			DWORD flags = 0;
			LONGLONG ts = 0;
			com_ptr<IMFSample> smp;
			HRESULT hr = g.reader->ReadSample((DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM, 0, nullptr, &flags, &ts, smp.put());
			if (FAILED(hr))
			{
				++g_vErr;
				g_vLastHr = hr;
				return;
			}
			if (flags & MF_SOURCE_READERF_ENDOFSTREAM)
			{
				VideoRestart();
				break;
			}
			if (smp)
				last = smp;
			if (ts >= now)
				break;
		}
		if (last)
		{
			VideoPresent(last.get());
			if (g.frames == 0)
			{
				g.vTick0 = GetTickCount();  // start smooth ease-in from the first actually painted frame
				g.video.Opacity(1.f);
			}
			++g_vFrames;
			++g.frames;
			void MacCompTryFadeIn(bool force);
			MacCompTryFadeIn(false);
		}
	}
}

// vídeo e camada do relógio do tamanho da janela (na criação a janela ainda podia estar sem tamanho)
static void EnsureFullSize()
{
	RECT rc;
	GetClientRect(g.host, &rc);
	float W = (float)rc.right, H = (float)rc.bottom;
	if (W <= 0 || H <= 0)
		return;
	auto sz = g.video.Size();
	if (sz.x == W && sz.y == H)
		return;
	Log(L"vídeo/camada: tamanho %.0fx%.0f -> %.0fx%.0f", sz.x, sz.y, W, H);
	g.videoS = NewSurface(W, H);
	g.video.Brush(g.compositor.CreateSurfaceBrush(g.videoS));
	g.video.Size({ W, H });
	g.topS = NewSurface(W, H);
	g.top.Brush(g.compositor.CreateSurfaceBrush(g.topS));
	g.top.Size({ W, H });
	g.limpoS = NewSurface(W, H);
	g.limpo.Brush(g.compositor.CreateSurfaceBrush(g.limpoS));
	g.limpo.Size({ W, H });
	g.black.Size({ W, H });
}

void MacCompSetAerialDir(const wchar_t* aerialDir, const wchar_t* movPath)
{
	g.aerialDir = aerialDir ? aerialDir : L"";
	g.aerialMovPath = movPath ? movPath : L"";
}

// liga o papel dinâmico (vídeo em loop) — caminho de um MP4 H.264; vazio desliga
void MacCompVideo(const wchar_t* path)
{
	if (!g.ok)
		return;
	EnsureFullSize();
	if (path && g.videoPath == path && g.reader)
		return;
	if (g.vTimer)
	{
		KillTimer(nullptr, g.vTimer);
		g.vTimer = 0;
	}
	g.reader = nullptr;
	g.videoPath = path ? path : L"";
	if (!path || !*path || !VideoOpen(path))
	{
		Log(L"vídeo de fundo: %s", path && *path ? L"não abriu" : L"desligado");
		g.video.Opacity(0.f);
		g.top.Opacity(0.f);
		return;
	}
	{
		auto vs = g.video.Size();
		auto hs = g.host ? IsWindowVisible(g.host) : 0;
		Log(L"vídeo de fundo: %s (%ux%u), visual %.0fx%.0f, janela visível %d, filhos da raiz %d, resumeMs=%u",
			path, g.vw, g.vh, vs.x, vs.y, hs, (int)g.root.Children().Count(), g.vResumeMs);
	}
	g.frames = 0;
	g.video.Opacity(0.f);  // keep static settled wallpaper visible until first live frame is painted (no black flash)
	if (g.vResumeMs == 0)
		VideoRestart();
	else
		g.vTick0 = GetTickCount();
	VideoTick(nullptr, 0, 0, 0);
	g.vTimer = SetTimer(nullptr, 0, 33, VideoTick);
}

// a imagem para onde a tela dissolve ao desbloquear: o papel sem relógio, data e teclado (macfundo.h, modo 3)
void MacCompLimpo(const BYTE* pbgra, int w, int h)
{
	if (!g.ok || !pbgra || w <= 0 || h <= 0)
		return;
	EnsureFullSize();
	Draw(g.limpoS, [&](ID2D1DeviceContext* dc) {
		com_ptr<ID2D1Bitmap> bmp;
		dc->CreateBitmap(D2D1::SizeU(w, h), pbgra, w * 4,
			D2D1::BitmapProperties(D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE)), bmp.put());
		if (bmp)
			dc->DrawBitmap(bmp.get());
	});
	g.limpo.Opacity(0.f);
}

// saída do desbloqueio, como no macOS 27 (medido quadro a quadro num vídeo de um MacBook): aceita a senha, o
// bloco do usuário some na hora (~0,1 s) e o relógio, a data e o canto se dissolvem em ~0,45 s
void ExportAerialHandoffFrame()
{
	if (g.aerialDir.empty() || g.lastFrameBgra.empty() || g.lastFrameW == 0 || g.lastFrameH == 0)
	{
		Log(L"aerial handoff: skip (dir=%d bytes=%zu)", g.aerialDir.empty() ? 0 : 1, g.lastFrameBgra.size());
		return;
	}
	com_ptr<IWICImagingFactory> wic;
	HRESULT hrWic = CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(wic.put()));
	if (FAILED(hrWic) || !wic)
	{
		Log(L"aerial handoff: CoCreateInstance WIC failed 0x%08X", (unsigned)hrWic);
		return;
	}
	wchar_t jpgName[64];
	swprintf_s(jpgName, L"Frozen-lock-%lu.jpg", GetTickCount());
	wchar_t jpgPath[MAX_PATH];
	swprintf_s(jpgPath, L"%s\\%s", g.aerialDir.c_str(), jpgName);

	com_ptr<IWICStream> stream;
	com_ptr<IWICBitmapEncoder> enc;
	com_ptr<IWICBitmapFrameEncode> frame;
	if (FAILED(wic->CreateStream(stream.put())) ||
		FAILED(stream->InitializeFromFilename(jpgPath, GENERIC_WRITE)) ||
		FAILED(wic->CreateEncoder(GUID_ContainerFormatJpeg, nullptr, enc.put())) ||
		FAILED(enc->Initialize(stream.get(), WICBitmapEncoderNoCache)) ||
		FAILED(enc->CreateNewFrame(frame.put(), nullptr)) ||
		FAILED(frame->Initialize(nullptr)) ||
		FAILED(frame->SetSize(g.lastFrameW, g.lastFrameH)))
	{
		Log(L"aerial handoff: WIC encode init failed");
		return;
	}
	WICPixelFormatGUID fmt = GUID_WICPixelFormat24bppBGR;
	if (FAILED(frame->SetPixelFormat(&fmt)))
		return;
	UINT srcStride = g.lastFrameW * 4;
	UINT bgrStride = g.lastFrameW * 3;
	std::vector<BYTE> bgr((size_t)bgrStride * g.lastFrameH);
	for (UINT y = 0; y < g.lastFrameH; ++y)
	{
		const BYTE* sp = g.lastFrameBgra.data() + (size_t)y * srcStride;
		BYTE* dp = bgr.data() + (size_t)y * bgrStride;
		for (UINT x = 0; x < g.lastFrameW; ++x)
		{
			dp[0] = sp[0];
			dp[1] = sp[1];
			dp[2] = sp[2];
			sp += 4;
			dp += 3;
		}
	}
	if (FAILED(frame->WritePixels(g.lastFrameH, bgrStride, (UINT)bgr.size(), bgr.data())) ||
		FAILED(frame->Commit()) ||
		FAILED(enc->Commit()))
		return;
	stream = nullptr;

	wchar_t pendingTmp[MAX_PATH], pendingDst[MAX_PATH];
	swprintf_s(pendingTmp, L"%s\\pending-frame.txt.tmp", g.aerialDir.c_str());
	swprintf_s(pendingDst, L"%s\\pending-frame.txt", g.aerialDir.c_str());
	std::wstring body = std::wstring(jpgName) + L"\n" + g.aerialMovPath + L"\n\n";
	int u8len = WideCharToMultiByte(CP_UTF8, 0, body.c_str(), (int)body.size(), nullptr, 0, nullptr, nullptr);
	if (u8len > 0)
	{
		std::string u8(u8len, '\0');
		WideCharToMultiByte(CP_UTF8, 0, body.c_str(), (int)body.size(), &u8[0], u8len, nullptr, nullptr);
		FILE* fp = nullptr;
		if (_wfopen_s(&fp, pendingTmp, L"wb") == 0 && fp)
		{
			fwrite(u8.data(), 1, u8.size(), fp);
			fclose(fp);
			MoveFileExW(pendingTmp, pendingDst, MOVEFILE_REPLACE_EXISTING);
			Log(L"aerial handoff: %s -> %s", jpgName, g.aerialMovPath.c_str());
		}
	}
}

void MacCompSaida()
{
	if (!g.ok)
		return;
	if (g.reader && g.vTick0)
	{
		double pts = (g.vResumeMs + (GetTickCount() - g.vTick0)) / 1000.0;
		SaveAerialResumeSec(pts);
		ExportAerialHandoffFrame();
		if (g.vTimer)
		{
			KillTimer(nullptr, g.vTimer);
			g.vTimer = 0;
		}
		g.reader = nullptr;
		g.videoPath.clear();
	}
	Log(L"saída: bloco some, relógio e data se dissolvem");
	Animate(BlockOpacity, g.block.Opacity(), 0.f, 0, 110, 0);
	Animate(LimpoOpacity, 0.f, 1.f, 60, 450, 2);
}

// camada com relógio, data e ícones (fundo transparente, pré-multiplicado) por cima do vídeo
void MacCompTop(const BYTE* pbgra, int w, int h, bool show)
{
	if (!g.ok)
		return;
	EnsureFullSize();
	if (pbgra && w > 0 && h > 0)
		Draw(g.topS, [&](ID2D1DeviceContext* dc) {
			com_ptr<ID2D1Bitmap> bmp;
			dc->CreateBitmap(D2D1::SizeU(w, h), pbgra, w * 4,
				D2D1::BitmapProperties(D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED)), bmp.put());
			if (bmp)
				dc->DrawBitmap(bmp.get());
		});
	g.top.Opacity(show ? 1.f : 0.f);
}

// ---- cursor de texto piscando (como no Mac: 530 ms aceso, 530 ms apagado; reinicia aceso a cada tecla)
namespace
{
	void PlaceCaret()
	{
		float d = g.d, h = (float)(g.pillRc.bottom - g.pillRc.top);
		int n = (std::min)(g.dots, 16);
		float x = n > 0 ? 16.f * d + (n - 1) * 9.5f * d + 5.2f * d : 14.5f * d;
		g.caret.Offset({ x, h / 2 - 7.5f * d, 0 });
	}
	VOID CALLBACK CaretTick(HWND, UINT, UINT_PTR, DWORD)
	{
		g.caretOn = !g.caretOn;
		g.caret.Opacity(g.revealed && g.caretOn ? 1.f : 0.f);
	}
}

void MacCompCaret(bool restart)
{
	if (!g.ok)
		return;
	PlaceCaret();
	if (!g.revealed)
	{
		g.caret.Opacity(0.f);
		if (g.caretTimer)
		{
			KillTimer(nullptr, g.caretTimer);
			g.caretTimer = 0;
		}
		return;
	}
	if (restart || !g.caretTimer)
	{
		g.caretOn = true;
		g.caret.Opacity(1.f);
		if (g.caretTimer)
			KillTimer(nullptr, g.caretTimer);
		g.caretTimer = SetTimer(nullptr, 0, 530, CaretTick);
	}
}

// desligar/reiniciar (como no Mac): relógio, foto e fundo somem num escurecer suave até ficar preto
// a tela está sendo montada/refeita (fundo, lista). As animações são por quadro nesta mesma thread; no PC
// (3440x1440) o Windows refaz a tela logo depois de ela abrir (375 ms + 141 ms de fundo) e uma animação nesse
// meio para e pula. Esperar tudo assentar para tirar o preto deixava ~1,5 s de tela preta, então: o preto sai
// logo e curto (o papel e o relógio já estão prontos) e a foto, o nome e a pílula entram depois, quando assenta.
static ULONGLONG g_ocupadoAte = 0;
static ULONGLONG g_entradaAte = 0;
// a lista de usuários já foi montada nesta tela: no PC o Windows a entrega ~10 ms depois de a tela abrir e montar
// as fotos e nomes leva 350 ms na mesma thread; o fade de entrada que começasse antes parava no meio
static bool g_listaPronta = false;
void MacCompListaPronta()
{
	if (g_listaPronta)
		return;
	g_listaPronta = true;
	MacCompTryFadeIn(false);
}  // até quando o bloco ainda entra com fade (a tela acabou de abrir)
void MacCompOcupado()
{
	g_ocupadoAte = GetTickCount64() + 180;  // entre um pedaço e outro da montagem o Windows leva até ~150 ms (PC)
}

// o fade de entrada (saída do preto) está andando: quem pode esperar (remontar o fundo) espera ele terminar
bool MacCompEntrando()
{
	for (auto& t : g_tw)
		if (t.on && t.prop == BlackOpacity && t.to == 0.f)
			return true;
	return false;
}

// o bloco (foto, nome, pílula) apareceu logo depois de a tela abrir: entra com fade quando a tela assentar
bool MacCompBlocoEntra()
{
	ULONGLONG agora = GetTickCount64();
	if (!g.ok || agora > g_entradaAte)
		return false;
	g.block.Opacity(0.f);
	Animate(BlockOpacity, 0.f, 1.f, g_ocupadoAte > agora ? (int)(g_ocupadoAte - agora) : 0, 350, 2);
	return true;
}

void MacCompTryFadeIn(bool force)
{
	if (!g.ok || !g.wantIn)
		return;
	bool videoOk = !g.reader || g.frames > 0;
	if (!videoOk && !force)
		return;
	if (!force && !g_listaPronta && g.black.Opacity() > 0.5f)
		return;  // espera a lista (MacCompListaPronta) ou o tempo-limite de 2 s
	g.wantIn = false;
	if (g.black.Opacity() > 0.5f)
	{
		g_entradaAte = GetTickCount64() + 4000;
		if (g.visible)
			g.block.Opacity(1.f);
	}
	if (g.inTimer)
	{
		KillTimer(nullptr, g.inTimer);
		g.inTimer = 0;
	}
	Log(L"fade in (%s)", force ? L"tempo esgotado" : L"pronto");
	// macOS 27: a tela de bloqueio entra num dissolver de ~0,45 s (medido no vídeo); antes 120 ms + 650 ms
	// curto: termina antes de o Windows refazer a tela (no PC isso vem ~170 ms depois de ela abrir)
	Animate(BlackOpacity, g.black.Opacity(), 0.f, 0, 250, 2);
	if (g.limpo)
		g.limpo.Opacity(0.f);  // tela nova: o relógio volta
}

// on: desligar/reiniciar escurece; off: tela nova — aparece com fade quando o vídeo tiver o 1º quadro (até 2 s)
void MacCompFadeBlack(bool on)
{
	if (!g.ok)
		return;
	if (on)
	{
		g.wantIn = false;
		Animate(BlackOpacity, g.black.Opacity(), 1.f, 0, 700, 2);
		return;
	}
	g.wantIn = true;
	if (g.black.Opacity() > 0.5f)
		MacCompOcupado();  // tela entrando: o Windows costuma refazer a lista logo em seguida, espera assentar
	if (g.inTimer)
		KillTimer(nullptr, g.inTimer);
	g.inTimer = SetTimer(nullptr, 0, 2000, [](HWND, UINT, UINT_PTR, DWORD) { MacCompTryFadeIn(true); });
	MacCompTryFadeIn(false);
}
