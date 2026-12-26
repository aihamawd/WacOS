// Widgets da mesa, como no macOS Sequoia: Relógio Mundial, Tempo, Relógio, Calendário e Nascer do Sol.
// Ficam logo acima da área de trabalho (abaixo de todas as janelas), arrastáveis; posições em ajustes.txt.
// Medidas da referência (Sequoia, 0,72 px por pt): pequeno 170 × 170 pt, médio 364 × 170 pt, 16 pt entre
// eles, canto de 21 pt. Claro: as cores de cada widget (Tempo em degradê do céu, Calendário branco, Relógio
// Mundial preto, Relógio em vidro). Escuro: todos em vidro desfocado da mesa, com texto e símbolos brancos.
// O tempo vem do Open-Meteo (sem chave), a cada 15 min, para a cidade em ajustes.txt (padrão: a do fuso do Windows, comum/cidade_padrao.h);
// a última resposta fica em %APPDATA%\Shell\tempo.json para aparecer já ao ligar.
#include "shell.h"
#include "../comum/weather-units-local.h"
#include "extensions.h"
#include "aerial-handoff-local.h"
#include "gallery-layout-local.h"
#include <shellscalingapi.h>
#include <windowsx.h>
#include "../comum/temperatura.h"
#include "../comum/fonte_cjk.h" // a reserva para coreano, japonês e chinês
#include "../comum/cidade_padrao.h"
#include "../menu/context_menu.h"
#include <dwmapi.h>
#include <wincodec.h>
#include <shellapi.h>
#include <shlobj.h>
#include <winhttp.h>
#include <algorithm>
#include <cmath>
#include <ctime>
#include <map>
#include <memory>
#include <mutex>
#include <thread>
#include <atomic>
#include "../comum/idioma.h"
#pragma comment(lib, "winhttp.lib")

namespace {

const float SMALL = 170, MEDIUM = 356, GAP = 16, RADIUS_SEQ = 21, MARGIN = 16;
inline float WidgetRadius() { return liquid::On() ? 26.f : RADIUS_SEQ; }  // Tahoe: mais redondos
const UINT WM_WX_READY = WM_APP + 60;
const float PI = 3.14159265f;

enum Kind { K_WORLD, K_WEATHER, K_CLOCK, K_CALENDAR, K_SUN, K_EXTENSION };
struct Widget {
    Kind kind; const wchar_t* id; const wchar_t* name; float w, h;
    HWND wnd = nullptr, back = nullptr;
    bool glass = false, on = true;
    int rc = -1, row = -1;
    float renderScale=1.f;  // casa na grade (rc: coluna da borda direita, contando da direita)
    ui::GpuSurface s;
    const wex::Def* ext=nullptr;
    std::shared_ptr<const wex::Def> ownedExt;
};
std::vector<Widget> g_w;
bool g_widgetMenu=false;
Widget* ById(const std::wstring& id){for(auto& w:g_w)if(id==w.id)return &w;return nullptr;}
HWND g_menuOwner;        // dono invisível do menu de contexto (o menu precisa de um dono em primeiro plano)
HWND g_ghost;            // sombra da casa de destino ao arrastar
HWND g_timer;            // janela que recebe os relógios e a chegada do tempo
bool g_dark, g_placing;
int g_lastMinute = -1;

// arrastar
Widget* g_drag; POINT g_dragStart, g_winStart; bool g_dragging;

// ---------------------------------------------------------------- tempo (Open-Meteo)
struct Hour { double t; float temp; int code; bool day; };
struct Weather {
    bool ok = false;
    float temp = 0; int code = 0; bool day = true;
    float hi = 0, lo = 0;
    double sunrise[2]{}, sunset[2]{};
    int utcOffset = -3 * 3600;
    std::vector<Hour> hours;
};
std::mutex g_mx;
Weather g_wx;
std::atomic<bool> g_fetching{ false };

std::wstring City() { static cidade::Padrao def; return shell::Setting(L"tempoCidade", def.nome.c_str()); }  // sem cidade: a do fuso do Windows
}  // namespace

// Para a Siri (issue #38: ela não sabia nada do PC): a condição do código WMO do Open-Meteo, em inglês (o modelo responde
// no idioma da pergunta)
// a temperatura na unidade escolhida (Ajustes > Barra de menus > Temperatura; issues #247 e #264)
static bool UnidadeF() { wchar_t measure[8]{}; bool imperial=GetLocaleInfoEx(LOCALE_NAME_USER_DEFAULT,LOCALE_IMEASURE,measure,8)&&measure[0]==L'1'; return wxunits::Temperature(shell::Setting(L"weather_temp_unit_local",L"C"),imperial)==wxunits::Temp::Fahrenheit; }
static float TF(float c) { return temperatura::Mostra(c, UnidadeF()); }

std::wstring widgets::ResumoTempo() {
    Weather w;
    { std::lock_guard<std::mutex> lk(g_mx); w = g_wx; }
    if (!w.ok) return L"";
    int c = w.code;
    const wchar_t* cond = c == 0 ? L"clear sky" : c <= 2 ? L"partly cloudy" : c == 3 ? L"overcast" : c <= 48 ? L"fog"
                        : c <= 57 ? L"drizzle" : c <= 67 ? L"rain" : c <= 77 ? L"snow" : c <= 82 ? L"rain showers"
                        : c <= 86 ? L"snow showers" : L"thunderstorm";
    wchar_t b[300];
    const wchar_t* u = UnidadeF() ? L"°F" : L"°C";
    swprintf_s(b, L"Weather now in %ls: %.0f%ls, %ls; today's high %.0f%ls, low %.0f%ls.", City().c_str(), TF(w.temp), u, cond, TF(w.hi), u, TF(w.lo), u);
    return b;
}

namespace {

std::string Section(const std::string& j, const char* key) {
    size_t p = j.find(std::string("\"") + key + "\":{");
    if (p == std::string::npos) return "";
    p = j.find('{', p);
    int depth = 0;
    for (size_t i = p; i < j.size(); i++) {
        if (j[i] == '{') depth++;
        else if (j[i] == '}' && --depth == 0) return j.substr(p, i - p + 1);
    }
    return "";
}
double Number(const std::string& s, const char* key) {
    size_t p = s.find(std::string("\"") + key + "\":");
    if (p == std::string::npos) return NAN;
    p += strlen(key) + 3;
    while (p < s.size() && s[p] == ' ') p++;
    if (s.compare(p, 4, "null") == 0) return NAN;
    return strtod(s.c_str() + p, nullptr);
}
std::vector<double> Array(const std::string& s, const char* key) {
    std::vector<double> v;
    size_t p = s.find(std::string("\"") + key + "\":[");
    if (p == std::string::npos) return v;
    p = s.find('[', p) + 1;
    while (p < s.size() && s[p] != ']') {
        while (p < s.size() && (s[p] == ' ' || s[p] == ',')) p++;
        if (s[p] == ']') break;
        if (s.compare(p, 4, "null") == 0) { v.push_back(NAN); p += 4; continue; }
        char* e = nullptr;
        v.push_back(strtod(s.c_str() + p, &e));
        if (e == s.c_str() + p) break;
        p = e - s.c_str();
    }
    return v;
}

bool Parse(const std::string& j, Weather& w) {
    std::string cur = Section(j, "current"), hr = Section(j, "hourly"), dl = Section(j, "daily");
    if (cur.empty() || hr.empty() || dl.empty()) return false;
    double off = Number(j, "utc_offset_seconds");
    if (!std::isnan(off)) w.utcOffset = (int)off;
    w.temp = (float)Number(cur, "temperature_2m");
    w.code = (int)Number(cur, "weather_code");
    w.day = Number(cur, "is_day") > 0.5;
    auto t = Array(hr, "time"), tp = Array(hr, "temperature_2m"), c = Array(hr, "weather_code"), d = Array(hr, "is_day");
    w.hours.clear();
    for (size_t i = 0; i < t.size() && i < tp.size() && i < c.size() && i < d.size(); i++)
        w.hours.push_back({ t[i], (float)tp[i], (int)c[i], d[i] > 0.5 });
    auto mx = Array(dl, "temperature_2m_max"), mn = Array(dl, "temperature_2m_min"), sr = Array(dl, "sunrise"), ss = Array(dl, "sunset");
    if (mx.empty() || mn.empty() || sr.size() < 2 || ss.size() < 2 || std::isnan(w.temp)) return false;
    w.hi = (float)mx[0]; w.lo = (float)mn[0];
    for (int i = 0; i < 2; i++) { w.sunrise[i] = sr[i]; w.sunset[i] = ss[i]; }
    w.ok = true;
    return true;
}

std::wstring CachePath() {
    PWSTR p = nullptr; std::wstring f;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, 0, nullptr, &p))) { f = std::wstring(p) + L"\\Shell\\tempo.json"; CoTaskMemFree(p); }
    return f;
}

std::string HttpGet(const wchar_t* host, const std::wstring& path) {
    std::string body;
    HINTERNET ses = WinHttpOpen(L"ShellProprio/1.0", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!ses) return body;
    WinHttpSetTimeouts(ses, 5000, 5000, 8000, 8000);
    HINTERNET con = WinHttpConnect(ses, host, INTERNET_DEFAULT_HTTPS_PORT, 0);
    HINTERNET req = con ? WinHttpOpenRequest(con, L"GET", path.c_str(), nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE) : nullptr;
    if (req && WinHttpSendRequest(req, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) && WinHttpReceiveResponse(req, nullptr)) {
        DWORD status = 0, sz = sizeof(status);
        WinHttpQueryHeaders(req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, nullptr, &status, &sz, nullptr);
        DWORD avail = 0;
        while (WinHttpQueryDataAvailable(req, &avail) && avail && body.size() < 256 * 1024) {
            std::string chunk(avail, '\0'); DWORD got = 0;
            if (!WinHttpReadData(req, chunk.data(), avail, &got) || !got) break;
            body.append(chunk.data(), got);
        }
        if (status != 200) body.clear();
    }
    if (req) WinHttpCloseHandle(req);
    if (con) WinHttpCloseHandle(con);
    WinHttpCloseHandle(ses);
    return body;
}

void Fetch() {
    if (g_fetching.exchange(true)) return;
    static cidade::Padrao def;
    std::wstring lat = shell::Setting(L"tempoLat", def.lat.c_str()), lon = shell::Setting(L"tempoLon", def.lon.c_str());
    std::thread([lat, lon] {
        std::wstring path = L"/v1/forecast?latitude=" + lat + L"&longitude=" + lon +
            L"&current=temperature_2m,weather_code,is_day&hourly=temperature_2m,weather_code,is_day"
            L"&daily=temperature_2m_max,temperature_2m_min,sunrise,sunset&timezone=auto&forecast_days=3&timeformat=unixtime";
        std::string body = HttpGet(L"api.open-meteo.com", path);
        Weather w;
        if (!body.empty() && Parse(body, w)) {
            { std::lock_guard<std::mutex> lk(g_mx); g_wx = w; }
            FILE* fp = nullptr;
            if (!_wfopen_s(&fp, CachePath().c_str(), L"wb") && fp) { fwrite(body.data(), 1, body.size(), fp); fclose(fp); }
            Log(L"widgets: tempo atualizado (%.1f°, código %d)", w.temp, w.code);
            PostMessageW(g_timer, WM_WX_READY, 0, 0);
        } else Log(L"widgets: não deu para buscar o tempo (%zu bytes)", body.size());
        g_fetching = false;
    }).detach();
}

void LoadCache() {
    FILE* fp = nullptr;
    if (_wfopen_s(&fp, CachePath().c_str(), L"rb") || !fp) return;
    std::string body; char buf[8192]; size_t n;
    while ((n = fread(buf, 1, sizeof(buf), fp)) > 0) body.append(buf, n);
    fclose(fp);
    Weather w;
    if (Parse(body, w)) { std::lock_guard<std::mutex> lk(g_mx); g_wx = w; }
}

enum Icon { I_SUN, I_MOON, I_PARTLY, I_PARTLY_NIGHT, I_CLOUD, I_FOG, I_DRIZZLE, I_RAIN, I_SNOW, I_THUNDER };
Icon IconOf(int code, bool day) {
    if (code == 0) return day ? I_SUN : I_MOON;
    if (code <= 2) return day ? I_PARTLY : I_PARTLY_NIGHT;
    if (code == 3) return I_CLOUD;
    if (code == 45 || code == 48) return I_FOG;
    if (code >= 51 && code <= 57) return I_DRIZZLE;
    if ((code >= 61 && code <= 67) || (code >= 80 && code <= 82)) return I_RAIN;
    if ((code >= 71 && code <= 77) || code == 85 || code == 86) return I_SNOW;
    if (code >= 95) return I_THUNDER;
    return I_CLOUD;
}
const wchar_t* ConditionOf(int code, bool day) {
    if (code == 0) return day ? Tr(L"Ensolarado") : Tr(L"Céu Limpo");
    if (code == 1) return day ? Tr(L"Predom. Ensolarado") : Tr(L"Predom. Limpo");
    if (code == 2) return Tr(L"Parcialmente Nublado");
    if (code == 3) return Tr(L"Nublado");
    if (code == 45 || code == 48) return Tr(L"Neblina");
    if (code >= 51 && code <= 57) return Tr(L"Garoa");
    if (code == 65 || code == 82) return Tr(L"Chuva Forte");
    if (code == 66 || code == 67) return Tr(L"Chuva Congelada");
    if ((code >= 61 && code <= 63) || code == 80 || code == 81) return Tr(L"Chuva");
    if ((code >= 71 && code <= 77) || code == 85 || code == 86) return Tr(L"Neve");
    if (code >= 95) return Tr(L"Tempestades");
    return Tr(L"Nublado");
}

// hora local da cidade do tempo, a partir de um instante unix
int LocalMinuteOfDay(double t, int off) { long long s = (long long)t + off; s %= 86400; if (s < 0) s += 86400; return (int)(s / 60); }
std::wstring HourMin(double t, int off) { int m = LocalMinuteOfDay(t, off); wchar_t b[16]; swprintf_s(b, L"%02d:%02d", m / 60, m % 60); return b; }

// ---------------------------------------------------------------- desenho
D2D1_COLOR_F C(float r, float g, float b, float a = 1) { return D2D1::ColorF(r, g, b, a); }
const D2D1_COLOR_F WHITE = { 1, 1, 1, 1 }, ORANGE = { 1, 0.584f, 0, 1 }, RED = { 1, 0.231f, 0.188f, 1 };

void Txt(ID2D1DeviceContext* dc, ID2D1SolidColorBrush* br, const std::wstring& s, float size, DWRITE_FONT_WEIGHT wgt,
         DWRITE_TEXT_ALIGNMENT al, D2D1_RECT_F r, D2D1_COLOR_F c, bool display = false) {
    IDWriteTextFormat* tf = nullptr;
    if (FAILED(cjk::Format(ui::dw, display ? L"SF Pro Display" : ui::family.c_str(), nullptr, wgt, DWRITE_FONT_STYLE_NORMAL,
                                        DWRITE_FONT_STRETCH_NORMAL, size, L"pt-br", &tf)) || !tf) return;
    tf->SetTextAlignment(al);
    tf->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    tf->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
    br->SetColor(c);
    dc->DrawText(s.c_str(), (UINT32)s.size(), tf, r, br, D2D1_DRAW_TEXT_OPTIONS_NONE);
    tf->Release();
}
float Width(const std::wstring& s, float size, DWRITE_FONT_WEIGHT wgt, bool display = false) {
    IDWriteTextFormat* tf = nullptr;
    if (FAILED(cjk::Format(ui::dw, display ? L"SF Pro Display" : ui::family.c_str(), nullptr, wgt, DWRITE_FONT_STYLE_NORMAL,
                                        DWRITE_FONT_STRETCH_NORMAL, size, L"pt-br", &tf)) || !tf) return 0;
    float w = ui::TextWidth(tf, s);
    tf->Release();
    return w;
}

ID2D1StrokeStyle* RoundCaps(ID2D1DeviceContext* dc) {
    ID2D1Factory* f = nullptr; dc->GetFactory(&f);
    ID2D1StrokeStyle* st = nullptr;
    if (f) { f->CreateStrokeStyle(D2D1::StrokeStyleProperties(D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND), nullptr, 0, &st); f->Release(); }
    return st;
}

ID2D1Geometry* Combine(ID2D1Factory* f, ID2D1Geometry* a, ID2D1Geometry* b, D2D1_COMBINE_MODE mode) {
    ID2D1PathGeometry* p = nullptr;
    if (a && b && SUCCEEDED(f->CreatePathGeometry(&p))) {
        ID2D1GeometrySink* s = nullptr;
        if (SUCCEEDED(p->Open(&s))) { a->CombineWithGeometry(b, mode, nullptr, s); s->Close(); s->Release(); }
    }
    if (a) a->Release();
    if (b) b->Release();
    return p;
}
ID2D1Geometry* Circle(ID2D1Factory* f, float x, float y, float r) {
    ID2D1EllipseGeometry* e = nullptr; f->CreateEllipseGeometry(D2D1::Ellipse({ x, y }, r, r), &e); return e;
}
// nuvem do SF Symbols: três bolhas sobre uma base arredondada (s = tamanho do símbolo)
ID2D1Geometry* Cloud(ID2D1Factory* f, float cx, float cy, float s) {
    ID2D1RoundedRectangleGeometry* rr = nullptr;
    f->CreateRoundedRectangleGeometry(D2D1::RoundedRect(D2D1::RectF(cx - 0.40f * s, cy + 0.02f * s, cx + 0.44f * s, cy + 0.25f * s), 0.115f * s, 0.115f * s), &rr);
    ID2D1Geometry* g = Combine(f, Circle(f, cx - 0.19f * s, cy + 0.05f * s, 0.20f * s), Circle(f, cx + 0.04f * s, cy - 0.06f * s, 0.27f * s), D2D1_COMBINE_MODE_UNION);
    g = Combine(f, g, Circle(f, cx + 0.26f * s, cy + 0.08f * s, 0.17f * s), D2D1_COMBINE_MODE_UNION);
    return Combine(f, g, rr, D2D1_COMBINE_MODE_UNION);
}
ID2D1Geometry* Moon(ID2D1Factory* f, float cx, float cy, float s) {
    return Combine(f, Circle(f, cx, cy, 0.32f * s), Circle(f, cx + 0.19f * s, cy - 0.13f * s, 0.27f * s), D2D1_COMBINE_MODE_EXCLUDE);
}

void Sun(ID2D1DeviceContext* dc, ID2D1SolidColorBrush* br, ID2D1StrokeStyle* st, float cx, float cy, float s, D2D1_COLOR_F c) {
    br->SetColor(c);
    dc->FillEllipse(D2D1::Ellipse({ cx, cy }, 0.2f * s, 0.2f * s), br);
    for (int i = 0; i < 8; i++) {
        float a = i * PI / 4, dx = std::sin(a), dy = -std::cos(a);
        dc->DrawLine({ cx + dx * 0.31f * s, cy + dy * 0.31f * s }, { cx + dx * 0.44f * s, cy + dy * 0.44f * s }, br, 0.075f * s, st);
    }
}

// símbolos do tempo no estilo multicolorido do SF Symbols (mono: tudo branco, para o vidro do modo escuro)
void DrawIcon(ID2D1DeviceContext* dc, ID2D1SolidColorBrush* br, Icon ic, float cx, float cy, float s, bool mono) {
    ID2D1Factory* f = nullptr; dc->GetFactory(&f);
    if (!f) return;
    ID2D1StrokeStyle* st = RoundCaps(dc);
    D2D1_COLOR_F yellow = mono ? WHITE : C(1, 0.84f, 0.04f), drop = mono ? WHITE : C(0.39f, 0.78f, 1), cloud = WHITE;
    auto fill = [&](ID2D1Geometry* g, D2D1_COLOR_F c) { if (g) { br->SetColor(c); dc->FillGeometry(g, br); g->Release(); } };
    float ccy = cy - 0.12f * s;  // nuvem mais alta quando tem algo caindo embaixo
    switch (ic) {
    case I_SUN: Sun(dc, br, st, cx, cy, s, yellow); break;
    case I_MOON: fill(Moon(f, cx, cy, s), WHITE); break;
    case I_PARTLY:
        Sun(dc, br, st, cx - 0.14f * s, cy - 0.14f * s, 0.78f * s, yellow);
        fill(Cloud(f, cx + 0.08f * s, cy + 0.06f * s, 0.82f * s), cloud);
        break;
    case I_PARTLY_NIGHT:
        fill(Moon(f, cx - 0.14f * s, cy - 0.16f * s, 0.72f * s), WHITE);
        fill(Cloud(f, cx + 0.08f * s, cy + 0.06f * s, 0.82f * s), cloud);
        break;
    case I_CLOUD: fill(Cloud(f, cx, cy, s), cloud); break;
    case I_FOG:
        fill(Cloud(f, cx, cy - 0.1f * s, 0.88f * s), cloud);
        br->SetColor(C(1, 1, 1, mono ? 1 : 0.85f));
        dc->DrawLine({ cx - 0.36f * s, cy + 0.28f * s }, { cx + 0.36f * s, cy + 0.28f * s }, br, 0.07f * s, st);
        dc->DrawLine({ cx - 0.26f * s, cy + 0.40f * s }, { cx + 0.30f * s, cy + 0.40f * s }, br, 0.07f * s, st);
        break;
    case I_DRIZZLE: case I_RAIN: case I_SNOW: case I_THUNDER: {
        fill(Cloud(f, cx, ccy, 0.92f * s), cloud);
        br->SetColor(ic == I_SNOW ? WHITE : drop);
        if (ic == I_THUNDER) {
            ID2D1PathGeometry* p = nullptr;
            if (SUCCEEDED(f->CreatePathGeometry(&p))) {
                ID2D1GeometrySink* sk = nullptr; p->Open(&sk);
                D2D1_POINT_2F pts[] = { { cx + 0.02f * s, cy + 0.12f * s }, { cx - 0.12f * s, cy + 0.33f * s }, { cx - 0.01f * s, cy + 0.33f * s },
                                        { cx - 0.06f * s, cy + 0.50f * s }, { cx + 0.12f * s, cy + 0.26f * s }, { cx + 0.01f * s, cy + 0.26f * s } };
                sk->BeginFigure(pts[0], D2D1_FIGURE_BEGIN_FILLED); sk->AddLines(pts + 1, 5); sk->EndFigure(D2D1_FIGURE_END_CLOSED);
                sk->Close(); sk->Release();
                br->SetColor(yellow); dc->FillGeometry(p, br); p->Release();
            }
            break;
        }
        for (int i = -1; i <= 1; i++) {
            float x = cx + i * 0.19f * s, y = cy + 0.22f * s;
            if (ic == I_RAIN) dc->DrawLine({ x + 0.04f * s, y }, { x - 0.04f * s, y + 0.2f * s }, br, 0.075f * s, st);
            else if (ic == I_DRIZZLE) { dc->FillEllipse(D2D1::Ellipse({ x, y + 0.06f * s }, 0.045f * s, 0.045f * s), br); dc->FillEllipse(D2D1::Ellipse({ x - 0.04f * s, y + 0.2f * s }, 0.045f * s, 0.045f * s), br); }
            else dc->FillEllipse(D2D1::Ellipse({ x, y + 0.12f * s + (i == 0 ? 0.06f * s : 0) }, 0.06f * s, 0.06f * s), br);
        }
        break;
    }
    }
    if (st) st->Release();
    f->Release();
}

