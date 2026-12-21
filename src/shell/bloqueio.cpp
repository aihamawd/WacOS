// Tela de bloqueio do macOS Sequoia (Win+L, menu da Apple → Bloquear Tela, tela apagada).
// Medidas tiradas do vídeo de referência (1920 × 1080, 1 px do vídeo ≈ 1 pt do Mac ≈ 1 DIP aqui):
//  - papel de parede nítido (como no vídeo; `bloqueio_desfoque=1` desfoca), cobrindo todos os monitores;
//  - data "sábado, 7 de novembro" em SF Pro Display Semibold 28 (linha de base em y = 125) e o relógio
//    "9:20" em SF Pro Display Semibold 133 (algarismos de y = 154 a 248), com vibração: o texto é pintado
//    com o próprio papel de parede desfocado e clareado, como o material do Mac;
//  - embaixo: foto redonda de 53 pt (centro 164 pt acima da borda), nome em 13 pt negrito, campo em pílula
//    de 120 × 20,5 ("Digite a Senha"), dica em 10 pt; no canto de cima à direita, teclado e botão de energia.
// Senha: conferida com LogonUserW (nunca guardada; a cópia é zerada). Senha errada: o campo chacoalha.
// Conta Microsoft: pelo nome "MicrosoftAccount\<e-mail>" (a senha atual da conta). PIN (só algarismos que não são a
// senha): vai para o Windows Hello, que é quem confere o PIN (issue #8).
// Segurança sem trancar o dono para fora (ver docs/problemas-conhecidos.md, "Tela de bloqueio"):
//  - desbloquear o Windows de verdade (Ctrl⁠+⁠Alt⁠+⁠Del → Bloquear, PIN/Windows Hello) também tira esta tela;
//  - se o Shell sair ou cair com a tela travada, o Windows é bloqueado (LockWorkStation), também por um
//    vigia em outro processo (Shell.exe --vigia), então matar o Shell não abre a sessão;
//  - erros do LogonUserW que não são "senha errada" NÃO destravam (issue #78): a tela fica travada, mostra o erro e
//    oferece o Windows Hello; ficam no shell.log;
//  - depois de 3 erros a tela espera antes de tentar de novo, para não disparar o bloqueio de conta do Windows.
#include "shell.h"
#include "../comum/fonte_cjk.h" // a reserva para coreano, japonês e chinês
#include <d2d1effects.h>
#include <dwrite_3.h>
#include <wincodec.h>
#include <sddl.h>
#include <lm.h>
#include <powrprof.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Security.Credentials.UI.h>
#include <UserConsentVerifierInterop.h>
#include <algorithm>
#include <tuple>
#include <atomic>
#include <cmath>
#include <thread>

#pragma comment(lib, "netapi32.lib")
#pragma comment(lib, "wtsapi32.lib")
#pragma comment(lib, "powrprof.lib")
#include <wtsapi32.h>
#include <bcrypt.h>
#include <shlobj.h>
#include "../comum/idioma.h"
#pragma comment(lib, "bcrypt.lib")

namespace {

const UINT WM_BQ_FRAME = WM_APP + 50, WM_BQ_RESULT = WM_APP + 51, WM_BQ_HELLO = WM_APP + 52;
const double IN_MS = 520, OUT_MS = 480, SHAKE_MS = 520;
enum { HIDDEN, LOCKING, LOCKED, UNLOCKING };

struct Mon {
    HWND h = nullptr;
    ui::GpuSurface s;
    RECT r{};
    bool primary = false;
    ID2D1Bitmap1* bg = nullptr;   // papel de parede no tamanho do monitor (px)
    ID2D1Bitmap1* frost = nullptr; // cached wallpaper blur for the input capsule
    ID2D1Bitmap1* vib = nullptr;  // desfocado e clareado: tinta do relógio (só o principal)
};

HINSTANCE g_hi;
HWND g_ctl;                       // janela escondida: sessão do Windows, energia, mensagem "ShellBloquearTela"
std::vector<Mon> g_mons;
std::atomic<int> g_phase{ HIDDEN };
double g_phaseAt;
std::wstring g_user, g_display, g_avatarPath;
std::wstring g_msa;               // e-mail da conta Microsoft ligada à conta do Windows (vazio = conta local)
UINT g_aw, g_ah; std::vector<BYTE> g_apx;
ID2D1Bitmap* g_avatar;
std::wstring g_pw;                // só enquanto digita; zerado ao conferir/sair
bool g_checking, g_menuOpen, g_demo, g_preview;  // preview: Shell.exe --testar-bloqueio (sem senha, sai sozinho)
int g_fails, g_menuHover = -1;
double g_shakeAt = -1e9, g_caretAt;
ULONGLONG g_waitUntil;
std::wstring g_msg;               // texto embaixo do campo (erro / espera)
std::atomic<bool> g_helloOk{ false }, g_helloBusy{ false };
std::atomic<unsigned long long> g_passwordResult{0};
std::atomic<int> g_consentResult{0};
HANDLE g_endEvent, g_lockedEvent;  // para o vigia: o Shell saiu direito / a tela está travada
bool g_watchdogReady;
bool g_policySet;                  // fomos nós que ligamos o DisableLockWorkstation (desligar ao sair)

// O Windows trata o Win+L antes de qualquer gancho de teclado. Para o Win+L chegar ao Shell, a política do
// usuário DisableLockWorkstation fica ligada SÓ enquanto o Shell roda (com a permissão do usuário); ao sair,
// cair ou ser encerrado (vigia), ela é apagada antes de bloquear o Windows de verdade.
const wchar_t* POL_KEY = L"Software\\Microsoft\\Windows\\CurrentVersion\\Policies\\System";
void PolicyOff() {
    HKEY k;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, POL_KEY, 0, KEY_SET_VALUE | KEY_QUERY_VALUE, &k) != ERROR_SUCCESS) return;
    RegDeleteValueW(k, L"DisableLockWorkstation");
    DWORD vals = 1, subs = 1;
    RegQueryInfoKeyW(k, nullptr, nullptr, nullptr, &subs, nullptr, nullptr, &vals, nullptr, nullptr, nullptr, nullptr);
    RegCloseKey(k);
    if (!vals && !subs) RegDeleteKeyW(HKEY_CURRENT_USER, POL_KEY);  // a chave não existia antes: não deixa rastro
}
void LockWindows() {  // bloqueio de verdade: a política precisa estar desligada, senão o LockWorkStation falha
    if (g_policySet) { PolicyOff(); g_policySet = false; }
    // com a política ligada pelo administrador (o Shell não consegue apagar), o LockWorkStation falha:
    // desconectar a sessão leva à tela de login do Windows do mesmo jeito (volta com o PIN, tudo aberto)
    if (!LockWorkStation()) WTSDisconnectSession(WTS_CURRENT_SERVER_HANDLE, WTS_CURRENT_SESSION, FALSE);
}
D2D1_RECT_F g_powerRc{}, g_menuRc{};

bool Enabled() { return g_preview || shell::Setting(L"bloqueio", L"1") != L"0"; }

void Wipe(std::wstring& s) { if (!s.empty()) SecureZeroMemory(s.data(), s.size() * sizeof(wchar_t)); s.clear(); }

// ---- senha própria da tela (opcional): só o resumo PBKDF2-SHA256 com sal, em %APPDATA%\Shell\bloqueio-senha.txt.
// Sem o arquivo, vale a senha da conta do Windows. Apagar o arquivo volta para ela.
const int PBKDF2_ITER = 200000;
std::wstring PassFile() {
    PWSTR p = nullptr; std::wstring f;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, 0, nullptr, &p))) { f = std::wstring(p) + L"\\Shell\\bloqueio-senha.txt"; CoTaskMemFree(p); }
    return f;
}
std::string Hex(const BYTE* b, size_t n) { static const char* d = "0123456789abcdef"; std::string s; for (size_t i = 0; i < n; i++) { s += d[b[i] >> 4]; s += d[b[i] & 15]; } return s; }
bool Derive(const std::wstring& pw, const BYTE* salt, ULONG saltLen, ULONGLONG iter, BYTE out[32]) {
    BCRYPT_ALG_HANDLE alg = nullptr;
    if (BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, nullptr, BCRYPT_ALG_HANDLE_HMAC_FLAG) < 0) return false;
    int n = WideCharToMultiByte(CP_UTF8, 0, pw.c_str(), (int)pw.size(), nullptr, 0, nullptr, nullptr);
    std::string u(n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, pw.c_str(), (int)pw.size(), u.data(), n, nullptr, nullptr);
    bool ok = BCryptDeriveKeyPBKDF2(alg, (PUCHAR)u.data(), (ULONG)u.size(), (PUCHAR)salt, saltLen, iter, out, 32, 0) >= 0;
    SecureZeroMemory(u.data(), u.size());
    BCryptCloseAlgorithmProvider(alg, 0);
    return ok;
}
bool HasOwnPassword() { return GetFileAttributesW(PassFile().c_str()) != INVALID_FILE_ATTRIBUTES; }
bool SaveOwnPassword(const std::wstring& pw) {
    BYTE salt[16], h[32];
    if (BCryptGenRandom(nullptr, salt, 16, BCRYPT_USE_SYSTEM_PREFERRED_RNG) < 0 || !Derive(pw, salt, 16, PBKDF2_ITER, h)) return false;
    FILE* fp = nullptr;
    if (_wfopen_s(&fp, PassFile().c_str(), L"wb") || !fp) return false;
    fprintf(fp, "pbkdf2-sha256$%d$%s$%s\n", PBKDF2_ITER, Hex(salt, 16).c_str(), Hex(h, 32).c_str());
    fclose(fp);
    return true;
}
// 1 = certa, 0 = errada, -1 = arquivo ilegível (cai na senha do Windows)
int CheckOwnPassword(const std::wstring& pw) {
    FILE* fp = nullptr;
    if (_wfopen_s(&fp, PassFile().c_str(), L"rb") || !fp) return -1;
    char line[256] = {}; fgets(line, sizeof(line), fp); fclose(fp);
    unsigned long long iter = 0; char saltHex[64] = {}, hashHex[80] = {};
    if (sscanf_s(line, "pbkdf2-sha256$%llu$%32[0-9a-f]$%64[0-9a-f]", &iter, saltHex, (unsigned)sizeof(saltHex), hashHex, (unsigned)sizeof(hashHex)) != 3 ||
        strlen(saltHex) != 32 || strlen(hashHex) != 64 || iter < 1000) return -1;
    BYTE salt[16], h[32];
    for (int i = 0; i < 16; i++) sscanf_s(saltHex + 2 * i, "%2hhx", &salt[i]);
    if (!Derive(pw, salt, 16, iter, h)) return -1;
    std::string got = Hex(h, 32);
    unsigned diff = 0;
    for (int i = 0; i < 64; i++) diff |= (unsigned)(got[i] ^ hashHex[i]);
    return diff == 0 ? 1 : 0;
}

// ---- quem é o usuário: nome de exibição e foto da conta do Windows
void LoadUser() {
    wchar_t u[256] = {}; DWORD n = 256;
    GetUserNameW(u, &n);
    g_user = u;
    g_display = g_user;
    // Conta Microsoft (issue #8: "a senha certa dá senha errada"): a senha de verdade é a da conta Microsoft, que o
    // LogonUserW só confere com o nome "MicrosoftAccount\<e-mail>" (com o nome local, vale a cópia antiga da senha
    // guardada no PC, que fica velha quando a senha muda na nuvem ou quando a pessoa só entra com PIN)
    g_msa.clear();
    USER_INFO_24* ui24 = nullptr;
    if (NetUserGetInfo(nullptr, u, 24, (LPBYTE*)&ui24) == NERR_Success && ui24) {
        if (ui24->usri24_internet_identity && ui24->usri24_internet_principal_name && *ui24->usri24_internet_principal_name)
            g_msa = ui24->usri24_internet_principal_name;
        NetApiBufferFree(ui24);
    }
    Log(L"bloqueio: conta %ls", g_msa.empty() ? L"local" : L"Microsoft");
    USER_INFO_2* ui2 = nullptr;
    if (NetUserGetInfo(nullptr, u, 2, (LPBYTE*)&ui2) == NERR_Success && ui2) {
        if (ui2->usri2_full_name && *ui2->usri2_full_name) g_display = ui2->usri2_full_name;
        NetApiBufferFree(ui2);
    }
    const auto displayOverride=shell::Setting(L"bloqueio_nome_exibicao",L"");
    if(!displayOverride.empty())g_display=displayOverride;
    HANDLE tok = nullptr;
    if (OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &tok)) {
        BYTE buf[256]; DWORD got = 0;
        if (GetTokenInformation(tok, TokenUser, buf, sizeof(buf), &got)) {
            LPWSTR sid = nullptr;
            if (ConvertSidToStringSidW(((TOKEN_USER*)buf)->User.Sid, &sid)) {
                std::wstring key = L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\AccountPicture\\Users\\" + std::wstring(sid);
                for (auto v : { L"Image448", L"Image424", L"Image240", L"Image192" }) {
                    wchar_t p[MAX_PATH] = {}; DWORD cb = sizeof(p);
                    if (RegGetValueW(HKEY_LOCAL_MACHINE, key.c_str(), v, RRF_RT_REG_SZ, nullptr, p, &cb) == ERROR_SUCCESS &&
                        GetFileAttributesW(p) != INVALID_FILE_ATTRIBUTES) { g_avatarPath = p; break; }
                }
                LocalFree(sid);
            }
        }
        CloseHandle(tok);
    }
    g_apx.clear();
    if (!g_avatarPath.empty() && !ui::LoadPng(g_avatarPath, g_aw, g_ah, g_apx)) g_apx.clear();
    if (g_avatar) { g_avatar->Release(); g_avatar = nullptr; }
}

