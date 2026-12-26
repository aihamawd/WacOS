#pragma once
#include <dwrite_3.h>
#include <d2d1effects_2.h>
#include <string>
#include <vector>
#include <algorithm>
#include <initializer_list>
#include <cstdio>
#include <share.h>

// Customizable macOS 26 Tahoe Lock Screen Clock (6 ADTNumeric.ttc variable faces + continuous weight + Liquid Glass optics).
struct V14ClockCfg {
    int font = 0;         // 0=SF Soft, 1=Rounded, 2=Stencil, 3=New York, 4=Slab, 5=Rail
    float weight = 0.62f; // 0.0 .. 1.0 slider
    int show = 0;         // 0=On Lock Screen, 1=Screen Saver & Lock Screen, 2=Never
};

static void V14ParseClockFile(const wchar_t* path, V14ClockCfg& cfg, bool& found) {
    FILE* f = _wfsopen(path, L"rb", _SH_DENYNO);
    if (!f) return;
    char buf[4096];
    while (fgets(buf, sizeof(buf), f)) {
        std::string line(buf);
        while (!line.empty() && (line.back() == '\r' || line.back() == '\n' || line.back() == ' ')) line.pop_back();
        if (line.rfind("\xEF\xBB\xBF", 0) == 0) line.erase(0, 3);
        auto eq = line.find('=');
        if (eq == std::string::npos) continue;
        std::string k = line.substr(0, eq), v = line.substr(eq + 1);
        if (k == "lock_clock_font") {
            cfg.font = std::clamp(atoi(v.c_str()), 0, 5);
            found = true;
        } else if (k == "lock_clock_weight") {
            cfg.weight = std::clamp((float)atof(v.c_str()), 0.f, 1.f);
            found = true;
        } else if (k == "lock_clock_show") {
            if (v == "never" || v == "2") cfg.show = 2;
            else if (v == "both" || v == "1") cfg.show = 1;
            else cfg.show = 0;
            found = true;
        }
    }
    fclose(f);
}

static V14ClockCfg V14ReadClockCfg() {
    V14ClockCfg cfg;
    bool found = false;
    V14ParseClockFile(L"C:\\ProgramData\\AuthUX\\clock.ini", cfg, found);
    if (found) return cfg;
    HKEY pl = nullptr;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\ProfileList", 0, KEY_READ, &pl) == ERROR_SUCCESS) {
        wchar_t sub[256];
        for (DWORD i = 0; ; ++i) {
            DWORD cch = _countof(sub);
            if (RegEnumKeyExW(pl, i, sub, &cch, nullptr, nullptr, nullptr, nullptr) != ERROR_SUCCESS) break;
            if (wcsncmp(sub, L"S-1-5-21-", 9) != 0) continue;
            HKEY sk = nullptr;
            if (RegOpenKeyExW(pl, sub, 0, KEY_READ, &sk) == ERROR_SUCCESS) {
                wchar_t prof[MAX_PATH] = {};
                DWORD cb = sizeof(prof);
                if (RegQueryValueExW(sk, L"ProfileImagePath", nullptr, nullptr, (BYTE*)prof, &cb) == ERROR_SUCCESS && prof[0]) {
                    wchar_t exp[MAX_PATH] = {};
                    ExpandEnvironmentStringsW(prof, exp, MAX_PATH);
                    std::wstring p = std::wstring(exp) + L"\\AppData\\Roaming\\Shell\\ajustes.txt";
                    V14ParseClockFile(p.c_str(), cfg, found);
                }
                RegCloseKey(sk);
                if (found) break;
            }
        }
        RegCloseKey(pl);
    }
    return cfg;
}

static const wchar_t* V14NumericFontPath() {
    static const wchar_t* const kPaths[] = {
        L"C:\\ProgramData\\AuthUX\\fonts\\ADTNumeric.ttc",
        L"F:\\AIHAM\\Downloads\\Fonts\\ADTNumeric.ttc"
    };
    for (auto* p : kPaths)
        if (GetFileAttributesW(p) != INVALID_FILE_ATTRIBUTES)
            return p;
    return kPaths[1];
}