ID2D1LinearGradientBrush* Gradient(ID2D1DeviceContext* dc, float y0, float y1, D2D1_COLOR_F a, D2D1_COLOR_F b) {
    D2D1_GRADIENT_STOP stops[] = { { 0, a }, { 1, b } };
    ID2D1GradientStopCollection* sc = nullptr; ID2D1LinearGradientBrush* lb = nullptr;
    dc->CreateGradientStopCollection(stops, 2, &sc);
    if (sc) { dc->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties({ 0, y0 }, { 0, y1 }), sc, &lb); sc->Release(); }
    return lb;
}
// céu do app Tempo: azul de dia, noite escura, cinza com nuvem ou chuva
void Sky(ID2D1DeviceContext* dc, float w, float h, int code, bool day) {
    D2D1_COLOR_F a, b;
    bool rain = code >= 51, cloudy = code == 3 || code == 45 || code == 48;
    if (day) {
        if (rain) { a = C(0.29f, 0.35f, 0.43f); b = C(0.45f, 0.51f, 0.59f); }
        else if (cloudy) { a = C(0.40f, 0.49f, 0.60f); b = C(0.58f, 0.66f, 0.75f); }
        else { a = C(0.16f, 0.40f, 0.74f); b = C(0.36f, 0.60f, 0.88f); }
    } else {
        if (rain || cloudy) { a = C(0.12f, 0.14f, 0.19f); b = C(0.24f, 0.27f, 0.33f); }
        else { a = C(0.03f, 0.06f, 0.16f); b = C(0.12f, 0.19f, 0.35f); }
    }
    if (auto* lb = Gradient(dc, 0, h, a, b)) { dc->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(0, 0, w, h), WidgetRadius(), WidgetRadius()), lb); lb->Release(); }
}

// mostrador analógico (relógio e relógio mundial)
// Tahoe, "Estilo de ícones e widgets" Transparente ou Tingido (macOS 26): o widget vira vidro claro e tudo por cima
// fica branco — os mostradores também (anel translúcido, ponteiros e números brancos)
bool g_vidroWidgets;
// Tahoe desktop widgets have their own appearance, independent of app icons.
bool IndependentWidgetStyle(){return liquid::On()&&!liquid::Golden();}
std::wstring WidgetStyle(){
    if(!IndependentWidgetStyle())return ui::IconStyle();
    auto s=shell::Setting(L"widget_appearance",L"padrao");
    return s==L"escuro"||s==L"transparente"||s==L"tingido"?s:L"padrao";
}
bool WidgetGlassDark(const std::wstring& style){
    return IndependentWidgetStyle()?ui::Dark():ui::IconVariantDark(style);
}
std::wstring WidgetAppearanceKey(){
    if(!IndependentWidgetStyle())return ui::IconStyleKey();
    return WidgetStyle()+L"/"+shell::Setting(L"destaque",L"azul");
}
void Face(ID2D1DeviceContext* dc, ID2D1SolidColorBrush* br, ID2D1StrokeStyle* st, float cx, float cy, float R,
          D2D1_COLOR_F face, D2D1_COLOR_F ink, float numSize, bool ticks, const SYSTEMTIME& t) {
    if (g_vidroWidgets) { face = C(1, 1, 1, 0.14f); ink = WHITE; }
    br->SetColor(face);
    dc->FillEllipse(D2D1::Ellipse({ cx, cy }, R, R), br);
    if (ticks) {
        D2D1_COLOR_F tc = ink; tc.a *= 0.35f; br->SetColor(tc);
        for (int i = 0; i < 60; i++) {
            if (i % 5 == 0) continue;
            float a = i * PI / 30, dx = std::sin(a), dy = -std::cos(a);
            dc->DrawLine({ cx + dx * R * 0.93f, cy + dy * R * 0.93f }, { cx + dx * R * 0.97f, cy + dy * R * 0.97f }, br, std::max(0.8f, R * 0.012f));
        }
    }
    float nr = R * (ticks ? 0.79f : 0.74f);
    for (int i = 1; i <= 12; i++) {
        float a = i * PI / 6, x = cx + std::sin(a) * nr, y = cy - std::cos(a) * nr;
        Txt(dc, br, std::to_wstring(i), numSize, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER,
            D2D1::RectF(x - numSize, y - numSize * 0.75f, x + numSize, y + numSize * 0.75f), ink);
    }
    float sec = t.wSecond + t.wMilliseconds / 1000.f;
    float mn = t.wMinute + sec / 60, hr = (t.wHour % 12) + mn / 60;
    auto hand = [&](float frac, float from, float to, float width) {
        float a = frac * 2 * PI, dx = std::sin(a), dy = -std::cos(a);
        dc->DrawLine({ cx + dx * from, cy + dy * from }, { cx + dx * to, cy + dy * to }, br, width, st);
    };
    br->SetColor(ink);
    hand(hr / 12, 0, R * 0.14f, std::max(1.2f, R * 0.028f));
    hand(hr / 12, R * 0.14f, R * 0.50f, R * 0.075f);
    hand(mn / 60, 0, R * 0.14f, std::max(1.2f, R * 0.028f));
    hand(mn / 60, R * 0.14f, R * 0.84f, R * 0.075f);
    dc->FillEllipse(D2D1::Ellipse({ cx, cy }, R * 0.06f, R * 0.06f), br);
    br->SetColor(ORANGE);
    hand(sec / 60, -R * 0.16f, R * 0.90f, std::max(1.f, R * 0.018f));
    dc->FillEllipse(D2D1::Ellipse({ cx, cy }, R * 0.045f, R * 0.045f), br);
    br->SetColor(face);
    dc->FillEllipse(D2D1::Ellipse({ cx, cy }, R * 0.017f, R * 0.017f), br);
}

// ---------------------------------------------------------------- relógio mundial
struct CityTz { std::wstring name, tz; };
std::vector<CityTz> Cities() {
    // ajustes.txt: relogioCidades=Cupertino|Pacific Standard Time;Tóquio|Tokyo Standard Time;...
    std::wstring s = shell::Setting(L"relogioCidades",
        L"Cupertino|Pacific Standard Time;Tóquio|Tokyo Standard Time;Sydney|AUS Eastern Standard Time;Paris|Romance Standard Time");
    std::vector<CityTz> v;
    size_t p = 0;
    while (p < s.size() && v.size() < 4) {
        size_t e = s.find(L';', p); if (e == std::wstring::npos) e = s.size();
        std::wstring item = s.substr(p, e - p);
        size_t bar = item.find(L'|');
        if (bar != std::wstring::npos) v.push_back({ item.substr(0, bar), item.substr(bar + 1) });
        p = e + 1;
    }
    return v;
}
bool TimeIn(const std::wstring& key, const SYSTEMTIME& utc, SYSTEMTIME& out) {
    static std::map<std::wstring, DYNAMIC_TIME_ZONE_INFORMATION> cache;
    auto it = cache.find(key);
    if (it == cache.end()) {
        DYNAMIC_TIME_ZONE_INFORMATION d{};
        for (DWORD i = 0; EnumDynamicTimeZoneInformation(i, &d) == ERROR_SUCCESS; i++)
            if (!_wcsicmp(d.TimeZoneKeyName, key.c_str())) { it = cache.emplace(key, d).first; break; }
        if (it == cache.end()) return false;
    }
    return SystemTimeToTzSpecificLocalTimeEx(&it->second, &utc, &out) != FALSE;
}
long long Minutes(const SYSTEMTIME& t) { FILETIME f; SystemTimeToFileTime(&t, &f); return (long long)(((ULONGLONG)f.dwHighDateTime << 32 | f.dwLowDateTime) / 600000000ULL); }

// uma cidade: o mostrador, o nome e, embaixo, "Hoje"/"Amanhã" e a diferença de horas (numa linha só se `junto`)
void WorldOne(ID2D1DeviceContext* dc, ID2D1SolidColorBrush* br, ID2D1StrokeStyle* st, const CityTz& c, const SYSTEMTIME& utc, const SYSTEMTIME& local,
              float cx, float cy, float R, float col, bool dark, bool junto) {
    SYSTEMTIME t;
    if (!TimeIn(c.tz, utc, t)) return;
    t.wMilliseconds = local.wMilliseconds;
    bool night = t.wHour < 6 || t.wHour >= 18;
    D2D1_COLOR_F face, ink;
    if (dark) { face = night ? C(0, 0, 0, 0.30f) : C(1, 1, 1, 0.88f); ink = night ? WHITE : C(0, 0, 0); }
    else { face = night ? C(0.23f, 0.23f, 0.24f) : WHITE; ink = night ? WHITE : C(0, 0, 0); }
    Face(dc, br, st, cx, cy, R, face, ink, R * 0.26f, false, t);
    float y = cy + R + 6;
    Txt(dc, br, Tr(c.name.c_str()), 12.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER, D2D1::RectF(cx - col / 2, y, cx + col / 2, y + 18), WHITE);
    long long diff = Minutes(t) - Minutes(local);
    int dayDiff = (int)((t.wYear * 10000 + t.wMonth * 100 + t.wDay) > (local.wYear * 10000 + local.wMonth * 100 + local.wDay)) -
                  (int)((t.wYear * 10000 + t.wMonth * 100 + t.wDay) < (local.wYear * 10000 + local.wMonth * 100 + local.wDay));
    D2D1_COLOR_F sub = C(1, 1, 1, 0.55f);
    std::wstring dia = dayDiff > 0 ? Tr(L"Amanhã") : dayDiff < 0 ? Tr(L"Ontem") : Tr(L"Hoje");
    long long ad = diff < 0 ? -diff : diff;
    wchar_t b[24];
    if (ad % 60) swprintf_s(b, Tr(L"%ls%lld:%02lld H"), diff < 0 ? L"−" : L"+", ad / 60, ad % 60);
    else swprintf_s(b, Tr(L"%ls%lld H"), diff < 0 ? L"−" : L"+", ad / 60);
    if (junto) Txt(dc, br, dia + L", " + b, 10, DWRITE_FONT_WEIGHT_MEDIUM, DWRITE_TEXT_ALIGNMENT_CENTER, D2D1::RectF(cx - col / 2, y + 18, cx + col / 2, y + 33), sub);
    else {
        Txt(dc, br, dia, 10, DWRITE_FONT_WEIGHT_MEDIUM, DWRITE_TEXT_ALIGNMENT_CENTER, D2D1::RectF(cx - col / 2, y + 18, cx + col / 2, y + 33), sub);
        Txt(dc, br, b, 10, DWRITE_FONT_WEIGHT_MEDIUM, DWRITE_TEXT_ALIGNMENT_CENTER, D2D1::RectF(cx - col / 2, y + 32, cx + col / 2, y + 47), sub);
    }
}

// pequeno: a primeira cidade grande; médio: as quatro numa fileira; grande: as quatro em 2 × 2
void PaintWorld(ID2D1DeviceContext* dc, ID2D1SolidColorBrush* br, ID2D1StrokeStyle* st, float w, float h, bool dark) {
    if (!dark) { br->SetColor(C(0.11f, 0.11f, 0.118f)); dc->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(0, 0, w, h), WidgetRadius(), WidgetRadius()), br); }
    SYSTEMTIME utc, local; GetSystemTime(&utc); GetLocalTime(&local);
    auto cities = Cities();
    if (cities.empty()) return;
    if (w < SMALL + 1) { WorldOne(dc, br, st, cities[0], utc, local, w / 2, 64, 46, w, dark, true); return; }
    if (h > SMALL + 1) {
        for (size_t i = 0; i < cities.size() && i < 4; i++) {
            float cx = w / 4 + (i % 2) * w / 2, cy = 72 + (i / 2) * (h / 2);
            WorldOne(dc, br, st, cities[i], utc, local, cx, cy, 50, w / 2, dark, true);
        }
        return;
    }
    float col = w / 4;
    for (size_t i = 0; i < cities.size(); i++) WorldOne(dc, br, st, cities[i], utc, local, col * (i + 0.5f), 60, 33, col, dark, false);
}

// ---------------------------------------------------------------- tempo
void PaintWeather(ID2D1DeviceContext* dc, ID2D1SolidColorBrush* br, float w, float h, bool dark) {
    Weather wx; { std::lock_guard<std::mutex> lk(g_mx); wx = g_wx; }
    wchar_t measure[8]{};bool imperial=GetLocaleInfoEx(LOCALE_NAME_USER_DEFAULT,LOCALE_IMEASURE,measure,8)&&measure[0]==L'1';
    auto unit=wxunits::Temperature(shell::Setting(L"weather_temp_unit_local",L"C"),imperial);
    auto display=[&](double c){return wxunits::Value(c,unit);};
    if (!dark) Sky(dc, w, h, wx.ok ? wx.code : 0, wx.ok ? wx.day : true);
    std::wstring city = Tr(City());  // a cidade padrão (inglês, cidade_padrao.h) no idioma do WacOS
    wchar_t b[64];
    if (w < SMALL + 1) {  // pequeno: a cidade, a temperatura grande e, embaixo, o ícone, a condição e a máxima/mínima
        dc->PushAxisAlignedClip(D2D1::RectF(0, 0, w - 12, h), D2D1_ANTIALIAS_MODE_ALIASED);
        Txt(dc, br, city, 14, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_LEADING, D2D1::RectF(16, 12, 400, 30), WHITE);
        dc->PopAxisAlignedClip();
        if (wx.ok) wcscpy_s(b,wxunits::Text(display(wx.temp),wxunits::Unit(unit)).c_str()); else wcscpy_s(b, L"--°");
        Txt(dc, br, b, 40, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_LEADING, D2D1::RectF(13, 30, w, 80), WHITE, true);
        if (!wx.ok) return;
        DrawIcon(dc, br, IconOf(wx.code, wx.day), 27, 104, 18, dark);
        Txt(dc, br, ConditionOf(wx.code, wx.day), 12, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_LEADING, D2D1::RectF(16, 118, w - 10, 136), WHITE);
        swprintf_s(b, Tr(L"Máx.: %ld° Mín.: %ld°"), lround(display(wx.hi)), lround(display(wx.lo)));
        Txt(dc, br, b, 12, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_LEADING, D2D1::RectF(16, 136, w - 10, 154), WHITE);
        return;
    }
    Txt(dc, br, city, 15, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_LEADING, D2D1::RectF(17, 12, 250, 32), WHITE);
    {   // seta de localização (location.fill)
        float x = 17 + Width(city, 15, DWRITE_FONT_WEIGHT_SEMI_BOLD) + 5, y = 22;
        ID2D1Factory* f = nullptr; dc->GetFactory(&f);
        ID2D1PathGeometry* p = nullptr;
        if (f && SUCCEEDED(f->CreatePathGeometry(&p))) {
            ID2D1GeometrySink* sk = nullptr; p->Open(&sk);
            D2D1_POINT_2F pts[] = { { x + 9, y - 5 }, { x + 5, y + 5 }, { x + 4, y + 1 }, { x, y } };
            sk->BeginFigure(pts[0], D2D1_FIGURE_BEGIN_FILLED); sk->AddLines(pts + 1, 3); sk->EndFigure(D2D1_FIGURE_END_CLOSED);
            sk->Close(); sk->Release();
            br->SetColor(WHITE); dc->FillGeometry(p, br); p->Release();
        }
        if (f) f->Release();
    }
    if (wx.ok) wcscpy_s(b,wxunits::Text(display(wx.temp),wxunits::Unit(unit)).c_str()); else wcscpy_s(b, L"--°");
    Txt(dc, br, b, 44, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_LEADING, D2D1::RectF(14, 32, 200, 86), WHITE, true);
    if (!wx.ok) {
        Txt(dc, br, Tr(L"Buscando o tempo…"), 13, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER, D2D1::RectF(0, 110, w, 140), C(1, 1, 1, 0.7f));
        return;
    }
    DrawIcon(dc, br, IconOf(wx.code, wx.day), w - 26, 24, 22, dark);
    Txt(dc, br, ConditionOf(wx.code, wx.day), 13, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_TRAILING, D2D1::RectF(120, 38, w - 17, 56), WHITE);
    swprintf_s(b, Tr(L"Máx.: %ld° Mín.: %ld°"), lround(display(wx.hi)), lround(display(wx.lo)));
    Txt(dc, br, b, 13, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_TRAILING, D2D1::RectF(120, 57, w - 17, 75), WHITE);
    // próximas horas: 6 no médio, 18 (três fileiras) no grande
    double now = (double)time(nullptr);
    size_t first = 0;
    while (first < wx.hours.size() && wx.hours[first].t <= now) first++;
    float pitch = (w - 34) / 6;
    int fileiras = h > SMALL + 1 ? 3 : 1;
    for (int f = 0; f < fileiras; f++) {
        float dy = f * 86.f;
        if (f) { br->SetColor(C(1, 1, 1, 0.18f)); dc->DrawLine({ 17, 86 + dy }, { w - 17, 86 + dy }, br, 1); }
        for (int i = 0; i < 6 && first + f * 6 + i < wx.hours.size(); i++) {
            auto& hr = wx.hours[first + f * 6 + i];
            float cx = 17 + pitch * (i + 0.5f);
            swprintf_s(b, L"%dh", LocalMinuteOfDay(hr.t, wx.utcOffset) / 60);
            Txt(dc, br, b, 11, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER, D2D1::RectF(cx - 30, 92 + dy, cx + 30, 108 + dy), C(1, 1, 1, 0.75f));
            DrawIcon(dc, br, IconOf(hr.code, hr.day), cx, 125 + dy, 21, dark);
            wcscpy_s(b,wxunits::Text(display(hr.temp),L"°").c_str());
            Txt(dc, br, b, 13, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER, D2D1::RectF(cx - 30, 144 + dy, cx + 30, 162 + dy), WHITE);
        }
    }
}

// ---------------------------------------------------------------- relógio
// pequeno: o mostrador; grande: o mostrador maior; médio: o mostrador à esquerda e a hora e a data por extenso à direita
void PaintClock(ID2D1DeviceContext* dc, ID2D1SolidColorBrush* br, ID2D1StrokeStyle* st, float w, float h, bool dark) {
    SYSTEMTIME t; GetLocalTime(&t);
    D2D1_COLOR_F face = dark ? C(0.07f,0.07f,0.08f,(liquid::On()&&!liquid::Golden()&&!g_vidroWidgets)?1.f:.92f) : WHITE, ink = dark ? WHITE : C(0, 0, 0);
    if (h > SMALL + 1) { Face(dc, br, st, w / 2, h / 2, 160, face, ink, 40, true, t); return; }
    if (w < SMALL + 1) { Face(dc, br, st, w / 2, h / 2, 75, face, ink, 20, true, t); return; }
    Face(dc, br, st, h / 2, h / 2, 75, face, ink, 20, true, t);
    D2D1_COLOR_F txt = dark ? WHITE : C(0, 0, 0, 0.85f), sub = dark ? C(1, 1, 1, 0.6f) : C(0, 0, 0, 0.5f);
    wchar_t b[16]; swprintf_s(b, L"%d:%02d", t.wHour, t.wMinute);
    Txt(dc, br, b, 44, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_LEADING, D2D1::RectF(h + 4, 42, w - 12, 96), txt, true);
    Txt(dc, br, idioma::Cap(idioma::DayName(t.wDayOfWeek)), 14, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_LEADING, D2D1::RectF(h + 6, 98, w - 12, 116), sub);
    Txt(dc, br, idioma::Date(t, 1), 13, DWRITE_FONT_WEIGHT_MEDIUM, DWRITE_TEXT_ALIGNMENT_LEADING, D2D1::RectF(h + 6, 116, w - 12, 134), sub);
}