// ---- texto
IDWriteTextLayout* Lay(const std::wstring& s, const wchar_t* fam, float size, DWRITE_FONT_WEIGHT wt, float boxW, bool wrap = false) {
    IDWriteTextFormat* tf = nullptr;
    if (FAILED(cjk::Format(ui::dw, fam, nullptr, wt, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, size, L"pt-br", &tf)) &&
        FAILED(cjk::Format(ui::dw, ui::family.c_str(), nullptr, wt, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, size, L"pt-br", &tf)))
        return nullptr;
    tf->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
    tf->SetWordWrapping(wrap ? DWRITE_WORD_WRAPPING_WRAP : DWRITE_WORD_WRAPPING_NO_WRAP);
    IDWriteTextLayout* l = nullptr;
    ui::dw->CreateTextLayout(s.c_str(), (UINT32)s.size(), tf, boxW, 2000, &l);
    tf->Release();
    return l;
}

// Private, file-backed variable font. Never install globally or redistribute.
int g_numericIndex=2;
float g_numericWidth=97.5f,g_numericWeight=620.f,g_numericSoft=45.f,g_numericGrade=450.f;
IDWriteTextLayout* ClockLay(const std::wstring& s,float size,float boxW){
    static IDWriteFontCollection2* fonts=nullptr;
    static IDWriteFactory6* f=nullptr;
    static std::wstring family;
    static bool attempted=false;
    const DWRITE_FONT_AXIS_VALUE axes[]={
        {DWRITE_FONT_AXIS_TAG_WIDTH,g_numericWidth},{DWRITE_FONT_AXIS_TAG_WEIGHT,g_numericWeight},
        {(DWRITE_FONT_AXIS_TAG)DWRITE_MAKE_OPENTYPE_TAG('S','O','F','T'),g_numericSoft},
        {(DWRITE_FONT_AXIS_TAG)DWRITE_MAKE_OPENTYPE_TAG('G','R','A','D'),g_numericGrade},
        {(DWRITE_FONT_AXIS_TAG)DWRITE_MAKE_OPENTYPE_TAG('H','G','H','T'),100.f}};
    if(!attempted){
        attempted=true;
        IDWriteFontFile* file=nullptr;IDWriteFontFaceReference1* face=nullptr;
        IDWriteFontSetBuilder2* builder=nullptr;IDWriteFontSet* set=nullptr;
        const wchar_t* path=L"F:\\AIHAM\\Downloads\\Fonts\\ADTNumeric.ttc";
        if(SUCCEEDED(ui::dw->QueryInterface(__uuidof(IDWriteFactory6),(void**)&f))&&
           SUCCEEDED(f->CreateFontFileReference(path,nullptr,&file))&&
           SUCCEEDED(f->CreateFontFaceReference(file,g_numericIndex,DWRITE_FONT_SIMULATIONS_NONE,axes,_countof(axes),&face))&&
           SUCCEEDED(f->CreateFontSetBuilder(&builder))&&
           SUCCEEDED(builder->AddFontFaceReference(face))&&SUCCEEDED(builder->CreateFontSet(&set))&&
           SUCCEEDED(f->CreateFontCollectionFromFontSet(set,DWRITE_FONT_FAMILY_MODEL_TYPOGRAPHIC,&fonts))){
            IDWriteFontFamily* ff=nullptr;IDWriteLocalizedStrings* names=nullptr;
            if(SUCCEEDED(static_cast<IDWriteFontCollection*>(fonts)->GetFontFamily(0,&ff))&&SUCCEEDED(ff->GetFamilyNames(&names))){
                UINT32 n=0;if(SUCCEEDED(names->GetStringLength(0,&n))){std::vector<wchar_t> v(n+1);if(SUCCEEDED(names->GetString(0,v.data(),n+1)))family=v.data();}
            }
            if(names)names->Release();if(ff)ff->Release();
            Log(L"lock numeric: file ADTNumeric.ttc face=%d family=%ls width=%.1f weight=%.1f soft=%.1f grade=%.1f",g_numericIndex,family.c_str(),g_numericWidth,g_numericWeight,g_numericSoft,g_numericGrade);
        }
        if(set)set->Release();if(builder)builder->Release();if(face)face->Release();if(file)file->Release();
        if(family.empty())Log(L"lock numeric: original font unavailable; fallback");
    }
    if(!fonts||!f||family.empty())return Lay(s,L"SF Pro Display",size,DWRITE_FONT_WEIGHT_BOLD,boxW);
    IDWriteTextFormat3* tf=nullptr;
    if(FAILED(f->CreateTextFormat(family.c_str(),fonts,axes,_countof(axes),size,L"en-us",&tf)))return Lay(s,L"SF Pro Display",size,DWRITE_FONT_WEIGHT_BOLD,boxW);
    tf->SetAutomaticFontAxes(DWRITE_AUTOMATIC_FONT_AXES_NONE);
    tf->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);tf->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
    IDWriteTextLayout* l=nullptr;ui::dw->CreateTextLayout(s.c_str(),(UINT32)s.size(),tf,boxW,2000,&l);tf->Release();
    return l;
}
// desenha centrado em cx com a primeira linha de base em `base`
void DrawAt(ID2D1DeviceContext* dc, IDWriteTextLayout* l, float cx, float base, ID2D1Brush* br) {
    if (!l) return;
    DWRITE_LINE_METRICS lm[4]; UINT32 n = 0;
    l->GetLineMetrics(lm, 4, &n);
    float b = n ? lm[0].baseline : 0;
    dc->DrawTextLayout({ cx - l->GetMaxWidth() / 2, base - b }, l, br, D2D1_DRAW_TEXT_OPTIONS_ENABLE_COLOR_FONT);
}

bool TahoeLock();
bool g_referenceClockFixture=false;
std::wstring g_fixtureWallpaper;
DWRITE_FONT_WEIGHT g_fixtureWeight=DWRITE_FONT_WEIGHT_HEAVY;
std::wstring DateText() {
    if(g_referenceClockFixture) return L"Sun 6 Dec";
    SYSTEMTIME st; GetLocalTime(&st);
    wchar_t d[128] = {};
    if (TahoeLock()) {  // macOS 26: data abreviada ("Thu Jun 19" / "qua. 11 de nov.")
        GetDateFormatEx(idioma::Locale(), 0, &st, L"ddd d MMM", d, 128, nullptr);
        return idioma::Cap(d);
    }
    GetDateFormatEx(idioma::Locale(), 0, &st, idioma::DatePattern(idioma::D_WEEKDAY_LONG), d, 128, nullptr);  // "sexta-feira, 20 de novembro"
    return d;
}
std::wstring TimeText() {
    if(g_referenceClockFixture) return L"2:44";
    SYSTEMTIME st; GetLocalTime(&st);
    std::wstring hora = shell::Hora(st, false, false);  // 12 ou 24 horas (issue #43); o relógio grande sem AM/PM, como no Mac
    const wchar_t* t = hora.c_str();
    return t;
}

std::wstring InputName() {  // fonte de entrada, como o Mac mostra no canto
    HKL k = GetKeyboardLayout(GetWindowThreadProcessId(GetForegroundWindow(), nullptr));
    switch (PRIMARYLANGID(LOWORD((UINT_PTR)k))) {
    case LANG_PORTUGUESE: return Tr(L"Brasileiro");
    case LANG_ENGLISH: return Tr(L"EUA");
    case LANG_SPANISH: return Tr(L"Espanhol");
    }
    wchar_t n[16] = {};
    GetLocaleInfoW(MAKELCID(LOWORD((UINT_PTR)k), SORT_DEFAULT), LOCALE_SABBREVLANGNAME, n, 16);
    return n;
}

// ---- papel de parede: nítido (ou desfocado) cobrindo o monitor; e a tinta da vibração
ID2D1Bitmap1* MakeTarget(int w, int h, float sc) {
    ID2D1Bitmap1* b = nullptr;
    ui::Gpu()->CreateBitmap(D2D1::SizeU(w, h), nullptr, 0,
                            D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_TARGET, D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96 * sc, 96 * sc), &b);
    return b;
}

void Paint(ID2D1DeviceContext* dc, ID2D1Bitmap1* target, ID2D1Bitmap* src, UINT sw, UINT sh, int wpx, int hpx, float blurPx, D2D1_COLOR_F over) {
    dc->SetTarget(target);
    dc->SetDpi(96, 96);
    dc->BeginDraw();
    dc->Clear(D2D1::ColorF(0.10f, 0.12f, 0.45f));  // sem papel de parede: o azul do Sequoia
    if (src) {
        float s = std::max(wpx / (float)sw, hpx / (float)sh);
        dc->SetTransform(D2D1::Matrix3x2F::Scale(s, s) * D2D1::Matrix3x2F::Translation((wpx - sw * s) / 2, (hpx - sh * s) / 2));
        if (blurPx > 0) {
            ID2D1Effect* blur = nullptr;
            dc->CreateEffect(CLSID_D2D1GaussianBlur, &blur);
            blur->SetInput(0, src);
            blur->SetValue(D2D1_GAUSSIANBLUR_PROP_STANDARD_DEVIATION, blurPx / s);
            blur->SetValue(D2D1_GAUSSIANBLUR_PROP_BORDER_MODE, D2D1_BORDER_MODE_HARD);
            dc->DrawImage(blur, D2D1_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC);
            blur->Release();
        } else dc->DrawBitmap(src, D2D1::RectF(0, 0, (float)sw, (float)sh), 1, D2D1_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC);
        dc->SetTransform(D2D1::Matrix3x2F::Identity());
    }
    if (over.a > 0) {
        ID2D1SolidColorBrush* br = nullptr;
        dc->CreateSolidColorBrush(over, &br);
        dc->FillRectangle(D2D1::RectF(0, 0, (float)wpx, (float)hpx), br);
        br->Release();
    }
    dc->EndDraw();
    dc->SetTarget(nullptr);
}

void BuildBitmaps(Mon& m, float sc) {
    auto* dc = ui::Gpu();
    if (!dc) return;
    int w = m.r.right - m.r.left, h = m.r.bottom - m.r.top;
    wchar_t path[MAX_PATH] = {};
    SystemParametersInfoW(SPI_GETDESKWALLPAPER, MAX_PATH, path, 0);
    {   // fundo escolhido no Ajustes do Sistema > Tela Bloqueada (imagem, ou o 1º quadro do vídeo)
        std::wstring own = shell::Setting(L"bloqueio_fundo", L"");
        if (!own.empty() && GetFileAttributesW(own.c_str()) != INVALID_FILE_ATTRIBUTES) wcsncpy_s(path, own.c_str(), _TRUNCATE);
    }
    if(g_referenceClockFixture&&!g_fixtureWallpaper.empty())wcsncpy_s(path,g_fixtureWallpaper.c_str(),_TRUNCATE);
    UINT sw = 0, sh = 0; std::vector<BYTE> px;
    ID2D1Bitmap* src = path[0] && ui::LoadPng(path, sw, sh, px) ? ui::Bitmap(dc, sw, sh, px) : nullptr;
    bool blur = shell::Setting(L"bloqueio_desfoque", L"0") == L"1";
    if ((m.bg = MakeTarget(w, h, sc)))
        Paint(dc, m.bg, src, sw, sh, w, h, blur ? 40 * sc : 0, D2D1::ColorF(0, 0, 0, blur ? 0.22f : 0.18f));
    if (m.primary && (m.vib = MakeTarget(w, h, sc)))
        Paint(dc, m.vib, src, sw, sh, w, h, 16.0f * sc, D2D1::ColorF(0, 0, 0, 0.18f));
    if (m.primary && (m.frost = MakeTarget(w, h, sc)))
        Paint(dc, m.frost, src, sw, sh, w, h, 28 * sc, D2D1::ColorF(0, 0, 0, 0.18f));
    if (src) src->Release();
}

