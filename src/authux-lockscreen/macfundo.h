#pragma once

// estilo Mac: fundo da tela de logon desenhado com Direct2D (papel nítido, data, relógio de vidro, fonte de entrada,

// pílulas dos campos de senha). Só depende do Windows: usado pelo AuthUX (logonframe.cpp) e pelo teste mac\teste_fundo.cpp.

#include <windows.h>

#include <d2d1_1.h>

#include <d2d1effects.h>

#include <dwrite.h>

#include <wincodec.h>

#include <stdio.h>

#include <wchar.h>

#include "macidioma.h"

#include "macsimbolo.h"

#pragma comment(lib, "d2d1.lib")

#pragma comment(lib, "dwrite.lib")

#pragma comment(lib, "windowscodecs.lib")

#pragma comment(lib, "dxguid.lib")



#ifndef MAC_SAFERELEASE

#define MAC_SAFERELEASE

template <class T> static void SafeRelease(T** p)

{

	if (*p)

	{

		(*p)->Release();

		*p = nullptr;

	}

}

#endif



// ---- estilo Mac (o mesmo da tela de bloqueio do SequoiaShell, modo Tahoe, medidas em 1080p):

// papel de parede nítido com 4% de escuro; data "Wed Nov 11" em SF Pro Display Semibold 25 (base y = 122);

// relógio em SF Pro Display Regular 124 (base y = 238) de vidro: o papel desfocado e clareado através dos

// algarismos, um véu branco, um fio de luz na borda e uma sombra suave; no canto de cima, a fonte de entrada.

// Tudo é desenhado com Direct2D numa imagem só, que vira o fundo; o relógio refaz a imagem a cada minuto.





static void MacDateTime(wchar_t* dateText, size_t dateLen, wchar_t* timeText, size_t timeLen)

{

	SYSTEMTIME st;

	GetLocalTime(&st);

	// curta, como no macOS 27 ("Thu Sep 10", captura do 512 Pixels): "ter. 1 de dez." / "Tue Dec 1" / "12月1日 火",

	// no idioma de exibição (o mesmo dos outros textos da tela, macidioma.h)

	const wchar_t* loc = MacIdiomaLocale();

	MacLingua lg = MacIdioma();

	if (lg == ML_pt)

	{

		wchar_t dia[16] = L"", mes[16] = L"";

		GetDateFormatEx(loc, 0, &st, L"ddd", dia, ARRAYSIZE(dia), nullptr);

		GetDateFormatEx(loc, 0, &st, L"MMM", mes, ARRAYSIZE(mes), nullptr);

		size_t a = wcslen(dia), b = wcslen(mes);

		swprintf_s(dateText, dateLen, L"%s%s %d de %s%s", dia, (a && dia[a - 1] != L'.') ? L"." : L"", st.wDay, mes,

			(b && mes[b - 1] != L'.' && b < 5) ? L"." : L"");

	}

	else

	{

		const wchar_t* fmt = L"ddd d MMM";  // es, fr, it, pl, ru, tr, vi: "jeu. 10 sept."

		if (lg == ML_en) fmt = L"ddd d MMM";

		else if (lg == ML_de) fmt = L"ddd d. MMM";

		else if (lg == ML_ja || lg == ML_zh) fmt = L"M月d日 ddd";

		else if (lg == ML_ko) fmt = L"M월 d일 ddd";

		GetDateFormatEx(loc, 0, &st, fmt, dateText, (int)dateLen, nullptr);

	}

	extern wchar_t g_macActiveUserSid[128];
	bool use12h = false;
	{
		wchar_t sub[256];
		if (g_macActiveUserSid[0])
			swprintf_s(sub, L"%s\\Control Panel\\International", g_macActiveUserSid);
		else
			wcscpy_s(sub, L".DEFAULT\\Control Panel\\International");
		wchar_t val[32] = L"";
		DWORD cb = sizeof(val);
		if (RegGetValueW(HKEY_USERS, sub, L"iTime", RRF_RT_REG_SZ, nullptr, val, &cb) != ERROR_SUCCESS && g_macActiveUserSid[0])
		{
			cb = sizeof(val);
			RegGetValueW(HKEY_USERS, L".DEFAULT\\Control Panel\\International", L"iTime", RRF_RT_REG_SZ, nullptr, val, &cb);
		}
		if (val[0] == L'0')
			use12h = true;
		else if (!val[0])
		{
			cb = sizeof(val);
			if (RegGetValueW(HKEY_USERS, sub, L"sShortTime", RRF_RT_REG_SZ, nullptr, val, &cb) == ERROR_SUCCESS && wcschr(val, L'h') && !wcschr(val, L'H'))
				use12h = true;
		}
	}
	int dispHour = use12h ? (st.wHour % 12 == 0 ? 12 : st.wHour % 12) : st.wHour;
	swprintf_s(timeText, timeLen, L"%d:%02d", dispHour, st.wMinute);

}