// ---------------------------------------------------------------- calendário
void PaintCalendar(ID2D1DeviceContext* dc, ID2D1SolidColorBrush* br, float w, float h, bool dark) {
    if (!dark) { br->SetColor(WHITE); dc->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(0, 0, w, h), WidgetRadius(), WidgetRadius()), br); }
    static const wchar_t* months[] = { L"JANEIRO", L"FEVEREIRO", L"MARÇO", L"ABRIL", L"MAIO", L"JUNHO", L"JULHO", L"AGOSTO", L"SETEMBRO", L"OUTUBRO", L"NOVEMBRO", L"DEZEMBRO" };
    SYSTEMTIME t; GetLocalTime(&t);
    // médio: o dia da semana e o número grande à esquerda, o mês à direita; grande: o mês com tudo em dobro
    float k = h > SMALL + 1 ? 2.f : 1.f, ox = w > SMALL + 1 && h < SMALL + 1 ? w - SMALL : (w - SMALL * k) / 2;
    if (k == 1 && w > SMALL + 1) {
        Txt(dc, br, idioma::Cap(idioma::DayName(t.wDayOfWeek)), 13, DWRITE_FONT_WEIGHT_BOLD, DWRITE_TEXT_ALIGNMENT_LEADING, D2D1::RectF(18, 16, ox, 34), RED);
        Txt(dc, br, std::to_wstring(t.wDay), 72, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_LEADING, D2D1::RectF(14, 30, ox, 120), dark ? WHITE : C(0, 0, 0), true);
        br->SetColor(dark ? C(1, 1, 1, 0.15f) : C(0, 0, 0, 0.10f));
        dc->DrawLine({ ox, 18 }, { ox, h - 18 }, br, 1);
    }
    Txt(dc, br, Tr(months[t.wMonth - 1]), 11 * k, DWRITE_FONT_WEIGHT_BOLD, DWRITE_TEXT_ALIGNMENT_LEADING, D2D1::RectF(ox + 16 * k, 16 * k, w, 33 * k), RED);
    SYSTEMTIME f = t; f.wDay = 1; f.wHour = 12; FILETIME ft; SystemTimeToFileTime(&f, &ft); FileTimeToSystemTime(&ft, &f);
    int startDow = f.wDayOfWeek;
    static const int dim[] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
    int days = dim[t.wMonth - 1] + (t.wMonth == 2 && ((t.wYear % 4 == 0 && t.wYear % 100) || t.wYear % 400 == 0));
    int rows = (startDow + days + 6) / 7;
    D2D1_COLOR_F ink = dark ? WHITE : C(0, 0, 0), weekend = dark ? C(1, 1, 1, 0.45f) : C(0, 0, 0, 0.40f);
    std::wstring heads = idioma::En() ? L"SMTWTFS" : idioma::Pt() ? L"DSTQQSS" : L"";
    if (heads.empty())  // os outros idiomas: a inicial do nome mais curto do Windows ("D L M M J V S", "日月火水木金土")
        for (int c = 0; c < 7; c++) { std::wstring n = idioma::Cap(idioma::DayName(c, 2)); heads += n.empty() ? L'?' : n[0]; }
    float pitchX = 21.2f * k, x0 = ox + 21 * k, top = 44 * k, pitchY = (rows > 5 ? 17 : 19.8f) * k;
    for (int c = 0; c < 7; c++) {
        wchar_t s[2] = { heads[c], 0 };
        Txt(dc, br, s, 10 * k, DWRITE_FONT_WEIGHT_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER, D2D1::RectF(x0 + c * pitchX - 10 * k, top - 8 * k, x0 + c * pitchX + 10 * k, top + 8 * k),
            dark ? C(1, 1, 1, 0.55f) : C(0, 0, 0, 0.45f));
    }
    for (int d = 1; d <= days; d++) {
        int cell = startDow + d - 1, c = cell % 7, r = cell / 7;
        float cx = x0 + c * pitchX, cy = top + 20 * k + r * pitchY;
        bool today = d == t.wDay;
        if (today) { br->SetColor(RED); dc->FillEllipse(D2D1::Ellipse({ cx, cy }, 9 * k, 9 * k), br); }
        Txt(dc, br, std::to_wstring(d), 11 * k, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER, D2D1::RectF(cx - 11 * k, cy - 8 * k, cx + 11 * k, cy + 8 * k),
            today ? WHITE : (c == 0 || c == 6) ? weekend : ink);
    }
}

// ---------------------------------------------------------------- nascer e pôr do sol
void PaintSun(ID2D1DeviceContext* dc, ID2D1SolidColorBrush* br, ID2D1StrokeStyle* st, float w, float h, bool dark) {
    Weather wx; { std::lock_guard<std::mutex> lk(g_mx); wx = g_wx; }
    if (!dark) Sky(dc, w, h, 0, wx.ok ? wx.day : true);
    double now = (double)time(nullptr);
    bool toSunset = false; double ev = 0, other = 0;
    if (wx.ok) {
        if (now < wx.sunrise[0]) { ev = wx.sunrise[0]; other = wx.sunset[0]; }
        else if (now < wx.sunset[0]) { toSunset = true; ev = wx.sunset[0]; other = wx.sunrise[1]; }
        else { ev = wx.sunrise[1]; other = wx.sunset[1]; }
    }
    // cabeçalho
    float hx = 16;
    Sun(dc, br, st, hx + 6, 22, 13, WHITE);
    Txt(dc, br, toSunset ? Tr(L"PÔR DO SOL") : Tr(L"NASCER DO SOL"), 11, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_LEADING,
        D2D1::RectF(hx + 16, 14, w, 30), C(1, 1, 1, 0.92f));
    Txt(dc, br, wx.ok ? HourMin(ev, wx.utcOffset) : L"--:--", 30, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_LEADING,
        D2D1::RectF(hx - 1, 32, w, 68), WHITE, true);
    // curva do dia: meia-noite embaixo, meio-dia em cima; a linha do horizonte passa no nascer do sol
    float cy = 104, A = 18;
    auto yOf = [&](float u) { return cy + A * std::cos(2 * PI * u); };
    float horizon = wx.ok ? yOf(LocalMinuteOfDay(wx.sunrise[0], wx.utcOffset) / 1440.f) : cy;
    br->SetColor(C(1, 1, 1, 0.35f));
    dc->DrawLine({ 0, horizon }, { w, horizon }, br, 1);
    ID2D1Factory* f = nullptr; dc->GetFactory(&f);
    for (int pass = 0; pass < 2 && f; pass++) {  // abaixo do horizonte apagada, acima clara
        ID2D1PathGeometry* p = nullptr;
        if (FAILED(f->CreatePathGeometry(&p))) break;
        ID2D1GeometrySink* sk = nullptr; p->Open(&sk);
        sk->BeginFigure({ 0, yOf(0) }, D2D1_FIGURE_BEGIN_HOLLOW);
        for (int i = 1; i <= 96; i++) sk->AddLine({ w * i / 96.f, yOf(i / 96.f) });
        sk->EndFigure(D2D1_FIGURE_END_OPEN); sk->Close(); sk->Release();
        D2D1_RECT_F clip = pass == 0 ? D2D1::RectF(0, horizon, w, h) : D2D1::RectF(0, 0, w, horizon);
        dc->PushAxisAlignedClip(clip, D2D1_ANTIALIAS_MODE_ALIASED);
        br->SetColor(C(1, 1, 1, pass == 0 ? 0.30f : 0.85f));
        dc->DrawGeometry(p, br, 2, st);
        dc->PopAxisAlignedClip();
        p->Release();
    }
    if (f) f->Release();
    if (wx.ok) {
        float u = LocalMinuteOfDay(now, wx.utcOffset) / 1440.f, x = w * u, y = yOf(u);
        br->SetColor(C(1, 1, 1, 0.25f)); dc->FillEllipse(D2D1::Ellipse({ x, y }, 8, 8), br);
        br->SetColor(WHITE); dc->FillEllipse(D2D1::Ellipse({ x, y }, 5, 5), br);
        std::wstring bottom = std::wstring(toSunset ? Tr(L"Nascer do sol: ") : Tr(L"Pôr do sol: ")) + HourMin(other, wx.utcOffset);
        Txt(dc, br, bottom, 11, DWRITE_FONT_WEIGHT_MEDIUM, DWRITE_TEXT_ALIGNMENT_LEADING, D2D1::RectF(hx, 138, w, 156), C(1, 1, 1, 0.85f));
    }
}

// ---- Rich WEXSTATE3 helpers (Quotes, Notion Calendar, MDVinyl)
struct ExtArtCache {
    std::wstring path;
    FILETIME mtime{};
    UINT w = 0, h = 0;
    std::vector<BYTE> px;
};
std::map<std::wstring, ExtArtCache> g_extArt;
float g_vinylAngle = 0.f;
bool g_vinylSpinOn = false;
ULONGLONG g_vinylLastTick = 0;
std::wstring g_copiedWidgetId;
ULONGLONG g_copiedUntil = 0;

D2D1_COLOR_F ParseHexColor(const std::wstring& hex, D2D1_COLOR_F fb) {
    if (hex.size() == 7 && hex[0] == L'#') {
        unsigned rgb = 0;
        if (swscanf_s(hex.c_str() + 1, L"%6x", &rgb) == 1)
            return C(((rgb >> 16) & 0xFF) / 255.f, ((rgb >> 8) & 0xFF) / 255.f, (rgb & 0xFF) / 255.f, 1.f);
    }
    return fb;
}

ID2D1Bitmap* CreateExtArtBitmap(ID2D1DeviceContext* dc, const std::wstring& wid, const std::wstring& path) {
    if (!dc || path.empty()) return nullptr;
    WIN32_FILE_ATTRIBUTE_DATA fad{};
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &fad)) return nullptr;
    auto& e = g_extArt[wid];
    if (e.px.empty() || e.path != path ||
        e.mtime.dwLowDateTime != fad.ftLastWriteTime.dwLowDateTime ||
        e.mtime.dwHighDateTime != fad.ftLastWriteTime.dwHighDateTime) {
        e.px.clear(); e.w = 0; e.h = 0; e.path = path; e.mtime = fad.ftLastWriteTime;
        IWICImagingFactory* f = nullptr;
        if (SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&f)))) {
            IWICBitmapDecoder* dec = nullptr; IWICBitmapFrameDecode* fr = nullptr; IWICFormatConverter* cv = nullptr;
            if (SUCCEEDED(f->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnLoad, &dec)) &&
                SUCCEEDED(dec->GetFrame(0, &fr)) && SUCCEEDED(f->CreateFormatConverter(&cv)) &&
                SUCCEEDED(cv->Initialize(fr, GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr, 0, WICBitmapPaletteTypeCustom))) {
                UINT w = 0, h = 0; cv->GetSize(&w, &h);
                if (w > 0 && h > 0 && w <= 4096 && h <= 4096) {
                    e.px.resize((size_t)w * h * 4);
                    if (SUCCEEDED(cv->CopyPixels(nullptr, w * 4, (UINT)e.px.size(), e.px.data()))) { e.w = w; e.h = h; }
                    else e.px.clear();
                }
            }
            if (cv) cv->Release(); if (fr) fr->Release(); if (dec) dec->Release();
            f->Release();
        }
    }
    if (!e.w || !e.h || e.px.size() != (size_t)e.w * e.h * 4) return nullptr;
    ID2D1Bitmap* bmp = nullptr;
    auto bp = D2D1::BitmapProperties(D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
    if (FAILED(dc->CreateBitmap(D2D1::SizeU(e.w, e.h), e.px.data(), e.w * 4, bp, &bmp))) return nullptr;
    return bmp;
}

void DrawCoverBitmap(ID2D1DeviceContext* dc, ID2D1Bitmap* bmp, D2D1_RECT_F dst) {
    if (!bmp) return;
    auto sz = bmp->GetSize();
    if (sz.width <= 0 || sz.height <= 0) return;
    float dw = dst.right - dst.left, dh = dst.bottom - dst.top;
    float k = std::max(dw / sz.width, dh / sz.height);
    float cx = (dst.left + dst.right) * 0.5f, cy = (dst.top + dst.bottom) * 0.5f;
    dc->DrawBitmap(bmp, D2D1::RectF(cx - sz.width * k * 0.5f, cy - sz.height * k * 0.5f, cx + sz.width * k * 0.5f, cy + sz.height * k * 0.5f),
                   1.f, D2D1_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC);
}

void ExtCopyClipboard(const std::wstring& s) {
    if (s.empty() || !OpenClipboard(nullptr)) return;
    EmptyClipboard();
    size_t bytes = (s.size() + 1) * sizeof(wchar_t);
    HGLOBAL hg = GlobalAlloc(GMEM_MOVEABLE, bytes);
    if (hg) {
        void* dst = GlobalLock(hg);
        if (dst) { memcpy(dst, s.c_str(), bytes); GlobalUnlock(hg); SetClipboardData(CF_UNICODETEXT, hg); }
        else GlobalFree(hg);
    }
    CloseClipboard();
}

void SendMediaVk(WORD vk) {
    INPUT in[2]{};
    in[0].type = INPUT_KEYBOARD; in[0].ki.wVk = vk;
    in[1].type = INPUT_KEYBOARD; in[1].ki.wVk = vk; in[1].ki.dwFlags = KEYEVENTF_KEYUP;
    SendInput(2, in, sizeof(INPUT));
}

void PaintQuotesExt(ID2D1DeviceContext* dc, ID2D1SolidColorBrush* br, const Widget& w, const wex::State& st, bool dark) {
    auto ink = dark ? WHITE : C(.11f, .11f, .13f);
    auto muted = dark ? C(1, 1, 1, .62f) : C(.12f, .12f, .15f, .60f);
    auto accent = ParseHexColor(st.accent, ui::Accent());
    br->SetColor(g_vidroWidgets ? C(.06f, .07f, .09f, .06f) : dark ? C(.12f, .12f, .14f, 1.0f) : C(.98f, .975f, .96f, 1.0f));
    dc->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(0, 0, w.w, w.h), WidgetRadius(), WidgetRadius()), br);

    // Subtle editorial opening quotation mark
    Txt(dc, br, L"\u201C", 28, DWRITE_FONT_WEIGHT_BOLD, DWRITE_TEXT_ALIGNMENT_LEADING, D2D1::RectF(14, 6, 44, 38), C(accent.r, accent.g, accent.b, 0.72f));

    // Subtle cadence badge pill (top-right)
    std::wstring badge = st.badge.empty() ? L"DAILY" : st.badge;
    float bw = std::clamp(16.f + badge.size() * 5.8f, 44.f, 88.f);
    D2D1_RECT_F bRect = D2D1::RectF(w.w - 14 - bw, 12, w.w - 14, 30);
    br->SetColor(dark ? C(1, 1, 1, .11f) : C(0, 0, 0, .06f));
    dc->FillRoundedRectangle(D2D1::RoundedRect(bRect, 9, 9), br);
    Txt(dc, br, badge, 9.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER, D2D1::RectF(bRect.left, bRect.top + 2.5f, bRect.right, bRect.bottom), muted);

    // Prominent quote body (wrapped cleanly)
    bool med = w.w > SMALL + 10;
    std::wstring quote = !st.body.empty() ? st.body : (!st.value.empty() ? st.value : L"Simplicity is the ultimate sophistication.");
    float qSize = med ? (quote.size() > 120 ? 13.5f : 15.5f) : (quote.size() > 85 ? 11.5f : 13.f);
    auto* tf = ui::Format(qSize, DWRITE_FONT_WEIGHT_MEDIUM);
    if (tf) {
        tf->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
        tf->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        br->SetColor(ink);
        dc->DrawTextW(quote.c_str(), (UINT32)quote.size(), tf, D2D1::RectF(16, 32, w.w - 16, w.h - 38), br, D2D1_DRAW_TEXT_OPTIONS_CLIP);
        tf->Release();
    }

    // Attributed author / source (bottom-left) + subtle Copy/Refresh buttons (bottom-right)
    std::wstring author = !st.subtitle.empty() ? (L"\u2014 " + st.subtitle) : (!st.detail.empty() ? (L"\u2014 " + st.detail) : L"");
    bool copied = (g_copiedWidgetId == w.id && GetTickCount64() < g_copiedUntil);
    Txt(dc, br, copied ? L"Copied to clipboard" : author, 11, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_LEADING,
        D2D1::RectF(16, w.h - 30, w.w - 64, w.h - 10), copied ? accent : muted);

    // Action icons: Copy (x: w-54..w-34) and Refresh (x: w-32..w-12)
    br->SetColor(dark ? C(1, 1, 1, .10f) : C(0, 0, 0, .06f));
    dc->FillEllipse(D2D1::Ellipse({ w.w - 46, w.h - 21 }, 10, 10), br);
    dc->FillEllipse(D2D1::Ellipse({ w.w - 22, w.h - 21 }, 10, 10), br);
    Txt(dc, br, L"\u29C9", 10.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER, D2D1::RectF(w.w - 56, w.h - 29, w.w - 36, w.h - 12), muted);
    Txt(dc, br, L"\u21BB", 11.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER, D2D1::RectF(w.w - 32, w.h - 30, w.w - 12, w.h - 12), muted);
}

void PaintNotionExt(ID2D1DeviceContext* dc, ID2D1SolidColorBrush* br, const Widget& w, const wex::State& st, bool dark) {
    auto ink = dark ? WHITE : C(.10f, .10f, .12f);
    auto muted = dark ? C(1, 1, 1, .60f) : C(.12f, .12f, .15f, .58f);
    auto accent = ParseHexColor(st.accent, C(0.04f, 0.52f, 1.f));
    br->SetColor(g_vidroWidgets ? C(.06f, .07f, .09f, .06f) : dark ? C(.11f, .11f, .13f, 1.0f) : C(.98f, .98f, .99f, 1.0f));
    dc->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(0, 0, w.w, w.h), WidgetRadius(), WidgetRadius()), br);

    // Header: Accent indicator dot + View Name + subtle badge/offline pill
    br->SetColor(accent);
    dc->FillEllipse(D2D1::Ellipse({ 20, 21 }, 4.5f, 4.5f), br);
    std::wstring hdr = !st.title.empty() ? st.title : (w.ext ? w.ext->title : L"Notion Calendar");
    Txt(dc, br, hdr, 12.5f, DWRITE_FONT_WEIGHT_BOLD, DWRITE_TEXT_ALIGNMENT_LEADING, D2D1::RectF(30, 12, w.w - 72, 30), ink);
    std::wstring bdg = st.offline ? L"CACHED" : st.badge;
    if (!bdg.empty()) {
        float bw = std::clamp(14.f + bdg.size() * 5.6f, 44.f, 82.f);
        D2D1_RECT_F brct = D2D1::RectF(w.w - 14 - bw, 12, w.w - 14, 29);
        br->SetColor(st.offline ? C(1.f, 0.62f, 0.04f, 0.22f) : C(accent.r, accent.g, accent.b, 0.18f));
        dc->FillRoundedRectangle(D2D1::RoundedRect(brct, 8.5f, 8.5f), br);
        Txt(dc, br, bdg, 9.f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER, D2D1::RectF(brct.left, brct.top + 2, brct.right, brct.bottom),
            st.offline ? C(1.f, 0.68f, 0.18f) : accent);
    }

    float y = 36.f;
    // Week-strip variant: compact 7-day bar at top for medium/large
    if (st.variant == L"week-strip" && w.w > SMALL + 10) {
        SYSTEMTIME lt{}; GetLocalTime(&lt);
        static const wchar_t* DOW[7] = { L"S", L"M", L"T", L"W", L"T", L"F", L"S" };
        float cellW = (w.w - 32.f) / 7.f;
        FILETIME ft{}; SystemTimeToFileTime(&lt, &ft);
        ULARGE_INTEGER uiNow{ ft.dwLowDateTime, ft.dwHighDateTime };
        for (int i = 0; i < 7; i++) {
            int delta = i - lt.wDayOfWeek;
            ULARGE_INTEGER uiD{};
            uiD.QuadPart = uiNow.QuadPart + (LONGLONG)delta * 864000000000LL;
            FILETIME ftd{ uiD.LowPart, uiD.HighPart }; SYSTEMTIME sd{}; FileTimeToSystemTime(&ftd, &sd);
            float cx = 16.f + cellW * (i + 0.5f);
            bool today = (i == lt.wDayOfWeek);
            Txt(dc, br, DOW[i], 9.f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER, D2D1::RectF(cx - 14, y, cx + 14, y + 12), today ? accent : muted);
            if (today) {
                br->SetColor(accent);
                dc->FillEllipse(D2D1::Ellipse({ cx, y + 23 }, 10, 10), br);
            }
            Txt(dc, br, std::to_wstring(sd.wDay), 11.f, today ? DWRITE_FONT_WEIGHT_BOLD : DWRITE_FONT_WEIGHT_MEDIUM, DWRITE_TEXT_ALIGNMENT_CENTER,
                D2D1::RectF(cx - 14, y + 15, cx + 14, y + 31), today ? WHITE : ink);
        }
        y += 38.f;
        br->SetColor(dark ? C(1, 1, 1, .10f) : C(0, 0, 0, .08f));
        dc->FillRectangle(D2D1::RectF(16, y, w.w - 16, y + 1), br);
        y += 6.f;
    }

    if (st.items.empty()) {
        std::wstring emptyMsg = !st.detail.empty() ? st.detail : L"No upcoming items";
        Txt(dc, br, emptyMsg, 12.f, DWRITE_FONT_WEIGHT_MEDIUM, DWRITE_TEXT_ALIGNMENT_CENTER, D2D1::RectF(16, y + 20, w.w - 16, w.h - 24), muted);
        return;
    }

    bool compact = (w.w <= SMALL + 10);
    float rowH = (w.h > SMALL + 10) ? 36.f : 30.f;
    int maxRows = std::max(1, (int)((w.h - y - 12.f) / rowH));
    for (int i = 0; i < (int)st.items.size() && i < maxRows; i++) {
        const auto& it = st.items[i];
        bool isDone = (it.status == L"done" || it.status == L"checked");
        bool isTask = (it.status == L"todo" || isDone || st.variant == L"tasks-focus");
        float cy = y + rowH * 0.5f;
        // Subtle card strip background
        br->SetColor(dark ? C(1, 1, 1, .06f) : C(0, 0, 0, .04f));
        dc->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(14, y + 2, w.w - 14, y + rowH - 3), 8, 8), br);

        if (isTask) {
            D2D1_POINT_2F cc{ 27, cy };
            if (isDone) {
                br->SetColor(accent);
                dc->FillEllipse(D2D1::Ellipse(cc, 6.5f, 6.5f), br);
                Txt(dc, br, L"\u2713", 9.f, DWRITE_FONT_WEIGHT_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER, D2D1::RectF(cc.x - 7, cc.y - 6.5f, cc.x + 7, cc.y + 6.5f), WHITE);
            } else {
                br->SetColor(accent);
                dc->DrawEllipse(D2D1::Ellipse(cc, 6.f, 6.f), br, 1.5f);
            }
        } else {
            br->SetColor(accent);
            dc->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(19, y + 6, 22.5f, y + rowH - 7), 1.75f, 1.75f), br);
        }

        float textL = isTask ? 39.f : 29.f;
        float textR = compact ? (w.w - 18.f) : (w.w - 86.f);
        Txt(dc, br, it.title, 11.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_LEADING,
            D2D1::RectF(textL, y + 4, textR, y + rowH - 12), isDone ? muted : ink);
        if (!compact && !it.time.empty()) {
            Txt(dc, br, it.time, 10.f, DWRITE_FONT_WEIGHT_MEDIUM, DWRITE_TEXT_ALIGNMENT_TRAILING,
                D2D1::RectF(w.w - 84.f, y + 6, w.w - 20.f, y + rowH - 6), muted);
        } else if (compact && !it.time.empty()) {
            Txt(dc, br, it.time, 9.5f, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_LEADING,
                D2D1::RectF(textL, y + rowH - 14, w.w - 18.f, y + rowH - 2), muted);
        } else if (!compact && !it.meta.empty()) {
            Txt(dc, br, it.meta, 9.5f, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_LEADING,
                D2D1::RectF(textL, y + rowH - 15, textR, y + rowH - 3), muted);
        }
        y += rowH;
    }
}