void FreeMon(Mon& m) {
    if (m.bg) m.bg->Release();
    if (m.vib) m.vib->Release();
    if (m.frost) m.frost->Release();
    ui::GpuFree(m.s);
    if (m.h) DestroyWindow(m.h);
    m = Mon{};
}

// ---- desenho
float Clamp01(float v) { return std::clamp(v, 0.f, 1.f); }

void Glyph(ID2D1DeviceContext* dc, ID2D1SolidColorBrush* br, const wchar_t* g, float size, D2D1_POINT_2F c) {
    if (auto* l = Lay(g, ui::iconFamily.c_str(), size, DWRITE_FONT_WEIGHT_NORMAL, 60)) {
        DWRITE_TEXT_METRICS tm{}; l->GetMetrics(&tm);
        dc->DrawTextLayout({ c.x - 30, c.y - tm.height / 2 }, l, br);
        l->Release();
    }
}

// Tahoe (vídeo do macOS 26): o relógio é de vidro: algarismos finos (Regular), translúcidos (o papel de
// parede aparece através deles, clareado), com um fio de luz na borda de cada algarismo e uma sombra suave
// embaixo; a data, menor, em cima. O texto vira uma "lista de comandos" (máscara) e os efeitos do D2D fazem a
// borda (máscara menos ela mesma encolhida 2 px) e a sombra.
bool TahoeLock() { return true; }
// Refraction derived from the glyph alpha field, rather than moving the
// whole wallpaper by a fixed offset. A blurred height field supplies two
// signed surface slopes, encoded in the R/G channels of a displacement map.
// All effects and coordinates are on the same D2D device as the wallpaper.
// Test-only bypass used by the existing offscreen PNG renderer; never set by the live lock screen.
bool g_fixtureNoGlyphWarp = false;
bool RefractGlyphs(ID2D1DeviceContext* dc, ID2D1Image* mask, ID2D1BitmapBrush1* wallpaper, float opacity, bool capsule=false) {
    if (g_fixtureNoGlyphWarp || !mask || !wallpaper) return false;
    ID2D1Bitmap* bg = nullptr;
    wallpaper->GetBitmap(&bg);
    if (!bg) return false;
    ID2D1Effect *height = nullptr, *smooth = nullptr, *dx = nullptr, *dy = nullptr,
        *red = nullptr, *green = nullptr, *map = nullptr, *warp = nullptr, *clip = nullptr, *sat = nullptr, *body = nullptr;
    bool ok = SUCCEEDED(dc->CreateEffect(CLSID_D2D1GaussianBlur, &smooth)) &&
        SUCCEEDED(dc->CreateEffect(CLSID_D2D1ColorMatrix, &height)) &&
        SUCCEEDED(dc->CreateEffect(CLSID_D2D1ConvolveMatrix, &dx)) &&
        SUCCEEDED(dc->CreateEffect(CLSID_D2D1ConvolveMatrix, &dy)) &&
        SUCCEEDED(dc->CreateEffect(CLSID_D2D1ColorMatrix, &red)) &&
        SUCCEEDED(dc->CreateEffect(CLSID_D2D1ColorMatrix, &green)) &&
        SUCCEEDED(dc->CreateEffect(CLSID_D2D1Composite, &map)) &&
        SUCCEEDED(dc->CreateEffect(CLSID_D2D1Saturation, &sat)) &&
        SUCCEEDED(dc->CreateEffect(CLSID_D2D1DisplacementMap, &warp)) &&
        SUCCEEDED(dc->CreateEffect(CLSID_D2D1Composite, &clip)) &&
        SUCCEEDED(dc->CreateEffect(CLSID_D2D1ColorMatrix, &body));
    if (ok) {
        smooth->SetInput(0, mask);
        smooth->SetValue(D2D1_GAUSSIANBLUR_PROP_STANDARD_DEVIATION, capsule ? 2.5f : 3.2f);
        // Alpha becomes grayscale, with opaque alpha for signed convolution.
        D2D1_MATRIX_5X4_F h{};
        h._41 = h._42 = h._43 = h._54 = 1.f;
        height->SetInputEffect(0, smooth);
        height->SetValue(D2D1_COLORMATRIX_PROP_ALPHA_MODE, D2D1_COLORMATRIX_ALPHA_MODE_STRAIGHT);
        height->SetValue(D2D1_COLORMATRIX_PROP_COLOR_MATRIX, h);
        const float kx[9] = { -.25f,0,.25f, -.50f,0,.50f, -.25f,0,.25f };
        const float ky[9] = { -.25f,-.50f,-.25f, 0,0,0, .25f,.50f,.25f };
        ID2D1Effect* conv[2] = {dx,dy};
        const float* kernels[2] = {kx,ky};
        for (int i=0;i<2;++i) {
            auto* c=conv[i];
            c->SetInputEffect(0,height);
            ok = ok && SUCCEEDED(c->SetValue(D2D1_CONVOLVEMATRIX_PROP_KERNEL_SIZE_X, 3u));
            ok = ok && SUCCEEDED(c->SetValue(D2D1_CONVOLVEMATRIX_PROP_KERNEL_SIZE_Y, 3u));
            ok = ok && SUCCEEDED(c->SetValue(D2D1_CONVOLVEMATRIX_PROP_KERNEL_MATRIX, D2D1_PROPERTY_TYPE_BLOB, reinterpret_cast<const BYTE*>(kernels[i]), sizeof(kx)));
            ok = ok && SUCCEEDED(c->SetValue(D2D1_CONVOLVEMATRIX_PROP_DIVISOR, 1.f));
            ok = ok && SUCCEEDED(c->SetValue(D2D1_CONVOLVEMATRIX_PROP_BIAS, .5f));
            ok = ok && SUCCEEDED(c->SetValue(D2D1_CONVOLVEMATRIX_PROP_PRESERVE_ALPHA, TRUE));
            ok = ok && SUCCEEDED(c->SetValue(D2D1_CONVOLVEMATRIX_PROP_BORDER_MODE, D2D1_BORDER_MODE_HARD));
        }
        D2D1_MATRIX_5X4_F r{}, g{};
        r._11 = g._22 = 1.f;
        r._44 = g._44 = 1.f; // preserve neutral R/G = 0.5 in the combined opaque map
        red->SetInputEffect(0,dx); green->SetInputEffect(0,dy);
        red->SetValue(D2D1_COLORMATRIX_PROP_ALPHA_MODE,D2D1_COLORMATRIX_ALPHA_MODE_STRAIGHT);
        green->SetValue(D2D1_COLORMATRIX_PROP_ALPHA_MODE,D2D1_COLORMATRIX_ALPHA_MODE_STRAIGHT);
        red->SetValue(D2D1_COLORMATRIX_PROP_COLOR_MATRIX,r);
        green->SetValue(D2D1_COLORMATRIX_PROP_COLOR_MATRIX,g);
        map->SetInputEffect(0,red); map->SetInputEffect(1,green);
        map->SetValue(D2D1_COMPOSITE_PROP_MODE,D2D1_COMPOSITE_MODE_PLUS);
        sat->SetInput(0,bg);
        sat->SetValue(D2D1_SATURATION_PROP_SATURATION,capsule ? .92f : .88f);
        warp->SetInputEffect(0,sat); warp->SetInputEffect(1,map);
        const float strength = std::clamp((float)_wtof(shell::Setting(L"liquid_refracao",L"0.6").c_str()),0.f,1.f);
        warp->SetValue(D2D1_DISPLACEMENTMAP_PROP_SCALE, capsule ? 2.f+4.f*strength : 8.f+12.f*strength);
        warp->SetValue(D2D1_DISPLACEMENTMAP_PROP_X_CHANNEL_SELECT,D2D1_CHANNEL_SELECTOR_R);
        warp->SetValue(D2D1_DISPLACEMENTMAP_PROP_Y_CHANNEL_SELECT,D2D1_CHANNEL_SELECTOR_G);
        // Frosted body: lift the wallpaper light level with a gentle colour
        // transfer instead of adding a uniform white veil. Preserve its hue.
        D2D1_MATRIX_5X4_F tone{};
        tone._11=tone._22=tone._33=.90f; tone._44=1.f;
        tone._51=.259f; tone._52=.302f; tone._53=.331f;
        if(capsule){
            // Frosted capsule: a neutral lift of a background sample,
            // instead of a fixed-colour translucent overlay.
            tone._11=tone._22=tone._33=.48f;
            tone._51=.32f; tone._52=.34f; tone._53=.32f;
        }
        body->SetInputEffect(0,warp);
        ok=ok&&SUCCEEDED(body->SetValue(D2D1_COLORMATRIX_PROP_COLOR_MATRIX,tone));
        body->SetValue(D2D1_COLORMATRIX_PROP_CLAMP_OUTPUT,TRUE);
        clip->SetInput(0,mask); clip->SetInputEffect(1,body);
        clip->SetValue(D2D1_COMPOSITE_PROP_MODE,D2D1_COMPOSITE_MODE_SOURCE_IN);
        if (ok) {
            dc->PushLayer(D2D1::LayerParameters1(D2D1::InfiniteRect(),nullptr,D2D1_ANTIALIAS_MODE_PER_PRIMITIVE,D2D1::IdentityMatrix(),opacity),nullptr);
            dc->DrawImage(clip);
            dc->PopLayer();
        }
    }
    for (auto* e : {height,smooth,dx,dy,red,green,map,warp,clip,sat,body}) if(e) e->Release();
    bg->Release();
    return ok;
}

void GlassText(ID2D1DeviceContext* dc, IDWriteTextLayout* l, float cx, float base, ID2D1BitmapBrush1* vib, float a) {
    if (!l) return;
    ID2D1SolidColorBrush* white = nullptr;
    dc->CreateSolidColorBrush(D2D1::ColorF(1, 1, 1, 1), &white);
    if (!white) return;
    D2D1_MATRIX_3X2_F tr; dc->GetTransform(&tr);
    // máscara: o texto em branco, nas coordenadas da tela (já com a transformação da animação)
    ID2D1CommandList* rawMask = nullptr;
    ID2D1Image* old = nullptr;
    dc->CreateCommandList(&rawMask);
    if (rawMask) {
        dc->GetTarget(&old);
        dc->SetTarget(rawMask);
        DrawAt(dc, l, cx, base, white);
        dc->SetTarget(old);
        rawMask->Close();
    }
    ID2D1Image* mask=rawMask;
    dc->SetTransform(D2D1::Matrix3x2F::Identity());
    ID2D1Effect *shadow = nullptr, *erode = nullptr, *ring = nullptr, *soft = nullptr, *bevel = nullptr;
    if (mask) {
        dc->CreateEffect(CLSID_D2D1Shadow, &shadow);
        dc->CreateEffect(CLSID_D2D1Morphology, &erode);
        dc->CreateEffect(CLSID_D2D1Composite, &ring);
        dc->CreateEffect(CLSID_D2D1GaussianBlur, &soft);
        dc->CreateEffect(CLSID_D2D1Composite, &bevel);
    }
    if (shadow) {  // sombra suave embaixo (o vidro "flutua" sobre o papel de parede)
        shadow->SetInput(0, mask);
        shadow->SetValue(D2D1_SHADOW_PROP_BLUR_STANDARD_DEVIATION, 4.f);
        shadow->SetValue(D2D1_SHADOW_PROP_COLOR, D2D1::Vector4F(0, 0, 0, 0.09f * a));
        dc->DrawImage(shadow, D2D1::Point2F(0, 1));
    }
    const bool refracted = RefractGlyphs(dc, mask, vib, .94f * a);
    dc->SetTransform(tr);
    // corpo: o papel de parede (desfocado e clareado) através do algarismo, mais um véu branco leve
    if (vib && !refracted) { vib->SetOpacity(.94f * a); DrawAt(dc, l, cx, base, vib); }
    white->SetColor(D2D1::ColorF(0.82f,0.94f,1.f));
    if(!refracted){white->SetOpacity((vib ? 0.39f : 0.53f) * a);
        DrawAt(dc, l, cx, base, white);}
    dc->SetTransform(D2D1::Matrix3x2F::Identity());
    if (erode && ring) {  // o fio de luz: a máscara menos ela mesma encolhida
        erode->SetInput(0, mask);
        erode->SetValue(D2D1_MORPHOLOGY_PROP_MODE, D2D1_MORPHOLOGY_MODE_ERODE);
        erode->SetValue(D2D1_MORPHOLOGY_PROP_WIDTH, 5u);
        erode->SetValue(D2D1_MORPHOLOGY_PROP_HEIGHT, 5u);
        ring->SetInput(0, mask);
        ring->SetInputEffect(1, erode);
        ring->SetValue(D2D1_COMPOSITE_PROP_MODE, D2D1_COMPOSITE_MODE_DESTINATION_OUT);
        // Soft interior bevel clipped to the original glyph silhouette.
        if (soft && bevel) {
            soft->SetInputEffect(0, ring);
            soft->SetValue(D2D1_GAUSSIANBLUR_PROP_STANDARD_DEVIATION, 0.9f);
            bevel->SetInput(0, mask);
            bevel->SetInputEffect(1, soft);
            bevel->SetValue(D2D1_COMPOSITE_PROP_MODE, D2D1_COMPOSITE_MODE_SOURCE_IN);
            dc->PushLayer(D2D1::LayerParameters1(D2D1::InfiniteRect(), nullptr, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE, D2D1::IdentityMatrix(), 0.065f * a), nullptr);
            dc->DrawImage(bevel);
            dc->PopLayer();
        }
        // Narrow specular edge above the wider translucent bevel.
        erode->SetValue(D2D1_MORPHOLOGY_PROP_WIDTH, 3u);
        erode->SetValue(D2D1_MORPHOLOGY_PROP_HEIGHT, 3u);
        dc->PushLayer(D2D1::LayerParameters1(D2D1::InfiniteRect(), nullptr, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE, D2D1::IdentityMatrix(), 0.045f * a), nullptr);
        dc->DrawImage(ring);
        dc->PopLayer();
    }
    // Optical glints: top and bottom edges receive different strengths.
    // Subtract a subpixel-shifted glyph mask, not a uniform white outline.
    if (mask) {
        ID2D1Effect *shift = nullptr, *edge = nullptr;
        if (SUCCEEDED(dc->CreateEffect(CLSID_D2D12DAffineTransform,&shift)) &&
            SUCCEEDED(dc->CreateEffect(CLSID_D2D1Composite,&edge))) {
            shift->SetInput(0,mask);
            edge->SetInput(0,mask); edge->SetInputEffect(1,shift);
            edge->SetValue(D2D1_COMPOSITE_PROP_MODE,D2D1_COMPOSITE_MODE_DESTINATION_OUT);
            for (int side=0;side<2;++side) {
                shift->SetValue(D2D1_2DAFFINETRANSFORM_PROP_TRANSFORM_MATRIX,
                    D2D1::Matrix3x2F::Translation(side ? -.25f : .25f,side ? -1.1f : 1.1f));
                dc->PushLayer(D2D1::LayerParameters1(D2D1::InfiniteRect(),nullptr,D2D1_ANTIALIAS_MODE_PER_PRIMITIVE,D2D1::IdentityMatrix(),(side ? .035f : .115f)*a),nullptr);
                dc->DrawImage(edge);
                dc->PopLayer();
            }
        }
        if(edge) edge->Release();
        if(shift) shift->Release();
    }
    dc->SetTransform(tr);
    for (ID2D1Effect* e : { shadow, erode, ring, soft, bevel }) if (e) e->Release();
    if(rawMask)rawMask->Release();
    if (old) old->Release();
    white->Release();
}