static const wchar_t* MacInputName()

{
	HKL hkl = GetKeyboardLayout(0);
	LANGID lang = LOWORD((UINT_PTR)hkl);
	WORD dev = HIWORD((UINT_PTR)hkl);
	switch (PRIMARYLANGID(lang))
	{
	case LANG_PORTUGUESE: return L"Brasileiro";
	case LANG_SPANISH: return L"Español";
	case LANG_ENGLISH: return L"U.S.";
	case LANG_ARABIC:
		if (dev == 0xd001 || dev == 0x0429)
			return L"Arabic (102)";
		return L"Arabic";
	case LANG_FRENCH: return L"French";
	case LANG_GERMAN: return L"German";
	default:
	{
		static wchar_t buf[64] = L"U.S.";
		if (GetLocaleInfoW(MAKELCID(lang, SORT_DEFAULT), LOCALE_SENGLISHLANGUAGENAME, buf, ARRAYSIZE(buf)) > 0 && buf[0])
			return buf;
		return L"U.S.";
	}
	}
}



static IDWriteTextLayout* MacLayout(IDWriteFactory* dw, const wchar_t* s, const wchar_t* family, float size, DWRITE_FONT_WEIGHT weight, float boxW)

{

	IDWriteTextFormat* tf = nullptr;

	if (FAILED(dw->CreateTextFormat(family, nullptr, weight, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, size, MacIdiomaLocale(), &tf)))

		return nullptr;

	tf->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);

	tf->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);

	IDWriteTextLayout* l = nullptr;

	dw->CreateTextLayout(s, (UINT32)wcslen(s), tf, boxW, 4000, &l);

	tf->Release();

	return l;

}



// desenha centrado em cx com a primeira linha de base em `base`

static void MacDrawAt(ID2D1DeviceContext* dc, IDWriteTextLayout* l, float cx, float base, ID2D1Brush* br)

{

	DWRITE_LINE_METRICS lm[4];

	UINT32 n = 0;

	l->GetLineMetrics(lm, 4, &n);

	float b = n ? lm[0].baseline : 0;

	dc->DrawTextLayout({ cx - l->GetMaxWidth() / 2, base - b }, l, br);

}



// desenha centrado em (cx, cy) pela tinta (o desenho das letras), não pela caixa da linha

static void MacDrawInkCentered(ID2D1DeviceContext* dc, IDWriteTextLayout* l, float cx, float cy, ID2D1Brush* br)

{

	DWRITE_OVERHANG_METRICS om{};

	DWRITE_TEXT_METRICS tm{};

	l->GetOverhangMetrics(&om);

	l->GetMetrics(&tm);

	float inkTop = -om.top, inkBottom = tm.layoutHeight + om.bottom;

	dc->DrawTextLayout({ cx - l->GetMaxWidth() / 2, cy - (inkTop + inkBottom) / 2 }, l, br);

}



#include "macclock-v14.h"

static void MacGlassText(ID2D1DeviceContext* dc, IDWriteTextLayout* l, float cx, float base, ID2D1BitmapBrush* vib, float sc)