void PaintVinylDisc(ID2D1DeviceContext* dc, ID2D1SolidColorBrush* br, ID2D1Bitmap* art, D2D1_POINT_2F c, float rad, float angleDeg, bool playing) {
    // Outer vinyl record body
    br->SetColor(C(.06f, .06f, .07f, .98f));
    dc->FillEllipse(D2D1::Ellipse(c, rad, rad), br);
    // Concentric micro-grooves
    for (float f = 0.90f; f >= 0.48f; f -= 0.10f) {
        br->SetColor(C(1, 1, 1, 0.07f));
        dc->DrawEllipse(D2D1::Ellipse(c, rad * f, rad * f), br, 0.7f);
    }
    // Subtle specular rim highlight
    br->SetColor(C(1, 1, 1, 0.16f));
    dc->DrawEllipse(D2D1::Ellipse(c, rad - 0.8f, rad - 0.8f), br, 1.0f);

    // Rotating center artwork label
    float lblR = rad * 0.42f;
    D2D1_MATRIX_3X2_F oldTx; dc->GetTransform(&oldTx);
    dc->SetTransform(D2D1::Matrix3x2F::Rotation(angleDeg, c) * oldTx);
    if (art) {
        ID2D1Factory* f = nullptr; dc->GetFactory(&f);
        ID2D1EllipseGeometry* eg = nullptr; f->CreateEllipseGeometry(D2D1::Ellipse(c, lblR, lblR), &eg);
        ID2D1Layer* lyr = nullptr; dc->CreateLayer(nullptr, &lyr);
        dc->PushLayer(D2D1::LayerParameters(D2D1::InfiniteRect(), eg), lyr);
        DrawCoverBitmap(dc, art, D2D1::RectF(c.x - lblR, c.y - lblR, c.x + lblR, c.y + lblR));
        dc->PopLayer(); lyr->Release(); eg->Release(); f->Release();
    } else {
        br->SetColor(C(0.88f, 0.25f, 0.28f, 0.92f));
        dc->FillEllipse(D2D1::Ellipse(c, lblR, lblR), br);
    }
    // Tiny spinning orientation notch on label so rotation is subtly visible even without art
    br->SetColor(C(1, 1, 1, 0.45f));
    dc->FillEllipse(D2D1::Ellipse({ c.x, c.y - lblR * 0.65f }, 1.6f, 1.6f), br);
    dc->SetTransform(oldTx);

    // Center spindle hole
    br->SetColor(C(.12f, .12f, .14f, 1.f));
    dc->FillEllipse(D2D1::Ellipse(c, rad * 0.11f, rad * 0.11f), br);
    br->SetColor(C(1, 1, 1, 0.25f));
    dc->DrawEllipse(D2D1::Ellipse(c, rad * 0.11f, rad * 0.11f), br, 0.8f);

    // Subtle tonearm pivoting onto record when playing
    D2D1_POINT_2F pivot{ c.x + rad * 0.78f, c.y - rad * 0.72f };
    D2D1_POINT_2F tip = playing ? D2D1_POINT_2F{ c.x + rad * 0.42f, c.y + rad * 0.28f }
                                : D2D1_POINT_2F{ c.x + rad * 0.88f, c.y + rad * 0.16f };
    br->SetColor(C(.82f, .84f, .88f, 0.85f));
    dc->DrawLine(pivot, tip, br, 2.0f);
    dc->FillEllipse(D2D1::Ellipse(pivot, 4.0f, 4.0f), br);
}

void PaintVinylExt(ID2D1DeviceContext* dc, ID2D1SolidColorBrush* br, const Widget& w, const wex::State& st, bool dark) {
    auto ink = dark ? WHITE : C(.10f, .10f, .12f);
    auto muted = dark ? C(1, 1, 1, .64f) : C(.12f, .12f, .15f, .62f);
    br->SetColor(g_vidroWidgets ? C(.06f, .07f, .09f, .07f) : dark ? C(.10f, .10f, .12f, 1.0f) : C(.97f, .97f, .99f, 1.0f));
    dc->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(0, 0, w.w, w.h), WidgetRadius(), WidgetRadius()), br);

    ID2D1Bitmap* art = CreateExtArtBitmap(dc, w.id, st.art);
    float angle = st.playing ? g_vinylAngle : 0.f;
    std::wstring title  = !st.title.empty() ? st.title : L"Nothing Playing";
    std::wstring artist = !st.subtitle.empty() ? st.subtitle : (!st.detail.empty() ? st.detail : L"Play music or podcasts");

    auto drawSleeve = [&](D2D1_RECT_F r, float rad) {
        if (art) {
            ID2D1Factory* f = nullptr; dc->GetFactory(&f);
            ID2D1RoundedRectangleGeometry* rg = nullptr; f->CreateRoundedRectangleGeometry(D2D1::RoundedRect(r, rad, rad), &rg);
            ID2D1Layer* lyr = nullptr; dc->CreateLayer(nullptr, &lyr);
            dc->PushLayer(D2D1::LayerParameters(D2D1::InfiniteRect(), rg), lyr);
            DrawCoverBitmap(dc, art, r);
            dc->PopLayer(); lyr->Release(); rg->Release(); f->Release();
        } else {
            br->SetColor(dark ? C(1, 1, 1, .12f) : C(0, 0, 0, .08f));
            dc->FillRoundedRectangle(D2D1::RoundedRect(r, rad, rad), br);
            Txt(dc, br, L"\u266B", (r.right - r.left) * 0.36f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER,
                D2D1::RectF(r.left, (r.top + r.bottom) * 0.5f - 18, r.right, (r.top + r.bottom) * 0.5f + 18), muted);
        }
        br->SetColor(C(1, 1, 1, 0.22f));
        dc->DrawRoundedRectangle(D2D1::RoundedRect(r, rad, rad), br, 0.9f);
    };

    auto drawControls = [&](float cx, float cy, float spread) {
        br->SetColor(dark ? C(1, 1, 1, .14f) : C(0, 0, 0, .08f));
        dc->FillEllipse(D2D1::Ellipse({ cx, cy }, 15, 15), br);
        Txt(dc, br, L"\u23EE", 12.f, DWRITE_FONT_WEIGHT_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER, D2D1::RectF(cx - spread - 16, cy - 10, cx - spread + 16, cy + 10), ink);
        Txt(dc, br, st.playing ? L"\u23F8" : L"\u25B6", 13.f, DWRITE_FONT_WEIGHT_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER, D2D1::RectF(cx - 14, cy - 10, cx + 14, cy + 10), ink);
        Txt(dc, br, L"\u23ED", 12.f, DWRITE_FONT_WEIGHT_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER, D2D1::RectF(cx + spread - 16, cy - 10, cx + spread + 16, cy + 10), ink);
    };

    bool isSmall  = (w.w <= SMALL + 10);
    bool isLarge  = (w.h > SMALL + 10);
    if (isSmall) {
        // Small (170x170): record sleeve left + peeking spinning vinyl right, track title + controls bottom
        PaintVinylDisc(dc, br, art, { 112, 54 }, 40, angle, st.playing);
        drawSleeve(D2D1::RectF(16, 14, 96, 94), 10);
        Txt(dc, br, title, 12.f, DWRITE_FONT_WEIGHT_BOLD, DWRITE_TEXT_ALIGNMENT_LEADING, D2D1::RectF(14, 100, w.w - 14, 118), ink);
        Txt(dc, br, artist, 10.f, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_LEADING, D2D1::RectF(14, 117, w.w - 14, 132), muted);
        drawControls(w.w * 0.5f, w.h - 21.f, 40.f);
    } else if (!isLarge) {
        // Medium (364x170): sleeve + peeking spinning vinyl on left, title/artist/progress/controls on right
        PaintVinylDisc(dc, br, art, { 132, 85 }, 58, angle, st.playing);
        drawSleeve(D2D1::RectF(16, 25, 136, 145), 12);
        float tx = 202.f;
        Txt(dc, br, st.playing ? L"NOW PLAYING" : L"VINYL PLAYER", 9.f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_LEADING, D2D1::RectF(tx, 18, w.w - 16, 32), muted);
        Txt(dc, br, title, 15.f, DWRITE_FONT_WEIGHT_BOLD, DWRITE_TEXT_ALIGNMENT_LEADING, D2D1::RectF(tx, 34, w.w - 16, 56), ink);
        Txt(dc, br, artist, 12.f, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_LEADING, D2D1::RectF(tx, 58, w.w - 16, 76), muted);
        if (st.progress >= 0) {
            br->SetColor(dark ? C(1, 1, 1, .16f) : C(0, 0, 0, .10f));
            dc->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(tx, 90, w.w - 18, 94), 2, 2), br);
            if (st.progress > 0) {
                br->SetColor(ui::Accent());
                dc->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(tx, 90, tx + (w.w - 18 - tx) * st.progress / 100.f, 94), 2, 2), br);
            }
        }
        drawControls((tx + w.w - 16) * 0.5f, w.h - 32.f, 44.f);
    } else {
        // Large (364x356): hero record sleeve + large spinning vinyl top half, rich metadata + controls bottom
        PaintVinylDisc(dc, br, art, { 242, 118 }, 88, angle, st.playing);
        drawSleeve(D2D1::RectF(24, 26, 208, 210), 14);
        Txt(dc, br, title, 17.f, DWRITE_FONT_WEIGHT_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER, D2D1::RectF(20, 224, w.w - 20, 248), ink);
        Txt(dc, br, artist, 13.f, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_CENTER, D2D1::RectF(20, 250, w.w - 20, 270), muted);
        if (st.progress >= 0) {
            br->SetColor(dark ? C(1, 1, 1, .16f) : C(0, 0, 0, .10f));
            dc->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(32, 282, w.w - 32, 287), 2.5f, 2.5f), br);
            if (st.progress > 0) {
                br->SetColor(ui::Accent());
                dc->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(32, 282, 32 + (w.w - 64) * st.progress / 100.f, 287), 2.5f, 2.5f), br);
            }
        }
        drawControls(w.w * 0.5f, w.h - 34.f, 62.f);
    }
    if (art) art->Release();
}

void PaintExtension(ID2D1DeviceContext* dc,ID2D1SolidColorBrush* br,const Widget& w,bool dark) {
    if(!w.ext)return;
    auto state=wex::Current(*w.ext);
    if (state.tmpl == L"quotes") { PaintQuotesExt(dc, br, w, state, dark); return; }
    if (state.tmpl == L"notion") { PaintNotionExt(dc, br, w, state, dark); return; }
    if (state.tmpl == L"vinyl")  { PaintVinylExt(dc, br, w, state, dark); return; }
    auto ink=dark?WHITE:C(.10f,.10f,.12f), muted=dark?C(1,1,1,.65f):C(.1f,.1f,.12f,.65f);
    br->SetColor(g_vidroWidgets?C(.06f,.07f,.09f,.06f):dark?C(.12f,.12f,.14f,1.0f):C(.97f,.97f,.99f,1.0f));
    dc->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(0,0,w.w,w.h),WidgetRadius(),WidgetRadius()),br);
    Txt(dc,br,w.ext->title,13,DWRITE_FONT_WEIGHT_SEMI_BOLD,DWRITE_TEXT_ALIGNMENT_LEADING,D2D1::RectF(16,12,w.w-16,38),muted);
    Txt(dc,br,state.value,32,DWRITE_FONT_WEIGHT_SEMI_BOLD,DWRITE_TEXT_ALIGNMENT_LEADING,D2D1::RectF(16,44,w.w-16,w.h-42),ink);
    Txt(dc,br,state.detail,12,DWRITE_FONT_WEIGHT_NORMAL,DWRITE_TEXT_ALIGNMENT_LEADING,D2D1::RectF(16,w.h-40,w.w-16,w.h-12),muted);
    if(state.progress>=0){
        const float y=w.h-49, width=w.w-32;
        br->SetColor(dark?C(1,1,1,.18f):C(0,0,0,.12f));
        dc->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(16,y,w.w-16,y+6),3,3),br);
        if(state.progress>0){br->SetColor(ui::Accent());dc->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(16,y,16+width*state.progress/100.f,y+6),3,3),br);}
    }
}
// ---------------------------------------------------------------- janelas
void Paint(Widget& wd) {
    if (!wd.on || !wd.wnd || wd.rc<0) return;
    float sc = wd.renderScale;
    int wpx = (int)std::lround(wd.w * sc), hpx = (int)std::lround(wd.h * sc);
    auto* dc = ui::GpuBegin(wd.s, wpx, hpx, sc);
    if (!dc) return;
    ID2D1SolidColorBrush* br = nullptr;
    dc->CreateSolidColorBrush(WHITE, &br);
    ID2D1StrokeStyle* st = RoundCaps(dc);
    std::wstring est = WidgetStyle();  // Tahoe/Golden Gate: Aparência > Estilo de ícones e widgets (Escuro "Auto" incluído)
    // Só há vidro de verdade com o backdrop ligado e sem "Reduzir transparência": com ela a tinta vira cor sólida
    // (AdjustAlpha = 1) e o vidro claro do Transparente saía BRANCO, com o conteúdo branco por cima: só sobravam o
    // ponteiro laranja dos segundos e o vermelho do calendário (prints do Discord, 19/11/2026). Aí o widget volta
    // ao desenho normal do tema claro/escuro.
    g_vidroWidgets = (est == L"transparente" || est == L"tingido") && wd.glass && !backdrop::Current().reduce;
    const bool tahoe=liquid::On()&&!liquid::Golden();
    const bool glassDark=WidgetGlassDark(est);
    bool dark = g_dark || g_vidroWidgets || (tahoe&&est==L"escuro");
    const bool opaqueTahoe=tahoe&&!g_vidroWidgets&&wd.kind!=K_CLOCK;
    if(br&&tahoe&&!g_vidroWidgets&&dark&&wd.kind==K_WEATHER){
        br->SetColor(C(.035f,.10f,.17f,1.0f));
        dc->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(0,0,wd.w,wd.h),WidgetRadius(),WidgetRadius()),br);
    }
    if(br&&opaqueTahoe&&wd.kind!=K_WEATHER&&wd.kind!=K_SUN&&wd.kind!=K_EXTENSION){
        auto face=dark?C(.10f,.10f,.12f):C(.95f,.95f,.97f);
        br->SetColor(face);
        dc->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(0,0,wd.w,wd.h),WidgetRadius(),WidgetRadius()),br);
    }
    if (br) {
        switch (wd.kind) {
        case K_WORLD: PaintWorld(dc, br, st, wd.w, wd.h, dark); break;
        case K_WEATHER: PaintWeather(dc, br, wd.w, wd.h, dark); break;
        case K_CLOCK: PaintClock(dc, br, st, wd.w, wd.h, dark); break;
        case K_CALENDAR: PaintCalendar(dc, br, wd.w, wd.h, dark); break;
        case K_SUN: PaintSun(dc, br, st, wd.w, wd.h, tahoe&&!g_vidroWidgets?false:dark); break;
        case K_EXTENSION: PaintExtension(dc,br,wd,dark);break;
        }
        // When Liquid Glass backdrop is active on Clear/Tinted widgets, backdrop::SpecFor already renders
        // the razor-sharp 45-deg Tahoe chamfer rim — do NOT stack a second muddy D2D rim on top.
        if (liquid::On()&&!opaqueTahoe&&!(g_vidroWidgets&&backdrop::Liquid())) liquid::Rim(dc,D2D1::RectF(0,0,wd.w,wd.h),WidgetRadius(),dark,g_vidroWidgets?1.0f:(tahoe?.65f:.9f),g_vidroWidgets?1.25f:1.f);
        else if (dark&&!g_vidroWidgets) {  // subtle hairline on opaque dark cards
            br->SetColor(C(1, 1, 1, 0.10f));
            dc->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(0.5f, 0.5f, wd.w - 0.5f, wd.h - 0.5f), WidgetRadius() - 0.5f, WidgetRadius() - 0.5f), br, 1);
        }
        br->Release();
    }
    if (st) st->Release();
    ui::GpuEnd(wd.s);
    D2D1_COLOR_F tint = dark ? C(0.10f, 0.10f, 0.11f, 0.38f)
                      : wd.kind == K_CLOCK ? C(0.96f, 0.95f, 1.0f, 0.30f) : C(1, 1, 1, 0);
    if (g_vidroWidgets) {  // Clean Tahoe Clear & Tinted optical glass tint
        if (est == L"tingido") { D2D1_COLOR_F a = ui::Accent(); tint = C(a.r * 0.58f, a.g * 0.58f, a.b * 0.58f, 0.20f); }
        else tint = C(0.05f, 0.06f, 0.08f, glassDark ? 0.18f : 0.08f);
    }
    if(opaqueTahoe)tint=dark?C(.10f,.10f,.12f,1):C(.95f,.95f,.97f,1);
    if(tahoe&&!g_vidroWidgets&&wd.kind==K_CLOCK)tint=C(.96f,.95f,1.f,.30f);
    if (wd.glass) {
        struct BdKey { int w = 0, h = 0; bool vidro = false, dark = false; std::wstring est; };
        static std::map<HWND, BdKey> bdCache;
        auto& bk = bdCache[wd.back];
        if (bk.w != wpx || bk.h != hpx || bk.vidro != g_vidroWidgets || bk.dark != dark || bk.est != est) {
            bk = { wpx, hpx, g_vidroWidgets, dark, est };
            if (g_vidroWidgets && liquid::On()) {
                std::vector<backdrop::Piece> pcs = { { 0.f, 0.f, (float)wpx, (float)hpx, WidgetRadius() * sc } };
                backdrop::SetPiecesStable(wd.back, (float)wpx, (float)hpx, pcs, tint, 18.f, true);
            } else {
                backdrop::Set(wd.back, (float)wpx, (float)hpx, WidgetRadius() * sc, tint);
            }
        }
    }
}

void PaintAll() { for (auto& w : g_w) Paint(w); }

// a janela mais alta da área de trabalho (Progman / WorkerW): os widgets ficam logo acima dela
HWND DesktopTop() {
    for (HWND w = GetTopWindow(nullptr); w; w = GetWindow(w, GW_HWNDNEXT)) {
        wchar_t c[32] = {}; GetClassNameW(w, c, 32);
        if (mesa::IsDeskClass(c) && IsWindowVisible(w)) return w;
    }
    return nullptr;
}
bool IsOurs(HWND h) { if (h && h == g_ghost) return true; for (auto& w : g_w) if (w.wnd == h || w.back == h) return true; return false; }