// Preview-only optical capsule. Its text is deliberately not a password
// prompt; native Windows sign-in is the only credential entry surface.
void GlassCapsule(ID2D1DeviceContext* dc,ID2D1SolidColorBrush* br,ID2D1Bitmap1* frost,D2D1_RECT_F r,float alpha){
    const float rad=(r.bottom-r.top)*.5f;
    const auto rr=D2D1::RoundedRect(r,rad,rad);
    D2D1_MATRIX_3X2_F tr{};dc->GetTransform(&tr);
    ID2D1Image* old=nullptr;ID2D1CommandList* mask=nullptr;ID2D1BitmapBrush1* sample=nullptr;
    if(frost)dc->CreateBitmapBrush(frost,D2D1::BitmapBrushProperties1(),D2D1::BrushProperties(),&sample);
    br->SetOpacity(1);br->SetColor(D2D1::ColorF(1,1,1));
    if(SUCCEEDED(dc->CreateCommandList(&mask))&&mask){
        dc->GetTarget(&old);dc->SetTarget(mask);dc->FillRoundedRectangle(rr,br);
        dc->SetTarget(old);mask->Close();
    }
    dc->SetTransform(D2D1::Matrix3x2F::Identity());
    if(mask){
        ID2D1Effect* sh=nullptr;
        if(SUCCEEDED(dc->CreateEffect(CLSID_D2D1Shadow,&sh))){
            sh->SetInput(0,mask);sh->SetValue(D2D1_SHADOW_PROP_BLUR_STANDARD_DEVIATION,2.6f);
            sh->SetValue(D2D1_SHADOW_PROP_COLOR,D2D1::Vector4F(0,0,0,.035f*alpha));
            dc->DrawImage(sh,D2D1::Point2F(0,1.4f));sh->Release();
        }
    }
    bool optical=RefractGlyphs(dc,mask,sample,.94f*alpha,true);
    dc->SetTransform(tr);
    if(!optical){
        if(sample){auto inv=D2D1::Matrix3x2F(tr._11,tr._12,tr._21,tr._22,tr._31,tr._32);inv.Invert();sample->SetTransform(inv);sample->SetOpacity(.94f*alpha);dc->FillRoundedRectangle(rr,sample);}
        br->SetColor(D2D1::ColorF(.83f,.88f,.87f,.28f*alpha));dc->FillRoundedRectangle(rr,br);
    }
    // A shallow vertical highlight is clipped by the capsule geometry.
    const D2D1_GRADIENT_STOP stops[]={
        {0.f,D2D1::ColorF(1,1,1,.025f*alpha)},
        {.38f,D2D1::ColorF(1,1,1,.006f*alpha)},
        {1.f,D2D1::ColorF(0,0,0,.008f*alpha)}};
    ID2D1GradientStopCollection* sc=nullptr;ID2D1LinearGradientBrush* gb=nullptr;
    if(SUCCEEDED(dc->CreateGradientStopCollection(stops,3,&sc))&&
       SUCCEEDED(dc->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties({r.left,r.top},{r.left,r.bottom}),sc,&gb))){
        dc->FillRoundedRectangle(rr,gb);gb->Release();
    }
    if(sc)sc->Release();
    // Reference field has a diffuse silhouette without an outlined rim.
    if(old)old->Release();if(mask)mask->Release();if(sample)sample->Release();
}

// geometria do bloco de baixo (DIPs)
struct Geo { float W, H, cx, avatarCy, nameBase, fieldTop; };
Geo GeoOf(float W, float H) { return { W, H, W / 2, H*.8627f, H*.916f, H*.9352f }; }
const float FIELD_W = 120, FIELD_H = 20.5f, AVATAR = 53;
// Explicitly labeled, synthetic-account design demonstration. Only a sample
// dot count exists; no typed characters, credentials, or sign-in requests.
int g_demoUsers=0,g_demoSelected=-1,g_demoFocus=0,g_demoDots=0;
bool g_demoHelp=false,g_demoSubmitted=false;
const wchar_t* DemoName(int i){
    static const wchar_t* names[]={L"Demo One",L"Demo Two",L"Demo Three",L"Demo Four",L"Demo Five",L"Demo Six",L"Demo Seven",L"Demo Eight",L"Demo Nine",L"Demo Ten",L"Demo Eleven",L"Demo Twelve"};
    return names[std::clamp(i,0,11)];
}
struct DemoCell { int row,col; D2D1_RECT_F rc; };
std::vector<DemoCell> DemoCells(float W,float H){
    std::vector<DemoCell> cells;
    int n=std::clamp(g_demoUsers,1,12), rows=n<=2?n:n<=4?2:3, cols=(n+rows-1)/rows;
    float pitchX=std::min(H*.23f,(W-24.f)/cols),pitchY=H*.064f;
    float left=W*.5f-cols*pitchX*.5f, top=H*.763f-(rows-1)*pitchY*.5f;
    // Stable first two columns: 11,21,12,22,31,32.
    // Remaining columns fill downwards, never more than three rows.
    for(int i=0;i<n;++i){
        int r,c;
        if(i<4){r=i%2;c=i/2;}
        else if(i<6){r=2;c=i-4;}
        else{r=(i-6)%3;c=2+(i-6)/3;}
        if(n==1){r=c=0;}
        float x=left+c*pitchX,y=top+r*pitchY;
        cells.push_back({r,c,D2D1::RectF(x,y-pitchY*.46f,x+pitchX-5.f,y+pitchY*.46f)});
    }
    return cells;
}
void DemoAvatar(ID2D1DeviceContext* dc,ID2D1SolidColorBrush* br,int idx,float x,float y,float d,float a){
    static const D2D1_COLOR_F colors[]={D2D1::ColorF(.28f,.52f,.75f),D2D1::ColorF(.42f,.66f,.48f),D2D1::ColorF(.68f,.45f,.73f),D2D1::ColorF(.70f,.52f,.30f)};
    auto c=colors[idx%4];c.a=a;br->SetColor(c);dc->FillEllipse(D2D1::Ellipse({x,y},d*.5f,d*.5f),br);
    br->SetColor(D2D1::ColorF(1,1,1,.86f*a));
    std::wstring mark=std::to_wstring(idx+1);
    if(auto* l=Lay(mark,L"SF Pro Text",d*.43f,DWRITE_FONT_WEIGHT_SEMI_BOLD,d*2)){
        DrawAt(dc,l,x,y+d*.15f,br);l->Release();
    }
}
void DemoChooser(ID2D1DeviceContext* dc,ID2D1SolidColorBrush* br,float W,float H,float a){
    auto cells=DemoCells(W,H);float d=H*.050f;
    for(int i=0;i<(int)cells.size();++i){
        auto r=cells[i].rc;float cy=(r.top+r.bottom)*.5f;
        if(i==g_demoFocus){br->SetColor(D2D1::ColorF(1,1,1,.12f*a));dc->FillRoundedRectangle(D2D1::RoundedRect(r,7,7),br);}
        DemoAvatar(dc,br,i,r.left+d*.5f+5,cy,d,a);
        br->SetColor(D2D1::ColorF(1,1,1,.95f*a));
        if(auto* l=Lay(DemoName(i),L"SF Pro Text",H*.0135f,DWRITE_FONT_WEIGHT_SEMI_BOLD,std::max(20.f,r.right-r.left-d-14))){
            l->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);DWRITE_TEXT_METRICS tm{};l->GetMetrics(&tm);
            dc->DrawTextLayout({r.left+d+11,cy-tm.height*.5f},l,br);l->Release();
        }
    }
}