static IDWriteTextLayout* V14ClockLay(IDWriteFactory* dw, const std::wstring& s, float size, float boxW) {
    const V14ClockCfg cfg = V14ReadClockCfg();
    // Face indices inside ADTNumeric.ttc (macOS 26 Tahoe Soft/Rounded lock-screen faces):
    // 0: [2] .SF Soft Numeric      1: [10] .SF Rounded Numeric   2: [11] .SF Stencil Numeric
    // 3: [7] .New York Soft Numeric 4: [5] .ADT Slab Soft Numeric 5: [9] .SF Rail Rounded Numeric
    static constexpr UINT32 kFaceIdx[6] = { 2u, 10u, 11u, 7u, 5u, 9u };
    const UINT32 faceIndex = kFaceIdx[std::clamp(cfg.font, 0, 5)];

    std::vector<DWRITE_FONT_AXIS_VALUE> axes;
    const float t = std::clamp(cfg.weight, 0.f, 1.f);
    switch (cfg.font) {
    case 1: // [10] .SF Rounded Numeric
        axes.push_back({ DWRITE_FONT_AXIS_TAG_WEIGHT, 100.f + t * 800.f });
        axes.push_back({ DWRITE_FONT_AXIS_TAG_WIDTH, 100.f });
        break;
    case 2: // [11] .SF Stencil Numeric
        axes.push_back({ DWRITE_FONT_AXIS_TAG_WEIGHT, 200.f + t * 700.f });
        axes.push_back({ (DWRITE_FONT_AXIS_TAG)DWRITE_MAKE_OPENTYPE_TAG('G','R','A','D'), 400.f });
        break;
    case 3: // [7] .New York Soft Numeric (opsz 12..200, SOFT 70)
        axes.push_back({ DWRITE_FONT_AXIS_TAG_OPTICAL_SIZE, std::clamp(size, 12.f, 200.f) });
        axes.push_back({ DWRITE_FONT_AXIS_TAG_WEIGHT, 300.f + t * 600.f });
        axes.push_back({ DWRITE_FONT_AXIS_TAG_WIDTH, 100.f });
        axes.push_back({ (DWRITE_FONT_AXIS_TAG)DWRITE_MAKE_OPENTYPE_TAG('S','O','F','T'), 70.f });
        break;
    case 4: // [5] .ADT Slab Soft Numeric (SOFT 70)
        axes.push_back({ DWRITE_FONT_AXIS_TAG_WEIGHT, 300.f + t * 600.f });
        axes.push_back({ (DWRITE_FONT_AXIS_TAG)DWRITE_MAKE_OPENTYPE_TAG('G','R','A','D'), 0.f });
        axes.push_back({ (DWRITE_FONT_AXIS_TAG)DWRITE_MAKE_OPENTYPE_TAG('S','O','F','T'), 70.f });
        break;
    case 5: // [9] .SF Rail Rounded Numeric (wght 1..400, default 400)
        axes.push_back({ DWRITE_FONT_AXIS_TAG_WEIGHT, 150.f + t * 250.f });
        break;
    default: // [2] .SF Soft Numeric (SOFT 70 default, GRAD 400)
        axes.push_back({ DWRITE_FONT_AXIS_TAG_WIDTH, 97.5f });
        axes.push_back({ DWRITE_FONT_AXIS_TAG_WEIGHT, 100.f + t * 800.f });
        axes.push_back({ (DWRITE_FONT_AXIS_TAG)DWRITE_MAKE_OPENTYPE_TAG('S','O','F','T'), 70.f });
        axes.push_back({ (DWRITE_FONT_AXIS_TAG)DWRITE_MAKE_OPENTYPE_TAG('G','R','A','D'), 400.f });
        break;
    }

    IDWriteFontCollection2* fonts = nullptr;
    IDWriteFactory6* f = nullptr;
    std::wstring family;
    {
        IDWriteFontFile* file = nullptr;
        IDWriteFontFaceReference1* face = nullptr;
        IDWriteFontSetBuilder2* builder = nullptr;
        IDWriteFontSet* set = nullptr;
        const wchar_t* path = V14NumericFontPath();
        if (SUCCEEDED(dw->QueryInterface(__uuidof(IDWriteFactory6), (void**)&f)) &&
            SUCCEEDED(f->CreateFontFileReference(path, nullptr, &file)) &&
            SUCCEEDED(f->CreateFontFaceReference(file, faceIndex, DWRITE_FONT_SIMULATIONS_NONE, axes.data(), (UINT32)axes.size(), &face)) &&
            SUCCEEDED(f->CreateFontSetBuilder(&builder)) &&
            SUCCEEDED(builder->AddFontFaceReference(face)) &&
            SUCCEEDED(builder->CreateFontSet(&set)) &&
            SUCCEEDED(f->CreateFontCollectionFromFontSet(set, DWRITE_FONT_FAMILY_MODEL_TYPOGRAPHIC, &fonts))) {
            IDWriteFontFamily* ff = nullptr;
            IDWriteLocalizedStrings* names = nullptr;
            if (SUCCEEDED(static_cast<IDWriteFontCollection*>(fonts)->GetFontFamily(0, &ff)) &&
                SUCCEEDED(ff->GetFamilyNames(&names))) {
                UINT32 n = 0;
                if (SUCCEEDED(names->GetStringLength(0, &n))) {
                    std::vector<wchar_t> v(n + 1);
                    if (SUCCEEDED(names->GetString(0, v.data(), n + 1))) family = v.data();
                }
            }
            if (names) names->Release();
            if (ff) ff->Release();
        }
        if (set) set->Release();
        if (builder) builder->Release();
        if (face) face->Release();
        if (file) file->Release();
    }

    auto release = [&] { if (fonts) fonts->Release(); if (f) f->Release(); };
    if (!fonts || !f || family.empty()) {
        release();
        return MacLayout(dw, s.c_str(), L"SF Pro Display", size, DWRITE_FONT_WEIGHT_BOLD, boxW);
    }

    IDWriteTextFormat3* tf = nullptr;
    if (FAILED(f->CreateTextFormat(family.c_str(), fonts, axes.data(), (UINT32)axes.size(), size, L"en-us", &tf))) {
        release();
        return MacLayout(dw, s.c_str(), L"SF Pro Display", size, DWRITE_FONT_WEIGHT_BOLD, boxW);
    }
    tf->SetAutomaticFontAxes(DWRITE_AUTOMATIC_FONT_AXES_NONE);
    tf->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
    tf->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
    IDWriteTextLayout* l = nullptr;
    dw->CreateTextLayout(s.c_str(), (UINT32)s.size(), tf, boxW, 2000, &l);
    if (l) {
        DWRITE_TEXT_RANGE fullRange{ 0u, (UINT32)s.size() };
        IDWriteTypography* typo = nullptr;
        if (SUCCEEDED(dw->CreateTypography(&typo)) && typo) {
            typo->AddFontFeature({ DWRITE_FONT_FEATURE_TAG_STYLISTIC_SET_3, 1u });       // centered clock colon
            typo->AddFontFeature({ DWRITE_FONT_FEATURE_TAG_CONTEXTUAL_ALTERNATES, 1u });
            l->SetTypography(typo, fullRange);
            typo->Release();
        }
        IDWriteTextLayout1* l1 = nullptr;
        if (SUCCEEDED(l->QueryInterface(__uuidof(IDWriteTextLayout1), (void**)&l1)) && l1) {
            l1->SetCharacterSpacing(0.f, -0.020f * size, 0.f, fullRange);
            l1->Release();
        }
    }
    tf->Release();
    release();
    return l;
}