bool StageWidgetsVisible(){return !palco::On()||revelar::DesktopShown()||shell::Setting(L"palco_widgets",L"1")!=L"0";}
void PlaceAtDesktop(Widget& wd) {
    if(!StageWidgetsVisible())return;
    HWND desk = DesktopTop();
    HWND above = desk ? GetWindow(desk, GW_HWNDPREV) : nullptr;
    while (above && IsOurs(above)) above = GetWindow(above, GW_HWNDPREV);  // acima dos outros widgets também
    g_placing = true;
    SetWindowPos(wd.wnd, above ? above : HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    SetWindowPos(wd.back, wd.wnd, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    g_placing = false;
}
// alguém (o Explorer, "mostrar a mesa") pôs a mesa por cima dos widgets?
bool BelowDesktop(const Widget& wd) {
    for (HWND w = GetTopWindow(nullptr); w; w = GetWindow(w, GW_HWNDNEXT)) {
        if (w == wd.wnd) return false;
        wchar_t c[32] = {}; GetClassNameW(w, c, 32);
        if (mesa::IsDeskClass(c) && IsWindowVisible(w)) return true;
    }
    return false;
}

// ---------------------------------------------------------------- grade
// Como no Mac: os widgets se encaixam em casas de 170 pt com 16 pt entre elas, contadas a partir do canto
// superior direito da tela (o médio ocupa duas casas). Arrastando, uma sombra mostra a casa livre mais perto
// e desliza até ela; ao soltar, o widget vai para a casa com a mola do sistema.
const float PITCH = SMALL + GAP;
const float SPRING_RESPONSE = 0.40f, SPRING_DAMPING = 0.86f;
const UINT WM_WG_FRAME = WM_APP + 61;

bool g_gridLeft=false;
struct Grid { float left, top, right, bottom, sc; int cols; };
Grid GridNow(HWND h,const Widget* prospective=nullptr,wchar_t size=0) {
    auto mon=MonitorFromPoint({0,0},MONITOR_DEFAULTTOPRIMARY);
    RECT r=shell::WorkAreaFor(mon);
    float dpi=ui::Scale(g_timer?g_timer:h);
    if(dpi<=0)dpi=1;
    float W=(r.right-r.left)/dpi,H=(r.bottom-r.top)/dpi;
    int minCols=1;
    std::vector<std::pair<int,int>> shapes;
    for(auto& w:g_w)if(w.on||&w==prospective){
        int c=&w==prospective?(size==L'p'?1:2):(w.w>SMALL+1?2:1);
        int rr=&w==prospective?(size==L'g'?2:1):(w.h>SMALL+1?2:1);
        minCols=std::max(minCols,c);shapes.emplace_back(c,rr);
    }
    // Compute columns at the actual isotropic widget scale (0.80x) so the grid spans 100% of the desktop width.
    const float baseFactor = .80f;
    int n=std::max(minCols,(int)std::ceil((W/baseFactor-2*MARGIN+GAP)/PITCH));
    n=std::clamp(n,1,128);
    // One isotropic scale for widgets AND pitch; no uneven gaps around wide widgets.
    float factor=std::min(baseFactor,W/(2*MARGIN+n*PITCH-GAP));
    std::stable_sort(shapes.begin(),shapes.end(),[](auto a,auto b){return a.first*a.second>b.first*b.second;});
    // Compute rows by the same first-fit packing used by the compact fallback.
    // ceil(total area / columns) alone underestimates rows for 2x2 widgets.
    std::vector<std::vector<bool>> occupied(10,std::vector<bool>(n,false));
    int rows=1;
    for(auto [cw,ch]:shapes){
        bool placed=false;
        for(int y=0;y+ch<=10&&!placed;y++)for(int x=0;x+cw<=n&&!placed;x++){
            bool free=true;
            for(int j=y;j<y+ch;j++)for(int i=x;i<x+cw;i++)if(occupied[j][i])free=false;
            if(!free)continue;
            for(int j=y;j<y+ch;j++)for(int i=x;i<x+cw;i++)occupied[j][i]=true;
            rows=std::max(rows,y+ch);placed=true;
        }
    }
    factor=std::min(factor,H/(2*MARGIN+rows*PITCH-GAP));
    factor=std::max(.05f,factor);
    float sc=dpi*factor;
    int fullCols=std::clamp((int)std::floor(((r.right-r.left)/sc-2*MARGIN+GAP)/PITCH),minCols,128);
    return {r.left/sc,r.top/sc,r.right/sc,r.bottom/sc,sc,fullCols};
}
int Cols(const Widget& w) { return w.w>SMALL+1?2:1; }
int Rows(const Widget& w) { return w.h>SMALL+1?2:1; }
int Colunas(const Grid& g) { return g.cols; }
int MaxRc(const Grid& g,const Widget& w){return Colunas(g)-Cols(w);}
int MaxRow(const Grid& g,const Widget& w){return (int)std::floor((g.bottom-g.top-2*MARGIN-w.h+.01f)/PITCH);}
POINT CellPx(const Grid& g,const Widget& w,int rc,int row){
    float x=g.right-MARGIN-w.w-rc*PITCH,y=g.top+MARGIN+row*PITCH;
    return {(LONG)std::lround(x*g.sc),(LONG)std::lround(y*g.sc)};
}
bool Overlaps(const Widget& w, int rc, int row,const Widget* exclude=nullptr) {
    int a0 = rc, a1 = rc + Cols(w) - 1, r0 = row, r1 = row + Rows(w) - 1;
    for (auto& o : g_w) {
        if (&o == &w || &o==exclude || !o.on || o.rc < 0) continue;
        int b0 = o.rc, b1 = o.rc + Cols(o) - 1, s0 = o.row, s1 = o.row + Rows(o) - 1;
        if (a0 <= b1 && b0 <= a1 && r0 <= s1 && s0 <= r1) return true;
    }
    return false;
}
// a casa livre mais perto de px (canto superior esquerdo do widget, em px)
void Nearest(const Grid& g, const Widget& w, POINT px, int& rc, int& row,const Widget* exclude=nullptr) {
    double best = 1e300; rc = -1; row = -1;
    for (int r = 0; r <= MaxRow(g, w); r++)
        for (int c = 0; c <= MaxRc(g, w); c++) {
            if (Overlaps(w, c, r,exclude)) continue;
            POINT p = CellPx(g, w, c, r);
            double dx = p.x - px.x, dy = p.y - px.y, d = dx * dx + dy * dy;
            if (d < best) { best = d; rc = c; row = r; }
        }
}
void DefaultCell(const Widget& wd, int& rc, int& row) {
    switch (wd.kind) {
    case K_WEATHER: rc = 0; row = 0; break;
    case K_WORLD: rc = 2; row = 0; break;
    case K_CLOCK: rc = 1; row = 1; break;
    case K_CALENDAR: rc = 0; row = 1; break;
    case K_SUN: rc = 2; row = 1; break;
    case K_EXTENSION: rc=0;row=0;break;
    }
}

void MoveWin(Widget& w, int x, int y) {
    g_placing = true;
    HDWP d = BeginDeferWindowPos(2);
    if (d) d = DeferWindowPos(d, w.back, nullptr, x, y, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    if (d) d = DeferWindowPos(d, w.wnd, nullptr, x, y, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    if (d) EndDeferWindowPos(d);
    g_placing = false;
}

// animações de encaixe
struct Move { Widget* w; POINT from, to; double t0; };
std::vector<Move> g_moves;
// sombra da casa de destino enquanto arrasta
ui::Surface g_ghostS;
double g_gx, g_gy, g_lastFrame; POINT g_ghostTo; int g_targetRc = -1, g_targetRow = -1;

void Animate(bool on) { ui::FrameClock(g_timer, WM_WG_FRAME, on); g_lastFrame = anim::Now(); }

void AnimateTo(Widget& w, POINT to) {
    RECT r; GetWindowRect(w.wnd, &r);
    g_moves.erase(std::remove_if(g_moves.begin(), g_moves.end(), [&](const Move& m) { return m.w == &w; }), g_moves.end());
    if (r.left == to.x && r.top == to.y) return;
    g_moves.push_back({ &w, { r.left, r.top }, to, anim::Now() });
    Animate(true);
}

void PaintGhost(const Widget& w) {
    float sc = w.renderScale;
    int wpx = (int)std::lround(w.w * sc), hpx = (int)std::lround(w.h * sc);
    auto* rt = ui::Begin(g_ghostS, wpx, hpx, sc);
    if (!rt) return;
    rt->Clear(D2D1::ColorF(0, 0, 0, 0));
    ID2D1SolidColorBrush* br = nullptr;
    rt->CreateSolidColorBrush(C(1, 1, 1, g_dark ? 0.10f : 0.22f), &br);
    if (br) {
        auto rr = D2D1::RoundedRect(D2D1::RectF(1, 1, w.w - 1, w.h - 1), WidgetRadius() - 1, WidgetRadius() - 1);
        rt->FillRoundedRectangle(rr, br);
        br->SetColor(C(1, 1, 1, g_dark ? 0.30f : 0.55f));
        rt->DrawRoundedRectangle(rr, br, 1.5f);
        br->Release();
    }
    ui::End(g_ghostS, true, { (LONG)g_gx, (LONG)g_gy });
}

void Frame() {
    double now = anim::Now();
    static float dur = anim::SpringDuration(SPRING_RESPONSE, SPRING_DAMPING);
    for (size_t i = 0; i < g_moves.size();) {
        auto& m = g_moves[i];
        float t = (float)((now - m.t0) / 1000.0);
        if (t >= dur) { MoveWin(*m.w, m.to.x, m.to.y); g_moves.erase(g_moves.begin() + i); continue; }
        float p = anim::Spring(t, SPRING_RESPONSE, SPRING_DAMPING);
        MoveWin(*m.w, (int)std::lround(m.from.x + (m.to.x - m.from.x) * p), (int)std::lround(m.from.y + (m.to.y - m.from.y) * p));
        i++;
    }
    if (g_ghost && IsWindowVisible(g_ghost)) {  // a sombra segue a casa de destino, suave (sem degrau)
        double dt = std::min(50.0, now - g_lastFrame), k = 1 - std::exp(-dt / 55.0);
        g_gx += (g_ghostTo.x - g_gx) * k; g_gy += (g_ghostTo.y - g_gy) * k;
        SetWindowPos(g_ghost, nullptr, (int)std::lround(g_gx), (int)std::lround(g_gy), 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
        if (!g_dragging && std::fabs(g_ghostTo.x - g_gx) < 0.5 && std::fabs(g_ghostTo.y - g_gy) < 0.5 && g_moves.empty()) ShowWindow(g_ghost, SW_HIDE);
    }
    g_lastFrame = now;
    if (g_moves.empty() && !g_dragging && !(g_ghost && IsWindowVisible(g_ghost))) Animate(false);
}

void SaveCell(const Widget& w) {
    wchar_t b[32]; swprintf_s(b, L"g:%d,%d", w.rc, w.row);
    shell::SetSetting((std::wstring(L"widget.") + w.id).c_str(), b);
}

void Position(Widget& wd, bool reset, bool animate = false,bool compact=false) {
    Grid g = GridNow(wd.wnd);
    // Preserve the local uniform horizontal and vertical pitch.
    wd.w = Cols(wd) == 2 ? SMALL + PITCH : SMALL;
    int rc = -1, row = -1, a, b;
    std::wstring saved = reset ? L"" : shell::Setting((std::wstring(L"widget.") + wd.id).c_str(), L"");
    wd.rc = -1;
    if (!saved.empty() && swscanf_s(saved.c_str(), L"g:%d,%d", &a, &b) == 2) { rc = a; row = b; }
    else if (!saved.empty() && swscanf_s(saved.c_str(), L"%d,%d", &a, &b) == 2) Nearest(g, wd, { a, b }, rc, row);  // posição antiga, em px
    else DefaultCell(wd, rc, row);
    if(MaxRc(g,wd)<0||MaxRow(g,wd)<0){wd.rc=wd.row=-1;return;}
    if(rc<0||row<0)DefaultCell(wd,rc,row);
    rc = std::clamp(rc, 0, MaxRc(g, wd)); row = std::clamp(row, 0, MaxRow(g, wd));
    if(compact){
        rc=row=-1;
        for(int y=0;y<=MaxRow(g,wd)&&rc<0;y++)for(int x=0;x<=MaxRc(g,wd);x++)
            if(!Overlaps(wd,x,y)){rc=x;row=y;break;}
    }else if (Overlaps(wd, rc, row)) Nearest(g, wd, CellPx(g, wd, rc, row), rc, row);
    wd.rc = rc; wd.row = row;
    if(rc<0||row<0)return;
    wd.renderScale=g.sc;
    POINT p = CellPx(g, wd, rc, row);
    int wpx = (int)std::lround(wd.w * g.sc), hpx = (int)std::lround(wd.h * g.sc);
    g_placing = true;
    UINT fl = SWP_NOZORDER | SWP_NOACTIVATE | (animate ? SWP_NOMOVE : 0);
    SetWindowPos(wd.back, nullptr, p.x, p.y, wpx, hpx, fl);
    SetWindowPos(wd.wnd, nullptr, p.x, p.y, wpx, hpx, fl);
    g_placing = false;
    if (animate) AnimateTo(wd, p);
}

// Reflow atomically from saved preferences, ignoring previous-resolution occupancy.
void Reflow(bool reset=false,bool animate=false){
    if(g_drag)return;
    g_moves.clear();
    // Preserve the edge of a saved left-side cluster when unused screen width remains.
    // Right-oriented and mixed layouts retain the default right-edge anchor.
    auto baseGrid=GridNow(g_timer);
    bool any=false,allLeft=!reset;
    for(auto& w:g_w)if(w.on&&w.wnd){
        int c=0,row=0;
        auto saved=shell::Setting((std::wstring(L"widget.")+w.id).c_str(),L"");
        if(swscanf_s(saved.c_str(),L"g:%d,%d",&c,&row)!=2||c<baseGrid.cols/2)allLeft=false;
        any=true;
    }
    g_gridLeft=any&&allLeft;
    for(auto& w:g_w)w.rc=w.row=-1;
    // Larger widgets first avoids unnecessary fragmentation in cramped layouts.
    std::vector<Widget*> order;
    for(auto& w:g_w)if(w.on&&w.wnd)order.push_back(&w);
    std::stable_sort(order.begin(),order.end(),[](Widget*a,Widget*b){return Cols(*a)*Rows(*a)>Cols(*b)*Rows(*b);});
    bool overflow=false;
    for(auto* w:order){Position(*w,reset,animate);overflow=overflow||w->rc<0;}
    if(overflow){
        g_moves.clear();
        for(auto& w:g_w)w.rc=w.row=-1;
        for(auto* w:order)Position(*w,reset,animate,true);
    }
    for(auto* w:order){
        if(w->rc<0||!StageWidgetsVisible()){ShowWindow(w->wnd,SW_HIDE);ShowWindow(w->back,SW_HIDE);continue;}
        ShowWindow(w->back,SW_SHOWNOACTIVATE);ShowWindow(w->wnd,SW_SHOWNOACTIVATE);
        PlaceAtDesktop(*w);Paint(*w);
    }
}
void Show(Widget& wd, bool on) {
    wd.on = on;
    if (!on) wd.rc = -1;  // a casa fica livre
    if (on) {
        Reflow();
    } else {
        ShowWindow(wd.wnd, SW_HIDE);
        ShowWindow(wd.back, SW_HIDE);
        Reflow();
    }
}

// Tamanho (issue #39): widget.<id>.tam = p, m ou g. O Nascer do Sol não tem o grande.
const float LARGE = MEDIUM;
bool TemTamanho(const Widget& wd, wchar_t t) { return wd.ext ? wd.ext->sizes.find(t)!=std::wstring::npos : !(wd.kind == K_SUN && t == L'g'); }
wchar_t TamanhoPadrao(const Widget& wd) { return wd.ext ? wd.ext->sizes[0] : wd.kind == K_WEATHER || wd.kind == K_WORLD ? L'm' : L'p'; }
void AplicaTamanho(Widget& wd, wchar_t t) {
    if (!TemTamanho(wd, t)) t = TamanhoPadrao(wd);
    wd.w = t == L'p' ? SMALL : MEDIUM;
    wd.h = t == L'g' ? LARGE : SMALL;
}
wchar_t TamanhoDe(const Widget& wd) { return wd.h > SMALL + 1 ? L'g' : wd.w > SMALL + 1 ? L'm' : L'p'; }

Widget* Of(HWND h) { for (auto& w : g_w) if (w.wnd == h || w.back == h) return &w; return nullptr; }

void RunWidgetScript(const std::wstring& script, const std::wstring& args) {
    if (GetFileAttributesW(script.c_str()) == INVALID_FILE_ATTRIBUTES) return;
    wchar_t sysdir[MAX_PATH]{};
    GetSystemDirectoryW(sysdir, MAX_PATH);
    std::wstring ps = std::wstring(sysdir) + L"\\WindowsPowerShell\\v1.0\\powershell.exe";
    std::wstring cmd = L"\"" + ps + L"\" -NoProfile -WindowStyle Hidden -ExecutionPolicy Bypass -File \"" + script + L"\" " + args;
    STARTUPINFOW si{ sizeof(si) };
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    PROCESS_INFORMATION pi{};
    if (CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
    }
}

std::wstring ExtStemOf(const Widget& wd) {
    if (wd.ext) return wd.ext->file.stem().wstring();
    std::wstring s(wd.id ? wd.id : L"");
    return s.rfind(L"ext_", 0) == 0 ? s.substr(4) : s;
}

void Click(Widget& wd, D2D1_POINT_2F pt = { -1, -1 }) {
    if (wd.ext) {
        auto st = wex::Current(*wd.ext);
        if (st.tmpl == L"quotes" && pt.x >= 0) {
            if (pt.y >= wd.h - 36 && pt.x >= wd.w - 60 && pt.x < wd.w - 34) {
                std::wstring txt = L"\"" + (!st.body.empty() ? st.body : st.value) + L"\"";
                if (!st.subtitle.empty()) txt += L" — " + st.subtitle;
                ExtCopyClipboard(txt);
                g_copiedWidgetId = wd.id; g_copiedUntil = GetTickCount64() + 1800ULL;
                wex::InvokeToken(*wd.ext, L"copy");
                Paint(wd);
                return;
            }
            wex::InvokeToken(*wd.ext, L"refresh");
            return;
        }
        if (st.tmpl == L"notion") {
            if (st.badge == L"SETUP") {
                RunWidgetScript(L"F:\\wacos-widgets\\wacos-widget-notion-calendar\\Notion-Setup-UI.ps1", L"-InstanceId \"" + ExtStemOf(wd) + L"\"");
                return;
            }
            wex::InvokeToken(*wd.ext, L"sync");
            return;
        }
        if (st.tmpl == L"vinyl" && pt.x >= 0) {
            bool isSmall = (wd.w <= SMALL + 10), isLarge = (wd.h > SMALL + 10);
            float cx = isSmall ? wd.w * 0.5f : (!isLarge ? (202.f + wd.w - 16.f) * 0.5f : wd.w * 0.5f);
            float cy = isSmall ? wd.h - 21.f : (!isLarge ? wd.h - 32.f : wd.h - 34.f);
            float sp = isSmall ? 40.f : (!isLarge ? 44.f : 62.f);
            if (fabsf(pt.y - cy) <= 24.f) {
                if (fabsf(pt.x - (cx - sp)) <= 22.f) { SendMediaVk(VK_MEDIA_PREV_TRACK); wex::InvokeToken(*wd.ext, L"prev"); return; }
                if (fabsf(pt.x - cx) <= 22.f) { SendMediaVk(VK_MEDIA_PLAY_PAUSE); wex::InvokeToken(*wd.ext, L"play_pause"); return; }
                if (fabsf(pt.x - (cx + sp)) <= 22.f) { SendMediaVk(VK_MEDIA_NEXT_TRACK); wex::InvokeToken(*wd.ext, L"next"); return; }
            }
            SendMediaVk(VK_MEDIA_PLAY_PAUSE);
            wex::InvokeToken(*wd.ext, L"play_pause");
            return;
        }
        wex::Invoke(*wd.ext);
        return;
    }
    const wchar_t* target = nullptr;
    std::wstring url;
    switch (wd.kind) {
    case K_WEATHER: case K_SUN: {
        std::wstring app = shell::dir + L"\\" EXE_WEATHER;  // como no Mac: o widget abre o app Tempo
        if (GetFileAttributesW(app.c_str()) != INVALID_FILE_ATTRIBUTES) { shell::Abrir(L"open", app.c_str(), nullptr, shell::dir.c_str(), SW_SHOWNORMAL); return; }
        url = L"https://www.google.com/search?q=tempo+" + City();
        for (auto& c : url) if (c == L' ') c = L'+';
        target = url.c_str(); break;
    }
    case K_CLOCK: case K_WORLD: target = L"ms-clock:"; break;
    case K_CALENDAR: {  // o app Calendário do WacOS (o "outlookcal:" dá erro sem o Outlook)
        std::wstring app = shell::dir + L"\\" EXE_CALENDAR;
        if (GetFileAttributesW(app.c_str()) != INVALID_FILE_ATTRIBUTES) { shell::Abrir(L"open", app.c_str(), nullptr, shell::dir.c_str(), SW_SHOWNORMAL); return; }
        target = L"outlookcal:"; break;
    }
    }
    if (target) shell::Abrir(L"open", target, nullptr, nullptr, SW_SHOWNORMAL);
}

namespace wg { void Open(POINT pt,bool center=false); }
void PublishCentral();
void RefreshWidgets();
void Menu(Widget* wd, POINT pt) {  // wd nulo: "Editar Widgets…" da mesa (só ligar/desligar e organizar)
    struct MenuGuard { MenuGuard(){g_widgetMenu=true;} ~MenuGuard(){g_widgetMenu=false;} } guard;
    std::vector<ctxmenu::Item> items;
    for (size_t i = 0; i < g_w.size(); i++) {
        ctxmenu::Item it; it.label = Tr(g_w[i].name); it.id = 100 + (int)i; it.checked = g_w[i].on; items.push_back(it);
    }
    ctxmenu::Item sep; sep.separator = true; items.push_back(sep);
    // Tempo e Nascer do Sol: o local é o "Meu Local" do app Tempo; daqui abre o Tempo já na busca (Reddit, 21/11/2026:
    // "só dá para ver em Campinas")
    bool local = wd && (wd->kind == K_WEATHER || wd->kind == K_SUN);
    if (local) { ctxmenu::Item ed; ed.label = Tr(L"Editar Local…"); ed.id = 3; items.push_back(ed); }
    std::wstring extTmpl;
    if (wd && wd->ext) {
        auto st = wex::Current(*wd->ext);
        extTmpl = st.tmpl;
        if (extTmpl == L"quotes") {
            ctxmenu::Item cad; cad.label = L"Quote Cadence";
            ctxmenu::Item c1; c1.label = L"Hourly"; c1.id = 80; c1.checked = (st.badge == L"HOURLY"); cad.sub.push_back(c1);
            ctxmenu::Item c2; c2.label = L"Twice Daily (08:00 & 20:00)"; c2.id = 81; c2.checked = (st.badge == L"2x DAILY"); cad.sub.push_back(c2);
            ctxmenu::Item c3; c3.label = L"Daily"; c3.id = 82; c3.checked = (st.badge == L"DAILY"); cad.sub.push_back(c3);
            items.push_back(cad);
            ctxmenu::Item qcfg; qcfg.label = L"Quotes Settings & Import…"; qcfg.id = 83; items.push_back(qcfg);
            ctxmenu::Item qnxt; qnxt.label = L"Next Quote"; qnxt.id = 84; items.push_back(qnxt);
            ctxmenu::Item qcpy; qcpy.label = L"Copy Quote"; qcpy.id = 85; items.push_back(qcpy);
            ctxmenu::Item sq; sq.separator = true; items.push_back(sq);
        } else if (extTmpl == L"notion") {
            ctxmenu::Item ncfg; ncfg.label = L"Configure Notion Calendar…"; ncfg.id = 86; items.push_back(ncfg);
            ctxmenu::Item nadd; nadd.label = L"Add Another Notion Widget…"; nadd.id = 87; items.push_back(nadd);
            ctxmenu::Item nsyn; nsyn.label = L"Sync Notion Now"; nsyn.id = 88; items.push_back(nsyn);
            ctxmenu::Item sn; sn.separator = true; items.push_back(sn);
        }
    }
    if (wd) {
        const wchar_t* nomes[] = { L"Pequeno", L"Médio", L"Grande" };
        const wchar_t tams[] = { L'p', L'm', L'g' };
        for (int i = 0; i < 3; i++) {
            if (!TemTamanho(*wd, tams[i])) continue;
            ctxmenu::Item t; t.label = Tr(nomes[i]); t.id = 20 + i; t.checked = TamanhoDe(*wd) == tams[i]; items.push_back(t);
        }
        ctxmenu::Item s2; s2.separator = true; items.push_back(s2);
        ctxmenu::Item rm; rm.label = Tr(L"Remover Widget"); rm.id = 1; items.push_back(rm);
    }
    if(IndependentWidgetStyle()){
        ctxmenu::Item appearance;appearance.label=L"Widget Appearance";
        const wchar_t* labels[]={L"Default (System)",L"Dark",L"Clear",L"Tinted"};
        const wchar_t* modes[]={L"padrao",L"escuro",L"transparente",L"tingido"};
        auto current=WidgetStyle();
        for(int i=0;i<4;++i){ctxmenu::Item m;m.label=labels[i];m.id=70+i;m.checked=current==modes[i];appearance.sub.push_back(m);}
        items.push_back(appearance);
    }
    ctxmenu::Item gallery; gallery.label=L"Edit Widgets..."; gallery.id=4; items.push_back(gallery);
    ctxmenu::Item reset; reset.label = Tr(L"Organizar Widgets"); reset.id = 2; items.push_back(reset);
    HWND fg = GetForegroundWindow();
    DWORD ft = fg ? GetWindowThreadProcessId(fg, nullptr) : 0, me = GetCurrentThreadId();
    bool att = ft && ft != me && AttachThreadInput(me, ft, TRUE);
    // visível só enquanto o menu está aberto: sempre visível, o Windows passava o foco para ela ao minimizar
    // a janela da frente, e o teclado ia para uma janela invisível (#199)
    ShowWindow(g_menuOwner, SW_SHOWNA);
    SetForegroundWindow(g_menuOwner);
    if (att) AttachThreadInput(me, ft, FALSE);
    int id = ctxmenu::ShowItems(g_menuOwner, pt, items);
    ShowWindow(g_menuOwner, SW_HIDE);
    if(id>=70&&id<=73&&IndependentWidgetStyle()){
        const wchar_t* modes[]={L"padrao",L"escuro",L"transparente",L"tingido"};
        shell::SetSetting(L"widget_appearance",modes[id-70]);PaintAll();return;
    }
    if (wd && wd->ext && id >= 80 && id <= 88) {
        std::wstring stem = ExtStemOf(*wd);
        if (id >= 80 && id <= 82) {
            const wchar_t* cads[] = { L"hourly", L"twice_daily", L"daily" };
            RunWidgetScript(L"F:\\wacos-widgets\\wacos-widget-quotes\\Configure-Quotes.ps1",
                L"-WidgetId \"" + stem + L"\" -Cadence " + cads[id - 80]);
            return;
        }
        if (id == 83) {
            RunWidgetScript(L"F:\\wacos-widgets\\wacos-widget-quotes\\Quotes-Settings-UI.ps1", L"-WidgetId \"" + stem + L"\"");
            return;
        }
        if (id == 84) { wex::InvokeToken(*wd->ext, L"refresh"); return; }
        if (id == 85) {
            auto st = wex::Current(*wd->ext);
            std::wstring txt = L"\"" + (!st.body.empty() ? st.body : st.value) + L"\"";
            if (!st.subtitle.empty()) txt += L" — " + st.subtitle;
            ExtCopyClipboard(txt);
            g_copiedWidgetId = wd->id; g_copiedUntil = GetTickCount64() + 1800ULL;
            Paint(*wd);
            return;
        }
        if (id == 86) {
            RunWidgetScript(L"F:\\wacos-widgets\\wacos-widget-notion-calendar\\Notion-Setup-UI.ps1", L"-InstanceId \"" + stem + L"\"");
            return;
        }
        if (id == 87) {
            RunWidgetScript(L"F:\\wacos-widgets\\wacos-widget-notion-calendar\\Notion-Setup-UI.ps1", L"-InstanceId \"wacos-notion-2\"");
            return;
        }
        if (id == 88) { wex::InvokeToken(*wd->ext, L"sync"); return; }
    }
    if(id==4){wg::Open(pt);return;}
    if (id == 3) {
        std::wstring exe = shell::dir + L"\\" EXE_WEATHER;
        shell::Abrir(L"open", exe.c_str(), L"--meu-local", shell::dir.c_str(), SW_SHOWNORMAL);
    } else if (id >= 20 && id <= 22 && wd) {  // outro tamanho: a mesma casa, ou a livre mais perto se não couber
        wchar_t t = L"pmg"[id - 20];
        if (t != TamanhoDe(*wd)) {
            AplicaTamanho(*wd, t);
            shell::SetSetting((std::wstring(L"widget.") + wd->id + L".tam").c_str(), std::wstring(1, t));
            Reflow();
            if(wd->rc>=0)SaveCell(*wd);
        }
    } else if (id == 1 && wd) { Show(*wd, false); shell::SetSetting((std::wstring(L"widget.") + wd->id + L".on").c_str(), L"0"); }
    else if (id == 2) {
        for (auto& w : g_w) w.rc = -1;
        for (auto& w : g_w) shell::SetSetting((std::wstring(L"widget.") + w.id).c_str(), L"");
        Reflow(true,true);
    } else if (id >= 100 && id < 100 + (int)g_w.size()) {
        Widget& t = g_w[id - 100];
        Show(t, !t.on);
        shell::SetSetting((std::wstring(L"widget.") + t.id + L".on").c_str(), t.on ? L"1" : L"0");
    }
}


// Native widget gallery: the existing desktop grid and renderers own placement and appearance.
namespace wg {
HWND wnd=nullptr,back=nullptr,dragWindow=nullptr;
ui::GpuSurface dragSurface;
bool dragging=false,dragRendered=false;
float dragSc=0;
bool glass=false;
ui::GpuSurface surface;
float W=1200,H=640,scale=1,scroll=0,content=0,sideScroll=0;
int selected=-1,pressed=-1;
wchar_t pressSize=L'p';
POINT down{};
std::wstring query;
struct Hit{int kind,index;wchar_t size;D2D1_RECT_F r;};
std::vector<Hit> hits;
float SIDE=250;
const float TOP=24,FOOT=54,ROW=38;
int hoverIndex=-1;wchar_t hoverSize=0;
bool searchFocused=false;
bool centralMode=false;
std::wstring CenterKey(const Widget& w){return std::wstring(L"central.widget.")+w.id;}
wchar_t CenterSize(const Widget& w){auto value=shell::Setting(CenterKey(w).c_str(),w.kind==K_CLOCK||w.kind==K_CALENDAR?L"p":L"0");return !value.empty()&&value[0]!=L'0'&&TemTamanho(w,value[0])?value[0]:0;}
bool Inside(D2D1_RECT_F r,float x,float y){return x>=r.left&&x<r.right&&y>=r.top&&y<r.bottom;}
void Hide(){
    pressed=-1;hoverIndex=-1;hoverSize=0;dragging=false;dragRendered=false;
    if(dragWindow)ShowWindow(dragWindow,SW_HIDE);
    if(wnd){if(GetCapture()==wnd)ReleaseCapture();ShowWindow(wnd,SW_HIDE);KillTimer(wnd,1);}
    if(back)ShowWindow(back,SW_HIDE);
}
LRESULT CALLBACK GalleryBackProc(HWND h,UINT m,WPARAM wp,LPARAM lp){
    if(m==WM_MOUSEACTIVATE)return MA_NOACTIVATE;
    if(m==WM_NCHITTEST)return HTTRANSPARENT;
    return DefWindowProcW(h,m,wp,lp);
}
void Text(ID2D1DeviceContext* dc,ID2D1SolidColorBrush* br,const std::wstring& t,float sz,D2D1_RECT_F r,D2D1_COLOR_F c,bool bold=false,bool center=false){
    Txt(dc,br,t,sz,bold?DWRITE_FONT_WEIGHT_SEMI_BOLD:DWRITE_FONT_WEIGHT_NORMAL,center?DWRITE_TEXT_ALIGNMENT_CENTER:DWRITE_TEXT_ALIGNMENT_LEADING,r,c);
}
void Preview(ID2D1DeviceContext* dc,ID2D1SolidColorBrush* br,ID2D1StrokeStyle* st,const Widget& w,wchar_t size,float x,float y,float factor,bool dark,bool central=false){
    Widget sample{w.kind,w.id,w.name,SMALL,SMALL};sample.ext=w.ext;AplicaTamanho(sample,size);
    D2D1_MATRIX_3X2_F old;dc->GetTransform(&old);
    dc->SetTransform(D2D1::Matrix3x2F::Scale(factor,factor)*D2D1::Matrix3x2F::Translation(x,y)*old);
    bool was=g_vidroWidgets;
    auto style=WidgetStyle();
    // Widget renderers normally rely on a separate backdrop window. A gallery
    // preview has no such window: draw the card material before its content.
    g_vidroWidgets=(style==L"transparente"||style==L"tingido")&&(glass||central)&&!backdrop::Current().reduce;
    const bool tahoe=liquid::On()&&!liquid::Golden();
    const bool glassDark=WidgetGlassDark(style);
    dark=dark||g_vidroWidgets||(tahoe&&style==L"escuro");
    auto bounds=D2D1::RectF(0,0,sample.w,sample.h);
    auto card=dark?C(.12f,.12f,.15f,.96f):C(.96f,.96f,.98f,.98f);
    if(tahoe&&w.kind==K_WEATHER&&!g_vidroWidgets)card=dark?C(.035f,.10f,.17f,.90f):C(.10f,.31f,.56f,.98f);
    if(g_vidroWidgets){
        if(style==L"tingido"){auto c=ui::Accent();float k=tahoe?(glassDark?.38f:.75f):.60f;card=C(c.r*k,c.g*k,c.b*k,.78f);}
        else card=tahoe&&!glassDark?C(.46f,.46f,.49f,.76f):C(.20f,.20f,.24f,.72f);
    }
    if(central&&g_vidroWidgets){
        // The Notification Center backdrop owns the optical body; do not cover it.
        if(style==L"tingido"){auto a=ui::Accent();card=C(a.r*.65f,a.g*.65f,a.b*.65f,.22f);}
        else card=C(.055f,.065f,.08f,style==L"escuro"?.24f:.12f);
    }
    br->SetColor(card);
    dc->FillRoundedRectangle(D2D1::RoundedRect(bounds,WidgetRadius(),WidgetRadius()),br);
    ID2D1Factory* factory=nullptr;dc->GetFactory(&factory);
    ID2D1RoundedRectangleGeometry* mask=nullptr;
    if(factory){factory->CreateRoundedRectangleGeometry(D2D1::RoundedRect(bounds,WidgetRadius(),WidgetRadius()),&mask);factory->Release();}
    if(mask)dc->PushLayer(D2D1::LayerParameters1(bounds,mask),nullptr);
    else dc->PushAxisAlignedClip(bounds,D2D1_ANTIALIAS_MODE_ALIASED);
    switch(w.kind){
        case K_WORLD:PaintWorld(dc,br,st,sample.w,sample.h,dark);break;
        case K_WEATHER:PaintWeather(dc,br,sample.w,sample.h,dark);break;
        case K_CLOCK:PaintClock(dc,br,st,sample.w,sample.h,dark);break;
        case K_CALENDAR:PaintCalendar(dc,br,sample.w,sample.h,dark);break;
        case K_SUN:PaintSun(dc,br,st,sample.w,sample.h,dark);break;
        case K_EXTENSION:PaintExtension(dc,br,sample,dark);break;
    }
    if(mask){dc->PopLayer();mask->Release();}else dc->PopAxisAlignedClip();
    if(liquid::On()&&(central||!tahoe||g_vidroWidgets))liquid::Rim(dc,bounds,WidgetRadius(),dark,central?1.0f:tahoe?.65f:.9f,central?1.25f:1.f);
    else{
        br->SetColor(dark?C(1,1,1,.16f):C(0,0,0,.10f));
        dc->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(.5f,.5f,sample.w-.5f,sample.h-.5f),WidgetRadius()-.5f,WidgetRadius()-.5f),br,1);
    }
    g_vidroWidgets=was;
    dc->SetTransform(old);
}
void CardShadow(ID2D1DeviceContext* dc,ID2D1SolidColorBrush* br,D2D1_RECT_F r,float factor,bool dark){
    float radius=WidgetRadius()*factor;
    // Six nested low-alpha contours approximate a small soft ambient shadow.
    // The gallery's viewport clips it; no extra HWND, capture, or effect texture.
    for(int i=6;i>=1;--i){
        float spread=i*factor*.95f,dy=2.5f*factor;
        auto b=D2D1::RectF(r.left-spread,r.top-spread+dy,r.right+spread,r.bottom+spread+dy);
        br->SetColor(C(0,0,0,(dark?.033f:.025f)*(7-i)/3.f));
        dc->FillRoundedRectangle(D2D1::RoundedRect(b,radius+spread,radius+spread),br);
    }
}
struct IconPixels{UINT w=0,h=0;std::vector<BYTE> px;};
std::map<std::wstring,IconPixels> galleryIcons;
void CategoryIcon(ID2D1DeviceContext* dc,ID2D1SolidColorBrush* br,int index,D2D1_RECT_F r,D2D1_COLOR_F ink){
    const wchar_t* name=nullptr;
    if(index>=0)switch(g_w[index].kind){
    case K_WEATHER:case K_SUN:name=L"Weather";break;
    case K_CLOCK:case K_WORLD:name=L"Clock";break;
    case K_CALENDAR:name=L"Calendar";break;
    default:break;
    }
    if(name){
        auto path=ui::PackIcon(name);
        if(!path.empty()){
            auto it=galleryIcons.find(path);
            if(it==galleryIcons.end()){
                IconPixels image;
                if(ui::LoadPng(path,image.w,image.h,image.px))ui::Downscale(image.w,image.h,image.px,64);
                if(galleryIcons.size()>=24)galleryIcons.clear();
                it=galleryIcons.emplace(path,std::move(image)).first;
            }
            auto& im=it->second;
            if(im.w&&im.h&&im.px.size()==(size_t)im.w*im.h*4){
                ID2D1Bitmap* bmp=nullptr;
                auto props=D2D1::BitmapProperties(D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM,D2D1_ALPHA_MODE_PREMULTIPLIED));
                if(SUCCEEDED(dc->CreateBitmap(D2D1::SizeU(im.w,im.h),im.px.data(),im.w*4,props,&bmp))&&bmp){
                    dc->DrawBitmap(bmp,r);bmp->Release();return;
                }
            }
        }
    }
    // Built-in grid glyph for All Widgets; a generic tile for local extensions.
    br->SetColor(ink);
    float w=r.right-r.left,h=r.bottom-r.top;
    for(int y=0;y<2;y++)for(int x=0;x<2;x++){
        auto b=D2D1::RectF(r.left+w*(.12f+x*.44f),r.top+h*(.12f+y*.44f),r.left+w*(.46f+x*.44f),r.top+h*(.46f+y*.44f));
        dc->DrawRoundedRectangle(D2D1::RoundedRect(b,2,2),br,1.2f);
    }
}
std::vector<int> CategoryOrder(){
    std::vector<int> order;
    for(int i=0;i<(int)g_w.size();i++)order.push_back(i);
    std::stable_sort(order.begin(),order.end(),[](int a,int b){
        return CompareStringEx(LOCALE_NAME_USER_DEFAULT,NORM_IGNORECASE,Tr(g_w[a].name),-1,Tr(g_w[b].name),-1,nullptr,nullptr,0)==CSTR_LESS_THAN;
    });
    return order;
}
bool Match(const Widget& w){
    std::wstring name=Tr(w.name),q=query;for(auto& c:name)c=towlower(c);for(auto& c:q)c=towlower(c);
    return q.empty()||name.find(q)!=std::wstring::npos;
}
void Paint(bool opening=false){
    if(!wnd||(!opening&&!IsWindowVisible(wnd)))return;
    auto* dc=ui::GpuBegin(surface,(int)std::lround(W*scale),(int)std::lround(H*scale),scale);
    if(!dc)return;
    ID2D1SolidColorBrush* br=nullptr;dc->CreateSolidColorBrush(WHITE,&br);
    if(!br){ui::GpuEnd(surface);return;}
    auto* st=RoundCaps(dc);bool dark=ui::Dark();
    auto ink=dark?WHITE:C(.12f,.12f,.14f),muted=dark?C(1,1,1,.58f):C(.12f,.12f,.14f,.58f),blue=C(.03f,.49f,1);
    auto fill=[&](D2D1_RECT_F r,float rad,D2D1_COLOR_F c){br->SetColor(c);dc->FillRoundedRectangle(D2D1::RoundedRect(r,rad,rad),br);};
    // Match the existing shell panel material path. Only the fallback is opaque.
    const bool translucent=glass&&!backdrop::Current().reduce;
    const bool tahoe=liquid::On()&&!liquid::Golden();
    if(!translucent)fill(D2D1::RectF(0,0,W,H),24,dark?C(.13f,.13f,.15f,1):C(.96f,.96f,.98f,1));
    else if(tahoe)fill(D2D1::RectF(0,0,W,H),24,dark?C(.13f,.13f,.15f,.36f):C(.96f,.96f,.98f,.38f));
    ID2D1Factory* panelFactory=nullptr;dc->GetFactory(&panelFactory);
    ID2D1RoundedRectangleGeometry* panelMask=nullptr;
    if(panelFactory){panelFactory->CreateRoundedRectangleGeometry(D2D1::RoundedRect(D2D1::RectF(0,0,W,H),24,24),&panelMask);panelFactory->Release();}
    if(panelMask)dc->PushLayer(D2D1::LayerParameters1(D2D1::RectF(0,0,W,H),panelMask),nullptr);
    // Sidebar, catalogue and footer share a common grid and independent clipping.
    fill(D2D1::RectF(1,1,SIDE,H-FOOT),0,dark?C(1,1,1,.035f):C(1,1,1,.10f));
    auto line=dark?C(1,1,1,.16f):C(0,0,0,.15f);
    br->SetColor(line);dc->DrawLine({SIDE,0},{SIDE,H-FOOT},br,1);
    fill(D2D1::RectF(18,20,SIDE-18,52),tahoe?16:9,dark?C(1,1,1,.10f):C(1,1,1,.58f));
    if(tahoe&&searchFocused){br->SetColor(ui::Accent());dc->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(17,19,SIDE-17,53),17,17),br,1.8f);}
    br->SetColor(muted);dc->DrawEllipse(D2D1::Ellipse({31,35},5,5),br,1.4f);dc->DrawLine({35,39},{40,44},br,1.4f);
    Text(dc,br,query.empty()?TrPick(L"Buscar Widgets",L"Search Widgets"):query,13,D2D1::RectF(46,20,SIDE-23,52),query.empty()?muted:ink);
    hits.clear();
    auto order=CategoryOrder();order.insert(order.begin(),-1);
    sideScroll=std::clamp(sideScroll,0.f,std::max(0.f,order.size()*ROW-(H-FOOT-64)));
    dc->PushAxisAlignedClip(D2D1::RectF(10,64,SIDE-3,H-FOOT),D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    float sy=64-sideScroll;
    for(int i:order){
        auto r=D2D1::RectF(15,sy,SIDE-14,sy+ROW-3);
        if(gallerylayout::Visible(r.top,r.bottom,64,H-FOOT)){
            if(i==selected)fill(r,9,dark?C(1,1,1,.18f):C(.40f,.44f,.50f,.15f));
            CategoryIcon(dc,br,i,D2D1::RectF(22,sy+4,49,sy+31),ink);
            Text(dc,br,i<0?TrPick(L"Todos os Widgets",L"All Widgets"):Tr(g_w[i].name),14,D2D1::RectF(58,sy,SIDE-19,sy+ROW-3),ink,i==selected);
            auto hit=r;hit.top=std::max(hit.top,64.f);hit.bottom=std::min(hit.bottom,H-FOOT);hits.push_back({0,i,0,hit});
        }
        sy+=ROW;
    }
    dc->PopAxisAlignedClip();
    auto area=D2D1::RectF(SIDE+1,TOP,W-8,H-FOOT);
    auto grid=gallerylayout::Make(SIDE+28,W-SIDE-56);
    float factor=grid.cell/SMALL;
    dc->PushAxisAlignedClip(area,D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    float y=TOP+5-scroll;
    auto heading=[&](const std::wstring& name){Text(dc,br,name,tahoe?13.f:15.f,D2D1::RectF(grid.left,y,W-20,y+26),tahoe?muted:ink,true);y+=tahoe?32.f:40.f;};
    auto divider=[&](){br->SetColor(line);dc->DrawLine({grid.left,y},{W-28,y},br,1);y+=16;};
    auto card=[&](int i,wchar_t size,float x,float yy,bool label){
        auto& w=g_w[i];float ww=(size==L'p'?SMALL:MEDIUM)*factor,hh=(size==L'g'?LARGE:SMALL)*factor;
        auto r=D2D1::RectF(x,yy,x+ww,yy+hh);
        if(!gallerylayout::Visible(r.top,r.bottom+(label?22:0),area.top,area.bottom))return;
        CardShadow(dc,br,r,factor,dark);Preview(dc,br,st,w,size,x,yy,factor,dark);
        bool current=centralMode?CenterSize(w)==size:w.on&&TamanhoDe(w)==size;
        if(current||(hoverIndex==i&&hoverSize==size)){
            br->SetColor(current?C(.40f,.43f,.47f):blue);
            dc->FillEllipse(D2D1::Ellipse({r.right-11,r.top+12},10,10),br);
            Text(dc,br,current?L"\x2212":L"+",15,D2D1::RectF(r.right-21,r.top+2,r.right-1,r.top+22),WHITE,true,true);
        }
        if(label)Text(dc,br,size==L'p'?TrPick(L"Pequeno",L"Small"):size==L'm'?TrPick(L"Médio",L"Medium"):TrPick(L"Grande",L"Large"),12,D2D1::RectF(x,yy+hh+5,x+ww,yy+hh+25),muted,false,true);
        auto hit=r;hit.top=std::max(hit.top,area.top);hit.bottom=std::min(hit.bottom,area.bottom);
        if(hit.bottom>hit.top)hits.push_back({1,i,size,hit});
    };
    if(selected<0&&query.empty()){
        if(tahoe){
            const float artLeft=std::max(grid.left+105,W-140);
            fill(D2D1::RectF(grid.left,y,W-28,y+104),14,dark?C(1,1,1,.07f):C(0,0,0,.055f));
            Text(dc,br,(centralMode?L"Notification Center Widgets":TrPick(L"Widgets na Mesa",L"Widgets on Desktop")),15,D2D1::RectF(grid.left+15,y+11,artLeft-10,y+38),ink,true);
            Text(dc,br,(centralMode?L"Choose widgets for Notification Center.":TrPick(L"Arraste widgets da galeria para a mesa.",L"Drag widgets from the gallery to your desktop.")),12,D2D1::RectF(grid.left+15,y+42,artLeft-10,y+76),muted);
            auto art=D2D1::RectF(artLeft,y+14,W-43,y+90);
            fill(art,8,dark?C(.17f,.29f,.42f,.8f):C(.45f,.68f,.86f,.8f));
            float ax=art.left+8,ay=art.top+8,sz=std::clamp((art.right-art.left-21)/2,1.f,23.f);
            fill(D2D1::RectF(ax,ay,ax+sz,ay+sz),5,C(1,1,1,.86f));
            fill(D2D1::RectF(ax+sz+5,ay,ax+2*sz+5,ay+sz),5,C(.13f,.35f,.65f,.90f));
            fill(D2D1::RectF(ax,ay+sz+5,ax+2*sz+5,ay+2*sz+5),5,C(1,1,1,.58f));
            y+=118;
        }
        heading(TrPick(L"Sugestões",L"Suggestions"));
        gallerylayout::Mosaic mosaic(grid.cols);
        // Clock and calendar, wide forecast, large world clock, sunrise, then
        // actual registered extensions. No fabricated providers or iPhone tiles.
        const Kind preferred[]={K_CLOCK,K_CALENDAR,K_WORLD,K_WEATHER,K_SUN};
        const wchar_t sizes[]={L'p',L'p',L'g',L'm',L'p'};
        auto suggest=[&](int i,wchar_t size){
            if(!TemTamanho(g_w[i],size))return;
            auto slot=mosaic.Add(size==L'p'?1:2,size==L'g'?2:1);
            card(i,size,grid.X(slot.x),y+slot.y*(grid.cell+grid.gap),false);
        };
        for(int k=0;k<5;k++)for(int i=0;i<(int)g_w.size();i++)if(g_w[i].kind==preferred[k]){suggest(i,sizes[k]);break;}
        int extra=0;
        for(int i=0;i<(int)g_w.size()&&extra<2;i++)if(g_w[i].kind==K_EXTENSION){
            wchar_t size=TemTamanho(g_w[i],L'p')?L'p':TemTamanho(g_w[i],L'm')?L'm':L'g';suggest(i,size);++extra;
        }
        y+=mosaic.rows*(grid.cell+grid.gap)+12;divider();
    }
    bool found=false;
    for(int i:order){
        if(i<0||(selected>=0&&i!=selected)||!Match(g_w[i]))continue;
        found=true;heading(Tr(g_w[i].name));
        if(tahoe){
            const float rowH=grid.Width(2);
            for(int j=0;j<3;++j){
                wchar_t size=L"pmg"[j];if(!TemTamanho(g_w[i],size))continue;
                float ww=(size==L'p'?SMALL:MEDIUM)*factor,hh=(size==L'g'?LARGE:SMALL)*factor;
                float x=grid.X(j*2)+(grid.Width(2)-ww)*.5f;
                card(i,size,x,y+(rowH-hh)*.5f,false);
                Text(dc,br,Tr(g_w[i].name),12,D2D1::RectF(grid.X(j*2),y+rowH+6,grid.X(j*2)+grid.Width(2),y+rowH+24),ink,true,true);
                Text(dc,br,size==L'p'?TrPick(L"Pequeno",L"Small"):size==L'm'?TrPick(L"Médio",L"Medium"):TrPick(L"Grande",L"Large"),11,D2D1::RectF(grid.X(j*2),y+rowH+24,grid.X(j*2)+grid.Width(2),y+rowH+42),muted,false,true);
            }
            y+=rowH+50;divider();continue;
        }
        int col=0;float rowHeight=0;
        for(wchar_t size:std::wstring(L"pmg")){
            if(!TemTamanho(g_w[i],size))continue;
            int span=size==L'p'?1:2;
            if(col+span>grid.cols){y+=rowHeight+36;col=0;rowHeight=0;}
            float hh=(size==L'g'?LARGE:SMALL)*factor;
            card(i,size,grid.X(col),y,true);col+=span;rowHeight=std::max(rowHeight,hh);
        }
        y+=rowHeight+42;divider();
    }
    if(!found&&!query.empty())Text(dc,br,TrPick(L"Nenhum resultado",L"No Results"),15,D2D1::RectF(grid.left,y,W-20,y+40),muted);
    content=std::max(0.f,y+scroll-TOP);
    dc->PopAxisAlignedClip();
    if(tahoe){
        auto bar=[&](float x,float top,float bottom,float total,float offset){
            float view=bottom-top;if(view<30||total<=view+1)return;
            float len=std::max(22.f,view*view/total),pos=top+(view-len)*std::clamp(offset/(total-view),0.f,1.f);
            fill(D2D1::RectF(x,top,x+4,bottom),2,dark?C(0,0,0,.15f):C(0,0,0,.06f));
            fill(D2D1::RectF(x,pos,x+4,pos+len),2,dark?C(1,1,1,.40f):C(0,0,0,.27f));
        };
        bar(SIDE-7,66,H-FOOT-2,(float)order.size()*ROW,sideScroll);
        bar(W-7,TOP,H-FOOT,content,scroll);
    }
    fill(D2D1::RectF(0,H-FOOT,W,H),0,dark?C(.10f,.10f,.12f,.28f):C(1,1,1,.24f));
    br->SetColor(line);dc->DrawLine({0,H-FOOT},{W,H-FOOT},br,1);
    Text(dc,br,TrPick(L"Arraste um widget para colocá-lo na mesa…",L"Drag a widget to place it on the desktop…"),13,D2D1::RectF(22,H-FOOT,W-130,H),ink,true);
    auto done=D2D1::RectF(W-100,H-43,W-20,H-11);fill(done,8,ui::Accent());
    Text(dc,br,TrPick(L"Concluído",L"Done"),13,done,WHITE,true,true);hits.push_back({2,0,0,done});
    if(panelMask){dc->PopLayer();panelMask->Release();}
    if(liquid::On())liquid::Rim(dc,D2D1::RectF(0,0,W,H),24,dark,tahoe?.65f:1.f);
    if(st)st->Release();br->Release();ui::GpuEnd(surface);
    if(glass){
        float wp=(float)std::lround(W*scale),hp=(float)std::lround(H*scale);
        auto tint=dark?C(.13f,.13f,.15f,tahoe?.78f:.60f):C(.96f,.96f,.98f,tahoe?.80f:.64f);
        if(liquid::On())backdrop::SetPiecesStable(back,wp,hp,{{D2D1::RectF(0,0,wp,hp),24*scale}},tint,tahoe?26.f:12.f,!opening);
        else backdrop::Set(back,wp,hp,24*scale,tint);
    }
}
struct DropCell {int rc=-1,row=-1;POINT pixel{};float scale=1;};
bool DesktopTarget(POINT p){
    if(!StageWidgetsVisible()||g_drag)return false;
    // Desktop widgets currently belong to the primary monitor only.
    auto primary=MonitorFromPoint({0,0},MONITOR_DEFAULTTOPRIMARY);
    if(MonitorFromPoint(p,MONITOR_DEFAULTTONULL)!=primary)return false;
    RECT work=shell::WorkAreaFor(primary),panel{};
    if(!PtInRect(&work,p)||!GetWindowRect(wnd,&panel)||PtInRect(&panel,p))return false;
    // Ignore only our floating drag preview, not ordinary application windows.
    struct Target {POINT point;HWND result=nullptr;};Target target{p};
    EnumWindows([](HWND h,LPARAM lp)->BOOL{
        auto& t=*reinterpret_cast<Target*>(lp);
        if(h==dragWindow||!IsWindowVisible(h)||IsIconic(h))return TRUE;
        DWORD cloak=0;if(SUCCEEDED(DwmGetWindowAttribute(h,DWMWA_CLOAKED,&cloak,sizeof(cloak)))&&cloak)return TRUE;
        if(GetWindowLongPtrW(h,GWL_EXSTYLE)&WS_EX_TRANSPARENT)return TRUE;
        RECT r{};if(!GetWindowRect(h,&r)||!PtInRect(&r,t.point))return TRUE;
        t.result=h;return FALSE;
    },reinterpret_cast<LPARAM>(&target));
    wchar_t cls[80]{};if(target.result)GetClassNameW(target.result,cls,80);
    return target.result&&(mesa::IsDeskClass(cls)||IsOurs(target.result));
}
Widget Sample(int index,wchar_t size){
    auto& w=g_w[index];Widget sample{w.kind,w.id,w.name,SMALL,SMALL};sample.ext=w.ext;AplicaTamanho(sample,size);return sample;
}
bool FindDrop(int index,wchar_t size,POINT p,DropCell& out){
    if(index<0||index>=(int)g_w.size()||!DesktopTarget(p))return false;
    auto& w=g_w[index];if(!w.wnd||!TemTamanho(w,size))return false;
    auto sample=Sample(index,size);auto grid=GridNow(w.wnd,&w,size);
    POINT origin{p.x-(LONG)std::lround(sample.w*grid.sc/2),p.y-(LONG)std::lround(sample.h*grid.sc/2)};
    Nearest(grid,sample,origin,out.rc,out.row,&w);
    if(out.rc<0||out.row<0)return false;
    out.pixel=CellPx(grid,sample,out.rc,out.row);out.scale=grid.sc;return true;
}
void CancelDrag(){
    dragging=false;dragRendered=false;pressed=-1;
    if(dragWindow)ShowWindow(dragWindow,SW_HIDE);
    if(GetCapture()==wnd)ReleaseCapture();
}
void MoveDrag(POINT p){
    if(pressed<0||pressed>=(int)g_w.size())return;
    if(!dragging){
        int limit=std::max(8,GetSystemMetrics(SM_CXDRAG)*2);
        if(abs(p.x-down.x)<=limit&&abs(p.y-down.y)<=limit)return;
        dragging=true;
    }
    if(!dragWindow){
        HINSTANCE hi=GetModuleHandleW(nullptr);WNDCLASSW wc{};
        wc.lpfnWndProc=GalleryBackProc;wc.hInstance=hi;wc.lpszClassName=L"ShellWidgetGalleryDrag";
        RegisterClassW(&wc);
        dragWindow=CreateWindowExW(WS_EX_TOPMOST|WS_EX_TOOLWINDOW|WS_EX_NOACTIVATE|WS_EX_NOREDIRECTIONBITMAP|WS_EX_TRANSPARENT,
            wc.lpszClassName,L"",WS_POPUP,0,0,1,1,nullptr,nullptr,hi,nullptr);
        if(!dragWindow)return;
        apps::ours.push_back(dragWindow);dragSurface.hwnd=dragWindow;
    }
    auto& w=g_w[pressed];auto sample=Sample(pressed,pressSize);auto grid=GridNow(w.wnd,&w,pressSize);
    DropCell cell;bool valid=FindDrop(pressed,pressSize,p,cell);
    float sc=grid.sc;int pw=(int)std::lround(sample.w*sc),ph=(int)std::lround(sample.h*sc);
    POINT at{p.x-pw/2,p.y-ph/2};
    // Snap visually only near a valid destination, otherwise follow the pointer.
    if(valid&&abs(cell.pixel.x-at.x)<pw/3&&abs(cell.pixel.y-at.y)<ph/3)at=cell.pixel;
    SetCursor(LoadCursorW(nullptr,valid?IDC_ARROW:IDC_NO));
    SetWindowPos(dragWindow,HWND_TOPMOST,at.x,at.y,pw,ph,SWP_NOACTIVATE);
    if(!dragRendered||dragSc!=sc){
        auto* dc=ui::GpuBegin(dragSurface,pw,ph,sc);
        if(dc){
            ID2D1SolidColorBrush* br=nullptr;dc->CreateSolidColorBrush(WHITE,&br);
            if(br){auto* st=RoundCaps(dc);Preview(dc,br,st,w,pressSize,0,0,1,ui::Dark());if(st)st->Release();br->Release();dragRendered=true;dragSc=sc;}
            ui::GpuEnd(dragSurface);
        }
    }
    if(dragRendered)SetWindowPos(dragWindow,HWND_TOPMOST,at.x,at.y,pw,ph,SWP_NOACTIVATE|SWP_SHOWWINDOW);
}
void Apply(int index,wchar_t size,bool drop,POINT point){
    if(index<0||index>=(int)g_w.size()||g_drag)return;
    auto& w=g_w[index];if(!w.wnd||!TemTamanho(w,size))return;
    if(centralMode){
        if(drop)return;
        shell::SetSetting(CenterKey(w).c_str(),CenterSize(w)==size?L"0":std::wstring(1,size));
        PublishCentral();return;
    }
    auto key=std::wstring(L"widget.")+w.id;
    if(!drop&&w.on&&TamanhoDe(w)==size){Show(w,false);shell::SetSetting((key+L".on").c_str(),L"0");return;}
    DropCell cell;
    // No preference or live widget changes until the complete drop is validated.
    if(drop&&!FindDrop(index,size,point,cell))return;
    AplicaTamanho(w,size);shell::SetSetting((key+L".tam").c_str(),std::wstring(1,size));
    if(drop){w.rc=cell.rc;w.row=cell.row;SaveCell(w);}
    Show(w,true);shell::SetSetting((key+L".on").c_str(),L"1");
    if(w.rc>=0)SaveCell(w);
    if(drop)Log(L"widget gallery: placed index=%d size=%c cell=%d,%d",index,size,w.rc,w.row);
}
LRESULT CALLBACK Proc(HWND h,UINT m,WPARAM wp,LPARAM lp){
    switch(m){
        case WM_PAINT:{PAINTSTRUCT ps;BeginPaint(h,&ps);EndPaint(h,&ps);Paint();return 0;}
        case WM_TIMER:Paint();return 0;
        case WM_MOUSEMOVE:{
            if(pressed>=0){if(!centralMode){POINT p;GetCursorPos(&p);MoveDrag(p);}return 0;}
            TRACKMOUSEEVENT tr{sizeof(tr),TME_LEAVE,h,0};TrackMouseEvent(&tr);
            int index=-1;wchar_t size=0;
            float x=GET_X_LPARAM(lp)/scale,y=GET_Y_LPARAM(lp)/scale;
            for(auto& hit:hits)if(hit.kind==1&&Inside(hit.r,x,y)){index=hit.index;size=hit.size;break;}
            if(index!=hoverIndex||size!=hoverSize){hoverIndex=index;hoverSize=size;Paint();}
            return 0;
        }
        case WM_MOUSELEAVE:if(hoverIndex>=0){hoverIndex=-1;hoverSize=0;Paint();}return 0;
        case WM_MOUSEWHEEL:{
            if(pressed>=0)return 0;
            POINT p;GetCursorPos(&p);ScreenToClient(h,&p);
            if(p.x/scale<SIDE)sideScroll=std::clamp(sideScroll-GET_WHEEL_DELTA_WPARAM(wp)/120.f*58,0.f,std::max(0.f,(g_w.size()+1)*ROW-(H-FOOT-64)));
            else scroll=std::clamp(scroll-GET_WHEEL_DELTA_WPARAM(wp)/120.f*84,0.f,std::max(0.f,content-(H-TOP-FOOT)));
            Paint();return 0;
        }
        case WM_CHAR:
            if(pressed>=0)return 0;
            if(wp==8){if(!query.empty())query.pop_back();}
            else if(wp>=32&&query.size()<80)query+=(wchar_t)wp;
            else return 0;
            searchFocused=true;selected=-1;scroll=0;Paint();return 0;
        case WM_KEYDOWN:if(wp==VK_ESCAPE){if(pressed>=0){CancelDrag();Paint();}else Hide();return 0;}break;
        case WM_LBUTTONDOWN:{
            float x=GET_X_LPARAM(lp)/scale,y=GET_Y_LPARAM(lp)/scale;
            searchFocused=Inside(D2D1::RectF(18,20,SIDE-18,52),x,y);
            if(searchFocused){Paint();return 0;}
            for(auto& hit:hits)if(Inside(hit.r,x,y)){
                if(hit.kind==0){selected=hit.index;query.clear();scroll=0;hoverIndex=-1;hoverSize=0;Paint();}
                else if(hit.kind==2)Hide();
                else{pressed=hit.index;pressSize=hit.size;dragging=false;dragRendered=false;GetCursorPos(&down);SetCapture(h);if(GetCapture()!=h)CancelDrag();}
                break;
            }
            return 0;
        }
        case WM_LBUTTONUP:{
            if(pressed<0)return 0;
            int i=pressed;wchar_t t=pressSize;
            POINT pos;GetCursorPos(&pos);
            bool moved=dragging||abs(pos.x-down.x)>8||abs(pos.y-down.y)>8;
            CancelDrag();
            if(!moved){
                POINT local=pos;ScreenToClient(h,&local);
                for(auto& hit:hits)if(hit.kind==1&&hit.index==i&&hit.size==t&&Inside(hit.r,local.x/scale,local.y/scale)){
                    Apply(i,t,false,pos);break;
                }
            }
            else Apply(i,t,true,pos);
            Paint();return 0;
        }
        case WM_CANCELMODE:case WM_CAPTURECHANGED:CancelDrag();return 0;
        case WM_ACTIVATE:if(LOWORD(wp)==WA_INACTIVE&&pressed<0)Hide();return 0;
        case WM_CLOSE:Hide();return 0;
    }
    return DefWindowProcW(h,m,wp,lp);
}
void Open(POINT pt,bool center){
    RefreshWidgets();
    centralMode=center;
    if(!wnd){
        HINSTANCE hi=GetModuleHandleW(nullptr);WNDCLASSW wc{};wc.lpfnWndProc=Proc;wc.hInstance=hi;wc.lpszClassName=L"ShellWidgetGallery";wc.hCursor=LoadCursorW(nullptr,IDC_ARROW);RegisterClassW(&wc);
        wnd=CreateWindowExW(WS_EX_TOPMOST|WS_EX_TOOLWINDOW|WS_EX_NOREDIRECTIONBITMAP,wc.lpszClassName,L"Widget Gallery",WS_POPUP,0,0,10,10,nullptr,nullptr,hi,nullptr);
        if(!wnd){Log(L"widget gallery: front creation failed");return;}apps::ours.push_back(wnd);surface.hwnd=wnd;
        WNDCLASSW bc{};bc.lpfnWndProc=GalleryBackProc;bc.hInstance=hi;bc.lpszClassName=L"ShellWidgetGalleryFundo";RegisterClassW(&bc);
        back=CreateWindowExW(WS_EX_TOPMOST|WS_EX_TOOLWINDOW|WS_EX_NOACTIVATE|WS_EX_NOREDIRECTIONBITMAP,bc.lpszClassName,L"",WS_POPUP,0,0,10,10,nullptr,nullptr,hi,nullptr);
        if(back){glass=backdrop::Attach(back);if(glass){
            DWORD corner=1;DwmSetWindowAttribute(back,33,&corner,sizeof(corner));
            COLORREF none=0xFFFFFFFE;DwmSetWindowAttribute(back,34,&none,sizeof(none));
            apps::ours.push_back(back);
        }else{DestroyWindow(back);back=nullptr;}}
        Log(L"widget gallery: backdrop attached=%d",glass);
    }
    HMONITOR mon=MonitorFromPoint(pt,MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{sizeof(mi)};if(!GetMonitorInfoW(mon,&mi))return;
    UINT dx=96,dy=96;scale=SUCCEEDED(GetDpiForMonitor(mon,MDT_EFFECTIVE_DPI,&dx,&dy))&&dx?dx/96.f:ui::Scale(wnd);
    W=std::min(1200.f,(mi.rcWork.right-mi.rcWork.left)/scale-32);
    H=std::min(640.f,(mi.rcWork.bottom-mi.rcWork.top)/scale-32);
    SIDE=std::clamp(W*.235f,145.f,260.f);
    if(W<450||H<240){Hide();Log(L"widget gallery: display too small");return;}
    int w=(int)std::lround(W*scale),h=(int)std::lround(H*scale);
    selected=-1;query.clear();scroll=sideScroll=0;hoverIndex=-1;hoverSize=0;searchFocused=true;
    int x=mi.rcWork.left+(mi.rcWork.right-mi.rcWork.left-w)/2,y=mi.rcWork.bottom-h-12;
    SetWindowPos(wnd,HWND_TOPMOST,x,y,w,h,SWP_NOACTIVATE);
    if(glass)SetWindowPos(back,wnd,x,y,w,h,SWP_NOACTIVATE);
    Paint(true);
    if(glass)SetWindowPos(back,wnd,x,y,w,h,SWP_NOACTIVATE|SWP_SHOWWINDOW);
    ShowWindow(wnd,SW_SHOW);
    SetForegroundWindow(wnd);SetFocus(wnd);SetTimer(wnd,1,5000,nullptr);
}
}
void PublishCentral(){
    std::vector<notificacoes::Widget> items;
    for(size_t i=0;i<g_w.size();++i){
        auto& w=g_w[i];auto size=wg::CenterSize(w);if(!size)continue;
        float width=size==L'p'?164.f:344.f, height=size==L'g'?344.f:164.f;
        std::wstring id=w.id;
        items.push_back({width,height,[id,size](ID2D1DeviceContext* dc,float ww,float hh,bool dark){
            auto* current=ById(id);if(!current||!TemTamanho(*current,size))return;
            ID2D1SolidColorBrush* br=nullptr;if(FAILED(dc->CreateSolidColorBrush(WHITE,&br)))return;
            auto* st=RoundCaps(dc);
            Widget sample{current->kind,current->id,current->name,SMALL,SMALL};sample.ext=current->ext;AplicaTamanho(sample,size);
            wg::Preview(dc,br,st,*current,size,0,0,std::min(ww/sample.w,hh/sample.h),dark,true);
            if(st)st->Release();br->Release();
        },[id]{if(auto* w=ById(id))Click(*w);},[id]{if(auto* w=ById(id)){shell::SetSetting(wg::CenterKey(*w).c_str(),L"0");PublishCentral();}}});
    }
    notificacoes::SetWidgets(std::move(items),[]{POINT p{};GetCursorPos(&p);wg::Open(p,true);});
}
LRESULT CALLBACK Proc(HWND h, UINT m, WPARAM wp, LPARAM lp) {
    Widget* wd = Of(h);
    switch (m) {
    case WM_PAINT: { PAINTSTRUCT ps; BeginPaint(h, &ps); EndPaint(h, &ps); if (wd && wd->wnd == h) Paint(*wd); return 0; }
    case WM_MOUSEACTIVATE: return MA_NOACTIVATE;
    case WM_WINDOWPOSCHANGING: {  // só nós mexemos na ordem: ficam sempre logo acima da mesa
        auto* p = (WINDOWPOS*)lp;
        if (!g_placing) p->flags |= SWP_NOZORDER;
        break;
    }
    case WM_LBUTTONDOWN:
        if (wd) { g_drag = wd; GetCursorPos(&g_dragStart); RECT r; GetWindowRect(wd->wnd, &r); g_winStart = { r.left, r.top }; g_dragging = false; SetCapture(h); }
        return 0;
    case WM_MOUSEMOVE:
        if (g_drag && GetCapture() == h) {
            POINT c; GetCursorPos(&c);
            int dx = c.x - g_dragStart.x, dy = c.y - g_dragStart.y;
            // só vira arrastar depois de ~8 px: com 3 px um clique com a mão tremendo mudava o widget de casa
            // e gravava o lugar novo (os widgets "pulavam" para o meio da tela, 17/11/2026)
            int lim = std::max(8, GetSystemMetrics(SM_CXDRAG) * 2);
            if (!g_dragging && (abs(dx) > lim || abs(dy) > lim)) {  // começou a arrastar: por cima dos outros, sombra na casa atual
                g_dragging = true;
                g_moves.erase(std::remove_if(g_moves.begin(), g_moves.end(), [&](const Move& mv) { return mv.w == g_drag; }), g_moves.end());
                PlaceAtDesktop(*g_drag);
                Grid g = GridNow(g_drag->wnd);
                g_targetRc = g_drag->rc; g_targetRow = g_drag->row;
                g_drag->rc = -1;  // a casa dele fica livre enquanto arrasta
                if (g_targetRc < 0) Nearest(g, *g_drag, g_winStart, g_targetRc, g_targetRow);
                g_ghostTo = CellPx(g, *g_drag, g_targetRc, g_targetRow);
                g_gx = g_ghostTo.x; g_gy = g_ghostTo.y;
                PaintGhost(*g_drag);
                g_placing = true;
                SetWindowPos(g_ghost, g_drag->back, (int)g_gx, (int)g_gy, 0, 0, SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
                g_placing = false;
                Animate(true);
            }
            if (g_dragging) {
                POINT p{ g_winStart.x + dx, g_winStart.y + dy };
                MoveWin(*g_drag, p.x, p.y);
                Grid g = GridNow(g_drag->wnd);
                Nearest(g, *g_drag, p, g_targetRc, g_targetRow);
                if(g_targetRc>=0)g_ghostTo = CellPx(g, *g_drag, g_targetRc, g_targetRow);
            }
        }
        return 0;
    case WM_LBUTTONUP: case WM_CAPTURECHANGED:
        if (g_drag && (m == WM_CAPTURECHANGED || GetCapture() == h)) {
            Widget* d = g_drag; g_drag = nullptr;
            bool dragged = g_dragging; g_dragging = false;
            if (m == WM_LBUTTONUP) ReleaseCapture();
            if (dragged) {  // encaixa na casa com a mola
                d->rc = g_targetRc; d->row = g_targetRow;
                if(d->rc>=0){SaveCell(*d);AnimateTo(*d,CellPx(GridNow(d->wnd),*d,d->rc,d->row));}
                else Reflow();
                Animate(true);
            } else if (m == WM_LBUTTONUP) {
                POINT c{}; GetCursorPos(&c); ScreenToClient(d->wnd, &c);
                float sc = d->renderScale > 0 ? d->renderScale : 1.f;
                Click(*d, { (float)c.x / sc, (float)c.y / sc });
            }
        }
        return 0;
    case WM_RBUTTONUP:
        if (wd) { POINT c; GetCursorPos(&c); Menu(wd, c); }
        return 0;
    }
    return DefWindowProcW(h, m, wp, lp);
}

const UINT WM_WG_DESK = WM_APP + 62;
// a mesa veio para a frente (Win+D, "mostrar a área de trabalho", clique na mesa): os widgets sobem na hora
// (antes só na conferência de 3 s: no Win+D eles demoravam a aparecer)
void CALLBACK OnForeground(HWINEVENTHOOK, DWORD, HWND h, LONG obj, LONG, DWORD, DWORD) {
    if (obj != OBJID_WINDOW || !h) return;
    wchar_t c[32] = {}; GetClassNameW(h, c, 32);
    if (mesa::IsDeskClass(c)) PostMessageW(g_timer, WM_WG_DESK, 0, 0);
}

void InitWidget(Widget& wd,HINSTANCE hi){
        wd.back = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_NOREDIRECTIONBITMAP, L"ShellWidgetFundo", L"", WS_POPUP, 0, 0, 10, 10, nullptr, nullptr, hi, nullptr);
        if (!wd.back) return;
        wd.glass = backdrop::Attach(wd.back);
        if (!wd.glass) {
            DestroyWindow(wd.back);
            wd.back = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, L"ShellWidgetFundo", L"", WS_POPUP, 0, 0, 10, 10, nullptr, nullptr, hi, nullptr);
            DWORD corner = 2; DwmSetWindowAttribute(wd.back, 33, &corner, sizeof(corner));
            ui::Acrylic(wd.back, g_dark ? 0x60201E1Eu : 0x30F6F6F6u);
        } else { DWORD corner = 1; DwmSetWindowAttribute(wd.back, 33, &corner, sizeof(corner)); }
        COLORREF none = 0xFFFFFFFE;
        DwmSetWindowAttribute(wd.back, 34, &none, sizeof(none));
        BOOL off = TRUE; DwmSetWindowAttribute(wd.back, DWMWA_TRANSITIONS_FORCEDISABLED, &off, sizeof(off));
        wd.wnd = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_NOREDIRECTIONBITMAP, L"ShellWidget", wd.name, WS_POPUP, 0, 0, 10, 10, wd.back, nullptr, hi, nullptr);
        if (!wd.wnd) {if(wd.back)DestroyWindow(wd.back);wd.back=nullptr;return;}
        DwmSetWindowAttribute(wd.wnd, DWMWA_TRANSITIONS_FORCEDISABLED, &off, sizeof(off));
        apps::ours.push_back(wd.wnd);
        apps::ours.push_back(wd.back);
        wd.s.hwnd = wd.wnd;
        {
            std::wstring t = shell::Setting((std::wstring(L"widget.") + wd.id + L".tam").c_str(), L"");
            if (!t.empty()) AplicaTamanho(wd, t[0]);
        }
        wd.on=shell::Setting((std::wstring(L"widget.") + wd.id + L".on").c_str(), wd.ext?L"0":L"1") != L"0";
    }
void BindExtension(Widget& w,const wex::Def& d){
    w.ownedExt=std::make_shared<const wex::Def>(d);
    w.ext=w.ownedExt.get();w.id=w.ext->id.c_str();w.name=w.ext->name.c_str();
}
void DropWidget(Widget& w){
    auto forget=[](HWND h){auto& v=apps::ours;v.erase(std::remove(v.begin(),v.end(),h),v.end());};
    if(w.wnd){ui::GpuFree(w.s);forget(w.wnd);DestroyWindow(w.wnd);w.wnd=nullptr;}
    if(w.back){if(w.glass)backdrop::Detach(w.back);forget(w.back);DestroyWindow(w.back);w.back=nullptr;}
}
void RefreshWidgets(){
    // No mutation when gallery, drag, animated placement or a nested menu owns widget pointers.
    if(g_widgetMenu||g_drag||!g_moves.empty()||(wg::wnd&&IsWindowVisible(wg::wnd)))return;
    auto defs=wex::WidgetCatalog();bool changed=false;
    for(size_t i=0;i<g_w.size();){
        auto& w=g_w[i];if(!w.ext){++i;continue;}
        auto d=std::find_if(defs.begin(),defs.end(),[&](const wex::Def& def){return def.id==w.id;});
        if(d==defs.end()){
            DropWidget(w);g_w.erase(g_w.begin()+i);changed=true;continue;
        }
        if(!wex::SameDefinition(*w.ext,*d)){
            auto size=TamanhoDe(w);auto centerKey=wg::CenterKey(w);
            auto center=shell::Setting(centerKey.c_str(),L"0");
            BindExtension(w,*d);AplicaTamanho(w,size);
            if(w.wnd)SetWindowTextW(w.wnd,w.name);
            if(!center.empty()&&center[0]!=L'0'&&!TemTamanho(w,center[0])){
                shell::SetSetting(centerKey.c_str(),std::wstring(1,TamanhoPadrao(w)));
            }
            changed=true;
        }
        ++i;
    }
    for(auto& d:defs){
        if(ById(d.id)||g_w.size()>=21)continue;
        Widget w{K_EXTENSION,nullptr,nullptr,SMALL,SMALL};
        BindExtension(w,d);AplicaTamanho(w,TamanhoPadrao(w));w.on=false;
        g_w.push_back(std::move(w));InitWidget(g_w.back(),GetModuleHandleW(nullptr));changed=true;
    }
    if(changed){Reflow();PublishCentral();Log(L"widgets: extension catalog reconciled");}
}
LRESULT CALLBACK TimerProc(HWND h, UINT m, WPARAM wp, LPARAM lp) {
    if (m == WM_WG_FRAME) { Frame(); return 0; }
    if (m == WM_WG_DESK) { if (!g_drag) for (auto& w : g_w) if (w.on && w.rc>=0 && BelowDesktop(w)) { for (auto& x : g_w) if (x.on && x.rc>=0) PlaceAtDesktop(x); break; } return 0; }
    if (m == WM_WX_READY) { for (auto& w : g_w) if (w.kind == K_WEATHER || w.kind == K_SUN) Paint(w); return 0; }
    if (m == WM_TIMER && wp == 1) {
        SYSTEMTIME t; GetLocalTime(&t);
        SetTimer(h, 1, 1000 - t.wMilliseconds + 5, nullptr);  // na virada do segundo
        bool dark = ui::Dark();
        bool all = dark != g_dark || t.wMinute != g_lastMinute;
        g_dark = dark; g_lastMinute = t.wMinute;
        static int tick;
        bool checkZ = true;  // ordem das janelas: todo segundo, só pelo primeiro widget ligado (barato: para no primeiro achado)
        ++tick;
        if(tick%5==0){RefreshWidgets();aerial_handoff::Service(shell::dir+L"\\WacOSAerial.scr");}
        {   // área de trabalho mudou (a barra de menus reservou a faixa de cima depois que os widgets nasceram, ou o
            // Dock mudou): reposiciona. O Shell muda a área sem avisar todo mundo, então o WM_SETTINGCHANGE não chegava
            // e os widgets ficavam por cima da barra de menus (17/11/2026)
            static RECT lastWork{}; static UINT lastDpi=0;
            RECT work = shell::WorkAreaFor(MonitorFromPoint({ 0, 0 }, MONITOR_DEFAULTTOPRIMARY));  // a do Shell (issue #1)
            UINT dpi=GetDpiForWindow(g_timer);
            if ((!EqualRect(&work, &lastWork)||dpi!=lastDpi) && !g_drag && g_moves.empty()) {
                lastDpi=dpi;
                bool first = lastWork.right == 0;
                lastWork = work;
                (void)first;  // também na primeira: os widgets podem ter nascido com a área antiga (sem a barra)
                Reflow();
            }
        }
        bool below = false;
        if (checkZ) for (auto& w : g_w) if (w.on) { below = BelowDesktop(w); break; }
        static std::map<std::wstring, uint64_t> lastExtRev;
        bool anyVinylPlaying = false;
        for (auto& w : g_w) {
            if (!w.on || w.rc<0) continue;
            if (below) PlaceAtDesktop(w);
            bool extDirty = false;
            if (w.ext) {
                auto st = wex::Current(*w.ext);
                if (st.tmpl == L"vinyl" && st.playing && w.wnd && IsWindowVisible(w.wnd)) anyVinylPlaying = true;
                auto it = lastExtRev.find(w.id);
                if (it == lastExtRev.end() || it->second != st.rev) {
                    lastExtRev[w.id] = st.rev;
                    extDirty = true;
                }
            }
            if (all || w.kind == K_CLOCK || w.kind == K_WORLD || extDirty) Paint(w);
        }
        if (anyVinylPlaying && !g_vinylSpinOn) {
            g_vinylSpinOn = true; g_vinylLastTick = GetTickCount64();
            SetTimer(h, 3, 50, nullptr);
        } else if (!anyVinylPlaying && g_vinylSpinOn) {
            g_vinylSpinOn = false;
            KillTimer(h, 3);
        }
        return 0;
    }
    if (m == WM_TIMER && wp == 3) {
        ULONGLONG now = GetTickCount64();
        float dt = std::min(0.1f, (now - g_vinylLastTick) / 1000.f);
        g_vinylLastTick = now;
        g_vinylAngle = fmodf(g_vinylAngle + dt * 36.f, 360.f);
        bool stillPlaying = false;
        for (auto& w : g_w) {
            if (!w.on || w.rc < 0 || !w.ext || !w.wnd || !IsWindowVisible(w.wnd)) continue;
            auto st = wex::Current(*w.ext);
            if (st.tmpl == L"vinyl" && st.playing) { Paint(w); stillPlaying = true; }
        }
        if (!stillPlaying) { g_vinylSpinOn = false; KillTimer(h, 3); }
        return 0;
    }
    if (m == WM_TIMER && wp == 2) { Fetch(); return 0; }
    if (m == WM_DISPLAYCHANGE || m==WM_DPICHANGED || (m == WM_SETTINGCHANGE && wp == SPI_SETWORKAREA)) {
        Reflow();
        return 0;
    }
    return DefWindowProcW(h, m, wp, lp);
}

LRESULT CALLBACK BackProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == WM_MOUSEACTIVATE) return MA_NOACTIVATE;
    if (m == WM_WINDOWPOSCHANGING && !g_placing) ((WINDOWPOS*)l)->flags |= SWP_NOZORDER;
    return DefWindowProcW(h, m, w, l);
}

}  // namespace