void Draw(ID2D1DeviceContext* dc, Mon& m, float W, float H, double now) {
    int ph = g_phase;
    float t = (float)(now - g_phaseAt);
    // fundo: entra suave; sai suave revelando a mesa (o mesmo papel de parede)
    float bgA = 1, topA = 1, topDy = 0, topSc = 1, botA = 1, botDy = 0;
    if (ph == LOCKING) {
        bgA = anim::Ease(Clamp01(t / 300));
        float k = anim::Spring(t / 1000, 0.5f, 0.92f);
        topA = anim::Ease(Clamp01((t - 60) / 380)); topSc = 1.06f - 0.06f * k; topDy = -10 * (1 - k);
        botA = anim::Ease(Clamp01((t - 160) / 320)); botDy = 14 * (1 - anim::Ease(Clamp01((t - 160) / 360)));
    } else if (ph == UNLOCKING) {
        float u = Clamp01(t / (float)OUT_MS);
        botA = 1 - anim::Ease(Clamp01(t / 180));
        topA = 1 - anim::EaseInOut(Clamp01((t - 40) / 300)); topDy = -46 * anim::EaseInOut(Clamp01(t / 380));
        bgA = 1 - anim::EaseInOut(Clamp01((t - 120) / (float)(OUT_MS - 120)));
        (void)u;
    }
    if (m.bg) dc->DrawBitmap(m.bg, D2D1::RectF(0, 0, W, H), bgA);
    if (!m.primary) return;

    ID2D1SolidColorBrush* br = nullptr;
    dc->CreateSolidColorBrush(D2D1::ColorF(1, 1, 1, 1), &br);
    ID2D1BitmapBrush1* vib = nullptr;
    if (m.vib) dc->CreateBitmapBrush(m.vib, D2D1::BitmapBrushProperties1(), D2D1::BrushProperties(), &vib);

    // data e relógio, com a tinta do papel de parede
    D2D1::Matrix3x2F M = D2D1::Matrix3x2F::Scale(topSc, topSc, { W / 2, 200 }) * D2D1::Matrix3x2F::Translation(0, topDy);
    D2D1::Matrix3x2F inv = M; inv.Invert();
    dc->SetTransform(M);
    ID2D1Brush* ink = vib ? (ID2D1Brush*)vib : (ID2D1Brush*)br;
    if (vib) vib->SetTransform(inv);
    // Match the reference ink bounds, independent of DPI and font line metrics.
    // A fixed reference string calibrates size; the live clock does not pulse
    // or resize when individual digits change.
    auto inkBounds=[](IDWriteTextLayout* l, float& width,float& height,float& fromBase){
        DWRITE_OVERHANG_METRICS o{}; DWRITE_LINE_METRICS lm[4]{}; UINT32 n=0;
        if(FAILED(l->GetOverhangMetrics(&o))||FAILED(l->GetLineMetrics(lm,4,&n))||!n)return false;
        width=l->GetMaxWidth()+o.left+o.right;
        height=l->GetMaxHeight()+o.top+o.bottom;
        fromBase=lm[0].baseline+o.top;
        return width>1&&height>1&&fromBase>0;
    };
    // Uniform optical scale. Screen-height calibration preserves the native
    // outline ratio on both 16:10 and 16:9 instead of independently stretching
    // the X and Y axes to percentages measured on a different viewport.
    float size=100.f,w0=0,h0=0,up0=0;
    if(auto* probe=ClockLay(L"2:44",size,W)){
        if(inkBounds(probe,w0,h0,up0))size*=H*.105f/h0;
        else size=H*.14f;
        probe->Release();
    }
    const float dateSize=H*.0275f;
    if(auto* l=Lay(DateText(),L"SF Pro Display",dateSize,DWRITE_FONT_WEIGHT_SEMI_BOLD,W)){
        float iw=0,ih=0,up=0;
        const float base=inkBounds(l,iw,ih,up)?H*.100f+up:H*.121f;
        if(vib){
            vib->SetOpacity(.34f*topA);DrawAt(dc,l,W/2,base,vib);
            br->SetColor(D2D1::ColorF(.80f,.94f,1.f,.84f*topA));
        }else br->SetColor(D2D1::ColorF(.80f,.94f,1.f,.90f*topA));
        DrawAt(dc,l,W/2,base,br);l->Release();
    }
    if(auto* l=ClockLay(TimeText(),size,W)){
        float iw=0,ih=0,up=0;
        const float base=inkBounds(l,iw,ih,up)?H*.143f+up:H*.249f;
        const auto clockTransform=M;
        auto clockInverse=clockTransform;clockInverse.Invert();
        dc->SetTransform(clockTransform);
        if(vib)vib->SetTransform(clockInverse);
        GlassText(dc,l,W/2,base,vib,topA);l->Release();
        if(vib)vib->SetTransform(inv);
        dc->SetTransform(M);
    }
    dc->SetTransform(D2D1::Matrix3x2F::Identity());
    br->SetOpacity(1);

    // Reference: compact, borderless input-source and power cluster.
    // Rendered as vector strokes, independent of Windows symbol-font metrics.
    {
        const float u=std::clamp(H/889.f,.65f,2.f);
        const float y=12.f*u, powerX=W-21.f*u, keyX=powerX-37.f*u;
        br->SetColor(D2D1::ColorF(.94f,.98f,1.f,.94f*topA));
        const float r=6.f*u, pen=1.05f*u;
        // Open circle, with a vertical power stroke.
        for(int j=0;j<28;++j){
            const float a0=-.94f+5.02f*j/28.f, a1=-.94f+5.02f*(j+1)/28.f;
            dc->DrawLine({powerX+r*std::cos(a0),y+r*std::sin(a0)},
                         {powerX+r*std::cos(a1),y+r*std::sin(a1)},br,pen);
        }
        dc->DrawLine({powerX,y-7.4f*u},{powerX,y-.9f*u},br,pen);
        g_powerRc=D2D1::RectF(powerX-11*u,0,W,28*u);
        const auto k=D2D1::RectF(keyX-8*u,y-4.6f*u,keyX+8*u,y+4.6f*u);
        dc->DrawRoundedRectangle(D2D1::RoundedRect(k,1.35f*u,1.35f*u),br,.9f*u);
        for(int row=0;row<2;++row)for(int col=0;col<6;++col){
            const float x=keyX-5.7f*u+col*2.25f*u, yy=y-2.6f*u+row*2.05f*u;
            dc->FillRectangle(D2D1::RectF(x,yy,x+1.25f*u,yy+1.05f*u),br);
        }
        dc->DrawLine({keyX-3.7f*u,y+2.5f*u},{keyX+3.7f*u,y+2.5f*u},br,.8f*u);
        const std::wstring input=g_referenceClockFixture?L"ABC":InputName();
        if(auto* l=Lay(input,L"SF Pro Text",11.f*u,DWRITE_FONT_WEIGHT_SEMI_BOLD,200*u)){
            DWRITE_TEXT_METRICS tm{};l->GetMetrics(&tm);
            DrawAt(dc,l,k.left-6*u-tm.width/2,y+4.3f*u,br);l->Release();
        }
    }

    // bloco de baixo: foto, nome, campo, dica
    Geo g = GeoOf(W, H);
    const float lowerDy=botDy-H*.015f;
    dc->SetTransform(D2D1::Matrix3x2F::Translation(0, lowerDy));
    if(g_demoUsers>1&&g_demoSelected<0){
        DemoChooser(dc,br,W,H,botA);
    }else{
    const float avatarSize=std::clamp(H*.0522f,38.f,80.f);
    D2D1_ELLIPSE av = D2D1::Ellipse({ g.cx, g.avatarCy }, avatarSize / 2, avatarSize / 2);
    if (!g_avatar && !g_apx.empty()) g_avatar = ui::Bitmap(dc, g_aw, g_ah, g_apx);
    if(g_demoUsers>0){DemoAvatar(dc,br,std::max(0,g_demoSelected),g.cx,g.avatarCy,avatarSize,botA);}
    else if (g_avatar) {
        ID2D1BitmapBrush* ab = nullptr;
        dc->CreateBitmapBrush(g_avatar, D2D1::BitmapBrushProperties(D2D1_EXTEND_MODE_CLAMP, D2D1_EXTEND_MODE_CLAMP, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR), &ab);
        float s = avatarSize / std::min(g_aw, g_ah);
        ab->SetTransform(D2D1::Matrix3x2F::Scale(s, s) * D2D1::Matrix3x2F::Translation(g.cx - g_aw * s / 2, g.avatarCy - g_ah * s / 2));
        ab->SetOpacity(botA);
        dc->FillEllipse(av, ab);
        ab->Release();
    } else {  // sem foto: monograma no cinza do Mac
        br->SetColor(D2D1::ColorF(0.56f, 0.56f, 0.60f, botA));
        dc->FillEllipse(av, br);
        br->SetColor(D2D1::ColorF(1, 1, 1, botA));
        std::wstring ini(1, g_display.empty() ? L'?' : towupper(g_display[0]));
        size_t sp = g_display.find_last_of(L' ');
        if (sp != std::wstring::npos && sp + 1 < g_display.size()) ini += towupper(g_display[sp + 1]);
        if (auto* l = Lay(ini, L"SF Pro Rounded", 22, DWRITE_FONT_WEIGHT_MEDIUM, 100)) { DrawAt(dc, l, g.cx, g.avatarCy + 8, br); l->Release(); }
    }
    br->SetColor(D2D1::ColorF(1, 1, 1, botA));
    if (auto* l = Lay(g_demoUsers>0?DemoName(std::max(0,g_demoSelected)):g_display, L"SF Pro Text", std::clamp(H*.0142f,10.f,24.f), DWRITE_FONT_WEIGHT_BOLD, 400)) {
        float iw=0,ih=0,up=0;
        const float base=inkBounds(l,iw,ih,up)?H*.9062f+up:g.nameBase;
        DrawAt(dc,l,g.cx,base,br);l->Release();
    }

    const float fw=std::clamp(H*.1547f,96.f,240.f),fh=std::clamp(H*.0271f,17.f,42.f);
    const auto f=D2D1::RectF(g.cx-fw/2,g.fieldTop,g.cx+fw/2,g.fieldTop+fh);
    GlassCapsule(dc,br,m.frost,f,botA);
    const float labelSize=std::clamp(H*.0133f,10.f,20.f);
    if(g_demoUsers>0&&g_demoDots>0){
        // Draw a fixed sample count, never a password or typed characters.
        float cy=(f.top+f.bottom)*.5f, x=f.left+fw*.082f, r=fh*.22f, ax=f.right-fh*.48f;
        br->SetColor(D2D1::ColorF(1,1,1,.91f*botA));
        for(int i=0;i<g_demoDots&&x+i*fh*.27f<ax-r-4;++i)
            dc->FillEllipse(D2D1::Ellipse({x+i*fh*.27f,cy},fh*.077f,fh*.077f),br);
        dc->DrawEllipse(D2D1::Ellipse({ax,cy},r,r),br,1.05f);
        dc->DrawLine({ax-r*.52f,cy},{ax+r*.48f,cy},br,1.05f);
        dc->DrawLine({ax+r*.1f,cy-r*.36f},{ax+r*.48f,cy},br,1.05f);
        dc->DrawLine({ax+r*.1f,cy+r*.36f},{ax+r*.48f,cy},br,1.05f);
    }else if(auto* l=Lay(L"Enter Password",L"SF Pro Text",labelSize,DWRITE_FONT_WEIGHT_MEDIUM,fw-20)){
        l->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
        l->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
        DWRITE_OVERHANG_METRICS om{};l->GetOverhangMetrics(&om);
        const float inkH=l->GetMaxHeight()+om.top+om.bottom;
        const float cy=(f.top+f.bottom)*.5f;
        const float caretX=f.left+fw*.082f;
        // Static specimen only: no focus, blinking timer, edit widget, or input.
        br->SetColor(D2D1::ColorF(.98f,1.f,.99f,.93f*botA));
        const float caretH=fh*.57f;
        dc->FillRectangle(D2D1::RectF(caretX,cy-caretH*.5f,caretX+std::max(1.4f,H*.0019f),cy+caretH*.5f),br);
        br->SetColor(D2D1::ColorF(.96f,1.f,.98f,.55f*botA));
        dc->DrawTextLayout({caretX+H*.0020f,cy-inkH*.5f+om.top},l,br);l->Release();
    }
    if(g_demoUsers>0&&g_demoDots>0){
        float cy=(f.top+f.bottom)*.5f,hx=f.right+fh*.65f,r=fh*.25f;
        br->SetColor(D2D1::ColorF(1,1,1,.86f*botA));
        dc->DrawEllipse(D2D1::Ellipse({hx,cy},r,r),br,1.1f);
        if(auto* l=Lay(L"?",L"SF Pro Text",fh*.46f,DWRITE_FONT_WEIGHT_SEMI_BOLD,fh*2)){
            DrawAt(dc,l,hx,cy+fh*.16f,br);l->Release();
        }
    }
    // Anchor the actual last glyph bottom to the content edge, excluding
    // the reference viewer's white border. No inherited viewer padding.
    const float helpSize=std::clamp(H*.0120f,9.f,18.f);
    br->SetColor(D2D1::ColorF(.97f,1.f,.98f,.90f*botA));
    if(auto* l=Lay(g_demoHelp?L"Sample help icon":g_demoSubmitted?L"Sample submitted - no sign-in":L"Your password is required to",L"SF Pro Text",helpSize,DWRITE_FONT_WEIGHT_MEDIUM,fw+60)){
        float iw=0,ih=0,up=0;
        const float base=inkBounds(l,iw,ih,up)?H*.9729f+up:H*.982f;
        DrawAt(dc,l,g.cx,base,br);l->Release();
    }
    if(auto* l=Lay(g_demoHelp?L"No actual password hint":g_demoSubmitted?L"Space adds sample dots":L"log in",L"SF Pro Text",helpSize,DWRITE_FONT_WEIGHT_MEDIUM,fw+60)){
        float iw=0,ih=0,up=0;
        const float base=inkBounds(l,iw,ih,up)?H*.9995f-ih+up:H*.997f;
        DrawAt(dc,l,g.cx,base,br);l->Release();
    }
    }
    dc->SetTransform(D2D1::Matrix3x2F::Identity());
    const wchar_t* notice=g_demoUsers>0?L"DESIGN DEMO - synthetic accounts - no password entry":L"Design preview - no password entry";
    if(auto* l=Lay(notice,L"SF Pro Text",std::clamp(H*.012f,10.f,18.f),DWRITE_FONT_WEIGHT_MEDIUM,600)){
        l->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
        br->SetColor(D2D1::ColorF(1,1,1,.98f*topA));dc->DrawTextLayout({12,8},l,br);l->Release();
    }
    if(g_demoUsers>0){
        if(auto* l=Lay(L"Tab / Enter: select   Space: sample dot   Backspace: remove   Esc: back   F12: exit",L"SF Pro Text",std::clamp(H*.012f,10.f,18.f),DWRITE_FONT_WEIGHT_MEDIUM,W-24)){
            l->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);dc->DrawTextLayout({12,24},l,br);l->Release();
        }
    }

    // menu de energia
    if (g_menuOpen && ph == LOCKED) {
        const wchar_t* items[] = { Tr(L"Suspender"), Tr(L"Reiniciar…"), Tr(L"Desligar…") };
        float mw = 150, ih = 22, mx = std::min(W - mw - 6, g_powerRc.left), my = 26;
        g_menuRc = D2D1::RectF(mx, my, mx + mw, my + 10 + ih * 3);
        br->SetColor(D2D1::ColorF(0.14f, 0.14f, 0.18f, 0.82f));
        dc->FillRoundedRectangle(D2D1::RoundedRect(g_menuRc, 8, 8), br);
        br->SetColor(D2D1::ColorF(1, 1, 1, 0.16f));
        dc->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(mx + 0.5f, my + 0.5f, mx + mw - 0.5f, g_menuRc.bottom - 0.5f), 7.5f, 7.5f), br, 1);
        for (int i = 0; i < 3; i++) {
            D2D1_RECT_F r = D2D1::RectF(mx + 5, my + 5 + i * ih, mx + mw - 5, my + 5 + (i + 1) * ih);
            if (i == g_menuHover) { br->SetColor(D2D1::ColorF(0.04f, 0.47f, 1.0f)); dc->FillRoundedRectangle(D2D1::RoundedRect(r, 4, 4), br); }
            br->SetColor(D2D1::ColorF(1, 1, 1, 0.95f));
            if (auto* l = Lay(items[i], L"SF Pro Text", 13, DWRITE_FONT_WEIGHT_NORMAL, 300)) {
                DWRITE_TEXT_METRICS tm{}; l->GetMetrics(&tm);
                DrawAt(dc, l, r.left + 9 + tm.width / 2, (r.top + r.bottom) / 2 + 4.5f, br); l->Release();
            }
        }
    }
    if (vib) vib->Release();
    br->Release();
}