static bool V14RefractGlyphs(ID2D1DeviceContext* dc, ID2D1Image* mask, ID2D1BitmapBrush1* wallpaper, float opacity, bool capsule = false) {
    if (!mask || !wallpaper) return false;
    ID2D1Bitmap* bg = nullptr;
    wallpaper->GetBitmap(&bg);
    if (!bg) return false;

    ID2D1Effect *height = nullptr, *smooth = nullptr, *dx = nullptr, *dy = nullptr,
        *red = nullptr, *green = nullptr, *map = nullptr, *bgBlur = nullptr, *warp = nullptr, *clip = nullptr, *sat = nullptr, *body = nullptr;
    bool ok = SUCCEEDED(dc->CreateEffect(CLSID_D2D1GaussianBlur, &smooth)) &&
        SUCCEEDED(dc->CreateEffect(CLSID_D2D1ColorMatrix, &height)) &&
        SUCCEEDED(dc->CreateEffect(CLSID_D2D1ConvolveMatrix, &dx)) &&
        SUCCEEDED(dc->CreateEffect(CLSID_D2D1ConvolveMatrix, &dy)) &&
        SUCCEEDED(dc->CreateEffect(CLSID_D2D1ColorMatrix, &red)) &&
        SUCCEEDED(dc->CreateEffect(CLSID_D2D1ColorMatrix, &green)) &&
        SUCCEEDED(dc->CreateEffect(CLSID_D2D1Composite, &map)) &&
        SUCCEEDED(dc->CreateEffect(CLSID_D2D1GaussianBlur, &bgBlur)) &&
        SUCCEEDED(dc->CreateEffect(CLSID_D2D1Saturation, &sat)) &&
        SUCCEEDED(dc->CreateEffect(CLSID_D2D1DisplacementMap, &warp)) &&
        SUCCEEDED(dc->CreateEffect(CLSID_D2D1Composite, &clip)) &&
        SUCCEEDED(dc->CreateEffect(CLSID_D2D1ColorMatrix, &body));

    if (ok) {
        smooth->SetInput(0, mask);
        smooth->SetValue(D2D1_GAUSSIANBLUR_PROP_STANDARD_DEVIATION, capsule ? 3.2f : 7.5f);

        D2D1_MATRIX_5X4_F h{};
        h._41 = h._42 = h._43 = h._54 = 1.f;
        height->SetInputEffect(0, smooth);
        height->SetValue(D2D1_COLORMATRIX_PROP_ALPHA_MODE, D2D1_COLORMATRIX_ALPHA_MODE_STRAIGHT);
        height->SetValue(D2D1_COLORMATRIX_PROP_COLOR_MATRIX, h);

        const float kx[9] = { -.25f,0,.25f, -.50f,0,.50f, -.25f,0,.25f };
        const float ky[9] = { -.25f,-.50f,-.25f, 0,0,0, .25f,.50f,.25f };
        ID2D1Effect* conv[2] = { dx, dy };
        const float* kernels[2] = { kx, ky };
        for (int i = 0; i < 2; ++i) {
            auto* c = conv[i];
            c->SetInputEffect(0, height);
            ok = ok && SUCCEEDED(c->SetValue(D2D1_CONVOLVEMATRIX_PROP_KERNEL_SIZE_X, 3u));
            ok = ok && SUCCEEDED(c->SetValue(D2D1_CONVOLVEMATRIX_PROP_KERNEL_SIZE_Y, 3u));
            ok = ok && SUCCEEDED(c->SetValue(D2D1_CONVOLVEMATRIX_PROP_KERNEL_MATRIX, D2D1_PROPERTY_TYPE_BLOB, reinterpret_cast<const BYTE*>(kernels[i]), sizeof(kx)));
            ok = ok && SUCCEEDED(c->SetValue(D2D1_CONVOLVEMATRIX_PROP_DIVISOR, capsule ? 0.35f : 0.22f));
            ok = ok && SUCCEEDED(c->SetValue(D2D1_CONVOLVEMATRIX_PROP_BIAS, .5f));
            ok = ok && SUCCEEDED(c->SetValue(D2D1_CONVOLVEMATRIX_PROP_PRESERVE_ALPHA, TRUE));
            ok = ok && SUCCEEDED(c->SetValue(D2D1_CONVOLVEMATRIX_PROP_BORDER_MODE, D2D1_BORDER_MODE_HARD));
        }

        D2D1_MATRIX_5X4_F r{}, g{};
        r._11 = g._22 = 1.f;
        r._44 = g._44 = 1.f;
        red->SetInputEffect(0, dx);
        green->SetInputEffect(0, dy);
        red->SetValue(D2D1_COLORMATRIX_PROP_ALPHA_MODE, D2D1_COLORMATRIX_ALPHA_MODE_STRAIGHT);
        green->SetValue(D2D1_COLORMATRIX_PROP_ALPHA_MODE, D2D1_COLORMATRIX_ALPHA_MODE_STRAIGHT);
        red->SetValue(D2D1_COLORMATRIX_PROP_COLOR_MATRIX, r);
        green->SetValue(D2D1_COLORMATRIX_PROP_COLOR_MATRIX, g);
        map->SetInputEffect(0, red);
        map->SetInputEffect(1, green);
        map->SetValue(D2D1_COMPOSITE_PROP_MODE, D2D1_COMPOSITE_MODE_PLUS);

        // Real macOS Tahoe Lock Screen clock: softly diffused, vividly hue-tinted frosted vibrancy
        // (luminous lavender over dark purple, warm frosted crimson over red, airy white over sky).
        bgBlur->SetInput(0, bg);
        bgBlur->SetValue(D2D1_GAUSSIANBLUR_PROP_STANDARD_DEVIATION, capsule ? 4.f : 5.0f);
        bgBlur->SetValue(D2D1_GAUSSIANBLUR_PROP_BORDER_MODE, D2D1_BORDER_MODE_HARD);
        sat->SetInputEffect(0, bgBlur);
        sat->SetValue(D2D1_SATURATION_PROP_SATURATION, capsule ? 1.05f : 1.55f);
        warp->SetInputEffect(0, sat);
        warp->SetInputEffect(1, map);
        warp->SetValue(D2D1_DISPLACEMENTMAP_PROP_SCALE, capsule ? 8.f : 28.f);
        warp->SetValue(D2D1_DISPLACEMENTMAP_PROP_X_CHANNEL_SELECT, D2D1_CHANNEL_SELECTOR_R);
        warp->SetValue(D2D1_DISPLACEMENTMAP_PROP_Y_CHANNEL_SELECT, D2D1_CHANNEL_SELECTOR_G);

        D2D1_MATRIX_5X4_F tone{};
        if (capsule) {
            tone._11 = tone._22 = tone._33 = 0.52f;
            tone._44 = 1.f;
            tone._51 = 0.28f; tone._52 = 0.29f; tone._53 = 0.30f;
        } else {
            // Balanced Tahoe molded crystal glass (0.62x refracted diffused wallpaper + 0.38 luminous lift)
            // so the digits feel genuinely glassy & translucent while staying bright over dark wallpapers.
            tone._11 = tone._22 = tone._33 = 0.62f;
            tone._44 = 1.f;
            tone._51 = 0.38f; tone._52 = 0.39f; tone._53 = 0.42f;
        }
        body->SetInputEffect(0, warp);
        ok = ok && SUCCEEDED(body->SetValue(D2D1_COLORMATRIX_PROP_COLOR_MATRIX, tone));
        body->SetValue(D2D1_COLORMATRIX_PROP_CLAMP_OUTPUT, TRUE);
        clip->SetInput(0, mask);
        clip->SetInputEffect(1, body);
        clip->SetValue(D2D1_COMPOSITE_PROP_MODE, D2D1_COMPOSITE_MODE_SOURCE_IN);
        if (ok) {
            dc->PushLayer(D2D1::LayerParameters1(D2D1::InfiniteRect(), nullptr, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE, D2D1::IdentityMatrix(), opacity), nullptr);
            dc->DrawImage(clip);
            dc->PopLayer();
        }
    }
    for (auto* e : { height, smooth, dx, dy, red, green, map, bgBlur, warp, clip, sat, body }) if (e) e->Release();
    bg->Release();
    return ok;
}