{

	ID2D1SolidColorBrush* white = nullptr;

	dc->CreateSolidColorBrush(D2D1::ColorF(1, 1, 1, 1), &white);

	if (!white)

		return;

	ID2D1CommandList* mask = nullptr;

	ID2D1Image* old = nullptr;

	dc->CreateCommandList(&mask);

	if (mask)

	{

		dc->GetTarget(&old);

		dc->SetTarget(mask);

		MacDrawAt(dc, l, cx, base, white);

		dc->SetTarget(old);

		mask->Close();

	}

	ID2D1Effect *shadow = nullptr, *erode = nullptr, *ring = nullptr;

	if (mask)

	{

		dc->CreateEffect(CLSID_D2D1Shadow, &shadow);

		dc->CreateEffect(CLSID_D2D1Morphology, &erode);

		dc->CreateEffect(CLSID_D2D1Composite, &ring);

	}

	if (shadow)  // sombra suave embaixo: o vidro "flutua" sobre o papel de parede

	{

		shadow->SetInput(0, mask);

		shadow->SetValue(D2D1_SHADOW_PROP_BLUR_STANDARD_DEVIATION, 7.f * sc);

		shadow->SetValue(D2D1_SHADOW_PROP_COLOR, D2D1::Vector4F(0, 0, 0, 0.16f));

		dc->DrawImage(shadow, D2D1::Point2F(0, 3 * sc));

	}

	// corpo: o papel de parede desfocado e clareado através do algarismo, mais um véu branco leve

	if (vib)

	{

		vib->SetOpacity(1.f);

		MacDrawAt(dc, l, cx, base, vib);

	}

	// véu branco por cima do vidro: o relógio fica encorpado e legível mesmo em papel claro (antes 0 com vidro)

	// macOS 27: os algarismos são o papel clareado e tingido, não brancos. Medido na captura: sobre um fundo

	// (95,75,60) o algarismo é (205,180,165), ~55-60% de branco por cima da cor do papel — o "vib" já traz 55%

	white->SetOpacity(vib ? 0.08f : 0.85f);

	MacDrawAt(dc, l, cx, base, white);

	if (erode && ring)  // o fio de luz: a máscara menos ela mesma encolhida

	{

		UINT32 r = max(1u, (UINT32)(3 * sc + 0.5f));

		erode->SetInput(0, mask);

		erode->SetValue(D2D1_MORPHOLOGY_PROP_MODE, D2D1_MORPHOLOGY_MODE_ERODE);

		erode->SetValue(D2D1_MORPHOLOGY_PROP_WIDTH, r);

		erode->SetValue(D2D1_MORPHOLOGY_PROP_HEIGHT, r);

		ring->SetInput(0, mask);

		ring->SetInputEffect(1, erode);

		ring->SetValue(D2D1_COMPOSITE_PROP_MODE, D2D1_COMPOSITE_MODE_DESTINATION_OUT);

		dc->PushLayer(D2D1::LayerParameters1(D2D1::InfiniteRect(), nullptr, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE, D2D1::IdentityMatrix(), 0.f), nullptr);

		dc->DrawImage(ring);

		dc->PopLayer();

	}

	SafeRelease(&shadow);

	SafeRelease(&erode);

	SafeRelease(&ring);

	if (mask) mask->Release();

	if (old) old->Release();

	white->Release();

}





// escala dos elementos para qualquer resolução: tamanho em pontos (DPI) como no Mac, ajustado de leve pela altura

// lógica da tela (1080 = 1; 768 -> 0,85; 1440 -> 1,15; 2160 lógico -> 1,25). Posições ficam em fração da altura.

static float MacEscala(int alturaPx, UINT dpi)

{

	float k = (dpi ? dpi : 96) / 96.f;

	// como no Mac: tamanhos fixos em pontos, só seguem o DPI (veja maccomp.cpp)

	(void)alturaPx;

	return k;

}



static bool g_macFundoCamada = false;  // true: só relógio/data/teclado em fundo transparente (vai por cima do vídeo)



static HBITMAP MacComposeBackground(HBITMAP wallpaper, int W, int H, const RECT* pills, int pillCount, int mode, void (*log)(const wchar_t*))