void PaintAll() {
    double now = anim::Now();
    for (auto& m : g_mons) {
        if (!m.h) continue;
        float sc = ui::Scale(m.h);
        int w = m.r.right - m.r.left, h = m.r.bottom - m.r.top;
        auto* dc = ui::GpuBegin(m.s, w, h, sc);
        if (!dc) continue;
        Draw(dc, m, w / sc, h / sc, now);
        ui::GpuEnd(m.s);
    }
}

Mon* Primary() { for (auto& m : g_mons) if (m.primary) return &m; return g_mons.empty() ? nullptr : &g_mons[0]; }

// ---- foco: a tela de bloqueio fica por cima de tudo e com o teclado
void Assert(bool focus) {
    if (g_helloBusy) return;  // a janela do Windows Hello precisa ficar na frente
    for (auto& m : g_mons) if (m.h) SetWindowPos(m.h, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER);
    Mon* p = Primary();
    if (focus && p && GetForegroundWindow() != p->h) {
        SetForegroundWindow(p->h);
        SetFocus(p->h);
    }
}

void Finish() {  // fim da animação de desbloquear
    ui::FrameClock(Primary() ? Primary()->h : nullptr, WM_BQ_FRAME, false);
    for (auto& m : g_mons) FreeMon(m);
    g_mons.clear();
    if (g_avatar) { g_avatar->Release(); g_avatar = nullptr; }
    g_phase = HIDDEN;
    if (g_lockedEvent) ResetEvent(g_lockedEvent);
    Log(L"bloqueio: tela liberada");
    if (g_preview) PostQuitMessage(0);
}

void Unlock(const wchar_t* why) {
    if (g_phase != LOCKED && g_phase != LOCKING) return;
    Log(L"bloqueio: desbloqueado (%ls)", why);
    Wipe(g_pw);
    g_menuOpen = false; g_msg.clear(); g_fails = 0; g_waitUntil = 0;
    g_phase = UNLOCKING; g_phaseAt = anim::Now();
    if (!g_preview) { dock::SetFullscreen(false); menubar::SetFullscreen(false); }
    if (Mon* p = Primary()) ui::FrameClock(p->h, WM_BQ_FRAME, true);
    g_demo = false;
}

void Fail() {
    g_fails++;
    g_shakeAt = anim::Now();
    MessageBeep(0xFFFFFFFF);
    ULONGLONG wait = g_fails == 3 ? 60000 : g_fails == 4 ? 5 * 60000 : g_fails >= 5 ? 15 * 60000 : 0;
    if (wait) {
        g_waitUntil = GetTickCount64() + wait;
        g_msg = wait == 60000 ? Tr(L"Tente novamente em 1 minuto. Ou Ctrl⁠+⁠Alt⁠+⁠Del → Bloquear e use o Windows.")
                              : Tr(L"Tente novamente mais tarde. Ou Ctrl⁠+⁠Alt⁠+⁠Del → Bloquear e use o PIN do Windows.");
    } else if (g_fails >= 2) g_msg = Tr(L"Senha incorreta. Esqueceu? Ctrl⁠+⁠Alt⁠+⁠Del → Bloquear usa o PIN do Windows.");
}

// Windows Hello (o "Touch ID" daqui): rosto, digital ou o PIN, na janela do próprio Windows
void StartHello(HWND h) {
    if (g_preview || !g_helloOk || g_helloBusy) return;
    g_helloBusy = true;
    std::thread([h] {
        bool ok = false;
        try {
            winrt::init_apartment(winrt::apartment_type::multi_threaded);
            namespace cui = winrt::Windows::Security::Credentials::UI;
            auto interop = winrt::get_activation_factory<cui::UserConsentVerifier, IUserConsentVerifierInterop>();
            winrt::Windows::Foundation::IAsyncOperation<cui::UserConsentVerificationResult> op{ nullptr };
            winrt::hstring text = Tr(L"Desbloquear a tela");
            winrt::check_hresult(interop->RequestVerificationForWindowAsync(h, (HSTRING)winrt::get_abi(text),
                winrt::guid_of<decltype(op)>(), winrt::put_abi(op)));
            ok = op.get() == cui::UserConsentVerificationResult::Verified;
        } catch (...) {}
        g_consentResult.store(ok ? 2 : 1);
        PostMessageW(h, WM_BQ_HELLO, 0, 0);
    }).detach();
}

void Submit(HWND h) {
    if (g_checking || g_phase != LOCKED || g_preview) return;
    if (GetTickCount64() < g_waitUntil) { g_shakeAt = anim::Now(); return; }
    if (g_pw.empty()) { StartHello(h); return; }
    g_checking = true;
    std::wstring pw = g_pw;  // cópia só para a thread, zerada logo depois
    Wipe(g_pw);
    std::wstring user = g_user, msa = g_msa;
    std::thread([h, pw, user, msa]() mutable {
        int own = HasOwnPassword() ? CheckOwnPassword(pw) : -1;  // senha própria da tela, se definida
        BOOL ok = FALSE; DWORD err = 0;
        auto logon = [&](const std::wstring& u, const wchar_t* dom) {
            HANDLE tok = nullptr;
            BOOL r = LogonUserW(u.c_str(), dom, pw.c_str(), LOGON32_LOGON_INTERACTIVE, LOGON32_PROVIDER_DEFAULT, &tok);
            DWORD e = r ? 0 : GetLastError();
            if (tok) CloseHandle(tok);
            return std::make_pair(r, e);
        };
        if (own >= 0) { ok = own == 1; err = ok ? 0 : ERROR_LOGON_FAILURE; }
        else if (!msa.empty()) {
            // conta Microsoft: primeiro pelo e-mail (confere a senha atual da conta, também sem internet pela cópia
            // em cache); só se o Windows não souber responder por esse caminho (erro que não é "senha errada"),
            // tenta pelo nome local. Uma tentativa por Enter: cada erro conta para o bloqueio de conta do Windows.
            auto [r, e] = logon(L"MicrosoftAccount\\" + msa, nullptr);
            ok = r; err = e;
            if (!ok && err != ERROR_LOGON_FAILURE && err != ERROR_ACCOUNT_LOCKED_OUT) {
                Log(L"bloqueio: conta Microsoft pelo e-mail deu %lu; tentando pelo nome local", err);
                std::tie(ok, err) = logon(user, L".");
            }
        } else std::tie(ok, err) = logon(user, L".");
        bool hadText = !pw.empty();
        // parece um PIN (só algarismos): o PIN do Windows Hello não passa pelo LogonUserW; se não era a senha, o
        // Windows Hello confere o PIN (em vez de "senha incorreta", que era o que acontecia)
        bool pinLike = pw.size() >= 4 && pw.size() <= 32 && std::all_of(pw.begin(), pw.end(), [](wchar_t c) { return c >= L'0' && c <= L'9'; });
        Wipe(pw);
        unsigned long long result = (unsigned long long)err | (hadText ? 0x80000000ULL : 0) | (pinLike ? 0x40000000ULL : 0);
        g_passwordResult.store(result | (ok ? (1ULL << 32) : 0) | (1ULL << 33));
        PostMessageW(h, WM_BQ_RESULT, 0, 0);
    }).detach();
}

void Power(int i) {
    g_menuOpen = false;
    if (g_preview) return;
    if (i == 0) { Log(L"bloqueio: suspender"); SetSuspendState(FALSE, FALSE, FALSE); return; }
    HANDLE tok;
    if (OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &tok)) {
        TOKEN_PRIVILEGES tp{ 1 };
        LookupPrivilegeValueW(nullptr, SE_SHUTDOWN_NAME, &tp.Privileges[0].Luid);
        tp.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
        AdjustTokenPrivileges(tok, FALSE, &tp, 0, nullptr, nullptr);
        CloseHandle(tok);
    }
    Log(L"bloqueio: %ls", i == 1 ? L"reiniciar" : L"desligar");
    ExitWindowsEx((i == 1 ? EWX_REBOOT : EWX_SHUTDOWN | EWX_POWEROFF), SHTDN_REASON_MAJOR_OTHER | SHTDN_REASON_FLAG_PLANNED);
}

int MenuHit(D2D1_POINT_2F p) {
    if (!g_menuOpen || p.x < g_menuRc.left || p.x > g_menuRc.right) return -1;
    int i = (int)((p.y - g_menuRc.top - 5) / 22);
    return p.y >= g_menuRc.top + 5 && i >= 0 && i < 3 ? i : -1;
}