// "Editar Widgets…" (menu da mesa e da Central): a lista dos widgets para ligar ou desligar, mesmo sem nenhum na
// tela (antes só dava pelo menu de um widget: removidos todos, não havia como trazer de volta)
void widgets::EditMenu(POINT pt) { if (!g_w.empty()) wg::Open(pt); }

// Ajustes > Mesa e Dock > Personalizar a Mesa liga/desliga cada widget (widget.<id>.on): segue o arquivo
void widgets::StageVisibilityChanged(){
    bool show=StageWidgetsVisible();
    for(auto& w:g_w){
        if(!w.on||w.rc<0||!w.wnd)continue;
        if(!show){ShowWindow(w.wnd,SW_HIDE);ShowWindow(w.back,SW_HIDE);}
        else if(!IsWindowVisible(w.wnd)){ShowWindow(w.back,SW_SHOWNOACTIVATE);ShowWindow(w.wnd,SW_SHOWNOACTIVATE);PlaceAtDesktop(w);Paint(w);}
    }
}
void widgets::SettingsChanged() {
    static std::wstring appearanceKey;
    auto nextKey=WidgetAppearanceKey()+std::wstring(ui::Dark()?L"/system-dark":L"/system-light");
    if(nextKey!=appearanceKey){appearanceKey=nextKey;g_dark=ui::Dark();PaintAll();}
    // a cidade do tempo mudou (Tempo > Usar como Meu Local, ou "Editar Local…" do widget): busca já, sem esperar 15 min
    static cidade::Padrao def;
    static std::wstring lastPlace = shell::Setting(L"tempoLat", def.lat.c_str()) + L"," + shell::Setting(L"tempoLon", def.lon.c_str());
    std::wstring place = shell::Setting(L"tempoLat", def.lat.c_str()) + L"," + shell::Setting(L"tempoLon", def.lon.c_str());
    if (place != lastPlace) { lastPlace = place; Fetch(); }
    for (auto& wd : g_w) {
        if (!wd.wnd) continue;
        if(wd.kind==K_WEATHER&&wd.on)InvalidateRect(wd.wnd,nullptr,FALSE);
        bool want = shell::Setting((std::wstring(L"widget.") + wd.id + L".on").c_str(), wd.ext?L"0":L"1") != L"0";
        if (want != wd.on) Show(wd, want);
    }
}