{

	HBITMAP result = nullptr;

	IWICImagingFactory* wic = nullptr;

	ID2D1Factory1* factory = nullptr;

	IDWriteFactory* dw = nullptr;

	IWICBitmap* target = nullptr;

	ID2D1RenderTarget* rt = nullptr;

	ID2D1DeviceContext* dc = nullptr;

	IWICBitmap* srcWic = nullptr;

	IWICFormatConverter* conv = nullptr;

	ID2D1Bitmap* src = nullptr;

	ID2D1Bitmap1* vibBmp = nullptr;
	ID2D1Bitmap1* v14Sample = nullptr;
	ID2D1BitmapBrush1* v14Brush = nullptr;

	ID2D1Bitmap1* blurBmp = nullptr;

	ID2D1Image* mainTarget = nullptr;

	ID2D1SolidColorBrush* br = nullptr;

	ID2D1BitmapBrush* vib = nullptr;

	float sc = MacEscala(H, GetDpiForSystem());  // tamanhos

	float sy = H / 1080.f;                       // posições



	do

	{

		if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic)))) break;

		if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, __uuidof(ID2D1Factory1), nullptr, (void**)&factory))) break;

		if (FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), (IUnknown**)&dw))) break;

		if (FAILED(wic->CreateBitmap(W, H, GUID_WICPixelFormat32bppPBGRA, WICBitmapCacheOnLoad, &target))) break;

		if (FAILED(factory->CreateWicBitmapRenderTarget(target, D2D1::RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_SOFTWARE,

			D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96, 96), &rt))) break;

		if (FAILED(rt->QueryInterface(IID_PPV_ARGS(&dc)))) break;

		dc->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);



		if (wallpaper && SUCCEEDED(wic->CreateBitmapFromHBITMAP(wallpaper, nullptr, WICBitmapIgnoreAlpha, &srcWic))

			&& SUCCEEDED(wic->CreateFormatConverter(&conv))

			&& SUCCEEDED(conv->Initialize(srcWic, GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr, 0, WICBitmapPaletteTypeCustom)))

			dc->CreateBitmapFromWicBitmap(conv, nullptr, &src);



		D2D1_MATRIX_3X2_F cover = D2D1::Matrix3x2F::Identity();

		D2D1_SIZE_F ss = src ? src->GetSize() : D2D1::SizeF(1, 1);

		if (src)

		{

			float s = max(W / ss.width, H / ss.height);

			cover = D2D1::Matrix3x2F::Scale(s, s) * D2D1::Matrix3x2F::Translation((W - ss.width * s) / 2, (H - ss.height * s) / 2);

		}



		// o papel de parede desfocado (28 px): vidro da pílula; com 42% de branco por cima: tinta do relógio.

		// Feito numa cópia 1/4 do tamanho e ampliado pelos pincéis (q): com desfoque tão forte não muda nada na tela,

		// e em 3440x1440 (tudo no processador) cada montagem caía de ~1 s para uma fração — bloquear dava uma travada.

		// O modo 3 (só o papel, para a saída) não usa o desfoque: pula.

		const int q = 4;

		const UINT32 qw = (UINT32)(W + q - 1) / q, qh = (UINT32)(H + q - 1) / q;

		dc->GetTarget(&mainTarget);

		auto targetProps = D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_TARGET, D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));

		ID2D1Bitmap1* reduzido = nullptr;

		if (src && mode != 3 && SUCCEEDED(dc->CreateBitmap(D2D1::SizeU(qw, qh), nullptr, 0, targetProps, &reduzido)))

		{

			dc->SetTarget(reduzido);

			dc->BeginDraw();

			dc->Clear(D2D1::ColorF(0.10f, 0.12f, 0.45f));

			dc->SetTransform(cover * D2D1::Matrix3x2F::Scale(1.f / q, 1.f / q));

			dc->DrawBitmap(src, D2D1::RectF(0, 0, ss.width, ss.height), 1, D2D1_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC);

			dc->SetTransform(D2D1::Matrix3x2F::Identity());

			if (FAILED(dc->EndDraw()))

				SafeRelease(&reduzido);

			dc->SetTarget(mainTarget);

		}

		if (reduzido && SUCCEEDED(dc->CreateBitmap(D2D1::SizeU(qw, qh), nullptr, 0, targetProps, &blurBmp)))

		{

			dc->SetTarget(blurBmp);

			dc->BeginDraw();

			dc->Clear(D2D1::ColorF(0.10f, 0.12f, 0.45f));

			ID2D1Effect* blur = nullptr;

			dc->CreateEffect(CLSID_D2D1GaussianBlur, &blur);

			if (blur)

			{

				blur->SetInput(0, reduzido);

				blur->SetValue(D2D1_GAUSSIANBLUR_PROP_STANDARD_DEVIATION, 28 * sc / q);

				blur->SetValue(D2D1_GAUSSIANBLUR_PROP_BORDER_MODE, D2D1_BORDER_MODE_HARD);

				dc->DrawImage(blur);

				blur->Release();

			}

			if (FAILED(dc->EndDraw()))

				SafeRelease(&blurBmp);

			dc->SetTarget(mainTarget);

		}

		SafeRelease(&reduzido);

		if (blurBmp && SUCCEEDED(dc->CreateBitmap(D2D1::SizeU(qw, qh), nullptr, 0, targetProps, &vibBmp)))

		{

			dc->SetTarget(vibBmp);

			dc->BeginDraw();

			dc->DrawBitmap(blurBmp);

			ID2D1SolidColorBrush* veil = nullptr;

			dc->CreateSolidColorBrush(D2D1::ColorF(1, 1, 1, 0.55f), &veil);  // tinta: cor do papel, bem clara

			if (veil) { dc->FillRectangle(D2D1::RectF(0, 0, (float)qw, (float)qh), veil); veil->Release(); }

			if (FAILED(dc->EndDraw()))

				SafeRelease(&vibBmp);

			dc->SetTarget(mainTarget);

		}



        if(src && mode!=3 && SUCCEEDED(dc->CreateBitmap(D2D1::SizeU(W,H),nullptr,0,targetProps,&v14Sample))){
            dc->SetTarget(v14Sample);dc->BeginDraw();dc->Clear(D2D1::ColorF(.1f,.12f,.45f));
            dc->SetTransform(cover);
            ID2D1Effect* blur=nullptr;
            if(SUCCEEDED(dc->CreateEffect(CLSID_D2D1GaussianBlur,&blur))){
                blur->SetInput(0,src);
                blur->SetValue(D2D1_GAUSSIANBLUR_PROP_STANDARD_DEVIATION,2.5f/cover._11);
                blur->SetValue(D2D1_GAUSSIANBLUR_PROP_BORDER_MODE,D2D1_BORDER_MODE_HARD);
                dc->DrawImage(blur);blur->Release();
            }else dc->DrawBitmap(src);
            dc->SetTransform(D2D1::Matrix3x2F::Identity());
            if(FAILED(dc->EndDraw()))SafeRelease(&v14Sample);
            dc->SetTarget(mainTarget);
        }

		if (log)

		{

			wchar_t m[200];

			swprintf_s(m, L"fundo Mac: papel %s, desfoque %s, tinta %s, pilulas %d", src ? L"ok" : L"-", blurBmp ? L"ok" : L"-", vibBmp ? L"ok" : L"-", pillCount);

			log(m);

		}

		dc->BeginDraw();

		dc->Clear(g_macFundoCamada ? D2D1::ColorF(0, 0, 0, 0) : D2D1::ColorF(0.10f, 0.12f, 0.45f));  // sem papel: o azul do Sequoia

		if (src && !g_macFundoCamada)

		{

			dc->SetTransform(cover);

			dc->DrawBitmap(src, D2D1::RectF(0, 0, ss.width, ss.height), 1, D2D1_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC);

			dc->SetTransform(D2D1::Matrix3x2F::Identity());

		}

		// a janela de login do macOS 27 escurece o papel: medido no mesmo papel (Golden Gate claro), em 8 pontos, o

		// do Mac sai ~16% mais escuro que o nosso com 4% -> 19%

		dc->CreateSolidColorBrush(D2D1::ColorF(0, 0, 0, 0.18f), &br);

		if (br)

		{

			if (!g_macFundoCamada)

				dc->FillRectangle(D2D1::RectF(0, 0, (float)W, (float)H), br);



			// pílulas dos campos de senha (como no vídeo do Sonoma): o papel desfocado por dentro, um véu branco,

			// um fio claro na borda e a seta de entrar num círculo à direita

			for (int i = 0; i < pillCount; ++i)

			{

				const RECT& p = pills[i];

				if (mode == 2)

					continue;

				if (mode == 0)

				{

					const wchar_t* hint = MacTxt(MT_DigiteSenha);

					UINT dpi = GetDpiForSystem();

					float dd = (dpi ? dpi : 96) / 96.f;

					if (auto* l = MacLayout(dw, hint, L"SF Pro Text", 11 * dd, DWRITE_FONT_WEIGHT_SEMI_BOLD, 400 * dd))

					{

						br->SetColor(D2D1::ColorF(0, 0, 0, 0.18f));  // sombra leve, como os outros textos

						MacDrawInkCentered(dc, l, (p.left + p.right) / 2.f, (p.top + p.bottom) / 2.f + 1, br);

						br->SetColor(D2D1::ColorF(1, 1, 1, 0.82f));

						MacDrawInkCentered(dc, l, (p.left + p.right) / 2.f, (p.top + p.bottom) / 2.f, br);

						l->Release();

					}

					continue;

				}

				float rad = (p.bottom - p.top) / 2.f;

				D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(D2D1::RectF((float)p.left, (float)p.top, (float)p.right, (float)p.bottom), rad, rad);

				if (blurBmp)

				{

					ID2D1BitmapBrush* glass = nullptr;

					dc->CreateBitmapBrush(blurBmp, &glass);

					if (glass)

					{

						glass->SetTransform(D2D1::Matrix3x2F::Scale((float)q, (float)q));  // o desfoque é 1/4 do tamanho

						dc->FillRoundedRectangle(rr, glass);

						glass->Release();

					}

				}

				br->SetColor(D2D1::ColorF(1, 1, 1, 0.26f));

				dc->FillRoundedRectangle(rr, br);

				br->SetColor(D2D1::ColorF(1, 1, 1, 0.22f));

				D2D1_ROUNDED_RECT edge = D2D1::RoundedRect(D2D1::RectF(rr.rect.left + 0.5f, rr.rect.top + 0.5f, rr.rect.right - 0.5f, rr.rect.bottom - 0.5f), rad - 0.5f, rad - 0.5f);

				dc->DrawRoundedRectangle(edge, br, 1.f);

				// seta num círculo

				float cr = rad * 0.62f, cx = p.right - rad, cy = (p.top + p.bottom) / 2.f;

				br->SetColor(D2D1::ColorF(1, 1, 1, 0.55f));

				dc->DrawEllipse(D2D1::Ellipse({ cx, cy }, cr, cr), br, 1.2f * sc);

				float a = cr * 0.45f;

				dc->DrawLine({ cx - a, cy }, { cx + a, cy }, br, 1.3f * sc);

				dc->DrawLine({ cx + a * 0.1f, cy - a * 0.85f }, { cx + a, cy }, br, 1.3f * sc);

				dc->DrawLine({ cx + a * 0.1f, cy + a * 0.85f }, { cx + a, cy }, br, 1.3f * sc);

			}



			// modo 3: só o papel (escurecido), sem data, relógio nem teclado — a imagem para onde a tela dissolve ao

			// desbloquear (macOS 27: o relógio e a data somem num esmaecer de ~0,45 s)

			if (mode != 3)

			{

			wchar_t dateText[128] = L"", timeText[32] = L"";

			MacDateTime(dateText, ARRAYSIZE(dateText), timeText, ARRAYSIZE(timeText));

			if (vibBmp && SUCCEEDED(dc->CreateBitmapBrush(vibBmp, &vib)))

				vib->SetTransform(D2D1::Matrix3x2F::Scale((float)q, (float)q));  // a tinta é 1/4 do tamanho

            if(v14Sample)dc->CreateBitmapBrush(v14Sample,D2D1::BitmapBrushProperties1(),D2D1::BrushProperties(),&v14Brush);
            auto inkBounds=[](IDWriteTextLayout* l,float& width,float& height,float& fromBase){
                DWRITE_OVERHANG_METRICS o{};DWRITE_LINE_METRICS lm[4]{};UINT32 n=0;
                if(FAILED(l->GetOverhangMetrics(&o))||FAILED(l->GetLineMetrics(lm,4,&n))||!n)return false;
                width=l->GetMaxWidth()+o.left+o.right;height=l->GetMaxHeight()+o.top+o.bottom;fromBase=lm[0].baseline+o.top;
                return width>1&&height>1&&fromBase>0;
            };
            if (V14ReadClockCfg().show != 2) {
            float size=100.f,w0=0,h0=0,up0=0;
            if(auto* probe=V14ClockLay(dw,L"2:44",size,(float)W)){
                if(inkBounds(probe,w0,h0,up0))size*=H*.105f/h0;else size=H*.14f;
                probe->Release();
            }
            if(auto* l=MacLayout(dw,dateText,L"SF Pro Display",H*.0275f,DWRITE_FONT_WEIGHT_SEMI_BOLD,(float)W)){
                float iw=0,ih=0,up=0;float base=inkBounds(l,iw,ih,up)?H*.100f+up:H*.121f;
                if(v14Brush){v14Brush->SetOpacity(.34f);MacDrawAt(dc,l,W/2.f,base,v14Brush);}
                br->SetColor(D2D1::ColorF(.96f,.98f,1.f,v14Brush?.88f:.94f));
                MacDrawAt(dc,l,W/2.f,base,br);l->Release();
            }
            if(auto* l=V14ClockLay(dw,timeText,size,(float)W)){
                float iw=0,ih=0,up=0;float base=inkBounds(l,iw,ih,up)?H*.143f+up:H*.249f;
                V14GlassText(dc,l,W/2.f,base,v14Brush,1.f);l->Release();
            }
            }
			(void)sy;
			(void)sy;



			// v14 top-right cluster: compact vector power + keyboard icons + input source label ("U.S.")
			{
				const float u = min(2.f, max(0.65f, H / 889.f));
				const float y = 12.f * u, powerX = W - 21.f * u, keyX = powerX - 37.f * u;
				br->SetColor(D2D1::ColorF(0.94f, 0.98f, 1.f, 0.94f));
				const float r = 6.f * u, pen = 1.05f * u;
				for (int j = 0; j < 28; ++j)
				{
					const float a0 = -0.94f + 5.02f * j / 28.f, a1 = -0.94f + 5.02f * (j + 1) / 28.f;
					dc->DrawLine({ powerX + r * cosf(a0), y + r * sinf(a0) },
						{ powerX + r * cosf(a1), y + r * sinf(a1) }, br, pen);
				}
				dc->DrawLine({ powerX, y - 7.4f * u }, { powerX, y - 0.9f * u }, br, pen);
				const D2D1_RECT_F k = D2D1::RectF(keyX - 8.f * u, y - 4.6f * u, keyX + 8.f * u, y + 4.6f * u);
				dc->DrawRoundedRectangle(D2D1::RoundedRect(k, 1.35f * u, 1.35f * u), br, 0.9f * u);
				for (int row = 0; row < 2; ++row)
					for (int col = 0; col < 6; ++col)
					{
						const float x = keyX - 5.7f * u + col * 2.25f * u, yy = y - 2.6f * u + row * 2.05f * u;
						dc->FillRectangle(D2D1::RectF(x, yy, x + 1.25f * u, yy + 1.05f * u), br);
					}
				dc->DrawLine({ keyX - 3.7f * u, y + 2.5f * u }, { keyX + 3.7f * u, y + 2.5f * u }, br, 0.8f * u);
				if (auto* l = MacLayout(dw, MacInputName(), L"SF Pro Text", 11.f * u, DWRITE_FONT_WEIGHT_SEMI_BOLD, 200.f * u))
				{
					DWRITE_TEXT_METRICS tm{};
					l->GetMetrics(&tm);
					MacDrawAt(dc, l, k.left - 6.f * u - tm.width / 2.f, y + 4.3f * u, br);
					l->Release();
				}
			}

			}  // mode != 3
		}

		if (FAILED(dc->EndDraw())) break;



		// WIC -> DIB de 32 bits para o DirectUI

		BITMAPINFO bi = {};

		bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);

		bi.bmiHeader.biWidth = W;

		bi.bmiHeader.biHeight = -H;

		bi.bmiHeader.biPlanes = 1;

		bi.bmiHeader.biBitCount = 32;

		bi.bmiHeader.biCompression = BI_RGB;

		void* bits = nullptr;

		HBITMAP dib = CreateDIBSection(nullptr, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);

		if (!dib) break;

		if (FAILED(target->CopyPixels(nullptr, W * 4, W * H * 4, (BYTE*)bits)))

		{

			DeleteObject(dib);

			break;

		}

		result = dib;

	} while (false);



	SafeRelease(&v14Brush);
	SafeRelease(&v14Sample);
	SafeRelease(&vib);

	SafeRelease(&br);

	SafeRelease(&mainTarget);

	SafeRelease(&vibBmp);

	SafeRelease(&blurBmp);

	SafeRelease(&src);

	SafeRelease(&conv);

	SafeRelease(&srcWic);

	SafeRelease(&dc);

	SafeRelease(&rt);

	SafeRelease(&target);

	SafeRelease(&dw);

	SafeRelease(&factory);

	SafeRelease(&wic);

	return result;

}