LRESULT CALLBACK Proc(HWND h, UINT m, WPARAM w, LPARAM l) {
    Mon* me = nullptr;
    for (auto& x : g_mons) if (x.h == h) me = &x;
    switch (m) {
    case WM_PAINT: { PAINTSTRUCT ps; BeginPaint(h, &ps); EndPaint(h, &ps); PaintAll(); return 0; }
    case WM_BQ_FRAME: {
        double t = anim::Now() - g_phaseAt;
        if (g_phase == UNLOCKING && t >= OUT_MS) { Finish(); return 0; }
        if (g_phase == LOCKING && t >= IN_MS + 200) { g_phase = LOCKED; g_phaseAt = anim::Now(); }
        PaintAll();
        return 0;
    }
    case WM_TIMER:
        if (w == 1) { if (g_phase == LOCKED || g_phase == LOCKING) Assert(true); }
        if (w == 2 && g_waitUntil && GetTickCount64() >= g_waitUntil) { g_waitUntil = 0; g_msg.clear(); }
        return 0;
    case WM_BQ_RESULT: {
        if (!g_checking || g_preview || g_phase != LOCKED) return 0;
        const auto result = g_passwordResult.exchange(0);
        if (!(result & (1ULL << 33))) return 0;
        g_checking = false;
        DWORD err = (DWORD)result & 0x3FFFFFFF; bool hadText = (result & 0x80000000) != 0, pinLike = (result & 0x40000000) != 0;
        if (result & (1ULL << 32)) { Unlock(L"senha"); return 0; }
        if (err == ERROR_LOGON_FAILURE && pinLike && g_helloOk && !g_helloBusy) {
            Log(L"bloqueio: não era a senha e parece um PIN: Windows Hello");
            g_msg = Tr(L"Para usar o PIN, confirme no Windows Hello.");
            StartHello(h);
            PaintAll();
            return 0;
        }
        if (err == ERROR_LOGON_FAILURE || (err == ERROR_ACCOUNT_RESTRICTION && !hadText)) { Log(L"bloqueio: senha incorreta"); Fail(); return 0; }
        if (err == ERROR_ACCOUNT_LOCKED_OUT) {
            Log(L"bloqueio: conta travada pelo Windows (1909)");
            g_shakeAt = anim::Now();
            g_msg = Tr(L"O Windows travou a conta por tentativas. Use Ctrl⁠+⁠Alt⁠+⁠Del → Bloquear e o PIN.");
            return 0;
        }
        // issue #78 (segurança): qualquer outro erro do LogonUserW (sem servidor de logon, conta desativada, tipo de logon
        // não permitido...) destravava "para não travar": a tela abria sem o Windows confirmar a senha. Agora fica travada
        // (falha fechada): o campo treme e mostra o erro; o Windows Hello continua valendo, e Ctrl+Alt+Del → Bloquear é a
        // saída do Windows. Não conta para a espera das senhas erradas.
        Log(L"bloqueio: LogonUserW falhou com %lu (não é senha errada): continua travado", err);
        g_shakeAt = anim::Now();
        {
            wchar_t m[200];
            swprintf_s(m, Tr(L"O Windows não confirmou a senha (erro %lu). Tente de novo ou use Ctrl⁠+⁠Alt⁠+⁠Del → Bloquear."), err);
            g_msg = m;
        }
        if (g_helloOk && !g_helloBusy) StartHello(h);
        PaintAll();
        return 0;
    }
    case WM_BQ_HELLO: {
        if (!g_helloBusy || g_preview) return 0;
        const int result = g_consentResult.exchange(0);
        if (!result) return 0;
        g_helloBusy = false;
        if (result == 2) Unlock(L"Windows Hello");
        else Assert(true);
        return 0;
    }
    case WM_CLOSE: return 0;
    case WM_SYSCOMMAND: if ((w & 0xFFF0) == SC_CLOSE || (w & 0xFFF0) == SC_KEYMENU) return 0; break;
    case WM_SETCURSOR: SetCursor(LoadCursorW(nullptr, IDC_ARROW)); return TRUE;
    case WM_MOUSEACTIVATE: return MA_ACTIVATE;
    case WM_MOUSEMOVE: if (me && me->primary && g_menuOpen) {
        float sc = ui::Scale(h); int hv = MenuHit({ (short)LOWORD(l) / sc, (short)HIWORD(l) / sc });
        if (hv != g_menuHover) { g_menuHover = hv; PaintAll(); }
    } return 0;
    case WM_LBUTTONDOWN: {
        if(g_preview){
            if(g_demoUsers>0&&me&&me->primary&&g_phase==LOCKED){
                float sc=ui::Scale(h);RECT rc{};GetClientRect(h,&rc);
                float W=rc.right/sc,H=rc.bottom/sc;
                D2D1_POINT_2F pt{(short)LOWORD(l)/sc,(short)HIWORD(l)/sc};
                if(g_demoUsers>1&&g_demoSelected<0){
                    auto cells=DemoCells(W,H);
                    for(int i=0;i<(int)cells.size();++i){auto r=cells[i].rc;r.top-=H*.015f;r.bottom-=H*.015f;if(pt.x>=r.left&&pt.x<=r.right&&pt.y>=r.top&&pt.y<=r.bottom){g_demoSelected=i;g_demoFocus=i;break;}}
                }else if(g_demoDots>0){
                    float fw=std::clamp(H*.1547f,96.f,240.f),fh=std::clamp(H*.0271f,17.f,42.f),x=W*.5f+fw*.5f,y=H*(.9352f-.015f)+fh*.5f;
                    if(std::fabs(pt.y-y)<fh*.5f){
                        if(std::fabs(pt.x-(x-fh*.48f))<fh*.45f){g_demoDots=0;g_demoSubmitted=true;g_demoHelp=false;}
                        else if(std::fabs(pt.x-(x+fh*.65f))<fh*.4f){g_demoHelp=!g_demoHelp;g_demoSubmitted=false;}
                    }
                }
                PaintAll();
            }
            return 0;
        }
        Mon* p = Primary();
        if (!me || !me->primary) { if (p) SetForegroundWindow(p->h); return 0; }
        float sc = ui::Scale(h);
        D2D1_POINT_2F pt{ (short)LOWORD(l) / sc, (short)HIWORD(l) / sc };
        if (g_menuOpen) { int i = MenuHit(pt); g_menuOpen = false; if (i >= 0) Power(i); PaintAll(); return 0; }
        if (pt.x >= g_powerRc.left && pt.x <= g_powerRc.right && pt.y <= g_powerRc.bottom) { g_menuOpen = true; g_menuHover = -1; PaintAll(); return 0; }
        RECT rc; GetClientRect(h, &rc);
        Geo g = GeoOf(rc.right / sc, rc.bottom / sc);
        if (!g_pw.empty() && std::fabs(pt.x - (g.cx + FIELD_W / 2 - 11)) < 10 && std::fabs(pt.y - (g.fieldTop + FIELD_H / 2)) < 10) Submit(h);
        return 0;
    }
    case WM_KEYDOWN: case WM_SYSKEYDOWN:
        if(g_preview){
            if(g_demoUsers>0&&g_phase==LOCKED){
                if(w==VK_F12){Unlock(L"demo exit");return 0;}
                if(g_demoUsers>1&&g_demoSelected<0){
                    if(w==VK_TAB||w==VK_DOWN||w==VK_RIGHT)g_demoFocus=(g_demoFocus+1)%g_demoUsers;
                    if(w==VK_UP||w==VK_LEFT)g_demoFocus=(g_demoFocus+g_demoUsers-1)%g_demoUsers;
                    if(w==VK_RETURN)g_demoSelected=g_demoFocus;
                    if(w==VK_ESCAPE){Unlock(L"demo exit");return 0;}
                }else{
                    if(w==VK_SPACE){g_demoDots=std::min(8,g_demoDots+1);g_demoSubmitted=g_demoHelp=false;}
                    else if(w==VK_BACK){g_demoDots=std::max(0,g_demoDots-1);g_demoSubmitted=g_demoHelp=false;}
                    else if(w==VK_RETURN&&g_demoDots){g_demoDots=0;g_demoSubmitted=true;g_demoHelp=false;}
                    else if(w==VK_ESCAPE){g_demoDots=0;g_demoSubmitted=g_demoHelp=false;if(g_demoUsers>1)g_demoSelected=-1;else{Unlock(L"demo exit");return 0;}}
                }
                PaintAll();
            }
            return 0;
        }
        if (g_phase != LOCKED && g_phase != LOCKING) return 0;
        if (g_menuOpen && w == VK_ESCAPE) { g_menuOpen = false; PaintAll(); return 0; }
        if (w == VK_ESCAPE) { Wipe(g_pw); PaintAll(); }
        if (w == VK_RETURN) Submit(h);
        if (w == VK_CAPITAL) PaintAll();
        return 0;
    case WM_CHAR:
        if (g_phase != LOCKED && g_phase != LOCKING) return 0;
        if (g_preview || g_checking || GetTickCount64() < g_waitUntil) return 0;
        if (w == 8) { if (!g_pw.empty()) { g_pw.back() = 0; g_pw.pop_back(); } }
        else if (w >= 32 && g_pw.size() < 256) g_pw += (wchar_t)w;
        else return 0;
        if (g_fails < 2 && !g_waitUntil) g_msg.clear();
        g_caretAt = anim::Now();
        PaintAll();
        return 0;
    case WM_SYSCHAR: return 0;
    }
    return DefWindowProcW(h, m, w, l);
}

// janela escondida: desbloqueio do Windows tira a nossa tela; tela apagada trava; mensagem de fora trava
LRESULT CALLBACK CtlProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    static UINT lockMsg = RegisterWindowMessageW(L"ShellBloquearTela");
    if (m == lockMsg && lockMsg) {
        if (w == 9) { if (g_preview && g_phase == LOCKED) { g_demo = true; Unlock(L"teste"); } }      // fecha o teste
        else if (w == 8) { if (g_preview && g_phase == LOCKED) { g_shakeAt = anim::Now(); g_fails++; g_msg = g_fails >= 2 ? Tr(L"Senha incorreta. Esqueceu? Ctrl⁠+⁠Alt⁠+⁠Del → Bloquear usa o PIN do Windows.") : L""; } }  // teste do chacoalho, sem senha
        else if (!g_preview) bloqueio::Lock();
        return 0;
    }
    switch (m) {
    case WM_WTSSESSION_CHANGE:
        if (w == WTS_SESSION_UNLOCK && (g_phase == LOCKED || g_phase == LOCKING)) Unlock(L"Windows desbloqueado (PIN/senha do Windows)");
        return 0;
    case WM_POWERBROADCAST:
        if (w == PBT_POWERSETTINGCHANGE) {
            auto* ps = (POWERBROADCAST_SETTING*)l;
            if (ps && ps->PowerSetting == GUID_CONSOLE_DISPLAY_STATE && ps->DataLength >= 4 && *(DWORD*)ps->Data == 0 &&
                shell::Setting(L"bloqueio_ao_apagar", L"0") == L"1" && Enabled() && g_phase == HIDDEN) {
                Log(L"bloqueio: tela apagou");
                bloqueio::Lock();
            }
        } else if (w == PBT_APMSUSPEND && shell::Setting(L"bloqueio_ao_apagar", L"0") == L"1" && Enabled() && g_phase == HIDDEN) {
            Log(L"bloqueio: suspendendo");
            bloqueio::Lock();
        }
        return TRUE;
    }
    return DefWindowProcW(h, m, w, l);
}

// vigia: outro Shell.exe que espera este sair; se sumir sem avisar, apaga a política e, se a tela estava
// travada, bloqueia o Windows
void StartWatchdog() {
    if (g_endEvent) return;
    wchar_t name[64];
    swprintf_s(name, L"ShellBloqueioFim-%lu", GetCurrentProcessId());
    g_endEvent = CreateEventW(nullptr, TRUE, FALSE, name);
    swprintf_s(name, L"ShellBloqueioAtivo-%lu", GetCurrentProcessId());
    g_lockedEvent = CreateEventW(nullptr, TRUE, FALSE, name);
    wchar_t exe[MAX_PATH]; GetModuleFileNameW(nullptr, exe, MAX_PATH);
    wchar_t cmd[MAX_PATH + 64]; swprintf_s(cmd, L"\"%ls\" --vigia %lu %d", exe, GetCurrentProcessId(), g_policySet ? 1 : 0);
    STARTUPINFOW si{ sizeof(si) }; PROCESS_INFORMATION pi{};
    if (g_endEvent && g_lockedEvent && CreateProcessW(nullptr, cmd, nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
        g_watchdogReady = true;
        CloseHandle(pi.hThread); CloseHandle(pi.hProcess);
    }
}

// ---- imagem em arquivo (testes sem cobrir a tela de ninguém)
bool SavePng(ID2D1Bitmap1* bmp, int w, int h, const std::wstring& path) {
    auto* dc = ui::Gpu();
    ID2D1Bitmap1* cpu = nullptr;
    dc->CreateBitmap(D2D1::SizeU(w, h), nullptr, 0, D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_CPU_READ | D2D1_BITMAP_OPTIONS_CANNOT_DRAW,
                     D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED)), &cpu);
    if (!cpu) return false;
    cpu->CopyFromBitmap(nullptr, bmp, nullptr);
    D2D1_MAPPED_RECT mr{};
    bool ok = false;
    if (SUCCEEDED(cpu->Map(D2D1_MAP_OPTIONS_READ, &mr))) {
        IWICImagingFactory* wic = nullptr; IWICStream* st = nullptr; IWICBitmapEncoder* enc = nullptr; IWICBitmapFrameEncode* fr = nullptr;
        if (SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic))) &&
            SUCCEEDED(wic->CreateStream(&st)) && SUCCEEDED(st->InitializeFromFilename(path.c_str(), GENERIC_WRITE)) &&
            SUCCEEDED(wic->CreateEncoder(GUID_ContainerFormatPng, nullptr, &enc)) && SUCCEEDED(enc->Initialize(st, WICBitmapEncoderNoCache)) &&
            SUCCEEDED(enc->CreateNewFrame(&fr, nullptr)) && SUCCEEDED(fr->Initialize(nullptr))) {
            WICPixelFormatGUID fmt = GUID_WICPixelFormat32bppPBGRA;
            fr->SetSize(w, h); fr->SetPixelFormat(&fmt);
            ok = SUCCEEDED(fr->WritePixels(h, mr.pitch, mr.pitch * h, mr.bits)) && SUCCEEDED(fr->Commit()) && SUCCEEDED(enc->Commit());
        }
        if (fr) fr->Release(); if (enc) enc->Release(); if (st) st->Release(); if (wic) wic->Release();
        cpu->Unmap();
    }
    cpu->Release();
    return ok;
}

}  // namespace

bool bloqueio::Active() { int p = g_phase; return p == LOCKING || p == LOCKED; }