void widgets::Create(HINSTANCE hi) {
    WNDCLASSW bc{}; bc.lpfnWndProc = BackProc; bc.hInstance = hi; bc.lpszClassName = L"ShellWidgetFundo";
    RegisterClassW(&bc);
    WNDCLASSW wc{}; wc.lpfnWndProc = Proc; wc.hInstance = hi; wc.lpszClassName = L"ShellWidget"; wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    RegisterClassW(&wc);
    WNDCLASSW tc{}; tc.lpfnWndProc = TimerProc; tc.hInstance = hi; tc.lpszClassName = L"ShellWidgetsRelogio";
    RegisterClassW(&tc);
    g_timer = CreateWindowExW(WS_EX_TOOLWINDOW, tc.lpszClassName, L"", WS_POPUP, 0, 0, 0, 0, nullptr, nullptr, hi, nullptr);  // recebe WM_DISPLAYCHANGE
    WNDCLASSW gc{}; gc.lpfnWndProc = BackProc; gc.hInstance = hi; gc.lpszClassName = L"ShellWidgetSombra";
    RegisterClassW(&gc);
    g_ghost = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_LAYERED | WS_EX_TRANSPARENT, gc.lpszClassName, L"", WS_POPUP, 0, 0, 10, 10, nullptr, nullptr, hi, nullptr);
    g_ghostS.hwnd = g_ghost;
    g_menuOwner = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_LAYERED, tc.lpszClassName, L"", WS_POPUP, -32000, -32000, 1, 1, nullptr, nullptr, hi, nullptr);
    SetLayeredWindowAttributes(g_menuOwner, 0, 0, LWA_ALPHA);
    apps::ours.push_back(g_menuOwner);
    apps::ours.push_back(g_ghost);

    g_w = { { K_WEATHER, L"tempo", L"Tempo", MEDIUM, SMALL },
            { K_CLOCK, L"relogio", L"Relógio", SMALL, SMALL },
            { K_CALENDAR, L"calendario", L"Calendário", SMALL, SMALL },
            { K_WORLD, L"mundial", L"Relógio Mundial", MEDIUM, SMALL },
            { K_SUN, L"sol", L"Nascer do Sol", SMALL, SMALL } };
    g_w.reserve(g_w.size()+16);
    for(auto& d:wex::WidgetCatalog()){
        Widget w{K_EXTENSION,nullptr,nullptr,SMALL,SMALL};
        BindExtension(w,d);AplicaTamanho(w,TamanhoPadrao(w));w.on=false;g_w.push_back(std::move(w));
    }
    g_dark = ui::Dark();
    LoadCache();
    for(auto& wd:g_w) InitWidget(wd,hi);
    Reflow();
    PublishCentral();
    SetTimer(g_timer, 1, 1000, nullptr);
    SetTimer(g_timer, 2, 15 * 60 * 1000, nullptr);
    SetWinEventHook(EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND, nullptr, OnForeground, 0, 0, WINEVENT_OUTOFCONTEXT);
    Fetch();
    Log(L"widgets: %zu na mesa (tempo de %ls)", g_w.size(), City().c_str());
}

std::vector<RECT> widgets::Areas() {
    std::vector<RECT> r;
    for (auto& w : g_w) if (w.on && w.wnd && IsWindowVisible(w.wnd)) { RECT x; GetWindowRect(w.wnd, &x); r.push_back(x); }
    return r;
}