static void V14GlassText(ID2D1DeviceContext* dc, IDWriteTextLayout* l, float cx, float base, ID2D1BitmapBrush1* vib, float a) {
    if (!l) return;
    ID2D1SolidColorBrush* white = nullptr;
    dc->CreateSolidColorBrush(D2D1::ColorF(1, 1, 1, 1), &white);
    if (!white) return;

    const V14ClockCfg cfg = V14ReadClockCfg();
    const bool thinStroke = (cfg.font == 5 || cfg.weight < 0.25f);

    D2D1_MATRIX_3X2_F tr;
    dc->GetTransform(&tr);
    ID2D1CommandList* rawMask = nullptr;
    ID2D1Image* old = nullptr;
    dc->CreateCommandList(&rawMask);
    if (rawMask) {
        dc->GetTarget(&old);
        dc->SetTarget(rawMask);
        MacDrawAt(dc, l, cx, base, white);
        dc->SetTarget(old);
        rawMask->Close();
    }
    ID2D1Image* mask = rawMask;
    dc->SetTransform(D2D1::Matrix3x2F::Identity());

    ID2D1Effect *shadow = nullptr, *erode = nullptr, *ring = nullptr, *soft = nullptr, *bevel = nullptr;
    if (mask) {
        dc->CreateEffect(CLSID_D2D1Shadow, &shadow);
        dc->CreateEffect(CLSID_D2D1Morphology, &erode);
        dc->CreateEffect(CLSID_D2D1Composite, &ring);
        dc->CreateEffect(CLSID_D2D1GaussianBlur, &soft);
        dc->CreateEffect(CLSID_D2D1Composite, &bevel);
    }

    if (shadow) {
        shadow->SetInput(0, mask);
        shadow->SetValue(D2D1_SHADOW_PROP_BLUR_STANDARD_DEVIATION, 6.f);
        shadow->SetValue(D2D1_SHADOW_PROP_COLOR, D2D1::Vector4F(0, 0, 0, 0.16f * a));
        dc->DrawImage(shadow, D2D1::Point2F(0, 2.0f));
    }

    const bool refracted = V14RefractGlyphs(dc, mask, vib, 0.98f * a);
    dc->SetTransform(tr);
    if (vib && !refracted) { vib->SetOpacity(0.94f * a); MacDrawAt(dc, l, cx, base, vib); }
    white->SetColor(D2D1::ColorF(0.95f, 0.97f, 1.f));
    if (!refracted) {
        white->SetOpacity((vib ? 0.36f : 0.56f) * a);
        MacDrawAt(dc, l, cx, base, white);
    }

    dc->SetTransform(D2D1::Matrix3x2F::Identity());
    // True 3D directional 45-degree specular lighting (D2D1DistantSpecular on glyph bevel height map)
    // instead of a uniform 360-degree border: peaks strictly along the -45 deg top-left key light
    // and +135 deg bottom-right exit catchlight, fading smoothly to zero on perpendicular edges.
    if (mask) {
        ID2D1Effect *hBlur = nullptr, *specKey = nullptr, *specExit = nullptr, *clipKey = nullptr, *clipExit = nullptr;
        if (SUCCEEDED(dc->CreateEffect(CLSID_D2D1GaussianBlur, &hBlur)) &&
            SUCCEEDED(dc->CreateEffect(CLSID_D2D1DistantSpecular, &specKey)) &&
            SUCCEEDED(dc->CreateEffect(CLSID_D2D1DistantSpecular, &specExit)) &&
            SUCCEEDED(dc->CreateEffect(CLSID_D2D1Composite, &clipKey)) &&
            SUCCEEDED(dc->CreateEffect(CLSID_D2D1Composite, &clipExit))) {
            hBlur->SetInput(0, mask);
            hBlur->SetValue(D2D1_GAUSSIANBLUR_PROP_STANDARD_DEVIATION, thinStroke ? 1.4f : 2.0f);

            // Key light: 225 deg (top-left 45-degree angle)
            specKey->SetInputEffect(0, hBlur);
            specKey->SetValue(D2D1_DISTANTSPECULAR_PROP_AZIMUTH, 225.0f);
            specKey->SetValue(D2D1_DISTANTSPECULAR_PROP_ELEVATION, 34.0f);
            specKey->SetValue(D2D1_DISTANTSPECULAR_PROP_SPECULAR_EXPONENT, 12.0f);
            specKey->SetValue(D2D1_DISTANTSPECULAR_PROP_SPECULAR_CONSTANT, 0.75f);
            specKey->SetValue(D2D1_DISTANTSPECULAR_PROP_SURFACE_SCALE, 3.0f);
            specKey->SetValue(D2D1_DISTANTSPECULAR_PROP_COLOR, D2D1::Vector3F(1.0f, 1.0f, 1.0f));
            clipKey->SetInput(0, mask);
            clipKey->SetInputEffect(1, specKey);
            clipKey->SetValue(D2D1_COMPOSITE_PROP_MODE, D2D1_COMPOSITE_MODE_SOURCE_IN);

            // Exit catchlight: 45 deg (bottom-right internal refraction bounce)
            specExit->SetInputEffect(0, hBlur);
            specExit->SetValue(D2D1_DISTANTSPECULAR_PROP_AZIMUTH, 45.0f);
            specExit->SetValue(D2D1_DISTANTSPECULAR_PROP_ELEVATION, 28.0f);
            specExit->SetValue(D2D1_DISTANTSPECULAR_PROP_SPECULAR_EXPONENT, 16.0f);
            specExit->SetValue(D2D1_DISTANTSPECULAR_PROP_SPECULAR_CONSTANT, 0.55f);
            specExit->SetValue(D2D1_DISTANTSPECULAR_PROP_SURFACE_SCALE, 3.0f);
            specExit->SetValue(D2D1_DISTANTSPECULAR_PROP_COLOR, D2D1::Vector3F(1.0f, 1.0f, 1.0f));
            clipExit->SetInput(0, mask);
            clipExit->SetInputEffect(1, specExit);
            clipExit->SetValue(D2D1_COMPOSITE_PROP_MODE, D2D1_COMPOSITE_MODE_SOURCE_IN);

            dc->PushLayer(D2D1::LayerParameters1(D2D1::InfiniteRect(), nullptr, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE, D2D1::IdentityMatrix(), 0.72f * a), nullptr);
            dc->DrawImage(clipKey);
            dc->PopLayer();
            dc->PushLayer(D2D1::LayerParameters1(D2D1::InfiniteRect(), nullptr, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE, D2D1::IdentityMatrix(), 0.45f * a), nullptr);
            dc->DrawImage(clipExit);
            dc->PopLayer();
        }
        if (clipExit) clipExit->Release();
        if (clipKey) clipKey->Release();
        if (specExit) specExit->Release();
        if (specKey) specKey->Release();
        if (hBlur) hBlur->Release();
    }

    dc->SetTransform(tr);
    for (ID2D1Effect* e : { shadow, erode, ring, soft, bevel }) if (e) e->Release();
    if (rawMask) rawMask->Release();
    if (old) old->Release();
    white->Release();
}