void bloqueio::Create(HINSTANCE hi) {
    g_hi = hi;
    WNDCLASSW wc{}; wc.lpfnWndProc = Proc; wc.hInstance = hi; wc.lpszClassName = L"ShellBloqueio";
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    RegisterClassW(&wc);
    WNDCLASSW cc{}; cc.lpfnWndProc = CtlProc; cc.hInstance = hi; cc.lpszClassName = L"ShellBloqueioControle";
    RegisterClassW(&cc);
    g_ctl = CreateWindowExW(WS_EX_TOOLWINDOW, cc.lpszClassName, L"", WS_POPUP, 0, 0, 0, 0, nullptr, nullptr, hi, nullptr);
    if (!g_ctl) { g_hi = nullptr; return; }
    apps::ours.push_back(g_ctl);
    // No UIPI exception for the legacy demo message.
    WTSRegisterSessionNotification(g_ctl, NOTIFY_FOR_THIS_SESSION);
    RegisterPowerSettingNotification(g_ctl, &GUID_CONSOLE_DISPLAY_STATE, DEVICE_NOTIFY_WINDOW_HANDLE);
    std::thread([] {  // Windows Hello disponível? (PIN, rosto ou digital configurados)
        try {
            winrt::init_apartment(winrt::apartment_type::multi_threaded);
            using namespace winrt::Windows::Security::Credentials::UI;
            g_helloOk = UserConsentVerifier::CheckAvailabilityAsync().get() == UserConsentVerifierAvailability::Available;
        } catch (...) {}
    }).detach();
    // Native Windows lock owns the security boundary; no custom lock watchdog.
    Log(L"bloqueio: pronto (%ls)", Enabled() ? L"ligado" : L"desligado: Win+L vai para o Windows");
}

void bloqueio::Lock() {
    if (!g_preview) { LockWindows(); return; }
    // Optional user-session visual overlay; native Windows Win+L remains the secure lock.
    if (!g_hi || !Enabled() || (!g_preview && !g_watchdogReady)) { if (!g_preview) LockWindows(); return; }
    if (g_phase == LOCKED || g_phase == LOCKING) return;
    if (g_phase == UNLOCKING) Finish();
    // Do not reuse an authentication result from a previous lock instance.
    if (!g_preview && (g_checking || g_helloBusy)) { LockWindows(); return; }
    g_passwordResult.store(0); g_consentResult.store(0);
    LoadUser();
    Wipe(g_pw);
    g_checking = g_menuOpen = false; g_msg.clear(); g_shakeAt = -1e9;
    g_mons.clear();
    EnumDisplayMonitors(nullptr, nullptr, [](HMONITOR hm, HDC, LPRECT, LPARAM) -> BOOL {
        MONITORINFO mi{ sizeof(mi) };
        GetMonitorInfoW(hm, &mi);
        Mon m; m.r = mi.rcMonitor; m.primary = (mi.dwFlags & MONITORINFOF_PRIMARY) != 0;
        g_mons.push_back(m);
        return TRUE;
    }, 0);
    for (auto& m : g_mons) {
        m.h = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOREDIRECTIONBITMAP, L"ShellBloqueio", L"Tela de Bloqueio", WS_POPUP,
                              m.r.left, m.r.top, m.r.right - m.r.left, m.r.bottom - m.r.top, nullptr, nullptr, g_hi, nullptr);
        if (!m.h) continue;
        apps::ours.push_back(m.h);
        m.s.hwnd = m.h;
        BuildBitmaps(m, ui::Scale(m.h));
    }
    Mon* p = Primary();
    if (!p || !p->h) { Log(L"bloqueio: erro criando a janela; usando o bloqueio do Windows"); for (auto& m : g_mons) FreeMon(m); g_mons.clear(); if (!g_preview) LockWindows(); return; }
    g_phase = LOCKING; g_phaseAt = g_caretAt = anim::Now();
    if (!g_preview) { if (g_lockedEvent) SetEvent(g_lockedEvent); dock::SetFullscreen(true); menubar::SetFullscreen(true); }
    PaintAll();
    for (auto& m : g_mons) if (m.h) ShowWindow(m.h, m.primary ? SW_SHOW : SW_SHOWNOACTIVATE);
    Assert(true);
    SetTimer(p->h, 1, 250, nullptr);
    SetTimer(p->h, 2, 1000, nullptr);
    ui::FrameClock(p->h, WM_BQ_FRAME, true);
    Log(L"bloqueio: tela travada (%zu monitor(es))", g_mons.size());
}

void bloqueio::Fallback() {
    if (Active()) { Log(L"bloqueio: o Shell saiu com a tela travada: bloqueando o Windows"); LockWindows(); }
    else if (g_policySet) { PolicyOff(); g_policySet = false; }
}

void bloqueio::Stop() {  // Shell saindo: o Win+L volta para o Windows e o vigia é dispensado
    if (g_policySet) { PolicyOff(); g_policySet = false; Log(L"bloqueio: DisableLockWorkstation apagada"); }
    if (g_endEvent) SetEvent(g_endEvent);
}

bool bloqueio::Watchdog(const wchar_t* cmdLine) {
    const wchar_t* a = wcsstr(cmdLine, L"--vigia ");
    if (!a) return false;
    wchar_t* end = nullptr;
    DWORD pid = wcstoul(a + 8, &end, 10);
    bool pol = end && wcstoul(end, nullptr, 10) == 1;
    HANDLE proc = OpenProcess(SYNCHRONIZE, FALSE, pid);
    wchar_t name[64]; swprintf_s(name, L"ShellBloqueioFim-%lu", pid);
    HANDLE ev = OpenEventW(SYNCHRONIZE, FALSE, name);
    swprintf_s(name, L"ShellBloqueioAtivo-%lu", pid);
    HANDLE locked = OpenEventW(SYNCHRONIZE, FALSE, name);
    if (proc && ev) {
        HANDLE hs[2] = { ev, proc };
        if (WaitForMultipleObjects(2, hs, FALSE, INFINITE) == WAIT_OBJECT_0 + 1 && WaitForSingleObject(ev, 0) != WAIT_OBJECT_0) {
            // o Shell sumiu sem avisar: o Win+L volta para o Windows; se a tela estava travada, bloqueia de verdade
            if (pol) PolicyOff();
            if (locked && WaitForSingleObject(locked, 0) == WAIT_OBJECT_0) LockWindows();
        }
    } else if (pol) PolicyOff();
    if (proc) CloseHandle(proc);
    if (ev) CloseHandle(ev);
    if (locked) CloseHandle(locked);
    return true;
}

// Shell.exe --senha-bloqueio: define (ou remove) a senha própria da tela de bloqueio. Só o resumo é gravado.
namespace {
HWND g_e1, g_e2, g_info;
std::wstring EditText(HWND e) { int n = GetWindowTextLengthW(e); std::wstring s(n, L'\0'); GetWindowTextW(e, s.data(), n + 1); return s; }
LRESULT CALLBACK PassProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == WM_COMMAND) {
        int id = LOWORD(w);
        if (id == 1) {
            std::wstring a = EditText(g_e1), b = EditText(g_e2);
            if (a.empty()) SetWindowTextW(g_info, Tr(L"Digite a senha."));
            else if (a != b) SetWindowTextW(g_info, Tr(L"As duas senhas não são iguais."));
            else if (SaveOwnPassword(a)) { MessageBoxW(h, Tr(L"Senha da tela de bloqueio definida."), Tr(L"Tela de Bloqueio"), MB_ICONINFORMATION); DestroyWindow(h); }
            else SetWindowTextW(g_info, Tr(L"Não consegui gravar a senha."));
            Wipe(a); Wipe(b);
            SetWindowTextW(g_e1, L""); SetWindowTextW(g_e2, L"");
            return 0;
        }
        if (id == 2) {
            DeleteFileW(PassFile().c_str());
            MessageBoxW(h, Tr(L"Senha própria removida: a tela volta a usar a senha da conta do Windows."), Tr(L"Tela de Bloqueio"), MB_ICONINFORMATION);
            DestroyWindow(h);
            return 0;
        }
        if (id == 3) { DestroyWindow(h); return 0; }
    }
    if (m == WM_DESTROY) { PostQuitMessage(0); return 0; }
    return DefWindowProcW(h, m, w, l);
}
}
int bloqueio::SetPasswordUi(HINSTANCE) {
    MessageBoxW(nullptr,L"Use Windows Settings > Accounts > Sign-in options. WacOS does not collect a lock-screen password.",L"WacOS - Windows authentication",MB_OK|MB_ICONINFORMATION);
    return 0;
}

// Shell.exe --testar-bloqueio: a tela de verdade por ~3,5 s (chacoalha em 1,6 s), sem conferir senha
int bloqueio::Preview(HINSTANCE hi) {
    g_preview = true;
    const wchar_t* demo=wcsstr(GetCommandLineW(),L"--demo-users=");
    if(demo){g_demoUsers=std::clamp(_wtoi(demo+13),1,12);g_demoSelected=g_demoUsers==1?0:-1;}
    Create(hi);
    Lock();
    if (g_mons.empty()) return 1;
    SetTimer(g_ctl, 11, g_demoUsers>0?45000:3200, [](HWND, UINT, UINT_PTR id, DWORD) { KillTimer(g_ctl, id); g_demo = true; Unlock(L"teste"); });
    MSG m;
    while (GetMessageW(&m, nullptr, 0, 0)) { TranslateMessage(&m); DispatchMessageW(&m); }
    return 0;
}

// Shell.exe --bloqueio-png <saida.png> <largura> <altura> <fase 1..3> <ms> [chacoalho_ms] [senha_fake_n]
bool bloqueio::RenderPng(const wchar_t* cmdLine) {
    const wchar_t* a = wcsstr(cmdLine, L"--bloqueio-png ");
    if (!a) return false;
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(a, &argc);
    if (!argv || argc < 6) return true;
    std::wstring out = argv[1];
    int w = _wtoi(argv[2]), h = _wtoi(argv[3]), ph = _wtoi(argv[4]);
    double t = _wtof(argv[5]), shake = argc > 6 ? _wtof(argv[6]) : -1;
    int dots = argc > 7 ? _wtoi(argv[7]) : 0;
    const bool compare = argc > 8 && wcscmp(argv[8],L"compare") == 0;
    g_referenceClockFixture = argc > 9 && wcscmp(argv[9],L"reference") == 0;
    if(g_referenceClockFixture&&argc>10)g_fixtureWallpaper=argv[10];
    if(g_referenceClockFixture&&argc>11){
        int idx=2;float width=102.5f,weight=665.f,soft=25.f,grade=400.f;
        if(swscanf_s(argv[11],L"%d,%f,%f,%f,%f",&idx,&width,&weight,&soft,&grade)==5&&idx>=0&&idx<=3){
            g_numericIndex=idx;g_numericWidth=std::clamp(width,30.f,150.f);g_numericWeight=std::clamp(weight,1.f,1000.f);
            g_numericSoft=std::clamp(soft,0.f,100.f);g_numericGrade=std::clamp(grade,400.f,1000.f);
        }
    }
    if(argc>12){
        g_demoUsers=std::clamp(_wtoi(argv[12]),0,12);
        g_demoSelected=g_demoUsers==1?0:-1;
        if(argc>13&&g_demoUsers>0)g_demoSelected=std::clamp(_wtoi(argv[13]),-1,g_demoUsers-1);
        if(argc>14&&g_demoUsers>0)g_demoDots=std::clamp(_wtoi(argv[14]),0,8);
    }
    LocalFree(argv);
    LoadUser();
    Mon m; m.r = { 0, 0, w, h }; m.primary = true;
    BuildBitmaps(m, 1);
    double now = anim::Now();
    g_phase = ph; g_phaseAt = now - t;
    if (shake >= 0) { g_shakeAt = now - shake; g_fails = 2; g_msg = Tr(L"Senha incorreta. Esqueceu? Ctrl⁠+⁠Alt⁠+⁠Del → Bloquear usa o PIN do Windows."); }
    // Offscreen test uses only synthetic dot count, never a password buffer.
    if(g_demoUsers>0&&dots>0)g_demoDots=std::clamp(dots,0,8);
    g_caretAt = now;
    auto* dc = ui::Gpu();
    ID2D1Bitmap1* target = MakeTarget(w, h, 1);
    // fundo de "mesa" para ver a transparência nas fases de entrada/saída
    auto render = [&](const std::wstring& path) {
        dc->SetTarget(target); dc->SetDpi(96, 96); dc->BeginDraw(); dc->Clear(D2D1::ColorF(0.3f, 0.3f, 0.3f));
        Draw(dc, m, (float)w, (float)h, now);
        const HRESULT result = dc->EndDraw(); dc->SetTarget(nullptr);
        return SUCCEEDED(result) && SavePng(target,w,h,path);
    };
    bool ok = render(out);
    if (ok && compare) {
        g_fixtureNoGlyphWarp = true;
        ok = render(out + L".unrefracted.png");
        g_fixtureNoGlyphWarp = false;
    }
    target->Release();
    Wipe(g_pw);
    g_phase = HIDDEN;
    wprintf(L"%ls\n", ok ? L"ok" : L"erro");
    return true;
}
