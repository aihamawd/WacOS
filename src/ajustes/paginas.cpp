// As páginas do Ajustes do Sistema, na ordem e com os nomes do macOS Sequoia (pt-BR). Cada uma
// mostra e muda o equivalente do Windows; o que não tem como ser feito aqui abre a página do Windows.
#include "ajustes.h"
#include "../shell/extensions.h"
#include <dwrite_3.h>
#include <cstdio>
#include "../comum/fonte_cjk.h" // a reserva para coreano, japonês e chinês
#include <set>
#include <mutex>
#include <thread>
#include <atomic>
#include <shlobj.h>
#include <shobjidl.h>
#include <shlwapi.h>
#include <shellapi.h>
#include <wincodec.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <mferror.h>
#include <mmsystem.h>
#pragma comment(lib, "winmm.lib")
#include "../comum/simbolos.h"  // símbolos SF da prévia do Liquid Glass (Golden Gate)
#include "../comum/siri.h"      // Siri com a chave do usuário (issue #39)
#include "../comum/spotlight_keywords.h"
#include "../comum/online_icons.h"
#include "../comum/wsm-desktop-integration.h"
#pragma comment(lib, "mfplat.lib")
#pragma comment(lib, "mfreadwrite.lib")
#pragma comment(lib, "mfuuid.lib")

void AskText(const std::wstring& title, const std::wstring& message, const std::wstring& okLabel, bool password,
             std::function<void(const std::wstring&)> ok, const std::wstring& prefill = L"");

using namespace aj;

Page Armazenamento();


namespace {

// cores dos quadradinhos (as do Ajustes do Mac)
const UINT32 C_BLUE = 0x0A84FF, C_GREEN = 0x34C759, C_GRAY = 0x8E8E93, C_DARK = 0x2C2C2E, C_RED = 0xFF3B30, C_PINK = 0xFF2D55,
             C_INDIGO = 0x5856D6, C_PURPLE = 0xAF52DE, C_CYAN = 0x32ADE6, C_ORANGE = 0xFF9500, C_TEAL = 0x30B0C7;

std::wstring Fmt(const wchar_t* f, ...) {
    wchar_t buf[512];
    va_list a; va_start(a, f); vswprintf_s(buf, Tr(f), a); va_end(a);  // o formato no idioma escolhido (mesmos %d/%ls)
    return buf;
}

std::wstring Size(ULONGLONG b) {
    double gb = b / 1e9;
    return gb >= 1000 ? Fmt(L"%.2f TB", gb / 1000) : gb >= 10 ? Fmt(L"%.0f GB", gb) : Fmt(L"%.1f GB", gb);
}

Row Value(const std::wstring& label, std::function<std::wstring()> v) { Row r; r.kind = Kind::Value; r.label = label; r.value = v; return r; }
Row Value(const std::wstring& label, const std::wstring& v) { return Value(label, [v] { return v; }); }
Row Toggle(const std::wstring& label, std::function<bool()> get, std::function<void(bool)> set, const std::wstring& detail = L"") {
    Row r; r.kind = Kind::Toggle; r.label = label; r.get = get; r.set = set; r.detail = detail; return r;
}
Row Popup(const std::wstring& label, std::vector<std::wstring> opts, std::function<int()> get, std::function<void(int)> set) {
    Row r; r.kind = Kind::Popup; r.label = label; r.options = opts; r.getIdx = get; r.setIdx = set; return r;
}
Row Slider(const std::wstring& label, float mn, float mx, std::function<float()> get, std::function<void(float)> set,
           const std::wstring& minG = L"", const std::wstring& maxG = L"") {
    Row r; r.kind = Kind::Slider; r.label = label; r.min = mn; r.max = mx; r.getF = get; r.setF = set; r.minGlyph = minG; r.maxGlyph = maxG; return r;
}
Row Link(const std::wstring& label, std::function<void()> click, wchar_t icon = 0, UINT32 color = 0, std::function<std::wstring()> v = nullptr) {
    Row r; r.kind = Kind::Link; r.label = label; r.click = click; r.icon = icon; r.iconColor = color; r.value = v; return r;
}
Row Uri(const std::wstring& label, const std::wstring& uri, wchar_t icon = 0, UINT32 color = 0) {
    return Link(label, [uri] { OpenUri(uri); }, icon, color);
}
Row Button(const std::wstring& label, const std::wstring& button, std::function<void()> click, const std::wstring& detail = L"") {
    Row r; r.kind = Kind::Button; r.label = label; r.button = button; r.click = click; r.detail = detail; return r;
}
Row Note(const std::wstring& text) {  // linha só de texto cinza (explicação)
    Row r; r.kind = Kind::Custom;
    r.height = 0;
    r.draw = [text](Ctx& c, D2D1_RECT_F rr) {
        c.note->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
        Text(c, text, D2D1::RectF(rr.left + 10, rr.top + 9, rr.right - 10, rr.bottom), c.note, c.text2);
        c.note->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    };
    r.height = 38;
    return r;
}
Group G(std::vector<Row> rows, const std::wstring& title = L"", const std::wstring& sub = L"") { Group g; g.rows = std::move(rows); g.title = title; g.subtitle = sub; return g; }

// botões alinhados à direita, fora das caixas (ex.: "Avançado…", "Relatório do Sistema…")
Row Buttons(std::vector<std::pair<std::wstring, std::function<void()>>> bs) {
    Row r; r.kind = Kind::Custom; r.height = 34;
    r.draw = [bs](Ctx& c, D2D1_RECT_F rr) {
        float right = rr.right;
        for (int i = (int)bs.size() - 1; i >= 0; i--) {
            float w = 0;
            IDWriteTextLayout* tl = nullptr;
            if (SUCCEEDED(gfx::dw->CreateTextLayout(bs[i].first.c_str(), (UINT32)bs[i].first.size(), c.center, 400, 30, &tl))) { DWRITE_TEXT_METRICS m{}; tl->GetMetrics(&m); w = m.width; tl->Release(); }
            w = std::max(w + (tahoe::On() ? 28 : 22), 60.f);
            D2D1_RECT_F b = tahoe::On() ? D2D1::RectF(right - w, rr.top + 4, right, rr.top + 30) : D2D1::RectF(right - w, rr.top + 6, right, rr.top + 28);
            ButtonFace(c, b, bs[i].first);
            right = b.left - 10;
        }
    };
    r.clickAt = [bs](D2D1_POINT_2F p, D2D1_RECT_F rr) {
        float right = rr.right;
        for (int i = (int)bs.size() - 1; i >= 0; i--) {
            float w = 0;
            IDWriteTextLayout* tl = nullptr;
            IDWriteTextFormat* tf = nullptr;
            cjk::Format(gfx::dw, L"SF Pro Text", nullptr, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, 13, L"pt-br", &tf);
            if (tf && SUCCEEDED(gfx::dw->CreateTextLayout(bs[i].first.c_str(), (UINT32)bs[i].first.size(), tf, 400, 30, &tl))) { DWRITE_TEXT_METRICS m{}; tl->GetMetrics(&m); w = m.width; tl->Release(); }
            if (tf) tf->Release();
            w = std::max(w + (tahoe::On() ? 28 : 22), 60.f);
            if (p.x >= right - w && p.x <= right && p.y >= rr.top + 4 && p.y <= rr.top + 30) { bs[i].second(); return; }
            right -= w + 10;
        }
    };
    return r;
}
Group Plain(Row r) { Group g; g.box = false; g.rows.push_back(r); return g; }

// cabeçalho grande no topo de páginas como Wi-Fi e Bluetooth (ícone + título + descrição)
Row Hero(wchar_t glyph, UINT32 color, const std::wstring& title, const std::wstring& text) {
    Row r; r.kind = Kind::Custom; r.height = 112;
    r.draw = [=](Ctx& c, D2D1_RECT_F rr) {
        float cx = (rr.left + rr.right) / 2;
        Tile(c, D2D1::RectF(cx - 24, rr.top + 14, cx + 24, rr.top + 62), glyph, color, SymbolFor(title));
        IDWriteTextFormat* tf = nullptr;
        cjk::Format(gfx::dw, L"SF Pro Display", nullptr, DWRITE_FONT_WEIGHT_BOLD, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, 15, L"pt-br", &tf);
        if (tf) { tf->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER); Text(c, title, D2D1::RectF(rr.left + 10, rr.top + 66, rr.right - 10, rr.top + 86), tf, c.text); tf->Release(); }
        c.note->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
        c.note->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
        Text(c, text, D2D1::RectF(rr.left + 40, rr.top + 87, rr.right - 40, rr.bottom), c.note, c.text2);
        c.note->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        c.note->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
    };
    return r;
}

// ---- reaproveitados por várias páginas
const std::vector<int> MINUTES = { 1, 2, 3, 5, 10, 15, 20, 30, 45, 60, 120, 180, 300, 0 };
std::vector<std::wstring> MinuteLabels(const wchar_t* prefix) {
    std::vector<std::wstring> r;
    for (int m : MINUTES) r.push_back(m == 0 ? L"Nunca" : m < 60 ? Fmt(L"%ls%d minuto%ls", Tr(prefix), m, m > 1 ? L"s" : L"") : Fmt(L"%ls%d hora%ls", Tr(prefix), m / 60, m >= 120 ? L"s" : L""));
    return r;
}
int MinuteIndex(int m) {
    if (m == 0) return (int)MINUTES.size() - 1;
    for (int i = 0; i < (int)MINUTES.size() - 1; i++) if (MINUTES[i] >= m) return i;
    return (int)MINUTES.size() - 2;
}

// ================= Conta
Page Conta() {
    const sys::Info& inf = sys::About();
    Page p;
    Row head; head.kind = Kind::Custom; head.height = 150;
    head.draw = [&inf](Ctx& c, D2D1_RECT_F rr) {
        float cx = (rr.left + rr.right) / 2;
        D2D1_POINT_2F m{ cx, rr.top + 52 };
        if (ID2D1Bitmap* pic = sys::AccountPicture()) {
            ID2D1Factory* f = nullptr; c.dc->GetFactory(&f);
            ID2D1EllipseGeometry* eg = nullptr; f->CreateEllipseGeometry(D2D1::Ellipse(m, 40, 40), &eg);
            c.dc->PushLayer(D2D1::LayerParameters(D2D1::InfiniteRect(), eg), nullptr);
            c.dc->DrawBitmap(pic, D2D1::RectF(m.x - 40, m.y - 40, m.x + 40, m.y + 40), 1, D2D1_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC);
            c.dc->PopLayer();
            eg->Release(); f->Release();
        } else {
            c.br->SetColor(D2D1::ColorF(0.6f, 0.6f, 0.63f, 1));
            c.dc->FillEllipse(D2D1::Ellipse(m, 40, 40), c.br);
        }
        IDWriteTextFormat* tf = nullptr;
        cjk::Format(gfx::dw, L"SF Pro Display", nullptr, DWRITE_FONT_WEIGHT_BOLD, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, 20, L"pt-br", &tf);
        if (tf) { tf->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER); Text(c, inf.fullName, D2D1::RectF(rr.left, rr.top + 100, rr.right, rr.top + 126), tf, c.text); tf->Release(); }
        c.note->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
        Text(c, inf.user + L" · " + inf.computer, D2D1::RectF(rr.left, rr.top + 126, rr.right, rr.top + 144), c.note, c.text2);
        c.note->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
    };
    p.groups.push_back(Plain(head));
    p.groups.push_back(G({ Uri(L"Informações Pessoais", L"ms-settings:yourinfo", 0xE77B, C_GRAY),
                           Uri(L"Início de Sessão e Segurança", L"ms-settings:signinoptions", 0xE72E, C_GRAY),
                           Uri(L"E-mail e Contas", L"ms-settings:emailandaccounts", L'@', C_BLUE) }));
    p.groups.push_back(G({ Uri(L"Família", L"ms-settings:family-group", 0xE716, C_BLUE),
                           Uri(L"Backup do Windows (OneDrive)", L"ms-settings:backup", 0xE753, C_CYAN) }));
    return p;
}

// ================= Wi-Fi
Page WiFi() {
    Page p;
    int st = sys::RadioState(sys::RADIO_WIFI);
    if (!sys::WifiPresent() && st == -1) {
        p.groups.push_back(Plain(Hero(0xE701, C_BLUE, L"Wi‑Fi", L"Nenhum adaptador de Wi‑Fi foi encontrado neste computador. A conexão de rede está em Rede.")));
        p.groups.push_back(G({ Link(L"Rede", [] { int i = SidebarIndexFor(L"rede"); (void)i; OpenUri(L"ms-settings:network"); }, 0xE774, C_BLUE) }));
        return p;
    }
    // como no macOS 26: ícone, título com a explicação embaixo e a chave à direita
    Row t = Toggle(L"Wi‑Fi", [] { return sys::RadioState(sys::RADIO_WIFI) == 1; }, [](bool on) { sys::SetRadio(sys::RADIO_WIFI, on); },
                   L"Configure o Wi‑Fi para conectar este computador à internet sem fio. Ligue o Wi‑Fi e escolha uma rede.");
    t.icon = 0xE701; t.iconColor = C_BLUE;
    t.height = 64;
    std::wstring cur = sys::WifiCurrent();
    Group top = G({ t });
    if (!cur.empty() && st != 0) {  // rede atual: nome, "● Conectado" em verde, cadeado, sinal e Detalhes…
        int sig = 100; bool sec = true;
        for (auto& n : sys::WifiNetworks()) if (n.connected) { sig = n.signal; sec = n.secure; }
        Row r; r.kind = Kind::Custom; r.height = 54;
        r.draw = [cur, sig, sec](Ctx& c, D2D1_RECT_F rr) {
            Text(c, cur, D2D1::RectF(rr.left + 10, rr.top + 7, rr.right - 160, rr.top + 27), c.body, c.text);
            c.br->SetColor(D2D1::ColorF(0.20f, 0.78f, 0.35f, 1));
            c.dc->FillEllipse(D2D1::Ellipse({ rr.left + 15, rr.top + 37 }, 4.5f, 4.5f), c.br);
            Text(c, L"Conectado", D2D1::RectF(rr.left + 25, rr.top + 27, rr.right - 160, rr.top + 47), c.note, c.text2);
            D2D1_RECT_F b = D2D1::RectF(rr.right - 10 - 96, (rr.top + rr.bottom) / 2 - 13, rr.right - 10, (rr.top + rr.bottom) / 2 + 13);
            ButtonFace(c, b, L"Detalhes…");
            float x = b.left - 12;
            D2D1_COLOR_F w = c.text; w.a *= sig > 66 ? 1 : sig > 33 ? 0.75f : 0.5f;
            Text(c, std::wstring(1, (wchar_t)0xE701), D2D1::RectF(x - 18, rr.top, x, rr.bottom), c.glyphSmall, w);
            if (sec) Text(c, std::wstring(1, (wchar_t)0xE72E), D2D1::RectF(x - 40, rr.top, x - 22, rr.bottom), c.glyphSmall, c.text);
        };
        r.clickAt = [](D2D1_POINT_2F pt, D2D1_RECT_F rr) { if (pt.x > rr.right - 110) OpenUri(L"ms-settings:network-wifi"); };
        top.rows.push_back(r);
    }
    p.groups.push_back(top);
    if (st == 0) return p;
    auto nets = sys::WifiNetworks();
    Group known = G({}, L"Redes Conhecidas"), other = G({}, L"Outras Redes");
    for (auto& n : nets) {
        if (n.connected) continue;
        Row r; r.kind = Kind::Custom; r.height = 42;
        std::wstring ssid = n.ssid; bool secure = n.secure, isKnown = n.known; int signal = n.signal;
        r.draw = [ssid, secure, signal](Ctx& c, D2D1_RECT_F rr) {
            Text(c, ssid, D2D1::RectF(rr.left + 30, rr.top, rr.right - 80, rr.bottom), c.body, c.text);
            float x = rr.right - 12;
            D2D1_COLOR_F weak = c.text; weak.a *= signal > 66 ? 1 : signal > 33 ? 0.7f : 0.45f;
            Text(c, std::wstring(1, (wchar_t)0xE701), D2D1::RectF(x - 18, rr.top, x, rr.bottom), c.glyphSmall, weak);
            if (secure) Text(c, std::wstring(1, (wchar_t)0xE72E), D2D1::RectF(x - 40, rr.top, x - 22, rr.bottom), c.glyphSmall, c.text);
        };
        r.clickAt = [ssid, secure, isKnown](D2D1_POINT_2F, D2D1_RECT_F) {
            if (isKnown || !secure) { sys::WifiConnect(ssid, L"", secure); Rebuild(); return; }
            AskText(Tr(L"A rede Wi‑Fi “") + ssid + Tr(L"” requer uma senha."), L"", L"Conectar", true,
                    [ssid](const std::wstring& pw) { sys::WifiConnect(ssid, pw, true); Rebuild(); });
        };
        (isKnown ? known : other).rows.push_back(r);
    }
    if (!known.rows.empty()) p.groups.push_back(known);
    if (!other.rows.empty()) p.groups.push_back(other);
    if (!cur.empty()) p.groups.push_back(G({ Button(Tr(L"Desconectar de “") + cur + L"”", L"Desconectar", [] { sys::WifiDisconnect(); Rebuild(); }) }));
    p.groups.push_back(Plain(Buttons({ { L"Avançado…", [] { OpenUri(L"ms-settings:network-wifisettings"); } } })));
    return p;
}

// ================= Bluetooth
Page Bluetooth() {
    Page p;
    int st = sys::RadioState(sys::RADIO_BT);
    if (st == -1) {
        p.groups.push_back(Plain(Hero(0xE702, C_BLUE, L"Bluetooth", L"Nenhum adaptador Bluetooth foi encontrado neste computador.")));
        return p;
    }
    wchar_t name[64]; DWORD n = 64; GetComputerNameW(name, &n);
    Row t = Toggle(L"Bluetooth", [] { return sys::RadioState(sys::RADIO_BT) == 1; }, [](bool on) { sys::SetRadio(sys::RADIO_BT, on); },
                   L"Conecte acessórios para ouvir música, digitar e jogar.");
    t.icon = 0xE702; t.iconColor = C_BLUE;
    Group top = G({ t });
    if (st == 1) top.rows.push_back(Note(std::wstring(Tr(L"Este computador está detectável como “")) + name + Tr(L"” enquanto os ajustes do Bluetooth estão abertos.")));
    p.groups.push_back(top);
    if (st == 0) return p;
    Group mine = G({}, L"Meus Dispositivos");
    for (auto& d : sys::BluetoothDevices()) {
        // ícone pelo tipo (classe Bluetooth: periférico = mouse/teclado, áudio = fone), nome e o estado embaixo, (i) à direita
        Row r; r.kind = Kind::Custom; r.height = 52;
        std::wstring nm = d.name; bool con = d.connected; ULONG cls = d.cls;
        r.draw = [nm, con, cls](Ctx& c, D2D1_RECT_F rr) {
            ULONG major = (cls >> 8) & 0x1F, minor = (cls >> 2) & 0x3F;
            wchar_t g = major == 4 ? 0xE7F6 /*fone*/ : major == 5 ? ((minor & 0x10) ? 0xE765 /*teclado*/ : 0xE962 /*mouse*/) : major == 2 ? 0xE8EA /*celular*/ : 0xE702;
            Text(c, std::wstring(1, g), D2D1::RectF(rr.left + 10, rr.top, rr.left + 36, rr.bottom), c.glyph, c.text2);
            Text(c, nm, D2D1::RectF(rr.left + 46, rr.top + 7, rr.right - 50, rr.top + 27), c.body, c.text);
            Text(c, con ? L"Conectado" : L"Não Conectado", D2D1::RectF(rr.left + 46, rr.top + 27, rr.right - 50, rr.top + 45), c.note, c.text2);
            float cx = rr.right - 22, cy = (rr.top + rr.bottom) / 2;  // (i)
            c.br->SetColor(c.text2);
            c.dc->DrawEllipse(D2D1::Ellipse({ cx, cy }, 9, 9), c.br, 1.2f);
            Text(c, L"i", D2D1::RectF(cx - 9, cy - 9, cx + 9, cy + 9), c.center, c.text2);
        };
        r.clickAt = [](D2D1_POINT_2F, D2D1_RECT_F) { OpenUri(L"ms-settings:bluetooth"); };
        mine.rows.push_back(r);
    }
    if (mine.rows.empty()) mine.rows.push_back(Note(L"Nenhum dispositivo emparelhado."));
    p.groups.push_back(mine);
    p.groups.push_back(G({ Button(L"Novo dispositivo", L"Adicionar…", [] {
        wchar_t sysdir[MAX_PATH]; GetSystemDirectoryW(sysdir, MAX_PATH);
        ShellExecuteW(nullptr, L"open", (std::wstring(sysdir) + L"\\DevicePairingWizard.exe").c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    }) }, L"Dispositivos Próximos"));
    p.groups.push_back(Plain(Buttons({ { L"Avançado…", [] { OpenUri(L"ms-settings:bluetooth"); } } })));
    return p;
}

// ================= Rede
Page RedeDetalhe(sys::NetIf n) {
    Page p;
    p.groups.push_back(G({ Value(L"Status", n.up ? L"Conectado" : L"Não conectado"), Value(L"Tipo", n.kind), Value(L"Endereço IP", n.ip.empty() ? L"—" : n.ip) }));
    p.groups.push_back(Plain(Buttons({ { L"Ajustes do Adaptador…", [] { OpenUri(L"ms-settings:network-advancedsettings"); } } })));
    return p;
}

Page Rede() {
    Page p;
    Group ifs = G({});
    for (auto& n : sys::Interfaces()) {
        Row r = Link(n.name, [n] { Push(n.name, [n] { return RedeDetalhe(n); }); }, n.kind == L"Ethernet" ? (wchar_t)0xE839 : (wchar_t)0xE701, C_BLUE,
                     [up = n.up] { return std::wstring(up ? L"Conectado" : L"Não conectado"); });
        ifs.rows.push_back(r);
    }
    if (ifs.rows.empty()) ifs.rows.push_back(Note(L"Nenhum adaptador de rede encontrado."));
    p.groups.push_back(ifs);
    p.groups.push_back(G({ Uri(L"Firewall", L"windowsdefender://network", 0xE83D, C_RED),
                           Uri(L"VPN", L"ms-settings:network-vpn", 0xE705, C_BLUE),
                           Uri(L"Proxies", L"ms-settings:network-proxy", 0xE774, C_GRAY) }, L"Outros Serviços"));
    return p;
}

// ================= Energia / Bateria
Page Energia() {
    Page p;
    int pct = 0; bool charging = false;
    if (sys::HasBattery(&pct, &charging))
        p.groups.push_back(G({ Value(L"Nível da Bateria", Fmt(L"%d%%%ls", pct, charging ? Tr(L" (carregando)") : L"")) }));
    p.groups.push_back(G({ Popup(L"Modo de Energia", { L"Economia de Energia", L"Equilibrado", L"Melhor Desempenho" }, [] { return sys::PowerMode(); },
                                 [](int i) { sys::SetPowerMode(i); }) }));
    p.groups.push_back(G({ Popup(L"Desligar a tela quando inativo", MinuteLabels(L"Após "), [] { return MinuteIndex(sys::DisplayOffMinutes()); },
                                 [](int i) { sys::SetDisplayOffMinutes(MINUTES[i]); }),
                           Popup(L"Repousar quando inativo", MinuteLabels(L"Após "), [] { return MinuteIndex(sys::SleepMinutes()); },
                                 [](int i) { sys::SetSleepMinutes(MINUTES[i]); }) }));
    // App Nap do Mac (shell\memoria.cpp): o Shell põe no modo eficiência do Windows quem está fora de vista
    p.groups.push_back(G({ Toggle(L"Soneca de Apps", [] { return Setting(L"app_nap", L"1") != L"0"; },
                                  [](bool v) { SetSetting(L"app_nap", v ? L"1" : L"0"); },
                                  L"Programas com todas as janelas escondidas, minimizadas ou cobertas por 30 segundos passam a gastar menos processador, como o App Nap do Mac. Voltam ao normal assim que aparecem. Não vale para o que está tocando ou gravando som.") }));
    // Modo Jogo do Mac (shell\jogo.cpp): jogo na frente → o Shell desliga o que mais pesa até o jogo fechar
    p.groups.push_back(G({ Toggle(L"Modo Jogo", [] { return Setting(L"modo_jogo", L"1") != L"0"; },
                                  [](bool v) { SetSetting(L"modo_jogo", v ? L"1" : L"0"); },
                                  L"Quando um jogo vem para a frente, o WacOS desliga o vidro real, os efeitos que acompanham o mouse e os Cantos Ativos e passa a usar menos processador, até o jogo fechar. Jogos que não forem reconhecidos podem ser postos em jogos.txt, na pasta de ajustes.") }));
    p.groups.push_back(Plain(Buttons({ { L"Opções de Energia…", [] { OpenUri(L"ms-settings:powersleep"); } } })));
    return p;
}

// ================= Geral
Page Sobre() {
    const sys::Info& i = sys::About();
    Page p;
    Row head; head.kind = Kind::Custom; head.height = 150;
    std::wstring model = i.model.empty() ? L"PC" : i.model;
    head.draw = [model](Ctx& c, D2D1_RECT_F rr) {
        float cx = (rr.left + rr.right) / 2;
        // monitor desenhado (no lugar da foto do Mac)
        D2D1_RECT_F scr = D2D1::RectF(cx - 52, rr.top + 14, cx + 52, rr.top + 80);
        c.br->SetColor(D2D1::ColorF(0.12f, 0.12f, 0.13f, 1));
        c.dc->FillRoundedRectangle(D2D1::RoundedRect(scr, 5, 5), c.br);
        ID2D1GradientStopCollection* st = nullptr;
        D2D1_GRADIENT_STOP gs[2] = { { 0, D2D1::ColorF(0.24f, 0.55f, 0.95f, 1) }, { 1, D2D1::ColorF(0.55f, 0.32f, 0.85f, 1) } };
        c.dc->CreateGradientStopCollection(gs, 2, &st);
        ID2D1LinearGradientBrush* lg = nullptr;
        if (st) c.dc->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties({ scr.left, scr.top }, { scr.right, scr.bottom }), st, &lg);
        if (lg) { c.dc->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(scr.left + 3, scr.top + 3, scr.right - 3, scr.bottom - 3), 3, 3), lg); lg->Release(); }
        if (st) st->Release();
        c.br->SetColor(c.dark ? D2D1::ColorF(0.6f, 0.6f, 0.62f, 1) : D2D1::ColorF(0.72f, 0.72f, 0.74f, 1));
        c.dc->FillRectangle(D2D1::RectF(cx - 8, scr.bottom, cx + 8, scr.bottom + 12), c.br);
        c.dc->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx - 24, scr.bottom + 11, cx + 24, scr.bottom + 15), 2, 2), c.br);
        IDWriteTextFormat* tf = nullptr;
        cjk::Format(gfx::dw, L"SF Pro Display", nullptr, DWRITE_FONT_WEIGHT_BOLD, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, 20, L"pt-br", &tf);
        if (tf) { tf->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER); Text(c, model, D2D1::RectF(rr.left, rr.top + 102, rr.right, rr.top + 128), tf, c.text); tf->Release(); }
    };
    p.groups.push_back(Plain(head));
    p.groups.push_back(G({ Value(L"Nome", i.computer), Value(L"Processador", i.cpu), Value(L"Memória", i.ram), Value(L"Gráficos", i.gpu) }));
    // Experimental > "Ocultar menções ao Windows" (issue #159): sem a linha do Windows e da compilação
    if (Setting(L"ocultar_windows", L"0") != L"1")
        p.groups.push_back(G({ Value(L"Windows", i.windows), Value(L"Compilação", i.build) }, L"Sistema"));
    auto mode = sys::CurrentResolution();
    p.groups.push_back(G({ Button(L"Tela", L"Ajustes de Telas…", [] { int k = SidebarIndexFor(L"telas"); if (k >= 0) { HWND w = Window(); COPYDATASTRUCT cd{ 0x414A5354, 10, (void*)L"telas" }; SendMessageW(w, WM_COPYDATA, 0, (LPARAM)&cd); } },
                                  Fmt(L"%d × %d", mode.w, mode.h)) }, L"Telas"));
    std::vector<Row> disks;
    for (auto& d : sys::Disks())
        disks.push_back(Button(d.label.empty() ? d.root : d.label + L" (" + d.root.substr(0, 2) + L")", L"Ajustes de Armazenamento…",
                               [] { Push(L"Armazenamento", Armazenamento); },
                               Size(d.free) + Tr(L" disponíveis de ") + Size(d.total)));
    if (!disks.empty()) p.groups.push_back(G(disks, L"Armazenamento"));
    // o que o "Sobre Este Mac" do menu da Apple mostra (sobre_mac=, src\shell\sobre.cpp): este PC ou o Mac Studio de enfeite
    p.groups.push_back(G({ Popup(L"Sobre Este Mac mostra", { L"Este PC", L"Mac Studio" },
                                 [] { return Setting(L"sobre_mac", L"pc") == L"macstudio" ? 1 : 0; },
                                 [](int i) { SetSetting(L"sobre_mac", i == 1 ? L"macstudio" : L"pc"); }),
                           Note(L"A janela do menu da Apple: os dados reais deste computador ou um Mac Studio de enfeite.") }, L"Menu da Apple"));
    p.groups.push_back(Plain(Buttons({ { L"Relatório do Sistema…",[] { ShellExecuteW(nullptr, L"open", L"msinfo32.exe", nullptr, nullptr, SW_SHOWNORMAL); } } })));
    return p;
}

}  // namespace

Page Armazenamento() {
    Page p;
    for (auto& d : sys::Disks()) {
        Row r; r.kind = Kind::Custom; r.height = 84;
        std::wstring name = (d.label.empty() ? std::wstring(Tr(L"Disco Local")) : d.label) + L" (" + d.root.substr(0, 2) + L")";
        ULONGLONG total = d.total, freeB = d.free;
        r.draw = [name, total, freeB](Ctx& c, D2D1_RECT_F rr) {
            Text(c, name, D2D1::RectF(rr.left + 12, rr.top + 10, rr.right - 12, rr.top + 28), c.bold, c.text);
            Text(c, Size(total - freeB) + Tr(L" usados de ") + Size(total), D2D1::RectF(rr.left + 12, rr.top + 28, rr.right - 12, rr.top + 44), c.note, c.text2);
            D2D1_RECT_F bar = D2D1::RectF(rr.left + 12, rr.top + 52, rr.right - 12, rr.top + 66);
            c.br->SetColor(c.dark ? D2D1::ColorF(1, 1, 1, 0.10f) : D2D1::ColorF(0, 0, 0, 0.07f));
            c.dc->FillRoundedRectangle(D2D1::RoundedRect(bar, 4, 4), c.br);
            float k = total ? (float)(total - freeB) / total : 0;
            c.br->SetColor(D2D1::ColorF(1.0f, 0.62f, 0.04f, 1));
            c.dc->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(bar.left, bar.top, bar.left + (bar.right - bar.left) * k, bar.bottom), 4, 4), c.br);
        };
        p.groups.push_back(G({ r }));
    }
    p.groups.push_back(Plain(Buttons({ { L"Recomendações…", [] { OpenUri(L"ms-settings:storagesense"); } } })));
    return p;
}

namespace {
Page WidgetExtensions();
Page IlhaDinamica();
Page Protetor();
Page PersonalizarMesa();


// ---- Atualização do WacOS pelo GitHub (tools\atualizar-github.ps1). Ao abrir a página o Ajustes confere sozinho,
// numa thread, a versão instalada (bin\versao.txt), a mais nova publicada e os commits que faltam; o botão só
// aparece quando há o que instalar e roda o mesmo script, que baixa e troca só o que mudou.
static std::wstring BinDir();
struct Upd { int state = 0; std::wstring atual, novo, data, erro; std::vector<std::wstring> faltam; };  // 0 nada, 1 procurando, 2 pronto
static Upd g_upd;
static std::mutex g_updMu;
static std::wstring UpdScript() {
    std::wstring root = BinDir(); root = root.substr(0, root.find_last_of(L'\\'));
    return root + L"\\tools\\atualizar-github.ps1";
}
static void UpdCheck() {
    { std::lock_guard<std::mutex> lk(g_updMu); if (g_upd.state == 1) return; g_upd.state = 1; }
    std::thread([] {
        Upd u; u.state = 2;
        wchar_t tmp[MAX_PATH], f[MAX_PATH]; GetTempPathW(MAX_PATH, tmp); GetTempFileNameW(tmp, L"wac", 0, f);
        std::wstring cmd = L"powershell.exe -NoProfile -ExecutionPolicy Bypass -File \"" + UpdScript() + L"\" -Verificar -Saida \"" + f + L"\" -Bin \"" + BinDir() + L"\"";
        STARTUPINFOW si{ sizeof(si) }; PROCESS_INFORMATION pi{};
        if (CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
            // rede parada: encerra o script (antes ele seguia rodando escondido depois de o Ajustes desistir)
            if (WaitForSingleObject(pi.hProcess, 45000) == WAIT_TIMEOUT) TerminateProcess(pi.hProcess, 1);
            CloseHandle(pi.hThread); CloseHandle(pi.hProcess);
        }
        FILE* fp = nullptr;
        if (!_wfopen_s(&fp, f, L"r, ccs=UTF-8") && fp) {
            wchar_t line[1024];
            while (fgetws(line, 1024, fp)) {
                std::wstring l = line;
                while (!l.empty() && (l.back() == L'\n' || l.back() == L'\r')) l.pop_back();
                if (!l.empty() && l[0] == 0xFEFF) l.erase(0, 1);
                auto val = [&](const wchar_t* k) { size_t n = wcslen(k); return l.compare(0, n, k) == 0 ? l.substr(n) : std::wstring(1, 0); };
                if (auto v = val(L"atual="); v != std::wstring(1, 0)) u.atual = v;
                else if (auto v2 = val(L"novo="); v2 != std::wstring(1, 0)) u.novo = v2;
                else if (auto v3 = val(L"data="); v3 != std::wstring(1, 0)) u.data = v3;
                else if (auto v4 = val(L"erro="); v4 != std::wstring(1, 0)) u.erro = v4;
                else if (auto v5 = val(L"commit="); v5 != std::wstring(1, 0)) u.faltam.push_back(v5);
            }
            fclose(fp);
        } else u.erro = Tr(L"não deu para conferir agora");
        DeleteFileW(f);
        if (u.novo.empty() && u.erro.empty()) u.erro = Tr(L"não deu para conferir agora");
        { std::lock_guard<std::mutex> lk(g_updMu); g_upd = u; }
        aj::Rebuild();
    }).detach();
}

Page Atualizacao() {
    const sys::Info& i = sys::About();
    Page p;
    Upd u;
    { std::lock_guard<std::mutex> lk(g_updMu); u = g_upd; }
    if (u.state == 0) { UpdCheck(); u.state = 1; }
    bool tem = u.state == 2 && !u.novo.empty() && u.novo != u.atual;
    std::vector<Row> rows;
    rows.push_back(Value(L"Versão instalada", u.atual.empty() ? (u.state == 2 ? Tr(L"desconhecida") : Tr(L"Procurando…")) : u.atual));
    rows.push_back(Value(L"Versão mais nova", u.state == 1 ? Tr(L"Procurando…") : !u.erro.empty() ? u.erro : u.novo + (u.data.empty() ? L"" : L" (" + u.data + L")")));
    if (tem) {
        std::wstring label = u.faltam.empty() ? Tr(L"Há uma versão nova do WacOS.")
                           : std::to_wstring(u.faltam.size()) + (u.faltam.size() == 1 ? Tr(L" mudança para instalar.") : Tr(L" mudanças para instalar."));
        rows.push_back(Button(label, L"Prepare Custom Update", [] {
            std::wstring root = BinDir(); root = root.substr(0, root.find_last_of(L'\\'));
            std::wstring script = root + L"\\tools\\custom-update.ps1";
            std::wstring cmd = L"powershell.exe -NoProfile -NoExit -ExecutionPolicy Bypass -File \"" + script + L"\"";
            STARTUPINFOW si{ sizeof(si) }; PROCESS_INFORMATION pi{};
            if (CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, CREATE_NEW_CONSOLE, nullptr, nullptr, &si, &pi)) { CloseHandle(pi.hThread); CloseHandle(pi.hProcess); }
        }));
        rows.push_back(Note(L"Updates are merged into an isolated source checkout. Conflicts and sensitive changes require review."));
    } else if (u.state == 2 && u.erro.empty()) rows.push_back(Note(Tr(L"O WacOS está atualizado.")));
    rows.push_back(Button(L"Confere de novo no GitHub.", L"Procurar Atualizações", [] { { std::lock_guard<std::mutex> lk(g_updMu); g_upd.state = 0; } aj::Rebuild(); }));
    p.groups.push_back(G(rows, L"WacOS"));
    p.groups.push_back(G({ Toggle(L"Avisar quando houver atualização", [] { return Setting(L"avisar_atualizacao", L"1") != L"0"; },
                                  [](bool v) { SetSetting(L"avisar_atualizacao", v ? L"1" : L"0"); },
                                  L"O WacOS confere o GitHub ao entrar e a cada 6 horas e mostra uma notificação quando sai uma versão nova."),
                           Note(L"Automatic stock binary updates are disabled. Prepare Custom Update preserves the customized source and requests approval before installing.") }));
    if (tem && !u.faltam.empty()) {
        std::vector<Row> ch;
        for (size_t k = 0; k < u.faltam.size() && k < 15; k++) ch.push_back(Note(L"• " + u.faltam[k]));
        if (u.faltam.size() > 15) ch.push_back(Note(L"… +" + std::to_wstring(u.faltam.size() - 15)));
        p.groups.push_back(G(ch, L"O que falta"));
    }
    p.groups.push_back(G({ Button(L"O Windows Update cuida das atualizações deste computador.", L"Abrir o Windows Update…", [] { OpenUri(L"ms-settings:windowsupdate"); }) }, L"Windows"));
    p.groups.push_back(G({ Value(L"Instalado", i.windows + L" (" + i.build + L")"), Link(L"Atualizações Automáticas", [] { OpenUri(L"ms-settings:windowsupdate-options"); }) }));
    return p;
}

Page Inicio() {
    Page p;
    Group g = G({}, L"Abrir ao Iniciar Sessão", L"Estes itens abrem automaticamente quando você inicia a sessão.");
    for (auto& s : sys::StartupItems()) {
        std::wstring name = s.name;
        g.rows.push_back(Toggle(name, [name] { for (auto& x : sys::StartupItems()) if (x.name == name) return x.enabled; return false; },
                                [name](bool on) { sys::SetStartupEnabled(name, on); }));
    }
    if (g.rows.empty()) g.rows.push_back(Note(L"Nenhum item."));
    p.groups.push_back(g);
    p.groups.push_back(Plain(Buttons({ { L"Mais Itens…", [] { OpenUri(L"ms-settings:startupapps"); } } })));
    return p;
}

Page DataHora() {
    Page p;
    TIME_ZONE_INFORMATION tz{};
    GetTimeZoneInformation(&tz);
    std::wstring zone = tz.StandardName;
    p.groups.push_back(G({
        Value(L"Data e hora", [] {
            SYSTEMTIME st; GetLocalTime(&st);
            wchar_t d[64], t[32];
            GetDateFormatEx(LOCALE_NAME_USER_DEFAULT, DATE_LONGDATE, &st, nullptr, d, 64, nullptr);
            GetTimeFormatEx(LOCALE_NAME_USER_DEFAULT, TIME_NOSECONDS, &st, nullptr, t, 32);
            return std::wstring(d) + L", " + t;
        }),
        Value(L"Fuso horário", zone),
    }));
    p.groups.push_back(Plain(Buttons({ { L"Ajustar…", [] { OpenUri(L"ms-settings:dateandtime"); } } })));
    return p;
}

// ================= O próprio WacOS (Geral): abrir ao entrar no Windows, pastas no Finder, desligar
// A tarefa agendada "WacOS" (a mesma do instalador e do docs\iniciar-com-windows.ps1) abre o Shell no login.
static std::wstring BinDir() {
    wchar_t exe[MAX_PATH]; GetModuleFileNameW(nullptr, exe, MAX_PATH);
    std::wstring d = exe;
    return d.substr(0, d.find_last_of(L'\\'));
}
static DWORD RunHidden(std::wstring cmd, DWORD waitMs = 15000) {
    STARTUPINFOW si{ sizeof(si) }; PROCESS_INFORMATION pi{};
    DWORD code = 1;
    if (!CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) return code;
    WaitForSingleObject(pi.hProcess, waitMs);
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hThread); CloseHandle(pi.hProcess);
    return code;
}
static bool ShellAutoStart() { return RunHidden(L"schtasks.exe /Query /TN WacOS", 5000) == 0; }
// A chave "Abrir ao entrar no Windows" lia o estado rodando o schtasks.exe A CADA DESENHO da linha (13-33 ms por
// processo, medido em 20/11/2026): rolar a página Geral até o fim, onde ela fica, travava a rolagem (cada quadro
// esperava um processo). Agora o estado é lido uma vez, numa thread, e guardado; o clique muda o guardado na hora.
static std::atomic<int> g_autoStart{ -1 };  // -1 não lido, -2 lendo, 0/1
static bool ShellAutoStartCached() {
    int v = g_autoStart.load();
    if (v == -1 && g_autoStart.compare_exchange_strong(v, -2))
        std::thread([] { g_autoStart = ShellAutoStart() ? 1 : 0; aj::Rebuild(); }).detach();
    return g_autoStart.load() == 1;
}
static void SetShellAutoStart(bool on);
static void SetShellAutoStartAsync(bool on) {
    g_autoStart = on ? 1 : 0;
    std::thread([on] { SetShellAutoStart(on); g_autoStart = ShellAutoStart() ? 1 : 0; aj::Rebuild(); }).detach();
}
static void SetShellAutoStart(bool on) {
    if (!on) { RunHidden(L"schtasks.exe /Delete /TN WacOS /F"); return; }
    // texto entre aspas simples do PowerShell: a aspa simples dobra (pasta de um usuário como O'Brien)
    auto lit = [](std::wstring s) { for (size_t i = 0; (i = s.find(L'\'', i)) != std::wstring::npos; i += 2) s.insert(i, 1, L'\''); return L"'" + s + L"'"; };
    std::wstring exe = BinDir() + L"\\WacOSShell.exe";
    // ao fazer logon, só para este usuário, sem administrador (o schtasks /SC ONLOGON pediria administrador)
    std::wstring ps = L"$u = $env:USERDOMAIN + '\\' + $env:USERNAME; Register-ScheduledTask -TaskName WacOS -Force "
                      L"-Action (New-ScheduledTaskAction -Execute " + lit(exe) + L" -WorkingDirectory " + lit(BinDir()) + L") "
                      L"-Trigger (New-ScheduledTaskTrigger -AtLogOn -User $u) "
                      L"-Settings (New-ScheduledTaskSettingsSet -AllowStartIfOnBatteries -DontStopIfGoingOnBatteries -ExecutionTimeLimit ([TimeSpan]::Zero) -Priority 4 -MultipleInstances IgnoreNew) "
                      L"-Principal (New-ScheduledTaskPrincipal -UserId $u -LogonType Interactive -RunLevel Limited) | Out-Null";
    // O comando vai codificado (-EncodedCommand: UTF-16 em base64), sem aspas na linha de comando. Antes ia em
    // -Command "...", e as aspas duplas de dentro ($u="...") fechavam o argumento no meio: erro de sintaxe, a tarefa
    // nunca era criada e "Abrir ao entrar no Windows" voltava a desligado sem aviso (PR #17 apontou, 21/11/2026).
    static const char* B64 = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string bytes;
    for (wchar_t c : ps) { bytes += (char)(c & 0xFF); bytes += (char)((c >> 8) & 0xFF); }
    std::wstring enc;
    for (size_t i = 0; i < bytes.size(); i += 3) {
        unsigned v = (unsigned char)bytes[i] << 16 | (i + 1 < bytes.size() ? (unsigned char)bytes[i + 1] << 8 : 0) | (i + 2 < bytes.size() ? (unsigned char)bytes[i + 2] : 0);
        enc += (wchar_t)B64[(v >> 18) & 63]; enc += (wchar_t)B64[(v >> 12) & 63];
        enc += i + 1 < bytes.size() ? (wchar_t)B64[(v >> 6) & 63] : L'=';
        enc += i + 2 < bytes.size() ? (wchar_t)B64[v & 63] : L'=';
    }
    RunHidden(L"powershell.exe -NoProfile -ExecutionPolicy Bypass -EncodedCommand " + enc, 30000);
}
// "Abrir no lugar da área de trabalho do Windows" (issue #39): o WacOSShell vira o shell do Windows deste usuário
// (HKCU\...\Winlogon, valor Shell). Ele abre logo no login, no lugar em que o Explorador abriria, e o Shell põe o Explorador
// no fundo sozinho (mesa.cpp, StartExplorer). Desligado, o valor é apagado e vale o do Windows (explorer.exe).
static const wchar_t* WINLOGON_K = L"Software\\Microsoft\\Windows NT\\CurrentVersion\\Winlogon";
static bool ShellDoWindows() {
    wchar_t b[1024]; DWORD cb = sizeof(b);
    if (RegGetValueW(HKEY_CURRENT_USER, WINLOGON_K, L"Shell", RRF_RT_REG_SZ, nullptr, b, &cb) != ERROR_SUCCESS) return false;
    std::wstring v = b; for (auto& c : v) c = (wchar_t)towlower(c);
    return v.find(L"wacosshell.exe") != std::wstring::npos || v.find(L"sequoiashell.exe") != std::wstring::npos;
}
// O valor que já estava lá (outro shell personalizado do usuário) fica guardado em winlogon_shell_antes e volta ao
// desligar; antes ele era sobrescrito e, ao desligar, apagado. Desligar só mexe no valor quando ele é o do WacOS.
static void SetShellDoWindows(bool on) {
    if (!on) {
        if (!ShellDoWindows()) return;
        std::wstring antes = Setting(L"winlogon_shell_antes", L"");
        if (antes.empty()) RegDeleteKeyValueW(HKEY_CURRENT_USER, WINLOGON_K, L"Shell");
        else RegSetKeyValueW(HKEY_CURRENT_USER, WINLOGON_K, L"Shell", REG_SZ, antes.c_str(), (DWORD)(antes.size() + 1) * 2);
        SetSetting(L"winlogon_shell_antes", L"");
        return;
    }
    std::wstring exe = BinDir() + L"\\WacOSShell.exe";
    if (GetFileAttributesW(exe.c_str()) == INVALID_FILE_ATTRIBUTES) return;
    int r = MessageBoxW(GetActiveWindow(),
        Tr(L"No próximo login, o WacOS abre no lugar da área de trabalho do Windows, antes do Explorador, sem a tela do Windows "
           L"aparecer antes. O Explorador continua rodando no fundo.\n\nSe algo der errado, aperte Ctrl+Alt+Shift+F11 para voltar ao "
           L"Explorador, ou desligue esta opção. Desinstalar o WacOS também desfaz isso."),
        Tr(L"Abrir no lugar da área de trabalho do Windows?"), MB_OKCANCEL | MB_ICONQUESTION | MB_DEFBUTTON2);
    if (r != IDOK) return;
    if (!ShellDoWindows()) {  // o que estava antes (vazio = o do Windows)
        wchar_t b[1024] = {}; DWORD cb = sizeof(b);
        bool tem = RegGetValueW(HKEY_CURRENT_USER, WINLOGON_K, L"Shell", RRF_RT_REG_SZ, nullptr, b, &cb) == ERROR_SUCCESS && b[0];
        SetSetting(L"winlogon_shell_antes", tem ? std::wstring(b) : std::wstring());
    }
    std::wstring v = L"\"" + exe + L"\"";
    RegSetKeyValueW(HKEY_CURRENT_USER, WINLOGON_K, L"Shell", REG_SZ, v.c_str(), (DWORD)(v.size() + 1) * 2);
}
static void TurnShellOff() {
    int r = MessageBoxW(GetActiveWindow(),
        Tr(L"O WacOS vai fechar agora e não vai mais abrir ao entrar no Windows. A barra de tarefas e o "
           L"Explorador do Windows voltam como antes, e as pastas voltam a abrir no Explorador.\n\n"
           L"Para usar de novo: abra \"WacOS\" no Menu Iniciar."),
        Tr(L"Desligar o WacOS?"), MB_OKCANCEL | MB_ICONQUESTION | MB_DEFBUTTON2);
    if (r != IDOK) return;
    SetShellAutoStart(false);
    g_autoStart = 0;
    SetShellDoWindows(false);  // o próximo login volta a abrir o Explorador
    RunHidden(L"\"" + BinDir() + L"\\WacOSFinder.exe\" --padrao off --quieto");  // pastas voltam para o Explorador
    SetSetting(L"finder_padrao", L"0");
    SetSetting(L"finder_volta", L"1");  // o Shell, ao abrir de novo, religa o Finder (issue #1: o Win+E ficava no Explorador)
    if (HWND h = FindWindowW(L"ShellMensagens", nullptr)) PostMessageW(h, WM_HOTKEY, 1, 0);  // o mesmo do "sair do Shell"
}

static std::wstring WsmManagerPath() {
    PWSTR local=nullptr;
    if(FAILED(SHGetKnownFolderPath(FOLDERID_LocalAppData,0,nullptr,&local))) return {};
    std::wstring p=std::wstring(local)+L"\\Programs\\WSM\\bin\\WsmManager.exe";
    CoTaskMemFree(local);
    return GetFileAttributesW(p.c_str())==INVALID_FILE_ATTRIBUTES?std::wstring{}:p;
}
static Page WsmIntegrationPage() {
    Page p;
    p.groups.push_back(G({
        Value(L"Host environment", []()->std::wstring{
            const auto m=wsm_integration::read().mode;
            return m==wsm_integration::Mode::Windows?L"Windows":m==wsm_integration::Mode::WacOS?L"WacOS":L"Automatic";
        }),
        Value(L"Global menu bar preference",[]()->std::wstring{auto p=wsm_integration::read();return p.mode!=wsm_integration::Mode::Windows&&p.menu?L"On":L"Off";}),
        Value(L"Dock menu bridge preference",[]()->std::wstring{auto p=wsm_integration::read();return p.mode!=wsm_integration::Mode::Windows&&p.dock?L"On":L"Off";}),
        Button(L"Managed by WSM",L"Configure WSM...",[]{
            const auto exe=WsmManagerPath();
            if(!exe.empty()) ShellExecuteW(nullptr,L"open",exe.c_str(),L"--integration",nullptr,SW_SHOWNORMAL);
        })
    },L"Windows Subsystem for macOS"));
    p.groups.push_back(G({Note(L"These are shared preferences, not live guest connection status. WSM Settings owns the integration policy. No duplicate settings are stored here.")}));
    return p;
}
Page Geral() {
    Page p;
    if (Setting(L"liquid_glass", L"0") == L"1" && Setting(L"golden_gate", L"0") == L"1") {
        // macOS 27 (captura Settings-General, 2x): cartão de 163,5 no alto com o ícone de 50 (centro a 50), "Geral" em
        // negrito de 22 (centro a 99) e a descrição cinza de 13 centrada embaixo
        Row hero; hero.kind = Kind::Custom; hero.height = 163.5f;
        hero.draw = [](Ctx& c, D2D1_RECT_F rr) {
            float cx = (rr.left + rr.right) / 2;
            Tile(c, D2D1::RectF(cx - 25, rr.top + 25, cx + 25, rr.top + 75), 0xE713, C_GRAY, L"gearshape.fill");
            static IDWriteTextFormat* tfBig = nullptr;
            if (!tfBig) { IDWriteFactory* dw = nullptr; DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), (IUnknown**)&dw);
                if (dw) { cjk::Format(dw, L"SF Pro Display", nullptr, DWRITE_FONT_WEIGHT_BOLD, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, 22, L"", &tfBig); dw->Release(); }
                if (tfBig) { tfBig->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER); tfBig->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER); } }
            if (tfBig) Text(c, L"Geral", D2D1::RectF(rr.left, rr.top + 85, rr.right, rr.top + 113), tfBig, c.text);
            DWRITE_WORD_WRAPPING ww = c.noteCenter->GetWordWrapping();
            c.noteCenter->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
            Text(c, L"Gerencie a configuração geral e as preferências do computador, como atualizações de software, idioma, compartilhamento e mais.",
                 D2D1::RectF(rr.left + 30, rr.top + 106, rr.right - 30, rr.top + 146), c.noteCenter, c.text2);
            c.noteCenter->SetWordWrapping(ww);
        };
        p.groups.push_back(G({ hero }));
    }
    p.groups.push_back(G({ Link(L"Sobre", [] { Push(L"Sobre", Sobre); }, 0xE7F4, C_GRAY),
                           Link(L"Atualização de Software", [] { Push(L"Atualização de Software", Atualizacao); }, 0xE895, C_GRAY) }));
    p.groups.push_back(G({ Link(L"Armazenamento", [] { Push(L"Armazenamento", Armazenamento); }, 0xEDA2, C_GRAY),
                           Uri(TrPick(L"Aplicativos instalados", L"Installed Apps"), L"ms-settings:appsfeatures", 0xE71D, C_GRAY),
                           Uri(TrPick(L"Aplicativos padrão", L"Default Apps"), L"ms-settings:defaultapps", 0xE8B7, C_GRAY) }));
    p.groups.push_back(G({ Uri(L"Compartilhamento por Proximidade", L"ms-settings:crossdevice", 0xE72D, C_BLUE),
                           Link(L"Itens de Início", [] { Push(L"Itens de Início", Inicio); }, 0xE8FD, C_GRAY) }));
    p.groups.push_back(G({Uri(L"AutoFill & Passwords (Windows)",L"ms-settings:signinoptions",0xE928,C_PINK),Uri(L"Device Management (Windows)",L"ms-settings:workplace",0xE7F4,C_GRAY)},L"Windows equivalents"));
    p.groups.push_back(G({Link(L"Login Items & Extensions",[]{Push(L"Login Items & Extensions",Inicio);}),Link(L"Widget Extensions",[]{Push(L"Widget Extensions",WidgetExtensions);})}));
    if(!WsmManagerPath().empty()) p.groups.push_back(G({Link(L"Windows Subsystem for macOS",[]{Push(L"Windows Subsystem for macOS",WsmIntegrationPage);},0xE7F4,C_BLUE)}));
    // Idioma do WacOS (idioma=<código> no ajustes.txt, idioma.h): o Shell troca na hora; este app também;
    // os outros apps abertos leem o idioma ao abrir. Cada idioma aparece com o nome na própria língua.
    std::vector<std::wstring> langs;
    for (int l : idioma::kMenuOrder) langs.push_back(idioma::kInfo[l].native);
    Row lang = Popup(L"Idioma", langs, [] {
                         int cur = idioma::FromCode(Setting(L"idioma", L"en"));
                         for (int i = 0; i < idioma::COUNT; i++) if (idioma::kMenuOrder[i] == cur) return i;
                         return 0;
                     },
                     [](int i) {
                         int l = idioma::kMenuOrder[std::clamp(i, 0, idioma::COUNT - 1)];
                         SetSetting(L"idioma", idioma::kInfo[l].code);
                         idioma::Set(l);
                         SetWindowTextW(Window(), TrPick(L"Ajustes do Sistema", L"System Settings"));
                         Rebuild();
                     });
    lang.icon = 0xE774; lang.iconColor = C_BLUE;
    p.groups.push_back(G({ lang, Note(L"O Shell muda na hora. Os apps abertos (Finder, Notas, Terminal…) mudam ao serem reabertos.") },
                         L"Idioma do WacOS"));
    p.groups.push_back(G({ Uri(L"Idioma e Região", L"ms-settings:regionlanguage", 0xE774, C_BLUE),
                           Link(L"Data e Hora", [] { Push(L"Data e Hora", DataHora); }, 0xE787, C_BLUE) }));
    bool hasArchive = GetFileAttributesW((BinDir() + L"\\WacOSArchiveUtility.exe").c_str()) != INVALID_FILE_ATTRIBUTES;
    bool hasStore = GetFileAttributesW((BinDir() + L"\\WacOSAppStore.exe").c_str()) != INVALID_FILE_ATTRIBUTES;
    std::vector<Row> optionalApps;
    if (hasArchive) optionalApps.push_back(Toggle(
        TrPick(L"Usar Archive Utility do WacOS", L"Use WacOS Archive Utility"),
        [] { return Setting(L"usar_arquivador", L"0") == L"1"; },
        [](bool on) { SetSetting(L"usar_arquivador", on ? L"1" : L"0"); },
        TrPick(L"Abre arquivos compactados e faz Compressão pelo aplicativo nativo do WacOS; desligado, mantém o comportamento atual do Windows/Finder.",
               L"Opens archives and handles Compress with the native WacOS app; off keeps the current Windows/Finder behavior.")));
    else optionalApps.push_back(Note(TrPick(L"Archive Utility não está instalado nesta compilação.", L"Archive Utility is not installed in this build.")));
    if (hasStore) optionalApps.push_back(Toggle(
        TrPick(L"Usar App Store do WacOS", L"Use WacOS App Store"),
        [] { return Setting(L"usar_appstore", L"0") == L"1"; },
        [](bool on) { SetSetting(L"usar_appstore", on ? L"1" : L"0"); },
        TrPick(L"Substitui a entrada Microsoft Store do menu Apple pela App Store do WacOS. Instalações e atualizações usam WinGet/MS Store.",
               L"Replaces the Microsoft Store entry in the Apple menu with the WacOS App Store. Installs and updates use WinGet/MS Store.")));
    else optionalApps.push_back(Note(TrPick(L"App Store não está instalada nesta compilação.", L"App Store is not installed in this build.")));
    p.groups.push_back(G(optionalApps, TrPick(L"Aplicativos do Sistema", L"System Applications"),
                         TrPick(L"Os dois aplicativos são opcionais e podem ser desligados a qualquer momento.",
                                L"Both apps are optional and can be disabled at any time.")));

    p.groups.push_back(G({ Uri(L"Compartilhamento", L"ms-settings:sharedexperiences", 0xE72D, C_GRAY),
                           Uri(L"Histórico de Arquivos", L"control.exe /name Microsoft.FileHistory", 0xE81C, C_GREEN),
                           Uri(L"Transferir ou Redefinir", L"ms-settings:recovery", 0xE777, C_GRAY) }));
    p.groups.push_back(G({ Toggle(L"Abrir ao entrar no Windows", [] { return ShellAutoStartCached(); }, [](bool on) { SetShellAutoStartAsync(on); }),
                           Toggle(L"Abrir pastas no Finder", [] { return Setting(L"finder_padrao", L"1") == L"1"; },
                                  [](bool on) {
                                      SetSetting(L"finder_padrao", on ? L"1" : L"0");
                                      // numa thread: o Finder grava no Registro e o Ajustes esperava até 15 s parado
                                      std::thread([on] { RunHidden(L"\"" + BinDir() + L"\\WacOSFinder.exe\" --quieto --padrao " + (on ? L"on" : L"off")); }).detach();
                                  }, L"Downloads do navegador, \"Mostrar na pasta\" e o Win+E também"),
                           // Só o Dock e a barra de menus (modo=dock, shell::SoDock): o resto fica com o Windows. Pastas voltam ao
                           // Explorador (o "Abrir pastas no Finder" de antes é guardado e volta no modo completo). Reinicia o Shell.
                           Popup(L"Modo do WacOS", { L"Completo", L"Só o Dock e a barra de menus" },
                                 [] { return Setting(L"modo", L"completo") == L"dock" ? 1 : 0; },
                                 [](int i) {
                                     bool dock = i == 1;
                                     if (dock == (Setting(L"modo", L"completo") == L"dock")) return;
                                     if (dock) {
                                         SetSetting(L"finder_padrao_antes", Setting(L"finder_padrao", L"1"));
                                         SetSetting(L"finder_padrao", L"0");
                                         RunHidden(L"\"" + BinDir() + L"\\WacOSFinder.exe\" --quieto --padrao off");
                                     } else if (Setting(L"finder_padrao_antes", L"1") == L"1") {
                                         SetSetting(L"finder_padrao", L"1");
                                         RunHidden(L"\"" + BinDir() + L"\\WacOSFinder.exe\" --quieto --padrao on");
                                     }
                                     SetSetting(L"modo", dock ? L"dock" : L"completo");
                                     static UINT msg = RegisterWindowMessageW(L"ShellReiniciar");
                                     HWND sh = FindWindowExW(HWND_MESSAGE, nullptr, L"ShellMensagens", nullptr);
                                     if (!sh) sh = FindWindowW(L"ShellMensagens", nullptr);
                                     if (sh) PostMessageW(sh, msg, 0, 0);
                                 }),
                           // reinicia só o Shell (barra, Dock, mesa, vidro): o mesmo do "ShellReiniciar" que a atualização usa
                           Button(L"Reiniciar o WacOS", L"Reiniciar", [] {
                               static UINT msg = RegisterWindowMessageW(L"ShellReiniciar");
                               HWND sh = FindWindowExW(HWND_MESSAGE, nullptr, L"ShellMensagens", nullptr);
                               if (!sh) sh = FindWindowW(L"ShellMensagens", nullptr);
                               if (sh) PostMessageW(sh, msg, 0, 0);
                               else ShellExecuteW(nullptr, L"open", (BinDir() + L"\\WacOSShell.exe").c_str(), nullptr, nullptr, SW_SHOWNORMAL);  // o Shell não está rodando: abre
                           }, L"Fecha e abre de novo a barra de menus, o Dock, a mesa e o vidro, sem sair do Windows. Os seus apps continuam abertos."),
                           Button(L"Parar de usar o WacOS", L"Desligar…", [] { TurnShellOff(); },
                                  L"Fecha o Shell e devolve a barra de tarefas e o Explorador do Windows") }, L"WacOS",
                         L"Só o Dock e a barra de menus: a área de trabalho, as pastas, o Alt+Tab, a tecla Windows, a captura de tela e as barras de título ficam com o Windows."));
    return p;
}

// ================= Acessibilidade
Page Acessibilidade() {
    Page p;
    p.groups.push_back(G({ Uri(L"Narrador", L"ms-settings:easeofaccess-narrator", 0xE7F5, C_DARK),
                           Uri(L"Lupa", L"ms-settings:easeofaccess-magnifier", 0xE71E, C_DARK),
                           Uri(L"Tela", L"ms-settings:easeofaccess-display", 0xE7F4, C_BLUE),
                           Uri(L"Tamanho do Texto", L"ms-settings:easeofaccess-display", 0xE8D2, C_BLUE),
                           Uri(L"Filtros de Cor", L"ms-settings:easeofaccess-colorfilter", 0xE790, C_ORANGE) }, L"Visão"));
    p.groups.push_back(G({ Uri(L"Áudio", L"ms-settings:easeofaccess-audio", 0xE767, C_PINK),
                           Uri(L"Legendas", L"ms-settings:easeofaccess-closedcaptioning", 0xE7F0, C_GRAY) }, L"Audição"));
    p.groups.push_back(G({ Uri(L"Controle por Voz", L"ms-settings:easeofaccess-speechrecognition", 0xE720, C_BLUE),
                           Uri(L"Teclado", L"ms-settings:easeofaccess-keyboard", 0xE765, C_GRAY),
                           Uri(L"Ponteiro do Mouse", L"ms-settings:easeofaccess-mousepointer", 0xE962, C_GRAY) }, L"Motor"));
    // Reduzir Movimento do Mac (Acessibilidade > Tela): janelas, Spotlight e Central de Notificações aparecem na hora,
    // a Central de Controle só com fade (medido no macOS 26; Shell: anim::reduceMotion)
    p.groups.push_back(G({ Toggle(L"Reduzir movimento", [] { return Setting(L"reduzir_movimento", L"0") == L"1"; },
                                  [](bool v) { SetSetting(L"reduzir_movimento", v ? L"1" : L"0"); Rebuild(); },
                                  L"Troca os movimentos e as mudanças de tamanho por cortes secos ou fades curtos.") }, L"Movimento"));
    return p;
}

// ================= Aparência
const std::vector<std::pair<std::wstring, UINT32>> ACCENTS = {
    { L"multicor", 0 }, { L"azul", 0x007AFF }, { L"roxo", 0x953D96 }, { L"rosa", 0xF74F9E }, { L"vermelho", 0xE0383E },
    { L"laranja", 0xF7821B }, { L"amarelo", 0xFCB827 }, { L"verde", 0x62BA46 }, { L"grafite", 0x8C8C8C } };
const wchar_t* ACCENT_NAMES[] = { L"Multicor", L"Azul", L"Roxo", L"Rosa", L"Vermelho", L"Laranja", L"Amarelo", L"Verde", L"Grafite" };

Page TransparenciaEfeitos();

Row TemaRow() {
    // Tema: o vidro do Sequoia, o Liquid Glass do macOS Tahoe ou o macOS Golden Gate (macOS 27: o Tahoe com botões
    // Aqua de vidro, um canto só e menor em todas as janelas e o controle de transparência). Golden Gate =
    // liquid_glass=1 + golden_gate=1, então tudo o que só conhece o Tahoe continua funcionando. Detalhes do vidro em
    // Transparência e Efeitos.
    // Mac OS X Leopard (10.5, 2007) = leopard=1 SEM o liquid_glass: o Sequoia por baixo (tudo o que não conhece o
    // Leopard continua no visual do Sequoia) e, por cima, o Aqua de 2007: barra de menus clara com a maçã grafite, Dock
    // em prateleira espelhada, botões de gel e barras cinza metálico. Ligar o Liquid Glass em outro lugar desliga o
    // Leopard sozinho (leopard só vale com liquid_glass=0).
    // Lançado em 20/11/2026 (antes só aparecia com leopard_previa=1): o pacote leva icones\leopard e cursor\Leopard.
    // ordem do usuário: o mais novo primeiro (0 Golden Gate, 1 Tahoe, 2 Sequoia, 3 Leopard)
    std::vector<std::wstring> temas = { L"macOS Golden Gate", L"macOS Tahoe", L"macOS Sequoia", L"Mac OS X Leopard" };
    return Popup(L"Tema", temas,
                     [] {
                         if (Setting(L"liquid_glass", L"0") != L"1") return Setting(L"leopard", L"0") == L"1" ? 3 : 2;
                         return Setting(L"golden_gate", L"0") == L"1" ? 0 : 1;
                     },
                     [](int i) {
                         if (i == 0) SetSetting(L"liquid_estilo", L"nitido");  // o vidro do Golden Gate é o controle deslizante
                         SetSetting(L"leopard", i == 3 ? L"1" : L"0");
                         SetSetting(L"golden_gate", i == 0 ? L"1" : L"0");
                         SetSetting(L"liquid_glass", i == 0 || i == 1 ? L"1" : L"0");
                         // o papel de parede do usuário nunca muda ao trocar de tema (o usuário pediu)
                         Rebuild();
                     });
}

Row GlassEstiloRow(bool title = true) {  // title = false: embaixo da foto da página nova, que já tem o título
    Row glass; glass.kind = Kind::Custom; glass.height = 96;
    glass.enabled = Setting(L"reduzir_transparencia", L"0") != L"1";
    glass.draw = [title](Ctx& c, D2D1_RECT_F rr) {
        if (title) Text(c, L"Liquid Glass", D2D1::RectF(rr.left + 10, rr.top + 8, rr.left + 160, rr.top + 28), c.body, c.text);
        const wchar_t* names[2] = { L"Transparente", L"Tingido" };
        int cur = Setting(L"liquid_estilo", L"nitido") == L"tingido" ? 1 : 0;
        float w = 66, h = 44, gap = 16, x = rr.right - 10 - 2 * w - gap;
        for (int k = 0; k < 2; k++, x += w + gap) {
            D2D1_RECT_F t = D2D1::RectF(x, rr.top + 12, x + w, rr.top + 12 + h);
            // papel de parede colorido atrás e uma placa de vidro por cima: clara (transparente) ou fosca (tingida)
            ID2D1GradientStopCollection* gs = nullptr;
            D2D1_GRADIENT_STOP st[2] = { { 0, D2D1::ColorF(0.30f, 0.55f, 0.98f, 1) }, { 1, D2D1::ColorF(0.95f, 0.50f, 0.55f, 1) } };
            c.dc->CreateGradientStopCollection(st, 2, &gs);
            ID2D1LinearGradientBrush* lg = nullptr;
            if (gs) c.dc->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties({ t.left, t.top }, { t.right, t.bottom }), gs, &lg);
            if (lg) { c.dc->FillRoundedRectangle(D2D1::RoundedRect(t, 6, 6), lg); lg->Release(); }
            if (gs) gs->Release();
            D2D1_RECT_F pl = D2D1::RectF(t.left + 9, t.top + 9, t.right - 9, t.bottom - 9);
            c.br->SetColor(k == 0 ? D2D1::ColorF(1, 1, 1, 0.18f) : (c.dark ? D2D1::ColorF(0.16f, 0.16f, 0.17f, 0.82f) : D2D1::ColorF(0.97f, 0.97f, 0.98f, 0.85f)));
            c.dc->FillRoundedRectangle(D2D1::RoundedRect(pl, 8, 8), c.br);
            c.br->SetColor(D2D1::ColorF(1, 1, 1, 0.75f));
            c.dc->DrawRoundedRectangle(D2D1::RoundedRect(pl, 8, 8), c.br, 0.8f);
            if (k == cur) { c.br->SetColor(c.accent); c.dc->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(t.left - 3, t.top - 3, t.right + 3, t.bottom + 3), 8, 8), c.br, 2.5f); }
            Text(c, names[k], D2D1::RectF(t.left - 12, t.bottom + 6, t.right + 12, t.bottom + 24), c.noteCenter, k == cur ? c.text : c.text2);
        }
    };
    glass.clickAt = [](D2D1_POINT_2F pt, D2D1_RECT_F rr) {
        float w = 66, gap = 16, x = rr.right - 10 - 2 * w - gap;
        for (int k = 0; k < 2; k++, x += w + gap)
            if (pt.x >= x - 6 && pt.x <= x + w + 6) { SetSetting(L"liquid_estilo", k == 0 ? L"nitido" : L"tingido"); Rebuild(); }
    };
    return glass;
}

Page AparenciaGolden();
Page AparenciaLeopard();
Page Aparencia() {
    // Mac OS X Leopard: o painel Aparência do 10.5 (pop-ups Aqua em vez das miniaturas do macOS moderno)
    if (Setting(L"leopard", L"0") == L"1" && Setting(L"liquid_glass", L"0") != L"1") return AparenciaLeopard();
    // a página do macOS 27 vale para os três temas (o usuário pediu): no Tahoe a foto ganha a escolha Transparente /
    // Tingido no lugar do controle; no Sequoia (sem Liquid Glass) só Aparência, Tema e o resto. A antiga fica de reserva.
    if (true) return AparenciaGolden();
    Page p;
    Row modes; modes.kind = Kind::Custom; modes.height = 108;
    auto modeIdx = [] { return Setting(L"aparencia_auto", L"0") == L"1" ? 0 : sys::Theme() == 0 ? 1 : 2; };
    modes.draw = [modeIdx](Ctx& c, D2D1_RECT_F rr) {
        Text(c, L"Aparência", D2D1::RectF(rr.left + 10, rr.top + 8, rr.left + 140, rr.top + 28), c.body, c.text);
        const wchar_t* names[3] = { L"Automático", L"Claro", L"Escuro" };
        int cur = modeIdx();
        float w = 66, h = 44, gap = 16, x = rr.right - 10 - 3 * w - 2 * gap;
        for (int k = 0; k < 3; k++) {
            D2D1_RECT_F t = D2D1::RectF(x, rr.top + 14, x + w, rr.top + 14 + h);
            // miniatura: fundo + janelinha clara/escura (automático: metade de cada)
            auto mini = [&](bool dark, D2D1_RECT_F clip) {
                c.dc->PushAxisAlignedClip(clip, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
                c.br->SetColor(dark ? D2D1::ColorF(0.12f, 0.2f, 0.42f, 1) : D2D1::ColorF(0.45f, 0.68f, 0.95f, 1));
                c.dc->FillRoundedRectangle(D2D1::RoundedRect(t, 6, 6), c.br);
                D2D1_RECT_F win = D2D1::RectF(t.left + 10, t.top + 8, t.right - 10, t.bottom - 6);
                c.br->SetColor(dark ? D2D1::ColorF(0.17f, 0.17f, 0.18f, 1) : D2D1::ColorF(0.97f, 0.97f, 0.97f, 1));
                c.dc->FillRoundedRectangle(D2D1::RoundedRect(win, 3, 3), c.br);
                c.br->SetColor(dark ? D2D1::ColorF(0.3f, 0.3f, 0.32f, 1) : D2D1::ColorF(0.85f, 0.85f, 0.86f, 1));
                c.dc->FillRectangle(D2D1::RectF(win.left, win.top + 3, win.left + 12, win.bottom - 1), c.br);
                c.br->SetColor(c.accent);
                c.dc->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(win.left + 16, win.top + 6, win.left + 32, win.top + 10), 2, 2), c.br);
                c.dc->PopAxisAlignedClip();
            };
            if (k == 0) { mini(false, D2D1::RectF(t.left, t.top, (t.left + t.right) / 2, t.bottom)); mini(true, D2D1::RectF((t.left + t.right) / 2, t.top, t.right, t.bottom)); }
            else mini(k == 2, t);
            if (k == cur) { c.br->SetColor(c.accent); c.dc->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(t.left - 3, t.top - 3, t.right + 3, t.bottom + 3), 8, 8), c.br, 2.5f); }
            Text(c, names[k], D2D1::RectF(t.left - 10, t.bottom + 6, t.right + 10, t.bottom + 24), c.noteCenter, k == cur ? c.text : c.text2);
            x += w + gap;
        }
    };
    modes.clickAt = [](D2D1_POINT_2F pt, D2D1_RECT_F rr) {
        float w = 66, gap = 16, x = rr.right - 10 - 3 * w - 2 * gap;
        for (int k = 0; k < 3; k++, x += w + gap) {
            if (pt.x < x - 6 || pt.x > x + w + 6) continue;
            if (k == 0) {  // automático: claro de dia, escuro à noite (o Shell troca na hora certa)
                SetSetting(L"aparencia_auto", L"1");
                SYSTEMTIME st; GetLocalTime(&st);
                sys::SetTheme(st.wHour >= 7 && st.wHour < 19 ? 0 : 1);
            } else {
                SetSetting(L"aparencia_auto", L"0");
                sys::SetTheme(k == 1 ? 0 : 1);
            }
            SetSetting(L"tema", L"auto");
            Rebuild();
        }
    };
    Row acc; acc.kind = Kind::Custom; acc.height = 56;
    acc.draw = [](Ctx& c, D2D1_RECT_F rr) {
        Text(c, L"Cor de destaque", D2D1::RectF(rr.left + 10, rr.top, rr.left + 160, rr.top + 38), c.body, c.text);
        std::wstring cur = Setting(L"destaque", L"azul");
        float x = rr.right - 10 - 9 * 22 + 8;
        for (int k = 0; k < 9; k++, x += 22) {
            D2D1_POINT_2F m{ x, rr.top + 19 };
            if (k == 0) {  // multicor: arco-íris
                const UINT32 cols[6] = { 0xE0383E, 0xF7821B, 0xFCB827, 0x62BA46, 0x007AFF, 0x953D96 };
                for (int s = 0; s < 6; s++) {
                    c.br->SetColor(D2D1::ColorF(((cols[s] >> 16) & 255) / 255.f, ((cols[s] >> 8) & 255) / 255.f, (cols[s] & 255) / 255.f, 1));
                    c.dc->PushAxisAlignedClip(D2D1::RectF(m.x - 8 + s * 16 / 6.f, m.y - 8, m.x - 8 + (s + 1) * 16 / 6.f, m.y + 8), D2D1_ANTIALIAS_MODE_ALIASED);
                    c.dc->FillEllipse(D2D1::Ellipse(m, 8, 8), c.br);
                    c.dc->PopAxisAlignedClip();
                }
            } else {
                UINT32 col = ACCENTS[k].second;
                c.br->SetColor(D2D1::ColorF(((col >> 16) & 255) / 255.f, ((col >> 8) & 255) / 255.f, (col & 255) / 255.f, 1));
                c.dc->FillEllipse(D2D1::Ellipse(m, 8, 8), c.br);
            }
            c.br->SetColor(D2D1::ColorF(0, 0, 0, 0.12f));
            c.dc->DrawEllipse(D2D1::Ellipse(m, 8, 8), c.br, 0.6f);
            if (ACCENTS[k].first == cur) { c.br->SetColor(D2D1::ColorF(1, 1, 1, 1)); c.dc->FillEllipse(D2D1::Ellipse(m, 3, 3), c.br); }
        }
        std::wstring name = L"Azul";
        for (int k = 0; k < 9; k++) if (ACCENTS[k].first == cur) name = ACCENT_NAMES[k];
        c.note->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_TRAILING);
        Text(c, name, D2D1::RectF(rr.left, rr.top + 30, rr.right - 10, rr.top + 48), c.note, c.text2);
        c.note->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
    };
    acc.clickAt = [](D2D1_POINT_2F pt, D2D1_RECT_F rr) {
        float x = rr.right - 10 - 9 * 22 + 8;
        for (int k = 0; k < 9; k++, x += 22)
            if (std::fabs(pt.x - x) <= 10 && std::fabs(pt.y - (rr.top + 19)) <= 10) { SetSetting(L"destaque", ACCENTS[k].first);  /* multicor fica multicor (issue #240); a cor é o azul */ Rebuild(); }
    };
    Row tema = TemaRow();
    // o Tema fica sempre livre: com "Reduzir transparência" o vidro só fica opaco (como no Mac)
    bool tahoeOn = Setting(L"liquid_glass", L"0") == L"1";
    if (!tahoeOn) { p.groups.push_back(G({ tema, modes, acc })); }
    else {
        // macOS 26 (Aparência): "Liquid Glass" com a escolha Transparente / Tingido (26.1) e "Estilo de ícones e widgets"
        // em miniaturas — Padrão, Escuro, Transparente (o modo translúcido) e Tingido. A transparência fina continua em
        // Transparência e Efeitos.
        Row glass = GlassEstiloRow();
        p.groups.push_back(G({ tema, modes, glass }));
        static const wchar_t* ESTILOS[] = { L"padrao", L"escuro", L"transparente", L"tingido" };
        Row icons; icons.kind = Kind::Custom; icons.height = 96;
        icons.draw = [](Ctx& c, D2D1_RECT_F rr) {
            Text(c, L"Estilo de ícones e widgets", D2D1::RectF(rr.left + 10, rr.top + 8, rr.left + 200, rr.top + 28), c.body, c.text);
            const wchar_t* names[4] = { L"Padrão", L"Escuro", L"Transparente", L"Tingido" };
            std::wstring v = Setting(L"estilo_icones", L"padrao");
            int cur = 0;
            for (int k = 0; k < 4; k++) if (v == ESTILOS[k]) cur = k;
            float w = 52, h = 44, gap = 14, x = rr.right - 10 - 4 * w - 3 * gap;
            for (int k = 0; k < 4; k++, x += w + gap) {
                D2D1_RECT_F t = D2D1::RectF(x, rr.top + 12, x + w, rr.top + 12 + h);
                c.br->SetColor(c.dark ? D2D1::ColorF(0.22f, 0.22f, 0.24f, 1) : D2D1::ColorF(0.88f, 0.89f, 0.92f, 1));
                c.dc->FillRoundedRectangle(D2D1::RoundedRect(t, 6, 6), c.br);
                // o ícone de exemplo (quadrado arredondado com uma folha) em cada estilo
                float s = 28, cx = (t.left + t.right) / 2, cy = (t.top + t.bottom) / 2;
                D2D1_RECT_F ic = D2D1::RectF(cx - s / 2, cy - s / 2, cx + s / 2, cy + s / 2);
                D2D1_COLOR_F bg, fg;
                if (k == 0) { bg = D2D1::ColorF(1, 1, 1, 1); fg = D2D1::ColorF(0.20f, 0.70f, 0.30f, 1); }
                else if (k == 1) { bg = D2D1::ColorF(0.13f, 0.13f, 0.14f, 1); fg = D2D1::ColorF(0.30f, 0.82f, 0.42f, 1); }
                else if (k == 2) { bg = D2D1::ColorF(1, 1, 1, c.dark ? 0.16f : 0.45f); fg = D2D1::ColorF(1, 1, 1, 0.92f); }
                else { bg = D2D1::ColorF(c.accent.r * 0.35f, c.accent.g * 0.35f, c.accent.b * 0.35f, 1); fg = c.accent; }
                c.br->SetColor(bg);
                c.dc->FillRoundedRectangle(D2D1::RoundedRect(ic, 7, 7), c.br);
                if (k == 2) { c.br->SetColor(D2D1::ColorF(1, 1, 1, 0.8f)); c.dc->DrawRoundedRectangle(D2D1::RoundedRect(ic, 7, 7), c.br, 0.8f); }
                c.br->SetColor(fg);
                c.dc->FillEllipse(D2D1::Ellipse({ cx, cy }, 7, 7), c.br);
                if (k == cur) { c.br->SetColor(c.accent); c.dc->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(t.left - 3, t.top - 3, t.right + 3, t.bottom + 3), 8, 8), c.br, 2.5f); }
                Text(c, names[k], D2D1::RectF(t.left - 12, t.bottom + 6, t.right + 12, t.bottom + 24), c.noteCenter, k == cur ? c.text : c.text2);
            }
        };
        icons.clickAt = [](D2D1_POINT_2F pt, D2D1_RECT_F rr) {
            float w = 52, gap = 14, x = rr.right - 10 - 4 * w - 3 * gap;
            for (int k = 0; k < 4; k++, x += w + gap)
                if (pt.x >= x - 5 && pt.x <= x + w + 5) { SetSetting(L"estilo_icones", ESTILOS[k]); Rebuild(); }
        };
        p.groups.push_back(G({ acc, icons }, L"Tema"));
    }
    // barras de rolagem: "Sempre" = barras do Windows sempre visíveis (DynamicScrollbars = 0)
    p.groups.push_back(G({ Popup(L"Mostrar barras de rolagem", { L"Ao rolar", L"Sempre" },
                                 [] { DWORD v = 1, cb = sizeof(v); RegGetValueW(HKEY_CURRENT_USER, L"Control Panel\\Accessibility", L"DynamicScrollbars", RRF_RT_REG_DWORD, nullptr, &v, &cb); return v ? 0 : 1; },
                                 [](int i) {
                                     DWORD v = i == 0 ? 1 : 0;
                                     RegSetKeyValueW(HKEY_CURRENT_USER, L"Control Panel\\Accessibility", L"DynamicScrollbars", REG_DWORD, &v, sizeof(v));
                                     SendMessageTimeoutW(HWND_BROADCAST, WM_SETTINGCHANGE, 0, (LPARAM)L"Accessibility", SMTO_ABORTIFHUNG, 200, nullptr);
                                 }) }));
    if (Setting(L"liquid_glass", L"0") == L"1") p.groups.back().title = L"Janelas";
    p.groups.push_back(G({ Link(L"Transparência e Efeitos", [] { Push(L"Transparência e Efeitos", TransparenciaEfeitos); }, 0xE790, C_BLUE) }));
    return p;
}

// ================= Aparência no macOS 27 Golden Gate
// Copiada da captura 2x dos Ajustes do macOS 27 (512 Pixels, Settings-Appearance.png), medidas em pt a partir da
// caixa (ver Documents\macOS27-Theme-Reference\MEDIDAS.md):
//   caixa 1: Aparência (85,5) com miniaturas 71,5 x 48,5 de passo 82 (Claro, Escuro, Automático), a última a 11 da
//            borda, 10,5 do alto, rótulos centrados a 69; Liquid Glass (196 + 36) com a foto 267,5 x 179,5 a 10 da
//            borda e 11 do alto, e o controle (trilho a 213 / 33,5 das bordas)
//   "Tema" (57,5 entre as caixas); caixa 2: Cor (61) com bolinhas de 23,5, passo 36, a última a 21,75 da borda e o
//            centro a 21,25 do alto, nome da escolhida embaixo; Cor do realce do texto (37,5)
//   caixa 3: Estilo de ícones e widgets (87,5) com quadrinhos de 29,5, passo 51,5, a 13 da borda e 24 do alto, rótulos
//            a 54; Cor das pastas (40). Menus: bolinha de 16, texto a 8,5 dela e o botão redondo a 13,5 da borda.
static D2D1_COLOR_F GGRgb(UINT32 c, float a = 1) { return D2D1::ColorF(((c >> 16) & 255) / 255.f, ((c >> 8) & 255) / 255.f, (c & 255) / 255.f, a); }

// Cor do realce do texto: a cor de seleção do Windows (HKCU\Control Panel\Colors\Hilight + SetSysColors, vale na hora
// para os programas clássicos). A original é guardada em realce_original na 1ª troca e volta com "Automática"
// (registrado em docs\registro-mudancas.txt).
static const UINT32 GG_REALCE[9] = { 0, 0x007AFF, 0x953D96, 0xF74F9E, 0xE0383E, 0xF7821B, 0xFFC726, 0x62BA46, 0x989898 };
static void GGAplicaRealce(int i) {
    wchar_t cur[64] = {}; DWORD cb = sizeof(cur);
    RegGetValueW(HKEY_CURRENT_USER, L"Control Panel\\Colors", L"Hilight", RRF_RT_REG_SZ, nullptr, cur, &cb);
    std::wstring orig = Setting(L"realce_original", L"");
    if (i <= 0) {
        if (orig.empty()) { SetSetting(L"realce_texto", L"0"); return; }
        int r = 0, g = 0, b = 0;
        if (swscanf_s(orig.c_str(), L"%d %d %d", &r, &g, &b) == 3) {
            RegSetKeyValueW(HKEY_CURRENT_USER, L"Control Panel\\Colors", L"Hilight", REG_SZ, orig.c_str(), (DWORD)((orig.size() + 1) * sizeof(wchar_t)));
            INT el = COLOR_HIGHLIGHT; COLORREF cr = RGB(r, g, b); SetSysColors(1, &el, &cr);
        }
        SetSetting(L"realce_original", L"");
        SetSetting(L"realce_texto", L"0");
        return;
    }
    if (orig.empty() && cur[0]) SetSetting(L"realce_original", cur);
    UINT32 c = GG_REALCE[i];
    int r = (c >> 16) & 255, g = (c >> 8) & 255, b = c & 255;
    wchar_t v[32]; swprintf_s(v, L"%d %d %d", r, g, b);
    RegSetKeyValueW(HKEY_CURRENT_USER, L"Control Panel\\Colors", L"Hilight", REG_SZ, v, (DWORD)((wcslen(v) + 1) * sizeof(wchar_t)));
    INT el = COLOR_HIGHLIGHT; COLORREF cr = RGB(r, g, b); SetSysColors(1, &el, &cr);
    SetSetting(L"realce_texto", std::to_wstring(i));
}

// "Usar o Aurora": o da coleção de papéis de parede do usuário (Imagens\Wallpapers macOS\Leopard) ou, sem ela, o que
// vem com o WacOS (icones\leopard\aurora.jpg). Antes só procurava na pasta Imagens do perfil: em quem não tinha a
// coleção o botão não fazia nada (21/11/2026).
static void UsarAurora() {
    const wchar_t* nome = L"\\Wallpapers macOS\\Leopard\\os-x-leopard-aurora-5120x3200-24048.jpg";
    std::vector<std::wstring> cands;
    wchar_t prof[MAX_PATH] = {};
    if (GetEnvironmentVariableW(L"USERPROFILE", prof, MAX_PATH)) cands.push_back(std::wstring(prof) + L"\\Pictures" + nome);
    PWSTR pics = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Pictures, 0, nullptr, &pics))) { cands.push_back(std::wstring(pics) + nome); CoTaskMemFree(pics); }
    wchar_t exe[MAX_PATH] = {}; GetModuleFileNameW(nullptr, exe, MAX_PATH);
    std::wstring inst = exe; inst = inst.substr(0, inst.find_last_of(L'\\')); inst = inst.substr(0, inst.find_last_of(L'\\'));  // bin\ -> instalação
    cands.push_back(inst + L"\\icones\\leopard\\aurora.jpg");
    for (auto& f : cands)
        if (GetFileAttributesW(f.c_str()) != INVALID_FILE_ATTRIBUTES) { sys::SetWallpaper(f); break; }
    Rebuild();
}

Page AparenciaGolden() {
    Page p;
    // ---- Aparência: Claro, Escuro, Automático
    Row modes; modes.kind = Kind::Custom; modes.height = 85.5f;
    auto modeIdx = [] { return Setting(L"aparencia_auto", L"0") == L"1" ? 2 : sys::Theme() == 0 ? 0 : 1; };
    modes.draw = [modeIdx](Ctx& c, D2D1_RECT_F rr) {
        Text(c, L"Aparência", D2D1::RectF(rr.left + 10, rr.top + 8, rr.left + 160, rr.top + 28), c.body, c.text);
        const wchar_t* names[3] = { L"Claro", L"Escuro", L"Automático" };
        int cur = modeIdx();
        float w = 71.5f, h = 48.5f, pitch = 82, x = rr.right - 11 - w - 2 * pitch;
        for (int k = 0; k < 3; k++, x += pitch) {
            D2D1_RECT_F t = D2D1::RectF(x, rr.top + 10.5f, x + w, rr.top + 10.5f + h);
            ID2D1Factory* fac = nullptr; c.dc->GetFactory(&fac);
            ID2D1RoundedRectangleGeometry* rg = nullptr; fac->CreateRoundedRectangleGeometry(D2D1::RoundedRect(t, 7, 7), &rg);
            c.dc->PushLayer(D2D1::LayerParameters(D2D1::InfiniteRect(), rg), nullptr);
            auto mini = [&](bool dark, D2D1_RECT_F clip) {
                c.dc->PushAxisAlignedClip(clip, D2D1_ANTIALIAS_MODE_ALIASED);
                // o papel de parede azul das miniaturas do macOS 27 (claro: céu pálido -> azul; escuro: anil profundo)
                D2D1_GRADIENT_STOP st[3] = { { 0, dark ? D2D1::ColorF(0.33f, 0.33f, 0.72f, 1) : D2D1::ColorF(0.80f, 0.82f, 0.86f, 1) },
                                             { 0.55f, dark ? D2D1::ColorF(0.14f, 0.16f, 0.52f, 1) : D2D1::ColorF(0.35f, 0.58f, 0.92f, 1) },
                                             { 1, dark ? D2D1::ColorF(0.05f, 0.07f, 0.28f, 1) : D2D1::ColorF(0.10f, 0.36f, 0.85f, 1) } };
                ID2D1GradientStopCollection* gs = nullptr; ID2D1LinearGradientBrush* lb = nullptr;
                if (SUCCEEDED(c.dc->CreateGradientStopCollection(st, 3, &gs)) &&
                    SUCCEEDED(c.dc->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties({ t.left, t.top }, { t.right, t.bottom }), gs, &lb)))
                    c.dc->FillRectangle(t, lb);
                if (lb) lb->Release();
                if (gs) gs->Release();
                // janelinha de cima à esquerda com a barra na cor de destaque
                D2D1_RECT_F top = D2D1::RectF(t.left + 3, t.top + 3, t.left + 44, t.top + 21);
                c.br->SetColor(dark ? D2D1::ColorF(0.10f, 0.10f, 0.22f, 0.85f) : D2D1::ColorF(1, 1, 1, 0.72f));
                c.dc->FillRoundedRectangle(D2D1::RoundedRect(top, 3.5f, 3.5f), c.br);
                c.br->SetColor(c.accent);
                c.dc->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(top.left + 3, top.top + 8, top.right - 3, top.top + 14), 1.5f, 1.5f), c.br);
                // janela de baixo à direita com os três botões
                D2D1_RECT_F win = D2D1::RectF(t.left + 19, t.top + 26, t.right + 6, t.bottom + 6);
                c.br->SetColor(dark ? D2D1::ColorF(0.07f, 0.07f, 0.09f, 1) : D2D1::ColorF(0.97f, 0.97f, 0.97f, 1));
                c.dc->FillRoundedRectangle(D2D1::RoundedRect(win, 5, 5), c.br);
                const UINT32 lights[3] = { 0xFF6159, 0xFEBC2E, 0x28C840 };
                for (int d = 0; d < 3; d++) {
                    c.br->SetColor(GGRgb(lights[d]));
                    c.dc->FillEllipse(D2D1::Ellipse({ win.left + 11 + d * 7.5f, win.top + 11 }, 2.6f, 2.6f), c.br);
                }
                c.dc->PopAxisAlignedClip();
            };
            if (k == 2) { mini(false, D2D1::RectF(t.left, t.top, (t.left + t.right) / 2, t.bottom)); mini(true, D2D1::RectF((t.left + t.right) / 2, t.top, t.right, t.bottom)); }
            else mini(k == 1, t);
            c.dc->PopLayer();
            if (rg) rg->Release();
            if (fac) fac->Release();
            c.br->SetColor(c.dark ? D2D1::ColorF(1, 1, 1, 0.12f) : D2D1::ColorF(0, 0, 0, 0.10f));
            c.dc->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(t.left + 0.25f, t.top + 0.25f, t.right - 0.25f, t.bottom - 0.25f), 7, 7), c.br, 0.5f);
            if (k == cur) { c.br->SetColor(c.accent); c.dc->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(t.left - 2, t.top - 2, t.right + 2, t.bottom + 2), 9, 9), c.br, 3); }
            // rótulo de 11 pt (escolhido em negrito), centrado a 69 do alto da linha
            Text(c, names[k], D2D1::RectF(t.left - 20, rr.top + 61, t.right + 20, rr.top + 77), k == cur && c.noteBoldCenter ? c.noteBoldCenter : c.noteCenter, k == cur ? c.text : c.text2);
        }
    };
    modes.clickAt = [](D2D1_POINT_2F pt, D2D1_RECT_F rr) {
        float w = 71.5f, pitch = 82, x = rr.right - 11 - w - 2 * pitch;
        for (int k = 0; k < 3; k++, x += pitch) {
            if (pt.x < x - 4 || pt.x > x + w + 4) continue;
            if (k == 2) {  // automático: claro de dia, escuro à noite (o Shell troca na hora certa)
                SetSetting(L"aparencia_auto", L"1");
                SYSTEMTIME st; GetLocalTime(&st);
                sys::SetTheme(st.wHour >= 7 && st.wHour < 19 ? 0 : 1);
            } else {
                SetSetting(L"aparencia_auto", L"0");
                sys::SetTheme(k == 0 ? 0 : 1);
            }
            SetSetting(L"tema", L"auto");
            Rebuild();
        }
    };
    // ---- Liquid Glass: a foto com a barra de vidro de exemplo e o controle embaixo
    bool reduce = Setting(L"reduzir_transparencia", L"0") == L"1";
    const bool liquidOn = Setting(L"liquid_glass", L"0") == L"1", goldenOn = liquidOn && Setting(L"golden_gate", L"0") == L"1";
    Row prev; prev.kind = Kind::Custom; prev.height = 196;
    prev.enabled = !reduce;
    // issue #33 ("no Tahoe ou no Golden Gate, rolar a Aparência enlouquece"): a foto era procurada A CADA QUADRO, e
    // onde a foto do Golden Gate não existe (no PC de quem baixou) isso perguntava o papel de parede ao Explorador por
    // COM, entre processos, a cada quadro da rolagem. Agora é lido uma vez, ao montar a página.
    std::wstring photo;
    {
        wchar_t prof[MAX_PATH];
        if (GetEnvironmentVariableW(L"USERPROFILE", prof, MAX_PATH)) photo = std::wstring(prof) + L"\\Pictures\\Wallpapers macOS\\macOS 27\\macos-27-golden-4096x2160-27635.jpg";
        if (photo.empty() || GetFileAttributesW(photo.c_str()) == INVALID_FILE_ATTRIBUTES) photo = sys::Wallpaper();
    }
    prev.draw = [photo](Ctx& c, D2D1_RECT_F rr) {
        Text(c, L"Liquid Glass", D2D1::RectF(rr.left + 10, rr.top + 9.5f, rr.left + 160, rr.top + 29.5f), c.body, c.text);
        float w = 267.5f, h = 179.5f;
        D2D1_RECT_F t = D2D1::RectF(rr.right - 10 - w, rr.top + 11, rr.right - 10, rr.top + 11 + h);
        ID2D1Factory* fac = nullptr; c.dc->GetFactory(&fac);
        ID2D1RoundedRectangleGeometry* rg = nullptr; fac->CreateRoundedRectangleGeometry(D2D1::RoundedRect(t, 14, 14), &rg);
        c.dc->PushLayer(D2D1::LayerParameters(D2D1::InfiniteRect(), rg), nullptr);
        c.br->SetColor(D2D1::ColorF(0.45f, 0.62f, 0.80f, 1));
        c.dc->FillRectangle(t, c.br);
        D2D1_RECT_F card = D2D1::RectF(t.left, t.bottom - 34.5f, t.right, t.bottom);
        if (ID2D1Bitmap* b = BitmapFromFile(photo, 640)) {  // a foto ocupa o que fica acima do cartão
            auto s2 = b->GetSize();
            float ph = card.top - t.top, k = std::max(w / s2.width, ph / s2.height);
            float bw = s2.width * k, bh = s2.height * k, cx = (t.left + t.right) / 2, cy = t.top + ph / 2;
            c.dc->PushAxisAlignedClip(D2D1::RectF(t.left, t.top, t.right, card.top), D2D1_ANTIALIAS_MODE_ALIASED);
            c.dc->DrawBitmap(b, D2D1::RectF(cx - bw / 2, cy - bh / 2, cx + bw / 2, cy + bh / 2), 1, D2D1_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC);
            c.dc->PopAxisAlignedClip();
        }
        // cartão de baixo (medido: 234,230,224 no claro) com o título em negrito, cortado pela borda como na referência
        c.br->SetColor(c.dark ? D2D1::ColorF(0.16f, 0.16f, 0.17f, 1) : GGRgb(0xEAE6E0));
        c.dc->FillRectangle(card, c.br);
        Text(c, L"Golden Gate Bridge", D2D1::RectF(card.left + 16.5f, card.top + 9, card.right - 10, card.top + 42), c.title, c.dark ? c.text : D2D1::ColorF(0, 0, 0, 0.85f));
        // barra de vidro: quanto mais para a direita o controle, mais opaco o vidro
        // Golden Gate: o controle; Tahoe: Transparente (quase nada) ou Tingido (fosco)
        float v = Setting(L"golden_gate", L"0") == L"1" ? std::clamp((float)_wtof(Setting(L"vidro_tinta", L"0.5").c_str()), 0.f, 1.f)
                                                        : Setting(L"liquid_estilo", L"nitido") == L"tingido" ? 0.85f : 0.15f;
        D2D1_COLOR_F fill = c.dark ? D2D1::ColorF(0.20f, 0.20f, 0.21f, 0.18f + 0.72f * v) : D2D1::ColorF(1, 1, 1, 0.28f + 0.66f * v);
        D2D1_COLOR_F ink = c.dark ? D2D1::ColorF(1, 1, 1, 0.9f) : D2D1::ColorF(0, 0, 0, 0.82f);
        auto pill = [&](D2D1_RECT_F q) {
            float rad = (q.bottom - q.top) / 2;
            c.br->SetColor(D2D1::ColorF(0, 0, 0, 0.08f));
            c.dc->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(q.left, q.top + 1, q.right, q.bottom + 1.5f), rad, rad), c.br);
            c.br->SetColor(fill);
            c.dc->FillRoundedRectangle(D2D1::RoundedRect(q, rad, rad), c.br);
            c.br->SetColor(D2D1::ColorF(1, 1, 1, c.dark ? 0.25f : 0.8f));
            c.dc->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(q.left + 0.5f, q.top + 0.5f, q.right - 0.5f, q.bottom - 0.5f), rad - 0.5f, rad - 0.5f), c.br, 0.8f);
        };
        float y0 = t.top + 8, hh = 36;
        D2D1_RECT_F g1 = D2D1::RectF(t.left + 8, y0, t.left + 8 + 73.5f, y0 + hh);
        D2D1_RECT_F g2 = D2D1::RectF(g1.right + 7.5f, y0, g1.right + 7.5f + hh, y0 + hh);
        D2D1_RECT_F g3 = D2D1::RectF(g2.right + 7.5f, y0, t.right - 8.5f, y0 + hh);
        pill(g1); pill(g2); pill(g3);
        c.br->SetColor(ink);
        simbolo::Draw(c.dc, L"square.and.arrow.up", D2D1::RectF(g1.left + 11, y0 + 8, g1.left + 29, y0 + 28), c.br);
        for (int k = 0; k < 3; k++) c.dc->FillEllipse(D2D1::Ellipse({ g1.left + 49.5f + k * 5.5f, y0 + hh / 2 }, 1.5f, 1.5f), c.br);
        c.dc->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(g2.left + 13, y0 + 13, g2.right - 8, y0 + 27), 3, 3), c.br, 1.5f);
        c.dc->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(g2.left + 9, y0 + 9, g2.right - 12, y0 + 23), 3, 3), c.br, 1.5f);
        simbolo::Draw(c.dc, L"magnifyingglass", D2D1::RectF(g3.left + 10, y0 + 11, g3.left + 24, y0 + 25), c.br);
        Text(c, L"Buscar", D2D1::RectF(g3.left + 32, y0, g3.right - 6, y0 + hh), c.body, c.dark ? D2D1::ColorF(1, 1, 1, 0.6f) : D2D1::ColorF(0, 0, 0, 0.5f));
        c.dc->PopLayer();
        if (rg) rg->Release();
        if (fac) fac->Release();
    };
    Row gg = Slider(L"", 0, 1, [] { return (float)_wtof(Setting(L"vidro_tinta", L"0.5").c_str()); },
                    [](float v) { wchar_t b[16]; swprintf_s(b, L"%.2f", v); SetSetting(L"vidro_tinta", b); Redraw(); }, L"", L"");
    gg.height = 36; gg.noLine = true; gg.gg = true; gg.enabled = !reduce;
    Row shadow=Popup(TrPick(L"Sombra da barra de menus",L"Menu bar shadow"),{TrPick(L"Desligado",L"Off"),TrPick(L"Automático",L"Auto"),TrPick(L"Ligado",L"On")},
        []{auto v=Setting(L"barra_sombra_local",L"auto");return v==L"0"?0:v==L"1"?2:1;},
        [](int i){SetSetting(L"barra_sombra_local",i==0?L"0":i==2?L"1":L"auto");});
    if (goldenOn) p.groups.push_back(G({ modes, prev, gg, shadow }));
    else if (liquidOn) { Row ge = GlassEstiloRow(false); ge.noLine = true; p.groups.push_back(G({ modes, prev, ge, shadow })); }
    else p.groups.push_back(G({ modes }));

    // ---- Tema: cor de destaque (Multicor + 10 cores; as do macOS 27 lidas na captura) e cor do realce do texto
    Row color; color.kind = Kind::Custom; color.height = 61;
    static const UINT32 GG_COLS[10] = { 0, 0x007AFF, 0x953D96, 0xF74F9E, 0xE0383E, 0xF7821B, 0xFFC726, 0x62BA46, 0x989898, 0x98A8D9 };
    static const wchar_t* GG_KEYS[10] = { L"multicor", L"azul", L"roxo", L"rosa", L"vermelho", L"laranja", L"amarelo", L"verde", L"grafite", L"lavanda" };
    static const wchar_t* GG_NAMES[10] = { L"Multicor", L"Azul", L"Roxo", L"Rosa", L"Vermelho", L"Laranja", L"Amarelo", L"Verde", L"Grafite", L"Lavanda" };
    color.draw = [](Ctx& c, D2D1_RECT_F rr) {
        Text(c, L"Cor", D2D1::RectF(rr.left + 10, rr.top + 8, rr.left + 120, rr.top + 28), c.body, c.text);
        std::wstring cur = Setting(L"destaque", L"azul");
        int sel = 1;
        for (int k = 0; k < 10; k++) if (cur == GG_KEYS[k]) sel = k;
        ID2D1Factory* f = nullptr; c.dc->GetFactory(&f);
        for (int k = 0; k < 10; k++) {
            D2D1_POINT_2F m{ rr.right - 21.75f - (9 - k) * 36.f, rr.top + 21.25f };
            if (k == 0) {  // multicor: disco de cores feito em fatias
                for (int s = 0; s < 36 && f; s++) {
                    float a0 = s * 10.f * 3.14159f / 180, a1 = (s + 1.2f) * 10.f * 3.14159f / 180;
                    float hue = s / 36.f;
                    float r = std::clamp(std::fabs(hue * 6 - 3) - 1, 0.f, 1.f), g = std::clamp(2 - std::fabs(hue * 6 - 2), 0.f, 1.f), b = std::clamp(2 - std::fabs(hue * 6 - 4), 0.f, 1.f);
                    ID2D1PathGeometry* pg = nullptr;
                    if (SUCCEEDED(f->CreatePathGeometry(&pg))) {
                        ID2D1GeometrySink* sk = nullptr;
                        if (SUCCEEDED(pg->Open(&sk))) {
                            sk->BeginFigure(m, D2D1_FIGURE_BEGIN_FILLED);
                            sk->AddLine({ m.x + 11.75f * std::cos(a0), m.y + 11.75f * std::sin(a0) });
                            sk->AddLine({ m.x + 11.75f * std::cos(a1), m.y + 11.75f * std::sin(a1) });
                            sk->EndFigure(D2D1_FIGURE_END_CLOSED);
                            sk->Close(); sk->Release();
                        }
                        c.br->SetColor(D2D1::ColorF(r, g, b, 1));
                        c.dc->FillGeometry(pg, c.br);
                        pg->Release();
                    }
                }
            } else {
                c.br->SetColor(GGRgb(GG_COLS[k]));
                c.dc->FillEllipse(D2D1::Ellipse(m, 11.75f, 11.75f), c.br);
            }
            if (k == sel) {  // anel na cor de destaque, com um respiro da cor da caixa
                c.br->SetColor(c.dark ? D2D1::ColorF(0.19f, 0.19f, 0.19f, 1) : D2D1::ColorF(0.97f, 0.97f, 0.97f, 1));
                c.dc->DrawEllipse(D2D1::Ellipse(m, 12.9f, 12.9f), c.br, 1.5f);
                c.br->SetColor(c.accent);
                c.dc->DrawEllipse(D2D1::Ellipse(m, 14.5f, 14.5f), c.br, 2.5f);
                Text(c, GG_NAMES[k], D2D1::RectF(m.x - 50, rr.top + 36, m.x + 50, rr.top + 52), c.noteCenter, c.text2);  // 11 pt, a 44 do alto
            }
        }
        if (f) f->Release();
    };
    color.clickAt = [](D2D1_POINT_2F pt, D2D1_RECT_F rr) {
        for (int k = 0; k < 10; k++) {
            float x = rr.right - 21.75f - (9 - k) * 36.f;
            if (std::fabs(pt.x - x) <= 15 && std::fabs(pt.y - (rr.top + 21.25f)) <= 15) { SetSetting(L"destaque", GG_KEYS[k]);  /* multicor fica multicor (issue #240) */ Rebuild(); }
        }
    };
    Row hl = Popup(L"Cor do realce do texto", { L"Automática", L"Azul", L"Roxo", L"Rosa", L"Vermelho", L"Laranja", L"Amarelo", L"Verde", L"Grafite" },
                   [] { return std::clamp(_wtoi(Setting(L"realce_texto", L"0").c_str()), 0, 8); }, [](int i) { GGAplicaRealce(i); Rebuild(); });
    hl.gg = true; hl.height = 37.5f;
    hl.dot = [](int i) { return i <= 0 ? D2D1::ColorF(0, 0, 0, -1) : GGRgb(GG_REALCE[std::clamp(i, 0, 8)]); };
    p.groups.push_back(G({ color, hl }, L"Tema"));

    // ---- Estilo de ícones e widgets (o símbolo do Tempo em cada estilo) e cor das pastas
    static const wchar_t* ESTILOS[] = { L"padrao", L"escuro", L"transparente", L"tingido" };
    Row icons; icons.kind = Kind::Custom;
    // com Escuro escolhido o macOS 27 mostra embaixo "Sempre / Auto" (Auto: escuro só no modo escuro) e a linha cresce
    icons.height = Setting(L"estilo_icones", L"padrao") == L"escuro" ? 102.5f : 87.5f;
    icons.draw = [](Ctx& c, D2D1_RECT_F rr) {
        Text(c, L"Estilo de ícones e widgets", D2D1::RectF(rr.left + 10, rr.top + 8, rr.left + 220, rr.top + 28), c.body, c.text);
        const wchar_t* names[4] = { L"Padrão", L"Escuro", L"Transparente", L"Tingido" };
        std::wstring v = Setting(L"estilo_icones", L"padrao");
        int cur = 0;
        for (int k = 0; k < 4; k++) if (v == ESTILOS[k]) cur = k;
        const float s = 29.5f, pitch = 51.5f;
        for (int k = 0; k < 4; k++) {
            float x = rr.right - 13 - s - (3 - k) * pitch;
            D2D1_RECT_F t = D2D1::RectF(x, rr.top + 13, x + s, rr.top + 13 + s);  // medido: 13 do alto da linha
            D2D1_COLOR_F top, bot;
            if (k == 0) { top = GGRgb(0x5AB8F5); bot = GGRgb(0x1E7AE6); }
            else if (k == 1) { top = GGRgb(0x2A2A2C); bot = GGRgb(0x0E0E10); }
            else if (k == 2) { top = GGRgb(0xA9A9AE); bot = GGRgb(0x7E7E84); }
            else { top = D2D1::ColorF(std::min(1.f, c.accent.r + 0.25f), std::min(1.f, c.accent.g + 0.25f), std::min(1.f, c.accent.b + 0.25f), 1); bot = c.accent; }
            D2D1_GRADIENT_STOP st[2] = { { 0, top }, { 1, bot } };
            ID2D1GradientStopCollection* gs = nullptr; ID2D1LinearGradientBrush* lb = nullptr;
            if (SUCCEEDED(c.dc->CreateGradientStopCollection(st, 2, &gs)) &&
                SUCCEEDED(c.dc->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties({ t.left, t.top }, { t.left, t.bottom }), gs, &lb)))
                c.dc->FillRoundedRectangle(D2D1::RoundedRect(t, 7, 7), lb);
            if (lb) lb->Release();
            if (gs) gs->Release();
            // nuvem com o sol atrás (o ícone do Tempo da referência)
            float cx = (t.left + t.right) / 2, cy = (t.top + t.bottom) / 2;
            if (k <= 1) { c.br->SetColor(GGRgb(0xFFC52E)); c.dc->FillEllipse(D2D1::Ellipse({ cx + 4.5f, cy - 4 }, 5.5f, 5.5f), c.br); }
            c.br->SetColor(k == 2 ? D2D1::ColorF(0.93f, 0.93f, 0.95f, 1) : D2D1::ColorF(1, 1, 1, 1));
            c.dc->FillEllipse(D2D1::Ellipse({ cx - 4, cy + 2.5f }, 5, 4.5f), c.br);
            c.dc->FillEllipse(D2D1::Ellipse({ cx + 1, cy }, 5.5f, 5.5f), c.br);
            c.dc->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx - 9, cy + 1.5f, cx + 9, cy + 7.5f), 3, 3), c.br);
            if (k == cur) { c.br->SetColor(c.accent); c.dc->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(t.left - 2.5f, t.top - 2.5f, t.right + 2.5f, t.bottom + 2.5f), 9, 9), c.br, 3); }
            Text(c, names[k], D2D1::RectF(t.left - 22, rr.top + 46, t.right + 22, rr.top + 62), k == cur && c.noteBoldCenter ? c.noteBoldCenter : c.noteCenter, k == cur ? c.text : c.text2);
        }
        if (cur == 1) {  // medido: bolinhas a 123,5 e 52,5 da borda, textos a 13 delas, centro a 85,5 do alto
            bool autoOn = Setting(L"estilo_escuro_auto", L"0") == L"1";
            float cy = rr.top + 85.5f;
            const wchar_t* labels[2] = { L"Sempre", L"Automático" };
            float xs[2] = { rr.right - 123.5f, rr.right - 52.5f };
            for (int k = 0; k < 2; k++) {
                bool on = (k == 1) == autoOn;
                D2D1_POINT_2F m{ xs[k], cy };
                if (on) {
                    c.br->SetColor(c.accent); c.dc->FillEllipse(D2D1::Ellipse(m, 7, 7), c.br);
                    c.br->SetColor(D2D1::ColorF(1, 1, 1, 1)); c.dc->FillEllipse(D2D1::Ellipse(m, 2.8f, 2.8f), c.br);
                } else {
                    c.br->SetColor(c.dark ? D2D1::ColorF(1, 1, 1, 0.16f) : D2D1::ColorF(0, 0, 0, 0.08f)); c.dc->FillEllipse(D2D1::Ellipse(m, 7, 7), c.br);
                }
                Text(c, labels[k], D2D1::RectF(m.x + 13, cy - 10, m.x + 80, cy + 10), c.body, c.text);
            }
        }
    };
    icons.clickAt = [](D2D1_POINT_2F pt, D2D1_RECT_F rr) {
        const float s = 29.5f, pitch = 51.5f;
        for (int k = 0; k < 4; k++) {
            float x = rr.right - 13 - s - (3 - k) * pitch;
            if (pt.x >= x - 10 && pt.x <= x + s + 10 && pt.y >= rr.top + 8 && pt.y <= rr.top + 64) { SetSetting(L"estilo_icones", ESTILOS[k]); Rebuild(); }
        }
        if (Setting(L"estilo_icones", L"padrao") == L"escuro" && std::fabs(pt.y - (rr.top + 85.5f)) <= 10) {
            if (pt.x >= rr.right - 132 && pt.x < rr.right - 60) { SetSetting(L"estilo_escuro_auto", L"0"); Rebuild(); }
            else if (pt.x >= rr.right - 60) { SetSetting(L"estilo_escuro_auto", L"1"); Rebuild(); }
        }
    };
    // Cor das pastas: "Automática" segue a cor de destaque; as outras retingem as pastas comuns do Finder (as mesmas cores
    // de Personalizar Pasta, finder\pastacor.cpp), gravado em cor_pastas (-1 = automática)
    static const UINT32 GG_PASTAS[9] = { 0xFF453A, 0xFF9F0A, 0xFFD60A, 0x30D158, 0x64D2FF, 0x0A84FF, 0xBF5AF2, 0xFF375F, 0x8E8E93 };
    Row folder = Popup(L"Cor das pastas", { L"Automática", L"Vermelho", L"Laranja", L"Amarelo", L"Verde", L"Menta", L"Azul", L"Roxo", L"Rosa", L"Cinza" },
                       [] { return std::clamp(_wtoi(Setting(L"cor_pastas", L"-1").c_str()) + 1, 0, 9); },
                       [](int i) { SetSetting(L"cor_pastas", std::to_wstring(i - 1)); Rebuild(); });
    folder.gg = true; folder.height = 40;
    folder.dot = [](int i) { return i <= 0 ? Accent() : GGRgb(GG_PASTAS[std::clamp(i - 1, 0, 8)]); };
    p.groups.push_back(G({ icons, folder }));

    // ---- Janelas (barras de rolagem), Transparência e Efeitos e o tema do WacOS
    p.groups.push_back(G({ Popup(L"Mostrar barras de rolagem", { L"Ao rolar", L"Sempre" },
                                 [] { DWORD v = 1, cb = sizeof(v); RegGetValueW(HKEY_CURRENT_USER, L"Control Panel\\Accessibility", L"DynamicScrollbars", RRF_RT_REG_DWORD, nullptr, &v, &cb); return v ? 0 : 1; },
                                 [](int i) {
                                     DWORD v = i == 0 ? 1 : 0;
                                     RegSetKeyValueW(HKEY_CURRENT_USER, L"Control Panel\\Accessibility", L"DynamicScrollbars", REG_DWORD, &v, sizeof(v));
                                     SendMessageTimeoutW(HWND_BROADCAST, WM_SETTINGCHANGE, 0, (LPARAM)L"Accessibility", SMTO_ABORTIFHUNG, 200, nullptr);
                                 }) }, L"Janelas"));
    p.groups.push_back(G({ Link(L"Transparência e Efeitos", [] { Push(L"Transparência e Efeitos", TransparenciaEfeitos); }, 0xE790, C_BLUE) }));
    Row tema = TemaRow();
    tema.label = L"Estilo do WacOS";
    if (Setting(L"leopard", L"0") == L"1" && Setting(L"liquid_glass", L"0") != L"1") {
        // Leopard: o Aurora (o papel de parede padrão do 10.5) só como sugestão; trocar de tema nunca muda o papel de
        // parede do usuário (pedido dele), quem troca é este botão
        Row aurora = Button(L"Papel de parede do Leopard", L"Usar o Aurora", UsarAurora, L"Aurora, o papel de parede original do Mac OS X Leopard. Trocar de tema não muda o seu papel de parede.");
        p.groups.push_back(G({ tema, aurora }));
    } else p.groups.push_back(G({ tema }));
    return p;
}

// ================= Aparência no Mac OS X Leopard
// O painel "Aparência" das Preferências do Sistema do 10.5: Aparência (Azul / Grafite: botões, menus e janelas), Cor
// de realce (a seleção do texto), barras de rolagem, a barra de menus translúcida (10.5.2) e o tema do WacOS.
Page AparenciaLeopard() {
    Page p;
    p.groups.push_back(G({
        Popup(L"Aparência", { L"Azul", L"Grafite" }, [] { return Setting(L"destaque", L"azul") == L"grafite" ? 1 : 0; },
              [](int i) { SetSetting(L"destaque", i == 1 ? L"grafite" : L"azul"); Rebuild(); }),
        Popup(L"Cor de realce", { L"Automática", L"Azul", L"Roxo", L"Rosa", L"Vermelho", L"Laranja", L"Amarelo", L"Verde", L"Grafite" },
              [] { return std::clamp(_wtoi(Setting(L"realce_texto", L"0").c_str()), 0, 8); }, [](int i) { GGAplicaRealce(i); Rebuild(); }),
        Note(L"A aparência vale para os botões, menus e janelas."),
    }));
    p.groups.push_back(G({
        Popup(L"Mostrar barras de rolagem", { L"Ao rolar", L"Sempre" },
              [] { DWORD v = 1, cb = sizeof(v); RegGetValueW(HKEY_CURRENT_USER, L"Control Panel\\Accessibility", L"DynamicScrollbars", RRF_RT_REG_DWORD, nullptr, &v, &cb); return v ? 0 : 1; },
              [](int i) {
                  DWORD v = i == 0 ? 1 : 0;
                  RegSetKeyValueW(HKEY_CURRENT_USER, L"Control Panel\\Accessibility", L"DynamicScrollbars", REG_DWORD, &v, sizeof(v));
                  SendMessageTimeoutW(HWND_BROADCAST, WM_SETTINGCHANGE, 0, (LPARAM)L"Accessibility", SMTO_ABORTIFHUNG, 200, nullptr);
              }),
        Toggle(L"Barra de menus translúcida", [] { return Setting(L"barra_translucida", L"1") == L"1"; },
               [](bool v) { SetSetting(L"barra_translucida", v ? L"1" : L"0"); Rebuild(); }),
    }));
    Row tema = TemaRow();
    tema.label = L"Estilo do WacOS";
    Row aurora = Button(L"Papel de parede do Leopard", L"Usar o Aurora", UsarAurora, L"Aurora, o papel de parede original do Mac OS X Leopard. Trocar de tema não muda o seu papel de parede.");
    p.groups.push_back(G({ tema, aurora }));
    return p;
}

// ================= Aparência > Transparência e Efeitos
// O vidro do Shell (Dock, barra de menus, menus, Central de Controle, Spotlight e painéis): o do
// Sequoia, ou o Liquid Glass do macOS Tahoe (lente nas bordas, brilho especular, cantos redondos)
// em "Nítido" ou "Tingido", como no 26.1. Tudo vai para %APPDATA%\Shell\ajustes.txt e o Shell
// reaplica na hora (mensagem ShellAjustesMudaram).
Page TransparenciaEfeitos() {
    Page p;
    auto on = [](const wchar_t* k, const wchar_t* d) { return Setting(k, d) == L"1"; };
    auto num = [](const wchar_t* k, const wchar_t* d) { return (float)_wtof(Setting(k, d).c_str()); };
    bool liquid = on(L"liquid_glass", L"0"), reduce = on(L"reduzir_transparencia", L"0");
    // modo leve ligado (a mesma conta do src/shell/leve.cpp): o Shell não liga o vidro real e o vidro fica fosco
    // mesmo com o botão ligado (issue #31: parecia quebrado, "Reiniciar o Liquid Glass" não fazia nada)
    bool leveOn = [] {
        auto m = Setting(L"modo_leve", L"auto");
        if (m == L"1") return true;
        if (m == L"0") return false;
        MEMORYSTATUSEX ms{ sizeof(ms) }; GlobalMemoryStatusEx(&ms);
        SYSTEM_INFO si{}; GetNativeSystemInfo(&si);
        SYSTEM_POWER_STATUS ps{};
        bool bat = GetSystemPowerStatus(&ps) && ps.ACLineStatus == 0;
        return bat || ms.ullTotalPhys / (1024.0 * 1024 * 1024) <= 10.0 || si.dwNumberOfProcessors <= 4;
    }();

    // material: três miniaturas (papel de parede com um Dock de vidro em cima)
    Row mat; mat.kind = Kind::Custom; mat.height = 112;
    auto current = [] {
        if (Setting(L"liquid_glass", L"0") != L"1") return 0;
        return Setting(L"liquid_estilo", L"nitido") == L"tingido" ? 2 : 1;
    };
    mat.draw = [current](Ctx& c, D2D1_RECT_F rr) {
        Text(c, L"Material", D2D1::RectF(rr.left + 10, rr.top, rr.left + 160, rr.top + 38), c.body, c.text);
        const wchar_t* names[3] = { L"Sequoia", L"Nítido", L"Tingido" };
        int cur = current();
        float w = 92, h = 58, gap = 16, x = rr.right - 10 - 3 * w - 2 * gap;
        for (int k = 0; k < 3; k++, x += w + gap) {
            D2D1_RECT_F t = D2D1::RectF(x, rr.top + 12, x + w, rr.top + 12 + h);
            // papel de parede: degradê com duas manchas de cor
            ID2D1GradientStopCollection* gs = nullptr;
            D2D1_GRADIENT_STOP st[3] = { { 0, c.dark ? D2D1::ColorF(0.10f, 0.16f, 0.38f, 1) : D2D1::ColorF(0.38f, 0.62f, 0.98f, 1) },
                                         { 0.55f, c.dark ? D2D1::ColorF(0.30f, 0.12f, 0.40f, 1) : D2D1::ColorF(0.78f, 0.52f, 0.95f, 1) },
                                         { 1, c.dark ? D2D1::ColorF(0.55f, 0.20f, 0.25f, 1) : D2D1::ColorF(1.0f, 0.62f, 0.45f, 1) } };
            c.dc->CreateGradientStopCollection(st, 3, &gs);
            ID2D1LinearGradientBrush* lg = nullptr;
            if (gs) c.dc->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties({ t.left, t.top }, { t.right, t.bottom }), gs, &lg);
            if (lg) { c.dc->FillRoundedRectangle(D2D1::RoundedRect(t, 6, 6), lg); lg->Release(); }
            if (gs) gs->Release();
            c.br->SetColor(D2D1::ColorF(1.0f, 0.85f, 0.35f, 0.85f));
            c.dc->FillEllipse(D2D1::Ellipse({ t.left + 30, t.bottom - 14 }, 10, 10), c.br);
            c.br->SetColor(D2D1::ColorF(0.2f, 0.85f, 0.75f, 0.8f));
            c.dc->FillEllipse(D2D1::Ellipse({ t.right - 24, t.bottom - 20 }, 8, 8), c.br);
            // "Dock" de vidro
            D2D1_RECT_F d = D2D1::RectF(t.left + 12, t.bottom - 22, t.right - 12, t.bottom - 7);
            float rad = k == 0 ? 3.5f : 7.5f;
            float a = k == 0 ? 0.42f : k == 1 ? 0.16f : 0.62f;
            c.br->SetColor(c.dark ? D2D1::ColorF(0.13f, 0.14f, 0.15f, a + 0.1f) : D2D1::ColorF(1, 1, 1, a));
            c.dc->FillRoundedRectangle(D2D1::RoundedRect(d, rad, rad), c.br);
            if (k == 0) {
                c.br->SetColor(D2D1::ColorF(1, 1, 1, 0.5f));
                c.dc->DrawRoundedRectangle(D2D1::RoundedRect(d, rad, rad), c.br, 0.6f);
            } else {  // contorno especular (claro em cima à esquerda e embaixo à direita)
                D2D1_GRADIENT_STOP rs[3] = { { 0, D2D1::ColorF(1, 1, 1, 0.95f) }, { 0.5f, D2D1::ColorF(1, 1, 1, 0.15f) }, { 1, D2D1::ColorF(1, 1, 1, 0.7f) } };
                gs = nullptr; lg = nullptr;
                c.dc->CreateGradientStopCollection(rs, 3, &gs);
                if (gs) c.dc->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties({ d.left, d.top }, { d.right, d.bottom }), gs, &lg);
                if (lg) { c.dc->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(d.left + 0.5f, d.top + 0.5f, d.right - 0.5f, d.bottom - 0.5f), rad - 0.5f, rad - 0.5f), lg, 1.0f); lg->Release(); }
                if (gs) gs->Release();
                c.br->SetColor(D2D1::ColorF(1, 1, 1, 0.22f));
                c.dc->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(d.left + 3, d.top + 1.5f, d.right - 3, d.top + 4.5f), 1.5f, 1.5f), c.br);
            }
            const UINT32 col[4] = { 0x0A84FF, 0x34C759, 0xFF9500, 0xFF2D55 };
            for (int i = 0; i < 4; i++) {  // ícones
                c.br->SetColor(D2D1::ColorF(((col[i] >> 16) & 255) / 255.f, ((col[i] >> 8) & 255) / 255.f, (col[i] & 255) / 255.f, 1));
                float ix = d.left + 7 + i * ((d.right - d.left - 14 - 9) / 3);
                c.dc->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(ix, d.top + 3, ix + 9, d.top + 12), 2.2f, 2.2f), c.br);
            }
            if (k == cur) { c.br->SetColor(c.accent); c.dc->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(t.left - 3, t.top - 3, t.right + 3, t.bottom + 3), 8, 8), c.br, 2.5f); }
            Text(c, names[k], D2D1::RectF(t.left - 10, t.bottom + 6, t.right + 10, t.bottom + 24), c.noteCenter, k == cur ? c.text : c.text2);
        }
    };
    mat.clickAt = [](D2D1_POINT_2F pt, D2D1_RECT_F rr) {
        float w = 92, gap = 16, x = rr.right - 10 - 3 * w - 2 * gap;
        for (int k = 0; k < 3; k++, x += w + gap) {
            if (pt.x < x - 6 || pt.x > x + w + 6) continue;
            if (k == 0) { SetSetting(L"liquid_glass", L"0"); SetSetting(L"golden_gate", L"0"); SetSetting(L"leopard", L"0"); }  // Sequoia: sai do Golden Gate e do Leopard também
            else { SetSetting(L"liquid_estilo", k == 1 ? L"nitido" : L"tingido"); SetSetting(L"liquid_glass", L"1"); }
            Rebuild();
        }
    };
    Row lg = Toggle(L"Liquid Glass", [] { return Setting(L"liquid_glass", L"0") == L"1"; },
                    [](bool v) { SetSetting(L"liquid_glass", v ? L"1" : L"0"); if (!v) SetSetting(L"golden_gate", L"0"); else SetSetting(L"leopard", L"0"); Rebuild(); },
                    L"O vidro do macOS Tahoe: pouco fosco e mais vivo, com brilho nas bordas e cantos mais redondos.");
    lg.enabled = !reduce;
    // vidro real: a tela por baixo, com refração de verdade na borda (como o Tahoe); desligado, o vidro
    // fosco (aparece em gravações de outros programas, que não veem as peças do vidro real)
    Row real = Toggle(L"Vidro real (refração)", [] { return Setting(L"vidro_real", L"1") == L"1"; },
                      [](bool v) { SetSetting(L"vidro_real", v ? L"1" : L"0"); Rebuild(); },
                      L"O fundo aparece através do vidro e dobra nas bordas, com o brilho da luz na borda, como no Tahoe. Desligado, o vidro fica fosco.");
    real.enabled = liquid && !reduce && !leveOn;
    Row refr = Slider(L"Refração nas bordas", 0, 1, [num] { return num(L"liquid_refracao", L"0.6"); },
                      [](float v) { wchar_t b[16]; swprintf_s(b, L"%.2f", v); SetSetting(L"liquid_refracao", b); }, L"Nenhum", L"Forte");
    refr.enabled = liquid && !reduce;
    refr.hasDef = true; refr.def = 0.6f;
    // (o vidro real é montado pelas janelas de trás e aparece nas gravações: não há mais o que trocar para gravar)
    Row redo = Button(L"Se o vidro ficar fosco, preto ou parado, refaz o Liquid Glass sem reiniciar o Shell.", L"Reiniciar o Liquid Glass", [] {
        static UINT msg = RegisterWindowMessageW(L"ShellReiniciarVidro");
        HWND sh = FindWindowExW(HWND_MESSAGE, nullptr, L"ShellMensagens", nullptr);
        if (!sh) sh = FindWindowW(L"ShellMensagens", nullptr);
        if (sh) PostMessageW(sh, msg, 0, 0);
    });
    redo.enabled = liquid && !reduce;
    // issues #138 e #140: "Efeitos de transparência" do Windows desligado deixa o desfoque do Windows sólido, e com ele o
    // vidro fosco do WacOS (Dock, barra, notificações, segundo monitor). Diz isso aqui e liga com um clique.
    {
        DWORD v = 1, n = sizeof(v);
        bool semTransp = RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                                      L"EnableTransparency", RRF_RT_REG_DWORD, nullptr, &v, &n) == ERROR_SUCCESS && v == 0;
        if (semTransp && !reduce) {
            Row liga = Button(L"\"Efeitos de transparência\" está desligado nas Configurações do Windows (Personalização > Cores). Com ele desligado, o vidro fosco fica sólido.",
                              L"Ligar", [] {
                DWORD um = 1;
                RegSetKeyValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                                L"EnableTransparency", REG_DWORD, &um, sizeof(um));
                DWORD_PTR r = 0;
                SendMessageTimeoutW(HWND_BROADCAST, WM_SETTINGCHANGE, 0, (LPARAM)L"ImmersiveColorSet", SMTO_ABORTIFHUNG, 500, &r);
                Rebuild();
            });
            p.groups.push_back(G({ liga }, L"Transparência do Windows"));
        }
        // issue #174: a Economia de energia do Windows também desliga o desfoque do Windows (sem mexer no ajuste acima)
        SYSTEM_POWER_STATUS ps{};
        if (!semTransp && !reduce && GetSystemPowerStatus(&ps) && ps.SystemStatusFlag == 1)
            p.groups.push_back(G({ Note(L"A Economia de energia do Windows está ligada e desliga a transparência do Windows: o vidro fosco fica sólido até ela desligar (Configurações do Windows > Sistema > Energia e bateria).") },
                                 L"Transparência do Windows"));
    }
    if (liquid && !reduce && leveOn)
        p.groups.push_back(G({ mat, lg, real, Note(L"O Modo leve está ligado e deixa o vidro fosco. Para usar o vidro real, mude o Modo leve para Desligado, em Desempenho, mais abaixo."), refr, redo },
                             L"Vidro", L"Vale para o Dock, a barra de menus, os menus, a Central de Controle, o Spotlight e os painéis do Shell."));
    else if (reduce)  // issue #140: as opções de vidro ficam cinza; aqui diz por quê
        p.groups.push_back(G({ mat, lg, Note(L"\"Reduzir transparência\" está ligado, mais abaixo: ele deixa o vidro quase opaco e trava o Liquid Glass e o vidro real. Desligue para mudar estas opções."), real, refr, redo },
                             L"Vidro", L"Vale para o Dock, a barra de menus, os menus, a Central de Controle, o Spotlight e os painéis do Shell."));
    else
        p.groups.push_back(G({ mat, lg, real, refr, redo }, L"Vidro", L"Vale para o Dock, a barra de menus, os menus, a Central de Controle, o Spotlight e os painéis do Shell."));

    Row red = Toggle(L"Reduzir transparência", [] { return Setting(L"reduzir_transparencia", L"0") == L"1"; },
                     [](bool v) { SetSetting(L"reduzir_transparencia", v ? L"1" : L"0"); Rebuild(); },
                     L"Deixa o vidro quase opaco (e desliga o Liquid Glass).");
    Row tint = Slider(L"Transparência do vidro", 0, 1, [num] { return num(L"vidro_tinta", L"0.5"); },
                      [](float v) { wchar_t b[16]; swprintf_s(b, L"%.2f", v); SetSetting(L"vidro_tinta", b); }, L"Transparente", L"Opaco");
    tint.enabled = !reduce;
    tint.hasDef = true; tint.def = 0.5f;
    Row bar = Toggle(L"Mostrar fundo da barra de menus", [] { return Setting(L"barra_fundo", L"1") != L"0"; },
                     [](bool v) { SetSetting(L"barra_fundo", v ? L"1" : L"0"); },
                     L"Desligado, a barra fica sem fundo, só com o papel de parede atrás (como no Tahoe).");
    bar.enabled = !reduce && !liquid;  // no Tahoe a barra nunca tem fundo, como no macOS 26
    // no Tahoe: a barra pode ter o vidro do Dock (barra_vidro; o Shell confere a cada segundo)
    Row barGlass = Toggle(L"Barra de menus de vidro (Liquid Glass)", [] { return Setting(L"barra_vidro", L"0") == L"1"; },
                          [](bool v) { SetSetting(L"barra_vidro", v ? L"1" : L"0"); },
                          L"O vidro do Dock atrás da barra de menus: as letras ficam legíveis em qualquer papel de parede.");
    barGlass.enabled = !reduce && liquid;
    Row barShadow=Popup(TrPick(L"Sombra da barra de menus",L"Menu bar shadow"),{TrPick(L"Desligado",L"Off"),TrPick(L"Automático",L"Auto"),TrPick(L"Ligado",L"On")},
        []{auto v=Setting(L"barra_sombra_local",L"auto");return v==L"0"?0:v==L"1"?2:1;},
        [](int i){SetSetting(L"barra_sombra_local",i==0?L"0":i==2?L"1":L"auto");});

    // menus (de contexto, da barra de menus e os do Windows) com o vidro do Dock em vez do vidro tingido (menu_vidro)
    Row menuGlass = Toggle(L"Menus de vidro (Liquid Glass)", [] { return Setting(L"menu_vidro", L"0") == L"1"; },
                           [](bool v) { SetSetting(L"menu_vidro", v ? L"1" : L"0"); },
                           L"Os menus (clique direito, barra de menus e Dock) ficam com o vidro claro do Dock, com refração na borda.");
    menuGlass.enabled = !reduce && liquid;
    // macOS 26: "Permitir tingir janelas com o papel de parede" (a barra lateral dos apps pega a cor dele)
    Row wtint = Toggle(L"Permitir tingir janelas com o papel de parede", [] { return Setting(L"tingir_janelas", L"1") != L"0"; },
                       [](bool v) { SetSetting(L"tingir_janelas", v ? L"1" : L"0"); },
                       L"A barra lateral dos apps (Lembretes, Calendário, Contatos, Fotos, Música) ganha um pouco da cor do papel de parede. Vale ao abrir o app de novo.");
    p.groups.push_back(G({ red, tint, bar, barGlass, barShadow, menuGlass, wtint }, L"Transparência"));

    Row genie = Toggle(L"Efeito gênio ao minimizar", [] { return Setting(L"genio", L"1") == L"1"; },
                       [](bool v) { SetSetting(L"genio", v ? L"1" : L"0"); });
    Row genieEngine = Popup(L"Motor do efeito gênio", { L"GPU (4x MSAA)", L"DirectComposition", L"Compatibilidade" },
        [] {
            auto m = Setting(L"genio_motor", L"gpu");
            if (m == L"composicao") return 1;
            if (m == L"antigo") return 2;
            return 0;
        },
        [](int i) {
            static const wchar_t* k[] = { L"gpu", L"composicao", L"antigo" };
            SetSetting(L"genio_motor", k[std::clamp(i, 0, 2)]);
        });
    Row animSpeed = Popup(L"Velocidade das animações", { L"50% (Rápida)", L"75%", L"100% (Padrão)", L"150%", L"200% (Lenta)" },
        [] {
            int pct = _wtoi(Setting(L"anim_velocidade", L"100").c_str());
            if (pct <= 60) return 0;
            if (pct <= 85) return 1;
            if (pct <= 125) return 2;
            if (pct <= 175) return 3;
            return 4;
        },
        [](int i) {
            static const wchar_t* v[] = { L"50", L"75", L"100", L"150", L"200" };
            SetSetting(L"anim_velocidade", v[std::clamp(i, 0, 4)]);
        });
    Row anim = Toggle(L"Animar aplicativos ao abrir", [] { return Setting(L"animar_abertura", L"1") == L"1"; },
                      [](bool v) { SetSetting(L"animar_abertura", v ? L"1" : L"0"); });
    Row screenCorners = Toggle(L"Cantos arredondados na tela", [] { return Setting(L"cantos_tela", L"0") == L"1"; },
                               [](bool v) { SetSetting(L"cantos_tela", v ? L"1" : L"0"); });
    Row screenCornersRadius = Popup(L"Raio dos cantos da tela", { L"8 pt", L"12 pt (Padrão)", L"16 pt", L"20 pt", L"26 pt" },
        [] {
            int r = _wtoi(Setting(L"cantos_tela_raio", L"12").c_str());
            if (r <= 10) return 0;
            if (r <= 14) return 1;
            if (r <= 18) return 2;
            if (r <= 23) return 3;
            return 4;
        },
        [](int i) {
            static const wchar_t* v[] = { L"8", L"12", L"16", L"20", L"26" };
            SetSetting(L"cantos_tela_raio", v[std::clamp(i, 0, 4)]);
        });
    Row hideWin = Toggle(L"Esconder telas do Windows", [] { return Setting(L"esconder_telas_windows", L"0") == L"1"; },
                         [](bool v) { SetSetting(L"esconder_telas_windows", v ? L"1" : L"0"); },
                         L"Esconde Snap Assist, Game Bar, Widgets, Copilot e intercepta o Mixer de Volume (revertido ao sair).");
    Row crashMac = Toggle(L"Alertas de falha no estilo Mac", [] { return Setting(L"crash_mac", L"1") == L"1"; },
                          [](bool v) { SetSetting(L"crash_mac", v ? L"1" : L"0"); },
                          L"Substitui o aviso de erro do Windows por um alerta do Mac com opção de Reabrir.");
    Row gameBanner = Toggle(L"Aviso do Modo Jogo", [] { return Setting(L"aviso_modo_jogo", L"1") != L"0"; },
                            [](bool v) { SetSetting(L"aviso_modo_jogo", v ? L"1" : L"0"); });
    auto mouseActPopup = [](const wchar_t* label, const wchar_t* key) {
        return Popup(label, { L"Desativado", L"Mission Control", L"Launchpad", L"Spotlight", L"Mostrar Mesa" },
            [key] {
                auto v = Setting(key, L"nenhum");
                if (v == L"mission") return 1;
                if (v == L"launchpad") return 2;
                if (v == L"spotlight") return 3;
                if (v == L"mesa") return 4;
                return 0;
            },
            [key](int i) {
                static const wchar_t* k[] = { L"nenhum", L"mission", L"launchpad", L"spotlight", L"mesa" };
                SetSetting(key, k[std::clamp(i, 0, 4)]);
            });
    };
    Row mMid = mouseActPopup(L"Botão do meio do mouse", L"mouse_meio");
    Row mX1  = mouseActPopup(L"Botão lateral 1 (Voltar)", L"mouse_x1");
    Row mX2  = mouseActPopup(L"Botão lateral 2 (Avançar)", L"mouse_x2");
    p.groups.push_back(G({ genie, genieEngine, animSpeed, anim, screenCorners, screenCornersRadius, hideWin, crashMac, gameBanner, mMid, mX1, mX2 }, L"Efeitos"));

    // Modo leve (src/shell/leve.cpp): PC fraco ou notebook na bateria
    Row leve = Popup(L"Modo leve", { L"Automático", L"Ligado", L"Desligado" },
                     [] { auto v = Setting(L"modo_leve", L"auto"); return v == L"1" ? 1 : v == L"0" ? 2 : 0; },
                     [](int i) { SetSetting(L"modo_leve", i == 1 ? L"1" : i == 2 ? L"0" : L"auto"); Rebuild(); });
    p.groups.push_back(G({ leve, Note(L"Menos vidro e animações a 60 quadros por segundo, para PCs com vídeo integrado ou pouca memória. "
                                      L"No Automático, liga na bateria e em PCs com até 8 GB de memória ou 4 núcleos.") }, L"Desempenho"));
    return p;
}

// ================= Apple Intelligence e Siri → Copilot e Fala
// Siri com a chave do próprio usuário (issue #39): src/comum/siri.h. O Ajustes não tem campo de texto, então a chave e um
// modelo fora da lista entram pela área de transferência (copiar no site do provedor, "Colar").
static std::wstring TextoCopiado() {
    std::wstring t;
    if (!OpenClipboard(nullptr)) return t;
    if (HANDLE h = GetClipboardData(CF_UNICODETEXT)) { if (auto* p = (const wchar_t*)GlobalLock(h)) { t = p; GlobalUnlock(h); } }
    CloseClipboard();
    while (!t.empty() && iswspace(t.back())) t.pop_back();
    size_t i = 0; while (i < t.size() && iswspace(t[i])) i++;
    return t.substr(i);
}
// a lista de modelos do serviço (siri::ListaModelos) numa thread: guarda em siri_modelos_<n> e, se o modelo escolhido não está
// nela (saiu do ar), troca pelo preferido da lista
static std::atomic<int> g_siriBuscando{ 0 };
static std::wstring g_siriErro;
static void SiriBuscaModelos(int prov) {
    if (g_siriBuscando.exchange(prov)) return;
    Rebuild();
    std::thread([prov] {
        std::wstring erro;
        auto l = siri::ListaModelos(prov, erro);
        // o resultado vale na thread da interface: Setting/SetSetting e o g_siriErro (lido ao desenhar a página) não são
        // para duas threads ao mesmo tempo
        aj::NaInterface([prov, l, erro] {
            if (!l.empty()) {
                std::wstring junta; for (auto& m : l) junta += (junta.empty() ? L"" : L"|") + m;
                SetSetting((L"siri_modelos_" + std::to_wstring(prov)).c_str(), junta);
                std::wstring atual = Setting(L"siri_modelo", L"");
                if (_wtoi(Setting(L"siri_provedor", L"0").c_str()) == prov && std::find(l.begin(), l.end(), atual) == l.end()) SetSetting(L"siri_modelo", l[0]);
                g_siriErro.clear();
            } else g_siriErro = Tr(erro);  // "sem chave" / "sem conexão" (siri.h) no idioma do WacOS
            g_siriBuscando = 0;
            aj::Rebuild();
        });
    }).detach();
}
Page Inteligencia() {
    Page p;
    p.groups.push_back(Plain(Hero(0xE720, C_PURPLE, L"Siri", L"Pergunte pelo Spotlight: digite a pergunta e escolha \"Perguntar à Siri\". A Siri usa um serviço de IA com a sua própria chave, um modelo no próprio PC ou um app de IA que já está instalado.")));
    const auto& provs = siri::Provedores();
    int prov = std::clamp(_wtoi(Setting(L"siri_provedor", L"0").c_str()), 0, (int)provs.size() - 1);
    std::vector<std::wstring> nomes;
    for (auto& pv : provs) nomes.push_back(pv.nome);
    Row rp = Popup(L"Serviço", nomes, [prov] { return prov; }, [](int i) {
        SetSetting(L"siri_provedor", std::to_wstring(i));
        const auto& v = siri::Provedores();
        if (i <= 0 || i >= (int)v.size()) { Rebuild(); return; }
        // o modelo: o primeiro da última lista que o serviço deu, ou a sugestão
        std::wstring lista = Setting((L"siri_modelos_" + std::to_wstring(i)).c_str(), L"");
        std::wstring primeiro = lista.substr(0, lista.find(L'|'));
        SetSetting(L"siri_modelo", !primeiro.empty() ? primeiro : !v[i].modelos.empty() ? std::wstring(v[i].modelos[0]) : L"");
        // sem chave a pedir (local) ou com a chave já colada: busca a lista atual
        if (*v[i].caminhoModelos && (!v[i].precisaChave || !siri::LeChave(i).empty())) SiriBuscaModelos(i);
        Rebuild();
    });
    std::vector<Row> rows{ rp };
    std::wstring nota;
    if (prov > 0) {
        const auto& pv = provs[prov];
        if (pv.fmt == siri::F_CLI) {
            nota = std::wstring(Tr(L"Usa o app instalado neste PC, com a conta que já está entrada nele (sem chave aqui). As respostas demoram um pouco mais.")) + L" " + pv.site;
        } else {
            // a lista do serviço (a última que veio) ou as sugestões
            std::vector<std::wstring> ms;
            std::wstring lista = Setting((L"siri_modelos_" + std::to_wstring(prov)).c_str(), L"");
            for (size_t a = 0; a < lista.size();) {
                size_t b = lista.find(L'|', a); if (b == std::wstring::npos) b = lista.size();
                if (b > a) ms.push_back(lista.substr(a, b - a));
                a = b + 1;
            }
            if (ms.empty()) for (auto m : pv.modelos) ms.push_back(m);
            if (ms.size() > 60) ms.resize(60);  // o OpenRouter tem centenas: os 60 primeiros (o preferido vem antes)
            std::wstring atual = Setting(L"siri_modelo", ms.empty() ? L"" : ms[0].c_str());
            if (!atual.empty() && std::find(ms.begin(), ms.end(), atual) == ms.end()) ms.insert(ms.begin(), atual);
            if (!ms.empty()) {
                int sel = (int)(std::find(ms.begin(), ms.end(), atual) - ms.begin());
                rows.push_back(Popup(L"Modelo", ms, [sel] { return sel; }, [ms](int i) { if (i >= 0 && i < (int)ms.size()) SetSetting(L"siri_modelo", ms[i]); Rebuild(); }));
            }
            std::wstring det = g_siriBuscando ? Tr(L"Buscando os modelos…")
                             : !g_siriErro.empty() ? std::wstring(Tr(L"Não deu para buscar:")) + L" " + g_siriErro
                             : Tr(L"Busca no serviço os modelos que a sua conta pode usar agora.");
            rows.push_back(Button(L"Lista de modelos", L"Atualizar", [prov] { SiriBuscaModelos(prov); }, det));
            if (pv.fmt == siri::F_GEMINI)  // issue #42: respostas com a pesquisa do Google (o Gemini deixa pela própria API)
                rows.push_back(Toggle(L"Pesquisar na web", [] { return Setting(L"siri_web", L"1") != L"0"; }, [](bool v) { SetSetting(L"siri_web", v ? L"1" : L"0"); },
                                      L"Para notícias, clima e o que aconteceu hoje, o Gemini pesquisa no Google antes de responder."));
            rows.push_back(Button(L"Usar outro modelo", L"Colar nome", [] {
                std::wstring t = TextoCopiado();
                if (!t.empty() && t.size() < 120 && t.find_first_of(L" \r\n\t\"") == std::wstring::npos) SetSetting(L"siri_modelo", t);
                Rebuild();
            }, L"Copie o nome do modelo no site do serviço e cole aqui."));
            if (pv.precisaChave) {
                std::wstring k = siri::LeChave(prov);
                rows.push_back(Button(L"Chave da API", L"Colar chave", [prov] {
                    std::wstring t = TextoCopiado();
                    if (!t.empty() && t.size() < 400 && t.find_first_of(L" \r\n\t") == std::wstring::npos && siri::GravaChave(prov, t)) SiriBuscaModelos(prov);
                    Rebuild();
                }, k.empty() ? Tr(L"Nenhuma chave. Copie a chave e clique em Colar chave.") : siri::ChaveMascarada(k)));
                if (!k.empty()) rows.push_back(Button(L"Apagar a chave deste PC", L"Apagar", [prov] { siri::GravaChave(prov, L""); Rebuild(); }));
                nota = std::wstring(Tr(L"Pegue a chave no site do serviço e use \"Colar chave\". A chave fica cifrada nesta conta do Windows, e as perguntas vão direto do PC para o serviço.")) + L" " + pv.site;
            } else nota = std::wstring(Tr(L"Roda no próprio PC: as perguntas não saem dele. Abra o app antes de perguntar.")) + L" " + pv.site;
        }
    }
    p.groups.push_back(G(rows, L"Siri", nota));
    {   // issue #38: instruções personalizadas (o que a Siri sabe sobre você e como responder), num .txt editável
        std::wstring ins = siri::Instrucoes();
        std::wstring det = ins.empty() ? std::wstring(Tr(L"Nenhuma. Escreva o que a Siri deve saber sobre você e como ela deve responder."))
                                       : (ins.size() > 90 ? ins.substr(0, 90) + L"…" : ins);
        for (auto& c : det) if (c == L'\r' || c == L'\n') c = L' ';
        p.groups.push_back(G({ Button(L"Instruções personalizadas", L"Editar…", [] {
            std::wstring f = siri::ArquivoInstrucoes();
            if (f.empty()) return;
            if (GetFileAttributesW(f.c_str()) == INVALID_FILE_ATTRIBUTES) {
                FILE* fp = nullptr;
                if (!_wfopen_s(&fp, f.c_str(), L"w, ccs=UTF-8") && fp) {
                    fwprintf(fp, L"%ls\n%ls\n\n", Tr(L"# Instruções personalizadas da Siri: escreva abaixo o que ela deve saber sobre você e como deve responder."),
                             Tr(L"# Linhas que começam com # são ignoradas. Salve o arquivo; vale já na próxima pergunta."));
                    fclose(fp);
                }
            }
            ShellExecuteW(nullptr, L"open", f.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        }, det) }, L"", Tr(L"Vão junto com cada pergunta, em qualquer serviço (inclusive os modelos no PC).")));
    }
    p.groups.push_back(Plain(Hero(0xE720, C_PURPLE, L"Assistente e Fala", L"No Windows, o assistente é o Copilot e o reconhecimento de fala fica nos ajustes de Fala.")));
    p.groups.push_back(G({ Uri(L"Copilot", L"ms-copilot:", 0xE99A, C_PURPLE), Uri(L"Fala", L"ms-settings:speech", 0xE720, C_GRAY) }));
    return p;
}

// ================= Central de Controle (a nossa barra de menus)
Page CentralControle() {
    Page p;
    auto showHide = [](const wchar_t* key, const wchar_t* def) {
        std::wstring k = key, d = def;
        return std::make_pair(std::function<int()>([k, d] { return Setting(k.c_str(), d.c_str()) == L"1" ? 0 : 1; }),
                              std::function<void(int)>([k](int i) { SetSetting(k.c_str(), i == 0 ? L"1" : L"0"); }));
    };
    auto wifi = showHide(L"barra_wifi", L"1"), spot = showHide(L"barra_spotlight", L"1");
    Row w = Popup(L"Wi‑Fi", { L"Mostrar na Barra de Menus", L"Não Mostrar na Barra de Menus" }, wifi.first, wifi.second); w.icon = 0xE701; w.iconColor = C_BLUE;
    Row s = Popup(L"Spotlight", { L"Mostrar na Barra de Menus", L"Não Mostrar na Barra de Menus" }, spot.first, spot.second); s.icon = 0xE721; s.iconColor = C_GRAY;
    // som e Bluetooth: fora da barra por padrão, como no Mac
    auto som = showHide(L"barra_som", L"0"), bt = showHide(L"barra_bluetooth", L"0");
    Row so = Popup(L"Som", { L"Mostrar na Barra de Menus", L"Não Mostrar na Barra de Menus" }, som.first, som.second); so.icon = 0xE767; so.iconColor = C_PURPLE;
    Row b = Popup(L"Bluetooth", { L"Mostrar na Barra de Menus", L"Não Mostrar na Barra de Menus" }, bt.first, bt.second); b.icon = 0xE702; b.iconColor = C_BLUE;
    // a Siri no canto da barra (aparece com um serviço escolhido em Apple Intelligence e Siri)
    auto siriB = showHide(L"barra_siri", L"1");
    Row si = Popup(L"Siri", { L"Mostrar na Barra de Menus", L"Não Mostrar na Barra de Menus" }, siriB.first, siriB.second); si.icon = 0xE720; si.iconColor = C_PURPLE;
    p.groups.push_back(G({ w, b, so, s, si }, L"Menu Bar Controls", L"Estes módulos ficam na Central de Controle. Você pode escolher quando eles também aparecem na barra de menus."));
    // ícones da bandeja: guardados (lista no botão direito da Central de Controle, como o Mac sem setinha),
    // na setinha » ou todos na barra
    Row tray = Popup(L"Ícones dos aplicativos", { L"Guardados (botão direito na Central de Controle)", L"Agrupados no menu »", L"Sempre na barra de menus" },
                     [] { return Setting(L"barra_icones_todos", L"0") == L"1" ? 2 : Setting(L"barra_seta", L"0") == L"1" ? 1 : 0; },
                     [](int i) { SetSetting(L"barra_icones_todos", i == 2 ? L"1" : L"0"); SetSetting(L"barra_seta", i == 1 ? L"1" : L"0"); });
    tray.icon = 0xE71D; tray.iconColor = C_GRAY;
    // o vidro da barra também aqui, à vista (antes só em Aparência > Transparência e Efeitos); o mesmo barra_vidro
    Row barGlass = Toggle(L"Barra de menus de vidro (Liquid Glass)", [] { return Setting(L"barra_vidro", L"0") == L"1"; },
                          [](bool v) { SetSetting(L"barra_vidro", v ? L"1" : L"0"); },
                          L"O vidro do Dock atrás da barra de menus: as letras ficam legíveis em qualquer papel de parede.");
    barGlass.icon = 0xE790; barGlass.iconColor = C_BLUE;
    barGlass.enabled = Setting(L"liquid_glass", L"0") == L"1" && Setting(L"reduzir_transparencia", L"0") != L"1" && Setting(L"leopard", L"0") != L"1";
    p.groups.push_back(G({ tray }, L"Barra de Menus", L"Ícones que os aplicativos põem na área de notificação do Windows."));
    // issue #44: uso do sistema na barra (como o Stats e o iStat Menus no Mac)
    auto uso = [](const wchar_t* rotulo, const wchar_t* chave, wchar_t icone) {
        std::wstring k = chave;
        Row r = Toggle(rotulo, [k] { return Setting(k.c_str(), L"0") == L"1"; }, [k](bool v) { SetSetting(k.c_str(), v ? L"1" : L"0"); });
        r.icon = icone; r.iconColor = C_GRAY;
        return r;
    };
    p.groups.push_back(G({ uso(L"CPU", L"barra_cpu", 0xE950), uso(L"GPU", L"barra_gpu", 0xE7F4), uso(L"Memória", L"barra_memoria", 0xE964),
                           uso(L"Disco", L"barra_disco", 0xEDA2) },
                         L"Uso do Sistema", L"Mostra o uso em porcentagem na barra de menus, atualizado a cada segundo. O disco é o espaço ocupado no disco do Windows. Clique para abrir o Monitor de Atividade."));
    // WMP1 widgets use the same per-user preferences and native switch control.
    auto extra = [](const wchar_t* label, const wchar_t* key, wchar_t icon) {
        std::wstring k=key;
        Row r=Toggle(label,[k]{return Setting(k.c_str(),L"1")!=L"0";},
                          [k](bool v){SetSetting(k.c_str(),v?L"1":L"0");});
        r.icon=icon;r.iconColor=C_GRAY;return r;
    };
    p.groups.push_back(G({
        extra(TrPick(L"Velocidade da rede",L"Network Speed"),L"barra_wmp_network",0xE701),
        extra(TrPick(L"Temperatura da CPU",L"CPU Temperature"),L"barra_wmp_cpu",0xE950),
        extra(TrPick(L"Temperatura da GPU",L"GPU Temperature"),L"barra_wmp_gpu",0xE7F4),
        extra(TrPick(L"Hor\u00e1rios de ora\u00e7\u00e3o",L"Prayer Times"),L"barra_wmp_prayer",0xE916),
        extra(TrPick(L"Uso do Codex",L"Codex Usage"),L"barra_wmp_codex",0xE943)
    },TrPick(L"M\u00e9tricas adicionais",L"Additional Metrics"),
       TrPick(L"Escolha os indicadores adicionais da barra de menus.",L"Choose which additional metrics appear in the menu bar.")));
    Row clock = Popup(L"Relógio", { L"Dia, data e hora", L"Só a hora" }, [] { return Setting(L"relogio_curto", L"0") == L"1" ? 1 : 0; },
                      [](int i) { SetSetting(L"relogio_curto", i == 1 ? L"1" : L"0"); });
    clock.icon = 0xE787; clock.iconColor = C_GRAY;
    // issue #43: 24 horas ou 12 horas (AM/PM); Automático segue o formato de hora do Windows
    Row formato = Popup(L"Formato da hora", { L"Automático", L"24 horas", L"12 horas (AM/PM)" },
                        [] { auto v = Setting(L"relogio_formato", L"auto"); return v == L"24" ? 1 : v == L"12" ? 2 : 0; },
                        [](int i) { SetSetting(L"relogio_formato", i == 1 ? L"24" : i == 2 ? L"12" : L"auto"); });
    formato.icon = 0xE916; formato.iconColor = C_GRAY;
    // issues #247 e #264: Celsius ou Fahrenheit (widgets, app Tempo); Automático segue a região do Windows
    Row temp = Popup(L"Temperatura", { L"Automático", L"Celsius (°C)", L"Fahrenheit (°F)" },
                     [] { auto v = Setting(L"weather_temp_unit_local", L"C"); return v == L"C" ? 1 : v == L"F" ? 2 : 0; },
                     [](int i) { SetSetting(L"weather_temp_unit_local", i == 1 ? L"C" : i == 2 ? L"F" : L"system"); });
    temp.icon = 0xE9CA; temp.iconColor = C_GRAY;
    // issue #38: os segundos no relógio da barra
    Row segundos = Toggle(L"Mostrar os segundos", [] { return Setting(L"relogio_segundos", L"0") == L"1"; },
                          [](bool v) { SetSetting(L"relogio_segundos", v ? L"1" : L"0"); });
    segundos.icon = 0xE916; segundos.iconColor = C_GRAY;
    // Reddit (dougnite, 20/11/2026): sem barra nos monitores secundários (o topo deles volta para as janelas)
    Row todos = Toggle(L"Mostrar a barra de menus em todos os monitores", [] { return Setting(L"barra_todos_monitores", L"1") != L"0"; },
                       [](bool v) { SetSetting(L"barra_todos_monitores", v ? L"1" : L"0"); },
                       L"Desligado, a barra de menus fica só no monitor principal e os outros usam a tela inteira.");
    todos.icon = 0xE7F4; todos.iconColor = C_GRAY;
    // issue #8: a bolinha laranja (microfone) / verde (câmera) entre a Central de Controle e a data, como no macOS
    Row priv = Toggle(L"Mostrar o uso do microfone e da câmera", [] { return Setting(L"barra_privacidade", L"1") != L"0"; },
                      [](bool v) { SetSetting(L"barra_privacidade", v ? L"1" : L"0"); },
                      L"Uma bolinha laranja (microfone) ou verde (câmera) aparece ao lado da data enquanto um app usa um deles.");
    priv.icon = 0xE720; priv.iconColor = C_ORANGE;
    // issue #29: sem barra em cima, junto do Dock
    Row baixo = Toggle(L"Barra de menus embaixo, junto do Dock", [] { return Setting(L"barra_embaixo", L"0") == L"1"; },
                       [](bool v) { SetSetting(L"barra_embaixo", v ? L"1" : L"0"); },
                       L"Os menus ficam à esquerda do Dock e os ícones e o relógio à direita. Precisa do Dock embaixo, no monitor principal; não vale no tema Leopard.");
    baixo.icon = 0xE90E; baixo.iconColor = C_GRAY;
    // issue #40: como no Mac, a barra some e as janelas usam o topo da tela; aparece com o ponteiro no topo
    Row ocultar = Toggle(L"Ocultar e mostrar a barra de menus automaticamente", [] { return Setting(L"barra_ocultar", L"0") == L"1"; },
                         [](bool v) { SetSetting(L"barra_ocultar", v ? L"1" : L"0"); },
                         L"As janelas usam a tela inteira. Leve o ponteiro até o topo da tela para a barra aparecer.");
    ocultar.icon = 0xE8A7; ocultar.iconColor = C_GRAY;
    // issue #179: tira a barra de menus de vez (para usar outra, como a YASB); volta desligando aqui
    Row desligar = Toggle(L"Desligar a barra de menus", [] { return Setting(L"barra_desligada", L"0") == L"1"; },
                          [](bool v) { SetSetting(L"barra_desligada", v ? L"1" : L"0"); },
                          L"A barra de menus não aparece e as janelas usam o topo da tela. Para ela voltar, desligue esta opção aqui (abra o Ajustes pelo Spotlight ou por Win+I).");
    desligar.icon = 0xE8A7; desligar.iconColor = C_GRAY;
    // issue #53: em tela cheia (fora de jogos) a barra aparece com o ponteiro no topo, como no Mac
    Row telaCheia = Toggle(L"Mostrar a barra de menus em tela cheia", [] { return Setting(L"barra_tela_cheia", L"1") == L"1"; },
                           [](bool v) { SetSetting(L"barra_tela_cheia", v ? L"1" : L"0"); },
                           L"Com um app em tela cheia, leve o ponteiro até o topo da tela para a barra aparecer. Nunca em jogos.");
    telaCheia.icon = 0xE740; telaCheia.iconColor = C_GRAY;
    // issue #68: a altura da barra (a do tema, menos 3 ou mais 6 pt)
    Row altura = Popup(L"Altura da barra de menus", { L"Menor", L"Padrão", L"Maior" },
                       [] { std::wstring a = Setting(L"barra_altura", L"padrao"); return a == L"menor" ? 0 : a == L"maior" ? 2 : 1; },
                       [](int i) { SetSetting(L"barra_altura", i == 0 ? L"menor" : i == 2 ? L"maior" : L"padrao"); });
    altura.icon = 0xE8A7; altura.iconColor = C_GRAY;
    // issue #150: o logo do Windows no lugar da maçã, no canto da barra
    Row logo = Popup(L"Logo da barra de menus", { L"Maçã", L"Windows" },
                     [] { return Setting(L"logo_barra", L"apple") == L"windows" ? 1 : 0; },
                     [](int i) { SetSetting(L"logo_barra", i == 1 ? L"windows" : L"apple"); });
    logo.icon = 0xE782; logo.iconColor = C_GRAY;
    p.groups.insert(p.groups.begin(),G({ocultar,barGlass,telaCheia},L"Menu Bar"));
    p.groups.push_back(G({clock,formato,segundos,temp},L"Clock Options"));
    p.groups.push_back(G({desligar,altura,logo,baixo,todos,priv,Link(L"WacOS Dynamic Island",[]{Push(L"WacOS Dynamic Island",IlhaDinamica);})},L"WacOS Menu Bar Options"));
    
    return p;
}

static float NumSetting(const wchar_t* k, float def) { std::wstring v = Setting(k, L""); return v.empty() ? def : (float)_wtof(v.c_str()); }
static std::function<void(float)> SetNum(const wchar_t* k) { std::wstring kk = k; return [kk](float v) { SetSetting(kk.c_str(), std::to_wstring((int)std::lround(v))); }; }

// ================= Ilha Dinâmica (issue #8: página própria; antes ficava no fim da Central de Controle)
Page IlhaDinamica() {
    Page p;
    // Ilha Dinâmica (src/shell/ilha.cpp): desligada por padrão; as outras opções só valem com ela ligada
    auto on = [](const wchar_t* k, const wchar_t* d) { std::wstring kk = k, dd = d; return std::function<bool()>([kk, dd] { return Setting(kk.c_str(), dd.c_str()) == L"1"; }); };
    auto set = [](const wchar_t* k) { std::wstring kk = k; return std::function<void(bool)>([kk](bool v) { SetSetting(kk.c_str(), v ? L"1" : L"0"); Rebuild(); }); };
    std::vector<Row> ilha = { Toggle(L"Ilha Dinâmica", on(L"ilha", L"0"), set(L"ilha"),
                                     L"Mostra no topo da tela a música tocando, timers, notificações, downloads, o volume e uma estante de arquivos. Passe o ponteiro sobre ela para abrir.") };
    if (Setting(L"ilha", L"0") == L"1") {
        // estilo: notch (entalhe grudado no topo), ilha (pílula sempre na barra) ou só quando acontece algo
        Row est = Popup(L"Estilo", { L"Notch", L"Ilha", L"Só quando houver algo" },
                        [] { std::wstring v = Setting(L"ilha_estilo", L"notch"); return v == L"ilha" ? 1 : v == L"notificacao" ? 2 : 0; },
                        [](int i) { SetSetting(L"ilha_estilo", i == 1 ? L"ilha" : i == 2 ? L"notificacao" : L"notch"); });
        ilha.push_back(est);
        ilha.push_back(Toggle(L"Abrir ao passar o ponteiro", on(L"ilha_passar", L"1"), set(L"ilha_passar")));
        ilha.push_back(Toggle(L"Mostrar notificações na ilha", on(L"ilha_notificacoes", L"1"), set(L"ilha_notificacoes")));
        ilha.push_back(Toggle(L"Mostrar o volume na ilha", on(L"ilha_volume", L"1"), set(L"ilha_volume")));
        ilha.push_back(Toggle(L"Avisar “Copiado” ao copiar", on(L"ilha_copiado", L"1"), set(L"ilha_copiado"),
                              L"Um aviso rápido na ilha quando você copia um texto, uma imagem ou arquivos."));
    }
    // issue #40: com a ilha desligada (ou no estilo "Só quando houver algo"), aparece na Estante ao arrastar um arquivo até o topo
    if (Setting(L"ilha", L"0") != L"1" || Setting(L"ilha_estilo", L"notch") == L"notificacao")
        ilha.push_back(Toggle(L"Mostrar ao arrastar arquivos", on(L"ilha_arrastar", L"1"), set(L"ilha_arrastar"),
                              L"Arraste um arquivo até o topo da tela e a ilha aparece aberta na Estante, mesmo quando ela não fica à mostra."));
    p.groups.push_back(G(ilha, L"Ilha Dinâmica"));
    if (Setting(L"ilha", L"0") == L"1") {
        bool tahoe = Setting(L"liquid_glass", L"0") == L"1";
        std::vector<Row> fundo = { Toggle(L"Fundo de vidro", on(L"ilha_vidro", L"0"), set(L"ilha_vidro"),
                                          L"Deixa a ilha com transparência em vidro (Liquid Glass ou fosco), como o Dock e os outros módulos.") };
        if (Setting(L"ilha_vidro", L"0") == L"1") {
            static const wchar_t* cores[] = { L"auto", L"clara", L"escura", L"destaque" };
            Row cor = Popup(L"Cor do vidro", { L"Automática", L"Clara", L"Escura", L"Cor de destaque" },
                            [] { std::wstring v = Setting(L"ilha_cor", L"auto"); for (int i = 0; i < 4; i++) if (v == cores[i]) return i; return 0; },
                            [](int i) { SetSetting(L"ilha_cor", cores[std::clamp(i, 0, 3)]); });
            float opacDef = tahoe ? 39.f : 45.f;
            Row opac = Slider(L"Opacidade do vidro", 0, 100, [opacDef] { return NumSetting(L"ilha_opacidade", opacDef); }, SetNum(L"ilha_opacidade"), L"Transparente", L"Sólido");
            opac.hasDef = true; opac.def = opacDef;
            fundo.push_back(cor);
            fundo.push_back(opac);
        }
        p.groups.push_back(G(fundo, L"Fundo"));
        p.groups.push_back(G({ Note(L"Na ilha também ficam a bolinha laranja (microfone) ou verde (câmera) em uso, o timer (aba Timer: pausar, parar, ±1 minuto) e o histórico do que você copiou (aba Transferência).") }));
    }
    return p;
}

// ================= Personalizar o Dock / a Mesa (pedido de 20/11/2026, na linha do MyDockFinder)
// O Shell lê cada chave (dock.cpp ReadSettings, mesa.cpp LerMedidas, widgets.cpp SettingsChanged) assim que o
// ajustes.txt muda. Chave vazia = o padrão medido do Mac em cada tema.
static Row Flag(const std::wstring& label, const wchar_t* k, const wchar_t* def, const std::wstring& detail = L"") {
    std::wstring kk = k, dd = def;
    return Toggle(label, [kk, dd] { return Setting(kk.c_str(), dd.c_str()) != L"0"; }, [kk](bool on) { SetSetting(kk.c_str(), on ? L"1" : L"0"); }, detail);
}
static std::wstring IconesDockDir() {
    PWSTR p = nullptr;
    std::wstring d;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, 0, nullptr, &p))) { d = std::wstring(p) + L"\\Shell\\icones-dock"; CoTaskMemFree(p); }
    return d;
}

Page PersonalizarDock() {
    Page p;
    bool tahoe = Setting(L"liquid_glass", L"0") == L"1";
    Row esp = Slider(L"Espaço entre os ícones", 0, 32, [] { return NumSetting(L"dock_espaco", 0); }, SetNum(L"dock_espaco"), L"Juntos", L"Separados");
    esp.hasDef = true; esp.def = 0;
    Row marg = Slider(L"Distância da borda da tela", 0, 40, [] { return NumSetting(L"dock_margem", 5); }, SetNum(L"dock_margem"), L"Encostado", L"Longe");
    marg.hasDef = true; marg.def = 5;
    // no Mac a janela maximizada encosta no Dock; quem quiser um respiro entre os dois escolhe aqui (issue #8)
    Row folga = Slider(L"Espaço acima das janelas maximizadas", 0, 24, [] { return NumSetting(L"dock_folga", 0); }, SetNum(L"dock_folga"), L"Encostado", L"Longe");
    folga.hasDef = true; folga.def = 0;
    p.groups.push_back(G({ esp, marg, folga }, L"Tamanho e Espaço"));
    float raioDef = tahoe ? 61.f : 43.f, opacDef = tahoe ? 39.f : 45.f;
    Row raio = Slider(L"Arredondamento dos cantos", 0, 100, [raioDef] { return NumSetting(L"dock_raio", raioDef); }, SetNum(L"dock_raio"), L"Reto", L"Pílula");
    raio.hasDef = true; raio.def = raioDef;
    static const wchar_t* cores[] = { L"auto", L"clara", L"escura", L"destaque" };
    Row cor = Popup(L"Cor do vidro", { L"Automática", L"Clara", L"Escura", L"Cor de destaque" },
                    [] { std::wstring v = Setting(L"dock_cor", L"auto"); for (int i = 0; i < 4; i++) if (v == cores[i]) return i; return 0; },
                    [](int i) { SetSetting(L"dock_cor", cores[std::clamp(i, 0, 3)]); });
    Row opac = Slider(L"Opacidade do vidro", 0, 100, [opacDef] { return NumSetting(L"dock_opacidade", opacDef); }, SetNum(L"dock_opacidade"), L"Transparente", L"Sólido");
    opac.hasDef = true; opac.def = opacDef;
    p.groups.push_back(G({ raio, cor, opac }, L"Fundo"));
    Row ind = Popup(L"Indicador de app aberto", { L"Ponto", L"Traço" }, [] { return Setting(L"dock_indicador", L"ponto") == L"traco" ? 1 : 0; },
                    [](int i) { SetSetting(L"dock_indicador", i == 1 ? L"traco" : L"ponto"); });
    // issue #40: ícones do Launchpad menores (a grade continua a mesma)
    Row lpIcones = Popup(L"Tamanho dos ícones do Launchpad", { L"Grande", L"Médio", L"Pequeno" },
                         [] { double v = _wtof(Setting(L"launchpad_icones", L"1").c_str()); return v < 0.78 ? 2 : v < 0.93 ? 1 : 0; },
                         [](int i) { SetSetting(L"launchpad_icones", i == 2 ? L"0.7" : i == 1 ? L"0.85" : L"1"); });
    p.groups.push_back(G({ Flag(L"Mostrar o Finder", L"dock_finder", L"1", L"Desligado, o Finder só aparece no Dock com uma janela aberta."),
                           Flag(L"Mostrar o Launchpad", L"dock_launchpad", L"1"), lpIcones, Flag(L"Mostrar a divisória", L"dock_separador", L"1"),
                           Flag(L"Separar os apps abertos que não estão no Dock", L"dock_separar_abertos", L"1"),
                           Flag(L"Pôr os ícones fora do formato num quadrado cinza (Tahoe e Golden Gate)", L"dock_icones_cinza", L"1"),
                           Flag(L"Mostrar o nome ao passar o ponteiro", L"dock_rotulos", L"1"), ind,
                           Flag(L"Mostrar indicadores de aplicativos abertos", L"indicadores", L"1"),
                           Flag(L"Animar aplicativos ao abrir", L"animar_abertura", L"1"),
                           Flag(L"Pular quando chega uma notificação", L"pulo_notificacao", L"1") }, L"Itens e Animações"));
    std::wstring onlineKey = siri::LeChave(onlineicons::KEY_SLOT);
    std::wstring catalog = Setting(L"icones_catalogo_url", L"");
    p.groups.push_back(G({
        Flag(TrPick(L"Catálogo online de ícones do macOS", L"Online macOS icons catalog"), L"icones_online", L"0",
             TrPick(L"Desligado por padrão. Quando ligado, Alterar Ícone… pesquisa o catálogo e, com uma chave, o macOSicons.com.",
                    L"Off by default. When enabled, Change Icon… searches the catalog and, with a key, macOSicons.com.")),
        Button(TrPick(L"URL do catálogo", L"Catalog URL"), TrPick(L"Alterar…", L"Change…"), [catalog] {
            AskText(TrPick(L"URL do catálogo", L"Catalog URL"),
                    TrPick(L"Link HTTPS do index.json. Deixe vazio para voltar ao catálogo padrão.",
                           L"HTTPS URL for index.json. Leave blank to reset to the default catalog."),
                    L"OK", false, [](const std::wstring& value) {
                        std::wstring v = onlineicons::Trim(value);
                        onlineicons::Url u;
                        if (v.empty() || v == onlineicons::DEFAULT_CATALOG) SetSetting(L"icones_catalogo_url", L"");
                        else if (onlineicons::CrackHttps(v, u)) SetSetting(L"icones_catalogo_url", v);
                        else MessageBeep(MB_ICONWARNING);
                        Rebuild();
                    }, catalog.empty() ? onlineicons::DEFAULT_CATALOG : catalog);
        }, catalog.empty() ? onlineicons::DEFAULT_CATALOG : catalog),
        Button(TrPick(L"Chave da API macOSicons.com (opcional)", L"macOSicons.com API key (optional)"),
               TrPick(L"Colar chave", L"Paste key"), [] {
            std::wstring k = TextoCopiado();
            if (k.empty()) { siri::GravaChave(onlineicons::KEY_SLOT, L""); Rebuild(); return; }
            if (onlineicons::ValidKey(k) && siri::GravaChave(onlineicons::KEY_SLOT, k)) Rebuild();
            else MessageBeep(MB_ICONWARNING);
        }, onlineKey.empty() ? TrPick(L"Nenhuma chave configurada.", L"No key configured.") : siri::ChaveMascarada(onlineKey)),
        Button(TrPick(L"Abrir macOSicons.com", L"Open macOSicons.com"), TrPick(L"Abrir", L"Open"), [] { OpenUri(L"https://macosicons.com/"); })
    }, TrPick(L"Ícones Online", L"Online Icons"),
       TrPick(L"A chave fica cifrada com DPAPI nesta conta do Windows. Nenhuma consulta de rede é feita enquanto esta opção estiver desligada.",
              L"The key is DPAPI-encrypted for this Windows account. No network lookup happens while this option is off.")));
    if (!onlineKey.empty())
        p.groups.push_back(G({ Button(TrPick(L"Apagar a chave deste PC", L"Delete key from this PC"), TrPick(L"Apagar", L"Delete"),
                                      [] { siri::GravaChave(onlineicons::KEY_SLOT, L""); Rebuild(); }) }));

    p.groups.push_back(G({ Button(L"Ícones próprios", L"Abrir a Pasta…", [] {
                               std::wstring d = IconesDockDir();
                               if (d.empty()) return;
                               SHCreateDirectoryExW(nullptr, d.c_str(), nullptr);
                               ShellExecuteW(nullptr, L"open", d.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
                           }, L"Ponha um PNG com o nome do .exe (chrome.png, discord.png) ou do app (Google Chrome.png) nesta pasta para trocar o ícone dele no Dock. Imagens de 512 × 512 com a margem do Mac ficam melhores.") }, L"Ícones"));
    p.groups.push_back(Plain(Buttons({ { L"Restaurar o Padrão", [] {
        for (auto k : { L"dock_espaco", L"dock_margem", L"dock_folga", L"dock_raio", L"dock_opacidade" }) SetSetting(k, L"");
        SetSetting(L"dock_cor", L"auto"); SetSetting(L"dock_indicador", L"ponto");
        for (auto k : { L"dock_launchpad", L"dock_separador", L"dock_separar_abertos", L"dock_rotulos" }) SetSetting(k, L"1");
        Rebuild();
    } } })));
    return p;
}

Page WidgetExtensions() {
    Page p;
    auto sdk=BinDir()+L"\\..\\tools\\WidgetSDK";
    Row import=Button(L"Import Widget",L"Choose File...",[sdk]{
        IFileOpenDialog* dlg=nullptr;
        if(FAILED(CoCreateInstance(CLSID_FileOpenDialog,nullptr,CLSCTX_ALL,IID_PPV_ARGS(&dlg))))return;
        COMDLG_FILTERSPEC filter{L"WacOS Widget (.wex)",L"*.wex"};dlg->SetFileTypes(1,&filter);
        if(SUCCEEDED(dlg->Show(Window()))){
            IShellItem* it=nullptr;if(SUCCEEDED(dlg->GetResult(&it))){
                PWSTR file=nullptr;if(SUCCEEDED(it->GetDisplayName(SIGDN_FILESYSPATH,&file))){
                    wchar_t sys[MAX_PATH]{};GetSystemDirectoryW(sys,MAX_PATH);
                    auto exe=std::wstring(sys)+L"\\WindowsPowerShell\\v1.0\\powershell.exe";
                    auto script=sdk+L"\\WacOSWidget.ps1";
                    auto args=L"-NoProfile -File \""+script+L"\" Install -Path \""+std::wstring(file)+L"\"";
                    auto rc=ShellExecuteW(Window(),L"open",exe.c_str(),args.c_str(),nullptr,SW_SHOWNORMAL);
                    if((INT_PTR)rc<=32)MessageBoxW(Window(),L"Could not start the widget importer.",L"WacOS",MB_OK|MB_ICONWARNING);
                    CoTaskMemFree(file);
                }it->Release();
            }
        }dlg->Release();
    },L"Import a declarative WEX1 package. WacOS does not execute code from the package.");
    p.groups.push_back(G({import,Link(L"Widget SDK and sample", [sdk]{ShellExecuteW(Window(),L"open",sdk.c_str(),nullptr,nullptr,SW_SHOWNORMAL);}),
        Link(L"Installed widget files", []{
            PWSTR base=nullptr;if(SUCCEEDED(SHGetKnownFolderPath(FOLDERID_RoamingAppData,0,nullptr,&base))){
                auto dir=std::wstring(base)+L"\\Shell\\extensions";CoTaskMemFree(base);SHCreateDirectoryExW(Window(),dir.c_str(),nullptr);
                ShellExecuteW(Window(),L"open",dir.c_str(),nullptr,nullptr,SW_SHOWNORMAL);
            }
        }),Note(L"Keep the widget gallery closed while installing, updating or removing widgets. Changes appear automatically within several seconds; no shell restart is needed.")},L"WacOS Widget Extensions"));
    std::vector<Row> installed;
    for(auto& d:wex::WidgetCatalog()){
        if(d.kind!=L"widget")continue;
        auto file=d.file;auto name=d.name;auto id=file.stem().wstring();
        installed.push_back(Button(name,L"Remove...",[file,name]{
            auto prompt=L"Remove "+name+L" from the desktop, Notification Center and widget picker?";
            if(MessageBoxW(Window(),prompt.c_str(),L"Remove WacOS Widget",MB_YESNO|MB_ICONQUESTION|MB_DEFBUTTON2)!=IDYES)return;
            if(!wex::PlainFile(file)||!DeleteFileW(file.c_str())){
                MessageBoxW(Window(),L"The widget could not be removed. It may already have been removed.",L"WacOS",MB_OK|MB_ICONWARNING);Rebuild();return;
            }
            for(auto ext:{L".state",L".action"}){
                auto side=file;side.replace_extension(ext);if(wex::PlainFile(side))DeleteFileW(side.c_str());
            }
            Rebuild();
        },id+L"  -  "+d.sizes));
    }
    if(installed.empty())installed.push_back(Note(L"No third-party widgets installed."));
    installed.push_back(Button(L"Installed widgets",L"Refresh",[]{Rebuild();}));
    p.groups.push_back(G(std::move(installed),L"Installed Widgets"));
    return p;
}
Page PersonalizarMesa() {
    Page p;
    Row tam = Slider(L"Tamanho dos ícones", 16, 128, [] { return NumSetting(L"mesa_icone_tamanho", 64); }, SetNum(L"mesa_icone_tamanho"), L"Pequeno", L"Grande");
    tam.hasDef = true; tam.def = 64;
    Row esp = Slider(L"Espaço da grade", -20, 80, [] { return NumSetting(L"mesa_espaco", 0); }, SetNum(L"mesa_espaco"), L"Junto", L"Separado");
    esp.hasDef = true; esp.def = 0;
    Row txt = Slider(L"Tamanho do texto", 10, 16, [] { return NumSetting(L"mesa_texto", 12); }, SetNum(L"mesa_texto"), L"10", L"16");
    txt.hasDef = true; txt.def = 12;
    p.groups.push_back(G({ Flag(L"Mostrar ícones na mesa", L"mesa_icones", L"1"), tam, esp, txt,
                           Toggle(L"Alinhar à grade", [] { return Setting(L"mesa_grade", L"0") == L"1"; }, [](bool on) { SetSetting(L"mesa_grade", on ? L"1" : L"0"); }),
                           Toggle(L"Usar Pilhas", [] { return Setting(L"mesa_pilhas", L"0") == L"1"; }, [](bool on) { SetSetting(L"mesa_pilhas", on ? L"1" : L"0"); },
                                  L"Agrupa os arquivos da mesa por tipo.") }, L"Ícones da Mesa"));
    p.groups.push_back(G({ Flag(L"Tempo", L"widget.tempo.on", L"1"), Flag(L"Relógio", L"widget.relogio.on", L"1"), Flag(L"Calendário", L"widget.calendario.on", L"1"),
                           Flag(L"Relógio Mundial", L"widget.mundial.on", L"1"), Flag(L"Nascer do Sol", L"widget.sol.on", L"1") }, L"Widgets na Mesa"));
    p.groups.push_back(Plain(Buttons({ { L"Restaurar o Padrão", [] {
        for (auto k : { L"mesa_icone_tamanho", L"mesa_espaco", L"mesa_texto" }) SetSetting(k, L"");
        Rebuild();
    } } })));
    return p;
}

// ================= Mesa e Dock
Page MesaDock() {
    Page p;
    auto num = [](const wchar_t* k, const wchar_t* d) { return (float)_wtof(Setting(k, d).c_str()); };
    auto flag = [](const wchar_t* k, const wchar_t* d) { std::wstring kk = k, dd = d; return std::function<bool()>([kk, dd] { return Setting(kk.c_str(), dd.c_str()) == L"1"; }); };
    auto setFlag = [](const wchar_t* k) { std::wstring kk = k; return std::function<void(bool)>([kk](bool on) { SetSetting(kk.c_str(), on ? L"1" : L"0"); }); };
    Row size = Slider(L"Tamanho", 16, 128, [num] { return num(L"tamanho", L"48"); }, [](float v) { SetSetting(L"tamanho", std::to_wstring((int)std::lround(v))); }, L"Pequeno", L"Grande");
    Row mag = Toggle(L"Ampliação", flag(L"ampliacao", L"0"), setFlag(L"ampliacao"));
    Row magSize = Slider(L"Tamanho da ampliação", 16, 256, [num] { return num(L"ampliacao_tamanho", L"128"); },
                         [](float v) { SetSetting(L"ampliacao_tamanho", std::to_wstring((int)std::lround(v))); }, L"Pequeno", L"Grande");
    magSize.enabled = Setting(L"ampliacao", L"0") == L"1";
    size.hasDef = true; size.def = 48;
    magSize.hasDef = true; magSize.def = 128;
    // dock_posicao = baixo | esquerda | direita (o Dock do Leopard, a prateleira em perspectiva, fica sempre embaixo)
    Row pos = Popup(L"Posição na tela", { L"Esquerda", L"Embaixo", L"Direita" }, [] {
        std::wstring v = Setting(L"dock_posicao", L"baixo");
        return v == L"esquerda" ? 0 : v == L"direita" ? 2 : 1;
    }, [](int i) { SetSetting(L"dock_posicao", i == 0 ? L"esquerda" : i == 2 ? L"direita" : L"baixo"); });
    // Monitor do Dock (dock_monitor = nome do monitor, ex. \\.\DISPLAY2; vazio = o principal). A barra de
    // menus fica em todos; o Dock só neste.
    std::vector<std::wstring> monDev{ L"" }, monName{ L"Tela principal" };
    {
        struct Ctx { std::vector<std::wstring>*dev, *name; } ctx{ &monDev, &monName };
        EnumDisplayMonitors(nullptr, nullptr, [](HMONITOR hm, HDC, LPRECT, LPARAM p) -> BOOL {
            auto* c = (Ctx*)p;
            MONITORINFOEXW mi{}; mi.cbSize = sizeof(mi);
            if (!GetMonitorInfoW(hm, &mi) || (mi.dwFlags & MONITORINFOF_PRIMARY)) return TRUE;
            DISPLAY_DEVICEW dd{ sizeof(dd) };
            std::wstring name = mi.szDevice;
            if (name.rfind(L"\\\\.\\", 0) == 0) name = name.substr(4);  // \\.\DISPLAY2 -> DISPLAY2
            if (EnumDisplayDevicesW(mi.szDevice, 0, &dd, 0) && dd.DeviceString[0]) name += std::wstring(L" (") + dd.DeviceString + L")";
            c->dev->push_back(mi.szDevice);
            c->name->push_back(name);
            return TRUE;
        }, (LPARAM)&ctx);
    }
    Row monRow = Popup(L"Monitor do Dock", monName,
                       [monDev] { std::wstring v = Setting(L"dock_monitor", L""); for (int i = 0; i < (int)monDev.size(); i++) if (!_wcsicmp(v.c_str(), monDev[i].c_str())) return i; return 0; },
                       [monDev](int i) { SetSetting(L"dock_monitor", monDev[std::clamp(i, 0, (int)monDev.size() - 1)]); });
    monRow.enabled = monDev.size() > 1;
    // Inteligente: só esconde quando uma janela encosta no Dock (pedido de um usuário no Reddit)
    // issue #179: "Desligado" tira o Dock de vez (para usar outro, como o MyDockFinder), sem reservar espaço
    Row hide = Popup(L"Ocultar o Dock", { L"Nunca", L"Automaticamente", L"Quando uma janela encostar nele", L"Desligado (nunca aparece)" },
                     [] { std::wstring v = Setting(L"ocultar", L"0"); return v == L"1" ? 1 : v == L"inteligente" ? 2 : v == L"desligado" ? 3 : 0; },
                     [](int i) { SetSetting(L"ocultar", i == 1 ? L"1" : i == 2 ? L"inteligente" : i == 3 ? L"desligado" : L"0"); });
    // issue #8 (macOS: "Minimizar janelas no ícone do aplicativo"): a janela minimizada vai para o ícone do app, sem a
    // miniatura entre Downloads e a Lixeira; clicar no ícone traz de volta
    Row minIcon = Toggle(L"Minimizar janelas no ícone do aplicativo", flag(L"dock_minimizar_no_icone", L"0"), setFlag(L"dock_minimizar_no_icone"));
    Row anim = Toggle(L"Animar aplicativos ao abrir", flag(L"animar_abertura", L"1"), setFlag(L"animar_abertura"));
    Row ind = Toggle(L"Mostrar indicadores de aplicativos abertos", flag(L"indicadores", L"1"), setFlag(L"indicadores"));
    Row dl = Toggle(L"Mostrar a pasta Downloads no Dock", flag(L"dock_downloads", L"1"), setFlag(L"dock_downloads"));
    Row pers = Link(L"Personalizar o Dock…", [] { Push(L"Personalizar o Dock", PersonalizarDock); });
    p.groups.push_back(G({size,mag,magSize,pos,minIcon,hide,anim,ind,
        Flag(L"Show recent apps in Dock",L"dock_recent_enabled",L"1",L"WacOS keeps up to three recent unpinned apps; active apps are always shown."),
        monRow,dl,pers},L"Dock"));
    // como no macOS 15/26 (Mesa e Dock > Área de Trabalho e Organizador Visual)
    // macOS 14+: "Mostrar Itens: Na Mesa" (o mesmo que o menu da mesa "Ocultar Ícones da Mesa")
    Row icons = Toggle(L"Mostrar ícones na mesa", [] { return Setting(L"mesa_icones", L"1") != L"0"; }, [](bool v) { SetSetting(L"mesa_icones", v ? L"1" : L"0"); });
    Row persMesa = Link(L"Personalizar a Mesa…", [] { Push(L"Personalizar a Mesa", PersonalizarMesa); });
    p.groups.push_back(G({ icons, persMesa, Popup(L"Clicar no papel de parede para mostrar a mesa", { L"Sempre", L"Só no Organizador Visual", L"Nunca" },
                                 [] { std::wstring v = Setting(L"clique_mostra_mesa", L"palco"); return v == L"1" ? 0 : v == L"0" ? 2 : 1; },
                                 [](int i) { SetSetting(L"clique_mostra_mesa", i == 0 ? L"1" : i == 2 ? L"0" : L"palco"); }) }, L"Área de Trabalho"));
    p.groups.back().title=L"Desktop & Stage Manager";
    // Organizador Visual (Stage Manager): só o app da frente na tela, os outros numa faixa à esquerda
    p.groups.push_back(G({ Toggle(L"Organizador Visual", flag(L"organizador", L"0"), setFlag(L"organizador")),
                         Toggle(L"Mostrar itens no Organizador Visual",flag(L"palco_icones",L"0"),setFlag(L"palco_icones")),
                         Toggle(L"Mostrar widgets no Organizador Visual",flag(L"palco_widgets",L"1"),setFlag(L"palco_widgets")) }, L"",
                         L"Os outros apps ficam numa faixa à esquerda; clique numa miniatura para trazer o app."));
    p.groups.back().title=L"Stage Manager";
    p.groups.push_back(G({Link(L"Widget Extensions",[]{Push(L"Widget Extensions",WidgetExtensions);}),
        Link(L"Desktop Widget Settings",[]{Push(L"Desktop Widget Settings",PersonalizarMesa);}),
        Flag(L"Show widgets in Stage Manager",L"palco_widgets",L"1"),
        Note(L"Choose desktop and Notification Center widgets independently using Edit Widgets.")},L"Widgets"));
    p.groups.push_back(G({ Toggle(L"Arrastar janelas para as bordas da tela para organizar", [] { return sys::SnapEnabled(); },
                                  [](bool on) { sys::SetSnapEnabled(on); if (on && Setting(L"encaixe_windows", L"0") == L"1") SystemParametersInfoW(0x0083, TRUE, nullptr, 0); }),
                           // o Snap do Windows no lugar do nosso: arrastar um app maximizado (Chrome, Discord) o desmaximiza (PR #14)
                           Toggle(L"Usar o encaixe do Windows (Snap)", [] { return Setting(L"encaixe_windows", L"0") == L"1"; },
                                  [](bool v) {
                                      SetSetting(L"encaixe_windows", v ? L"1" : L"0");
                                      // na hora, sem reiniciar o Shell (0x0083 = SPI_SETWINARRANGING, só nesta sessão)
                                      if (v && sys::SnapEnabled()) SystemParametersInfoW(0x0083, TRUE, nullptr, 0);
                                      else if (!v && FindWindowW(L"ShellMensagens", nullptr)) SystemParametersInfoW(0x0083, FALSE, nullptr, 0);
                                  }),
                           // issue #4: como no Mac, o Finder fica no Alt+Tab mesmo sem janela; desligado, só com janela aberta
                           Toggle(L"Mostrar o Finder no Alt+Tab mesmo sem janelas", [] { return Setting(L"seletor_finder", L"1") != L"0"; },
                                  [](bool v) { SetSetting(L"seletor_finder", v ? L"1" : L"0"); }),
                           Uri(L"Navegador padrão", L"ms-settings:defaultapps") }, L"Janelas"));
    p.groups.push_back(G({Uri(L"Windows virtual desktops and multitasking",L"ms-settings:multitasking"),Note(L"WacOS Mission Control uses the Windows window and desktop system.")},L"Mission Control"));
    // Cantos Ativos (como no Mac): uma ação por canto da tela; o Shell lê canto_se/sd/ie/id
    {
        static const wchar_t* vals[] = { L"nada", L"mission", L"janelas", L"mesa", L"launchpad", L"notificacoes", L"central", L"spotlight", L"bloquear", L"tela", L"nota" };
        static const std::vector<std::wstring> names = { L"Nada", L"Mission Control", L"Janelas do Aplicativo", L"Mesa", L"Launchpad", L"Central de Notificações",
                                                         L"Central de Controle", L"Spotlight", L"Bloquear Tela", L"Descansar a Tela", L"Nota Rápida" };
        const int NV = (int)(sizeof(vals) / sizeof(vals[0]));
        auto corner = [](const wchar_t* label, const wchar_t* key, const wchar_t* def) {
            std::wstring k = key, d = def;
            return Popup(label, names,
                         [k, d] { std::wstring v = Setting(k.c_str(), d.c_str()); for (int i = 0; i < NV; i++) if (v == vals[i]) return i; return 0; },
                         [k](int i) { SetSetting(k.c_str(), vals[std::clamp(i, 0, NV - 1)]); });
        };
        p.groups.push_back(G({ corner(L"Canto superior esquerdo", L"canto_se", L"nada"), corner(L"Canto superior direito", L"canto_sd", L"nada"),
                               corner(L"Canto inferior esquerdo", L"canto_ie", L"nada"), corner(L"Canto inferior direito", L"canto_id", L"nota"),
                               Note(L"Leve o ponteiro até um canto da tela para fazer a ação. Não funciona arrastando nem com um app em tela cheia.") },
                             L"Cantos Ativos"));
    }
    p.groups.push_back(G({
        Popup(L"Motor do efeito gênio", { L"GPU (4x MSAA)", L"DirectComposition", L"Compatibilidade" },
            [] { auto m = Setting(L"genio_motor", L"gpu"); return m == L"composicao" ? 1 : m == L"antigo" ? 2 : 0; },
            [](int i) { static const wchar_t* k[] = { L"gpu", L"composicao", L"antigo" }; SetSetting(L"genio_motor", k[std::clamp(i, 0, 2)]); }),
        Popup(L"Velocidade das animações", { L"50% (Rápida)", L"75%", L"100% (Padrão)", L"150%", L"200% (Lenta)" },
            [] { int pct = _wtoi(Setting(L"anim_velocidade", L"100").c_str()); return pct <= 60 ? 0 : pct <= 85 ? 1 : pct <= 125 ? 2 : pct <= 175 ? 3 : 4; },
            [](int i) { static const wchar_t* v[] = { L"50", L"75", L"100", L"150", L"200" }; SetSetting(L"anim_velocidade", v[std::clamp(i, 0, 4)]); }),
        Toggle(L"Cantos arredondados na tela", [] { return Setting(L"cantos_tela", L"0") == L"1"; },
               [](bool v) { SetSetting(L"cantos_tela", v ? L"1" : L"0"); }),
        Popup(L"Raio dos cantos da tela", { L"8 pt", L"12 pt (Padrão)", L"16 pt", L"20 pt", L"26 pt" },
            [] { int r = _wtoi(Setting(L"cantos_tela_raio", L"12").c_str()); return r <= 10 ? 0 : r <= 14 ? 1 : r <= 18 ? 2 : r <= 23 ? 3 : 4; },
            [](int i) { static const wchar_t* v[] = { L"8", L"12", L"16", L"20", L"26" }; SetSetting(L"cantos_tela_raio", v[std::clamp(i, 0, 4)]); }),
        Toggle(L"Esconder telas do Windows", [] { return Setting(L"esconder_telas_windows", L"0") == L"1"; },
               [](bool v) { SetSetting(L"esconder_telas_windows", v ? L"1" : L"0"); },
               L"Esconde Snap Assist, Game Bar, Widgets, Copilot e intercepta o Mixer de Volume (revertido ao sair)."),
        Toggle(L"Alertas de falha no estilo Mac", [] { return Setting(L"crash_mac", L"1") == L"1"; },
               [](bool v) { SetSetting(L"crash_mac", v ? L"1" : L"0"); },
               L"Substitui o aviso de erro do Windows por um alerta do Mac com opção de Reabrir."),
        Toggle(L"Aviso do Modo Jogo", [] { return Setting(L"aviso_modo_jogo", L"1") != L"0"; },
               [](bool v) { SetSetting(L"aviso_modo_jogo", v ? L"1" : L"0"); }),
        Note(L"Atalhos rápidos: Ctrl+Alt+V (Histórico da Área de Transferência) • Ctrl+Alt+E (Emojis e Símbolos)")
    }, L"Animações e Sistema"));
    return p;
}

// ================= Telas
static bool g_allRes;  // Telas: "Mostrar todas as resoluções"

Page Telas() {
    Page p;
    DISPLAY_DEVICEW dd{ sizeof(dd) }, mon{ sizeof(mon) };
    std::wstring name = L"Tela";
    for (DWORD k = 0; EnumDisplayDevicesW(nullptr, k, &dd, 0); k++)
        if (dd.StateFlags & DISPLAY_DEVICE_PRIMARY_DEVICE) { if (EnumDisplayDevicesW(dd.DeviceName, 0, &mon, 0) && mon.DeviceString[0]) name = mon.DeviceString; break; }
    auto mode = sys::CurrentResolution();
    std::wstring wall = sys::Wallpaper();
    // monitor com a imagem de fundo na tela e o pé, como no macOS 26; nome embaixo
    Row head; head.kind = Kind::Custom; head.height = 150;
    head.draw = [name, mode, wall](Ctx& c, D2D1_RECT_F rr) {
        float cx = (rr.left + rr.right) / 2;
        float ar = mode.h ? (float)mode.w / mode.h : 1.6f;
        float h = 78, w = std::min(220.f, h * ar);
        D2D1_RECT_F scr = D2D1::RectF(cx - w / 2, rr.top + 14, cx + w / 2, rr.top + 14 + h);
        c.br->SetColor(D2D1::ColorF(0.08f, 0.08f, 0.09f, 1));
        c.dc->FillRoundedRectangle(D2D1::RoundedRect(scr, 5, 5), c.br);
        D2D1_RECT_F in = D2D1::RectF(scr.left + 3, scr.top + 3, scr.right - 3, scr.bottom - 3);
        if (ID2D1Bitmap* b = BitmapFromFile(wall, 480)) {
            auto s2 = b->GetSize();
            float k = std::max((in.right - in.left) / s2.width, (in.bottom - in.top) / s2.height);
            float dw = s2.width * k, dh = s2.height * k, mx = (in.left + in.right) / 2, my = (in.top + in.bottom) / 2;
            c.dc->PushAxisAlignedClip(in, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
            c.dc->DrawBitmap(b, D2D1::RectF(mx - dw / 2, my - dh / 2, mx + dw / 2, my + dh / 2), 1, D2D1_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC);
            c.dc->PopAxisAlignedClip();
        } else { c.br->SetColor(c.accent); c.dc->FillRectangle(in, c.br); }
        c.br->SetColor(D2D1::ColorF(0.55f, 0.55f, 0.57f, 1));  // pé
        c.dc->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx - 22, scr.bottom, cx + 22, scr.bottom + 6), 1.5f, 1.5f), c.br);
        Text(c, name, D2D1::RectF(rr.left, scr.bottom + 14, rr.right, scr.bottom + 34), c.center, c.text);
        // setinha embaixo do nome (a tela escolhida), como no Mac
        c.br->SetColor(c.dark ? D2D1::ColorF(1, 1, 1, 0.10f) : D2D1::ColorF(0, 0, 0, 0.08f));
        c.dc->FillRectangle(D2D1::RectF(rr.left - 20, rr.bottom - 1, rr.right + 20, rr.bottom), c.br);
    };
    p.groups.push_back(Plain(head));

    // resoluções numa lista dentro da caixa (a atual destacada); "Mostrar todas" abre as de outras proporções
    auto res = sys::Resolutions();
    std::vector<sys::Mode> shown;
    float curAr = mode.h ? (float)mode.w / mode.h : 0;
    for (auto& m : res) {
        bool dup = false;
        for (auto& o : shown) if (o.w == m.w && o.h == m.h) dup = true;
        if (dup) continue;
        if (!g_allRes && m.h && std::fabs((float)m.w / m.h - curAr) > 0.02f) continue;
        shown.push_back(m);
    }
    std::sort(shown.begin(), shown.end(), [](const sys::Mode& a, const sys::Mode& b) { return a.w * a.h > b.w * b.h; });
    if (!g_allRes && shown.size() > 6) {  // as 6 em volta da atual
        int ci = 0;
        for (int k = 0; k < (int)shown.size(); k++) if (shown[k].w == mode.w && shown[k].h == mode.h) ci = k;
        int from = std::clamp(ci - 2, 0, (int)shown.size() - 6);
        shown = std::vector<sys::Mode>(shown.begin() + from, shown.begin() + from + 6);
    }
    Group rg = G({});
    if (!shown.empty()) {
        Row list; list.kind = Kind::Custom; list.height = 8 + shown.size() * 34.f;
        list.draw = [shown, mode](Ctx& c, D2D1_RECT_F rr) {
            for (size_t k = 0; k < shown.size(); k++) {
                D2D1_RECT_F r = D2D1::RectF(rr.left + 8, rr.top + 4 + k * 34, rr.right - 8, rr.top + 4 + (k + 1) * 34);
                bool cur = shown[k].w == mode.w && shown[k].h == mode.h;
                if (cur) { c.br->SetColor(c.dark ? D2D1::ColorF(1, 1, 1, 0.16f) : D2D1::ColorF(0, 0, 0, 0.08f)); c.dc->FillRoundedRectangle(D2D1::RoundedRect(r, 6, 6), c.br); }
                else if (k > 0 && !(shown[k - 1].w == mode.w && shown[k - 1].h == mode.h)) {
                    c.br->SetColor(c.line); c.dc->FillRectangle(D2D1::RectF(r.left + 10, r.top - 0.5f, r.right - 10, r.top + 0.5f), c.br);
                }
                Text(c, std::to_wstring(shown[k].w) + L" × " + std::to_wstring(shown[k].h), D2D1::RectF(r.left + 10, r.top, r.right - 10, r.bottom), c.body, c.text);
            }
        };
        list.clickAt = [shown](D2D1_POINT_2F pt, D2D1_RECT_F rr) {
            int k = (int)((pt.y - rr.top - 4) / 34);
            if (k >= 0 && k < (int)shown.size()) { sys::SetResolution(shown[k]); Rebuild(); }
        };
        rg.rows.push_back(list);
    }
    rg.rows.push_back(Toggle(L"Mostrar todas as resoluções", [] { return g_allRes; }, [](bool on) { g_allRes = on; Rebuild(); }));
    p.groups.push_back(rg);

    float b = sys::Brightness();
    if (b >= 0) p.groups.push_back(G({ Slider(L"Brilho", 0, 1, [] { return std::max(0.f, sys::Brightness()); }, [](float v) { sys::SetBrightness(v); },
                                              std::wstring(1, (wchar_t)0xE706), std::wstring(1, (wchar_t)0xE706)) }));
    auto rates = sys::RefreshRates();
    if (rates.size() > 1) {
        std::vector<std::wstring> ol;
        int cr = sys::RefreshRate(), ci = 0;
        for (int k = 0; k < (int)rates.size(); k++) { ol.push_back(std::to_wstring(rates[k]) + Tr(L" Hertz")); if (rates[k] == cr) ci = k; }
        p.groups.push_back(G({ Popup(L"Taxa de atualização", ol, [ci] { return ci; }, [rates](int k) { sys::SetRefreshRate(rates[k]); }) }));
    }
    p.groups.push_back(G({ Link(L"Escala", [] { OpenUri(L"ms-settings:display"); }, 0, 0, [] { return Fmt(L"%d%%", (int)std::lround(sys::ScaleFactor() * 100)); }),
                           Uri(L"HDR", L"ms-settings:display", 0xE706, C_GRAY) }));
    p.groups.push_back(Plain(Buttons({ { L"Avançado…", [] { OpenUri(L"ms-settings:display-advanced"); } }, { L"Night Shift…", [] { OpenUri(L"ms-settings:nightlight"); } } })));
    return p;
}

// ================= Protetor de Tela
const wchar_t* SAVER_FILES[] = { L"", L"scrnsave.scr", L"Bubbles.scr", L"Ribbons.scr", L"Mystify.scr", L"PhotoScreensaver.scr", L"ssText3d.scr" };
const wchar_t* SAVER_NAMES[] = { L"Nenhum", L"Em Branco", L"Bolhas", L"Fitas", L"Mistificar", L"Fotos", L"Texto 3D" };

Page Protetor() {
    Page p;
    std::vector<std::wstring> names(std::begin(SAVER_NAMES), std::end(SAVER_NAMES));
    names.push_back(L"WacOS Apple Aerial");
    p.groups.push_back(G({
        Popup(L"Protetor de tela", names,
              [] {
                  wchar_t buf[MAX_PATH] = {}; DWORD cb = sizeof(buf);
                  RegGetValueW(HKEY_CURRENT_USER, L"Control Panel\\Desktop", L"SCRNSAVE.EXE", RRF_RT_REG_SZ, nullptr, buf, &cb);
                  std::wstring f = PathFindFileNameW(buf);
                  for (int i = 1; i < 7; i++) if (_wcsicmp(f.c_str(), SAVER_FILES[i]) == 0) return i;
                  if(_wcsicmp(f.c_str(),L"WacOSAerial.scr")==0)return 7;
                  return 0;
              },
              [](int i) {
                  wchar_t sysdir[MAX_PATH]; GetSystemDirectoryW(sysdir, MAX_PATH);
                  if(i==7){MessageBoxW(Window(),L"Choose an Apple Aerial in Wallpaper and select Live Wallpaper to activate it.",L"WacOS",MB_OK|MB_ICONINFORMATION);Rebuild();return;}
                  if (i == 0) { RegDeleteKeyValueW(HKEY_CURRENT_USER, L"Control Panel\\Desktop", L"SCRNSAVE.EXE"); SystemParametersInfoW(SPI_SETSCREENSAVEACTIVE, FALSE, nullptr, SPIF_UPDATEINIFILE | SPIF_SENDCHANGE); return; }
                  std::wstring path = std::wstring(sysdir) + L"\\" + SAVER_FILES[i];
                  RegSetKeyValueW(HKEY_CURRENT_USER, L"Control Panel\\Desktop", L"SCRNSAVE.EXE", REG_SZ, path.c_str(), (DWORD)((path.size() + 1) * 2));
                  SystemParametersInfoW(SPI_SETSCREENSAVEACTIVE, TRUE, nullptr, SPIF_UPDATEINIFILE | SPIF_SENDCHANGE);
              }),
        Popup(L"Iniciar o protetor de tela quando inativo", MinuteLabels(L"Após "),
              [] { UINT s = 0; SystemParametersInfoW(SPI_GETSCREENSAVETIMEOUT, 0, &s, 0); BOOL on = FALSE; SystemParametersInfoW(SPI_GETSCREENSAVEACTIVE, 0, &on, 0); return MinuteIndex(on ? (int)(s / 60) : 0); },
              [](int i) { if (MINUTES[i]) SystemParametersInfoW(SPI_SETSCREENSAVETIMEOUT, MINUTES[i] * 60, nullptr, SPIF_UPDATEINIFILE | SPIF_SENDCHANGE);
                          else SystemParametersInfoW(SPI_SETSCREENSAVEACTIVE, FALSE, nullptr, SPIF_UPDATEINIFILE | SPIF_SENDCHANGE); }),
    }));
    p.groups.push_back(Plain(Buttons({ { L"Pré-visualizar", [] {
        wchar_t buf[MAX_PATH] = {}; DWORD cb = sizeof(buf);
        if (RegGetValueW(HKEY_CURRENT_USER, L"Control Panel\\Desktop", L"SCRNSAVE.EXE", RRF_RT_REG_SZ, nullptr, buf, &cb) == ERROR_SUCCESS)
            ShellExecuteW(nullptr, L"open", buf, L"/s", nullptr, SW_SHOWNORMAL);
    } } })));
    return p;
}

// ================= Spotlight
std::wstring KwActionName(spotkw::Action a) {
    using A = spotkw::Action;
    switch (a) {
    case A::Kill: return TrPick(L"Encerrar processo", L"Kill process");
    case A::Google: return TrPick(L"Pesquisar no Google", L"Search Google");
    case A::Youtube: return TrPick(L"Pesquisar no YouTube", L"Search YouTube");
    case A::Wiki: return TrPick(L"Pesquisar na Wikipédia", L"Search Wikipedia");
    case A::Url: return TrPick(L"Pesquisar num site", L"Search a website");
    case A::Run: return TrPick(L"Executar (como Win+R)", L"Run (like Win+R)");
    case A::Siri: return TrPick(L"Perguntar à Siri", L"Ask Siri");
    case A::Apps: return TrPick(L"Só apps", L"Apps only");
    case A::Files: return TrPick(L"Só arquivos", L"Files only");
    case A::Settings: return TrPick(L"Só ajustes", L"Settings only");
    case A::Clipboard: return TrPick(L"Histórico da área de transferência", L"Clipboard history");
    }
    return L"";
}
std::vector<spotkw::Shortcut> KwRead() { return spotkw::Parse(Setting(spotkw::KEY, spotkw::DEFAULTS)); }
void KwSave(const std::vector<spotkw::Shortcut>& v) { SetSetting(spotkw::KEY, spotkw::Serialize(v)); Rebuild(); }
void KwAskUrl(const std::wstring& word, const std::wstring& current) {
    std::wstring pre = current.empty() ? L"https://www.example.com/search?q={q}" : current;
    AskText(std::wstring(TrPick(L"Site do atalho", L"Website for")) + L" “" + word + L"”",
            TrPick(L"Endereço da pesquisa. {q} vira o texto digitado no Spotlight.", L"Search address. {q} becomes the text typed in Spotlight."),
            L"OK", false, [word](const std::wstring& value) {
                std::wstring u = spotkw::Trim(value); if (u.empty()) return;
                auto list = KwRead();
                for (auto& k : list) if (k.word == word) { k.action = spotkw::Action::Url; k.arg = u; KwSave(list); return; }
            }, pre);
}
std::vector<Row> KwRows() {
    auto actions = spotkw::Actions();
    std::vector<std::wstring> opts; for (auto a : actions) opts.push_back(KwActionName(a));
    opts.push_back(TrPick(L"Remover atalho", L"Remove shortcut"));
    std::vector<Row> rows;
    for (auto k : KwRead()) {
        std::wstring word = k.word;
        Row r = Popup(word, opts,
            [word, actions] {
                auto list = KwRead();
                for (auto& x : list) if (x.word == word)
                    for (int i = 0; i < (int)actions.size(); i++) if (actions[i] == x.action) return i;
                return 0;
            },
            [word, actions](int i) {
                auto list = KwRead();
                auto it = std::find_if(list.begin(), list.end(), [&](const spotkw::Shortcut& x) { return x.word == word; });
                if (it == list.end()) return;
                if (i < 0 || i >= (int)actions.size()) { list.erase(it); KwSave(list); return; }
                auto a = actions[i];
                if (a == spotkw::Action::Url) { KwAskUrl(word, it->arg); return; }
                it->action = a; it->arg.clear(); KwSave(list);
            });
        if (k.action == spotkw::Action::Url) r.detail = k.arg;
        rows.push_back(std::move(r));
    }
    rows.push_back(Button(TrPick(L"Novo atalho", L"New shortcut"), TrPick(L"Adicionar…", L"Add…"), [] {
        AskText(TrPick(L"Nova palavra-chave", L"New keyword"),
                TrPick(L"Uma palavra curta, sem espaços. Depois escolha a ação dela na lista.", L"A short word with no spaces. Then choose its action in the list."),
                TrPick(L"Adicionar", L"Add"), false, [](const std::wstring& value) {
                    std::wstring word = spotkw::Lower(spotkw::Trim(value));
                    auto list = KwRead();
                    if (!spotkw::ValidWord(word) || std::any_of(list.begin(), list.end(), [&](const spotkw::Shortcut& x) { return x.word == word; })) { MessageBeep(MB_ICONWARNING); return; }
                    list.push_back({ word, spotkw::Action::Google, L"" }); KwSave(list);
                });
    }));
    rows.push_back(Button(TrPick(L"Atalhos padrão", L"Default shortcuts"), TrPick(L"Restaurar", L"Restore"), [] {
        SetSetting(spotkw::KEY, spotkw::DEFAULTS); Rebuild();
    }, L"kl, gg, yt, wiki, run, ai"));
    return rows;
}
Page Spotlight() {
    Page p;
    // issue #50: o atalho que abre o Spotlight (o Shell lê atalho_spotlight; Win+Espaço é o do Mac, Cmd+Espaço)
    Row atalho = Popup(L"Atalho do Spotlight", { L"Win+Espaço", L"Alt+Espaço", L"Ctrl+Espaço" },
                       [] { std::wstring v = Setting(L"atalho_spotlight", L"win"); return v == L"alt" ? 1 : v == L"ctrl" ? 2 : 0; },
                       [](int i) { SetSetting(L"atalho_spotlight", i == 1 ? L"alt" : i == 2 ? L"ctrl" : L"win"); });
    p.groups.push_back(G({ atalho }, L"Teclado", L"Com Alt+Espaço ou Ctrl+Espaço, o Win+Espaço volta a trocar o idioma do teclado no Windows."));
    p.groups.push_back(G(KwRows(), TrPick(L"Atalhos de Palavra-Chave", L"Keyword Shortcuts"),
                         TrPick(L"Digite a palavra no Spotlight e aperte Tab; depois digite o texto da ação.", L"Type the keyword in Spotlight and press Tab, then type the action text.")));
    p.groups.push_back(G({ Uri(L"Permissões de Pesquisa", L"ms-settings:search-permissions", 0xE721, C_GRAY),
                           Uri(L"Pesquisa no Windows (Indexação)", L"ms-settings:cortana-windowssearch", 0xE8B7, C_BLUE) },
                         L"Resultados da Pesquisa", L"O Spotlight usa o índice de pesquisa do Windows para achar arquivos."));
    return p;
}

// ================= Imagem de Fundo
const wchar_t* FIT_NAMES[] = { L"Centralizar", L"Lado a Lado", L"Esticar", L"Ajustar à Tela", L"Preencher Tela", L"Estender" };

static bool g_allPhotos;  // Imagem de Fundo: "Mostrar Todas"

void AddPhoto() {
    IFileOpenDialog* d = nullptr;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_ALL, IID_PPV_ARGS(&d)))) return;
    COMDLG_FILTERSPEC spec[] = { { Tr(L"Imagens"), L"*.jpg;*.jpeg;*.png;*.bmp" } };
    d->SetFileTypes(1, spec);
    if (SUCCEEDED(d->Show(Window()))) {
        IShellItem* it = nullptr;
        if (SUCCEEDED(d->GetResult(&it))) {
            PWSTR path = nullptr;
            if (SUCCEEDED(it->GetDisplayName(SIGDN_FILESYSPATH, &path))) { SetSetting(L"fundo_dinamico", L""); sys::SetWallpaper(path); CoTaskMemFree(path); }
            it->Release();
        }
    }
    d->Release();
    Rebuild();
}

static int LockClockFont() { return std::clamp(_wtoi(Setting(L"lock_clock_font", L"0").c_str()), 0, 5); }
static float LockClockWeight() { return std::clamp((float)_wtof(Setting(L"lock_clock_weight", L"0.62").c_str()), 0.f, 1.f); }
static int LockClockShow() {
    auto v = Setting(L"lock_clock_show", L"lock");
    return (v == L"never" || v == L"2") ? 2 : (v == L"both" || v == L"1") ? 1 : 0;
}
static void SyncLockClockIni(int font, float weight, int show) {
    wchar_t wbuf[32]; swprintf_s(wbuf, L"%.2f", std::clamp(weight, 0.f, 1.f));
    const wchar_t* sstr = show == 2 ? L"never" : show == 1 ? L"both" : L"lock";
    SetSetting(L"lock_clock_font", std::to_wstring(std::clamp(font, 0, 5)));
    SetSetting(L"lock_clock_weight", wbuf);
    SetSetting(L"lock_clock_show", sstr);
    CreateDirectoryW(L"C:\\ProgramData\\AuthUX", nullptr);
    FILE* f = nullptr;
    if (_wfopen_s(&f, L"C:\\ProgramData\\AuthUX\\clock.ini", L"wb") == 0 && f) {
        fprintf(f, "lock_clock_font=%d\r\nlock_clock_weight=%.2f\r\nlock_clock_show=%s\r\n",
                std::clamp(font, 0, 5), std::clamp(weight, 0.f, 1.f),
                show == 2 ? "never" : show == 1 ? "both" : "lock");
        fclose(f);
    }
}
static IDWriteTextLayout* MakeLockClockLayout(const std::wstring& s, int font, float weight, float size, float boxW) {
    if (!gfx::dw) return nullptr;
    static const wchar_t* const kPaths[] = {
        L"C:\\ProgramData\\AuthUX\\fonts\\ADTNumeric.ttc",
        L"F:\\AIHAM\\Downloads\\Fonts\\ADTNumeric.ttc"
    };
    const wchar_t* path = kPaths[1];
    for (auto* p : kPaths) if (GetFileAttributesW(p) != INVALID_FILE_ATTRIBUTES) { path = p; break; }
    static constexpr UINT32 kFaceIdx[6] = { 2u, 10u, 11u, 7u, 5u, 9u };
    const int fi = std::clamp(font, 0, 5);
    const float t = std::clamp(weight, 0.f, 1.f);
    std::vector<DWRITE_FONT_AXIS_VALUE> axes;
    switch (fi) {
    case 1:
        axes.push_back({ DWRITE_FONT_AXIS_TAG_WEIGHT, 100.f + t * 800.f });
        axes.push_back({ DWRITE_FONT_AXIS_TAG_WIDTH, 100.f });
        break;
    case 2:
        axes.push_back({ DWRITE_FONT_AXIS_TAG_WEIGHT, 200.f + t * 700.f });
        axes.push_back({ (DWRITE_FONT_AXIS_TAG)DWRITE_MAKE_OPENTYPE_TAG('G','R','A','D'), 400.f });
        break;
    case 3:
        axes.push_back({ DWRITE_FONT_AXIS_TAG_OPTICAL_SIZE, std::clamp(size, 12.f, 200.f) });
        axes.push_back({ DWRITE_FONT_AXIS_TAG_WEIGHT, 300.f + t * 600.f });
        axes.push_back({ DWRITE_FONT_AXIS_TAG_WIDTH, 100.f });
        axes.push_back({ (DWRITE_FONT_AXIS_TAG)DWRITE_MAKE_OPENTYPE_TAG('S','O','F','T'), 70.f });
        break;
    case 4:
        axes.push_back({ DWRITE_FONT_AXIS_TAG_WEIGHT, 300.f + t * 600.f });
        axes.push_back({ (DWRITE_FONT_AXIS_TAG)DWRITE_MAKE_OPENTYPE_TAG('G','R','A','D'), 0.f });
        axes.push_back({ (DWRITE_FONT_AXIS_TAG)DWRITE_MAKE_OPENTYPE_TAG('S','O','F','T'), 70.f });
        break;
    case 5:
        axes.push_back({ DWRITE_FONT_AXIS_TAG_WEIGHT, 150.f + t * 250.f });
        break;
    default:
        axes.push_back({ DWRITE_FONT_AXIS_TAG_WIDTH, 97.5f });
        axes.push_back({ DWRITE_FONT_AXIS_TAG_WEIGHT, 100.f + t * 800.f });
        axes.push_back({ (DWRITE_FONT_AXIS_TAG)DWRITE_MAKE_OPENTYPE_TAG('S','O','F','T'), 70.f });
        axes.push_back({ (DWRITE_FONT_AXIS_TAG)DWRITE_MAKE_OPENTYPE_TAG('G','R','A','D'), 400.f });
        break;
    }
    IDWriteFactory6* f6 = nullptr;
    IDWriteFontFile* file = nullptr;
    IDWriteFontFaceReference1* face = nullptr;
    IDWriteFontSetBuilder2* builder = nullptr;
    IDWriteFontSet* set = nullptr;
    IDWriteFontCollection2* fonts = nullptr;
    IDWriteTextFormat3* tf = nullptr;
    IDWriteTextLayout* layout = nullptr;
    std::wstring fam;
    if (SUCCEEDED(gfx::dw->QueryInterface(__uuidof(IDWriteFactory6), (void**)&f6)) &&
        SUCCEEDED(f6->CreateFontFileReference(path, nullptr, &file)) &&
        SUCCEEDED(f6->CreateFontFaceReference(file, kFaceIdx[fi], DWRITE_FONT_SIMULATIONS_NONE, axes.data(), (UINT32)axes.size(), &face)) &&
        SUCCEEDED(f6->CreateFontSetBuilder(&builder)) &&
        SUCCEEDED(builder->AddFontFaceReference(face)) &&
        SUCCEEDED(builder->CreateFontSet(&set)) &&
        SUCCEEDED(f6->CreateFontCollectionFromFontSet(set, DWRITE_FONT_FAMILY_MODEL_TYPOGRAPHIC, &fonts))) {
        IDWriteFontFamily* ff = nullptr;
        IDWriteLocalizedStrings* names = nullptr;
        if (SUCCEEDED(static_cast<IDWriteFontCollection*>(fonts)->GetFontFamily(0, &ff)) && SUCCEEDED(ff->GetFamilyNames(&names))) {
            UINT32 n = 0;
            if (SUCCEEDED(names->GetStringLength(0, &n))) {
                std::vector<wchar_t> v(n + 1);
                if (SUCCEEDED(names->GetString(0, v.data(), n + 1))) fam = v.data();
            }
        }
        if (names) names->Release();
        if (ff) ff->Release();
        if (!fam.empty() && SUCCEEDED(f6->CreateTextFormat(fam.c_str(), fonts, axes.data(), (UINT32)axes.size(), size, L"en-us", &tf))) {
            tf->SetAutomaticFontAxes(DWRITE_AUTOMATIC_FONT_AXES_NONE);
            tf->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
            tf->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            tf->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
            gfx::dw->CreateTextLayout(s.c_str(), (UINT32)s.size(), tf, boxW, size * 1.8f, &layout);
            if (layout) {
                DWRITE_TEXT_RANGE fullRange{ 0u, (UINT32)s.size() };
                IDWriteTypography* typo = nullptr;
                if (SUCCEEDED(gfx::dw->CreateTypography(&typo)) && typo) {
                    typo->AddFontFeature({ DWRITE_FONT_FEATURE_TAG_STYLISTIC_SET_3, 1u });
                    typo->AddFontFeature({ DWRITE_FONT_FEATURE_TAG_CONTEXTUAL_ALTERNATES, 1u });
                    layout->SetTypography(typo, fullRange);
                    typo->Release();
                }
                IDWriteTextLayout1* l1 = nullptr;
                if (SUCCEEDED(layout->QueryInterface(__uuidof(IDWriteTextLayout1), (void**)&l1)) && l1) {
                    l1->SetCharacterSpacing(0.f, -0.020f * size, 0.f, fullRange);
                    l1->Release();
                }
            }
        }
    }
    if (tf) tf->Release();
    if (fonts) fonts->Release();
    if (set) set->Release();
    if (builder) builder->Release();
    if (face) face->Release();
    if (file) file->Release();
    if (f6) f6->Release();
    return layout;
}

static void DrawLockClockSample(Ctx& c, D2D1_RECT_F r, const std::wstring& s, int font, float weight, float size, D2D1_COLOR_F col, bool shadow = false) {
    float rw = r.right - r.left, rh = r.bottom - r.top;
    // Cache the DirectWrite layout so scrolling Wallpaper never reloads ADTNumeric.ttc from disk every frame.
    struct CacheEntry { std::wstring s; int font = -1; int w100 = -1; int sz10 = -1; int bw = -1; IDWriteTextLayout* tl = nullptr; };
    static std::vector<CacheEntry> cache;
    int w100 = (int)std::lround(weight * 100.f), sz10 = (int)std::lround(size * 10.f), bw = (int)std::lround(rw);
    IDWriteTextLayout* tl = nullptr;
    for (auto& e : cache) {
        if (e.font == font && e.w100 == w100 && e.sz10 == sz10 && e.bw == bw && e.s == s) { tl = e.tl; break; }
    }
    if (!tl) {
        tl = MakeLockClockLayout(s, font, weight, size, rw);
        if (tl) {
            if (cache.size() >= 16) { if (cache.front().tl) cache.front().tl->Release(); cache.erase(cache.begin()); }
            cache.push_back({ s, font, w100, sz10, bw, tl });
        }
    }
    if (tl) {
        float y = r.top + (rh - size * 1.8f) * 0.5f;
        if (shadow) {
            c.br->SetColor(D2D1::ColorF(0, 0, 0, 0.25f));
            c.dc->DrawTextLayout(D2D1::Point2F(r.left, y + 1.2f), tl, c.br);
        }
        c.br->SetColor(col);
        c.dc->DrawTextLayout(D2D1::Point2F(r.left, y), tl, c.br);
    } else {
        Text(c, s, r, c.title, col);
    }
}

Page AparenciaRelogio() {
    Page p;
    std::wstring cur = sys::Wallpaper();
    Row prev; prev.kind = Kind::Custom; prev.height = 152;
    prev.draw = [cur](Ctx& c, D2D1_RECT_F rr) {
        D2D1_RECT_F box = D2D1::RectF(rr.left, rr.top + 4, rr.right, rr.bottom - 4);
        c.br->SetColor(c.dark ? D2D1::ColorF(1, 1, 1, 0.08f) : D2D1::ColorF(0, 0, 0, 0.06f));
        c.dc->FillRoundedRectangle(D2D1::RoundedRect(box, 12, 12), c.br);
        if (ID2D1Bitmap* b = BitmapFromFile(cur, 640)) {
            auto s2 = b->GetSize();
            float k = std::max((box.right - box.left) / s2.width, (box.bottom - box.top) / s2.height);
            float w = s2.width * k, h = s2.height * k, cx = (box.left + box.right) / 2, cy = (box.top + box.bottom) / 2;
            ID2D1Factory* f = nullptr; c.dc->GetFactory(&f);
            ID2D1RoundedRectangleGeometry* rg = nullptr; f->CreateRoundedRectangleGeometry(D2D1::RoundedRect(box, 12, 12), &rg);
            c.dc->PushLayer(D2D1::LayerParameters(D2D1::InfiniteRect(), rg), nullptr);
            c.dc->DrawBitmap(b, D2D1::RectF(cx - w / 2, cy - h / 2, cx + w / 2, cy + h / 2), 1, D2D1_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC);
            c.dc->PopLayer();
            rg->Release(); f->Release();
        }
        if (LockClockShow() != 2) {
            SYSTEMTIME st{}; GetLocalTime(&st);
            int hr = st.wHour % 12; if (hr == 0) hr = 12;
            wchar_t tbuf[16]; swprintf_s(tbuf, L"%d:%02d", hr, st.wMinute);
            DrawLockClockSample(c, D2D1::RectF(box.left, box.top + 16, box.right, box.top + 96),
                                tbuf, LockClockFont(), LockClockWeight(), 56.f, D2D1::ColorF(0.95f, 0.97f, 1.f, 0.86f), true);
        }
    };
    p.groups.push_back(Plain(prev));

    Row show = Popup(TrPick(L"Mostrar relógio grande", L"Show large clock"),
                     { TrPick(L"Na Tela Bloqueada", L"On Lock Screen"), TrPick(L"No Protetor de Tela e na Tela Bloqueada", L"On Screen Saver and Lock Screen"), TrPick(L"Nunca", L"Never") },
                     [] { return LockClockShow(); },
                     [](int i) { SyncLockClockIni(LockClockFont(), LockClockWeight(), i); Redraw(); });

    Row fonts; fonts.kind = Kind::Custom; fonts.height = 76;
    fonts.draw = [](Ctx& c, D2D1_RECT_F rr) {
        const float pad = 12.f, gap = 8.f;
        const float tw = (rr.right - rr.left - pad * 2 - gap * 5) / 6.f;
        const int sel = LockClockFont();
        const float wt = LockClockWeight();
        for (int i = 0; i < 6; ++i) {
            D2D1_RECT_F tr = D2D1::RectF(rr.left + pad + i * (tw + gap), rr.top + 10, rr.left + pad + i * (tw + gap) + tw, rr.bottom - 10);
            c.br->SetColor(c.dark ? D2D1::ColorF(1, 1, 1, i == sel ? 0.14f : 0.05f) : D2D1::ColorF(0, 0, 0, i == sel ? 0.07f : 0.03f));
            c.dc->FillRoundedRectangle(D2D1::RoundedRect(tr, 10, 10), c.br);
            if (i == sel) {
                c.br->SetColor(c.accent);
                c.dc->DrawRoundedRectangle(D2D1::RoundedRect(tr, 10, 10), c.br, 2.2f);
            }
            DrawLockClockSample(c, tr, L"12", i, wt, 28.f, c.text, false);
        }
    };
    fonts.clickAt = [](D2D1_POINT_2F pt, D2D1_RECT_F rr) {
        const float pad = 12.f, gap = 8.f;
        const float tw = (rr.right - rr.left - pad * 2 - gap * 5) / 6.f;
        for (int i = 0; i < 6; ++i) {
            float l = rr.left + pad + i * (tw + gap);
            if (pt.x >= l && pt.x < l + tw && pt.y >= rr.top + 8 && pt.y < rr.bottom - 8) {
                SyncLockClockIni(i, LockClockWeight(), LockClockShow());
                Redraw();
                return;
            }
        }
    };

    Row weight = Slider(TrPick(L"Peso", L"Weight"), 0.f, 1.f,
                        [] { return LockClockWeight(); },
                        [](float v) { SyncLockClockIni(LockClockFont(), v, LockClockShow()); Redraw(); });
    p.groups.push_back(G({ show, fonts, weight }));
    return p;
}

static void OpenClockPopover(D2D1_RECT_F anchor) {
    static bool s_dragWeight = false;
    Popover pop;
    pop.anchor = anchor;
    pop.w = 346.f;
    pop.h = 170.f;
    pop.draw = [](Ctx& c, D2D1_RECT_F r) {
        const float pad = 16.f;
        // Row 1: Show large clock + On Lock Screen popup
        D2D1_RECT_F row1 = D2D1::RectF(r.left + pad, r.top + 8.f, r.right - pad, r.top + 44.f);
        Text(c, TrPick(L"Mostrar relógio grande", L"Show large clock"), D2D1::RectF(row1.left, row1.top, row1.right - 140.f, row1.bottom), c.body, c.text);
        static const wchar_t* const kShowPt[3] = { L"Na Tela Bloqueada", L"No Protetor e Bloqueio", L"Nunca" };
        static const wchar_t* const kShowEn[3] = { L"On Lock Screen", L"On Screen Saver and Lock Screen", L"Never" };
        int sh = LockClockShow();
        std::wstring shLbl = TrPick(kShowPt[sh], kShowEn[sh]);
        c.body->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_TRAILING);
        Text(c, shLbl, D2D1::RectF(row1.left + 120.f, row1.top, row1.right - 24.f, row1.bottom), c.body, c.text);
        c.body->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
        PopupBadge(c, row1.right - 10.f, (row1.top + row1.bottom) * 0.5f);

        // Divider 1
        c.br->SetColor(c.line);
        c.dc->FillRectangle(D2D1::RectF(r.left + pad, r.top + 48.f, r.right - pad, r.top + 49.f), c.br);

        // Row 2: 6 live "12" font tiles (ADTNumeric.ttc)
        const float gap = 6.f;
        const float tw = (r.right - r.left - pad * 2.f - gap * 5.f) / 6.f;
        const int sel = LockClockFont();
        const float wt = LockClockWeight();
        for (int i = 0; i < 6; ++i) {
            float l = r.left + pad + i * (tw + gap);
            D2D1_RECT_F tr = D2D1::RectF(l, r.top + 58.f, l + tw, r.top + 112.f);
            if (i == sel) {
                c.br->SetColor(c.dark ? D2D1::ColorF(1, 1, 1, 0.08f) : D2D1::ColorF(0, 0, 0, 0.04f));
                c.dc->FillRoundedRectangle(D2D1::RoundedRect(tr, 8.f, 8.f), c.br);
                c.br->SetColor(c.accent);
                c.dc->DrawRoundedRectangle(D2D1::RoundedRect(tr, 8.f, 8.f), c.br, 2.2f);
            }
            DrawLockClockSample(c, tr, L"12", i, wt, 27.f, c.text, false);
        }

        // Divider 2
        c.br->SetColor(c.line);
        c.dc->FillRectangle(D2D1::RectF(r.left + pad, r.top + 121.f, r.right - pad, r.top + 122.f), c.br);

        // Row 3: Weight label + smooth accent slider
        D2D1_RECT_F row3 = D2D1::RectF(r.left + pad, r.top + 126.f, r.right - pad, r.bottom - 6.f);
        Text(c, TrPick(L"Peso", L"Weight"), D2D1::RectF(row3.left, row3.top, row3.left + 84.f, row3.bottom), c.body, c.text);
        float tx0 = row3.left + 118.f, tx1 = row3.right - 6.f, ty = (row3.top + row3.bottom) * 0.5f;
        float knobX = tx0 + wt * (tx1 - tx0);
        c.br->SetColor(c.dark ? D2D1::ColorF(1, 1, 1, 0.18f) : D2D1::ColorF(0, 0, 0, 0.14f));
        c.dc->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(tx0, ty - 2.5f, tx1, ty + 2.5f), 2.5f, 2.5f), c.br);
        c.br->SetColor(c.accent);
        c.dc->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(tx0, ty - 2.5f, knobX, ty + 2.5f), 2.5f, 2.5f), c.br);
        c.br->SetColor(D2D1::ColorF(0, 0, 0, 0.22f));
        c.dc->FillEllipse(D2D1::Ellipse({ knobX, ty + 1.f }, 8.5f, 8.5f), c.br);
        c.br->SetColor(D2D1::ColorF(1, 1, 1, 1));
        c.dc->FillEllipse(D2D1::Ellipse({ knobX, ty }, 8.f, 8.f), c.br);
    };
    pop.input = [](D2D1_POINT_2F pt, D2D1_RECT_F r, bool drag) -> bool {
        const float pad = 16.f;
        float tx0 = r.left + pad + 118.f, tx1 = r.right - pad - 6.f;
        if (drag) {
            if (!s_dragWeight) return true;
            float v = std::clamp((pt.x - tx0) / std::max(1.f, tx1 - tx0), 0.f, 1.f);
            SyncLockClockIni(LockClockFont(), v, LockClockShow());
            Redraw();
            return true;
        }
        s_dragWeight = false;
        // Row 1 popup
        if (pt.y >= r.top + 6.f && pt.y <= r.top + 46.f && pt.x >= r.left + 120.f) {
            int k = Menu(D2D1::RectF(r.right - 220.f, r.top + 10.f, r.right - pad, r.top + 44.f),
                         { TrPick(L"Na Tela Bloqueada", L"On Lock Screen"),
                           TrPick(L"No Protetor de Tela e na Tela Bloqueada", L"On Screen Saver and Lock Screen"),
                           TrPick(L"Nunca", L"Never") },
                         LockClockShow());
            if (k >= 0) { SyncLockClockIni(LockClockFont(), LockClockWeight(), k); Redraw(); }
            return true;
        }
        // Row 2 font tiles
        if (pt.y >= r.top + 54.f && pt.y <= r.top + 116.f) {
            const float gap = 6.f;
            const float tw = (r.right - r.left - pad * 2.f - gap * 5.f) / 6.f;
            for (int i = 0; i < 6; ++i) {
                float l = r.left + pad + i * (tw + gap);
                if (pt.x >= l && pt.x <= l + tw) {
                    SyncLockClockIni(i, LockClockWeight(), LockClockShow());
                    Redraw();
                    return true;
                }
            }
            return true;
        }
        // Row 3 weight slider
        if (pt.y >= r.top + 122.f && pt.y <= r.bottom && pt.x >= tx0 - 12.f && pt.x <= tx1 + 12.f) {
            s_dragWeight = true;
            float v = std::clamp((pt.x - tx0) / std::max(1.f, tx1 - tx0), 0.f, 1.f);
            SyncLockClockIni(LockClockFont(), v, LockClockShow());
            Redraw();
            return true;
        }
        return true;
    };
    OpenPopover(std::move(pop));
}

Page Fundo() {
    Page p;
    std::wstring cur = sys::Wallpaper();
    // Tahoe Wallpaper header: preview thumbnail with live clock on left, 2-row info/toggle card + 2 rounded-rect buttons on right, bottom divider.
    Row head; head.kind = Kind::Custom; head.height = 136;
    auto layout = [](D2D1_RECT_F rr, D2D1_RECT_F& t, D2D1_RECT_F& box, D2D1_RECT_F& b1, D2D1_RECT_F& b2) {
        t = D2D1::RectF(rr.left, rr.top + 6, rr.left + 190, rr.top + 6 + 114);
        box = D2D1::RectF(t.right + 16, rr.top + 6, rr.right, rr.top + 6 + 74);
        float bw = std::min(152.f, (box.right - box.left - 10) / 2);
        b2 = D2D1::RectF(box.right - bw, box.bottom + 12, box.right, box.bottom + 38);
        b1 = D2D1::RectF(b2.left - 10 - bw, box.bottom + 12, b2.left - 10, box.bottom + 38);
    };
    head.draw = [cur, layout](Ctx& c, D2D1_RECT_F rr) {
        D2D1_RECT_F t, box, b1, b2; layout(rr, t, box, b1, b2);
        c.br->SetColor(c.dark ? D2D1::ColorF(1, 1, 1, 0.08f) : D2D1::ColorF(0, 0, 0, 0.06f));
        c.dc->FillRoundedRectangle(D2D1::RoundedRect(t, 8, 8), c.br);
        if (ID2D1Bitmap* b = BitmapFromFile(cur, 400)) {
            auto s2 = b->GetSize();
            float k = std::max((t.right - t.left) / s2.width, (t.bottom - t.top) / s2.height);
            float w = s2.width * k, h = s2.height * k, cx = (t.left + t.right) / 2, cy = (t.top + t.bottom) / 2;
            ID2D1BitmapBrush* bb = nullptr;
            if (SUCCEEDED(c.dc->CreateBitmapBrush(b, D2D1::BitmapBrushProperties(D2D1_EXTEND_MODE_CLAMP, D2D1_EXTEND_MODE_CLAMP, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR), &bb))) {
                bb->SetTransform(D2D1::Matrix3x2F::Scale(k, k) * D2D1::Matrix3x2F::Translation(cx - w / 2, cy - h / 2));
                c.dc->FillRoundedRectangle(D2D1::RoundedRect(t, 8, 8), bb);
                bb->Release();
            }
            if (LockClockShow() != 2) {
                SYSTEMTIME st{}; GetLocalTime(&st);
                int hr = st.wHour % 12; if (hr == 0) hr = 12;
                wchar_t tbuf[16]; swprintf_s(tbuf, L"%d:%02d", hr, st.wMinute);
                DrawLockClockSample(c, D2D1::RectF(t.left, t.top + 8, t.right, t.top + 54),
                                    tbuf, LockClockFont(), LockClockWeight(), 27.f, D2D1::ColorF(0.95f, 0.97f, 1.f, 0.88f), true);
            }
            float mcx = (t.left + t.right) * 0.5f;
            c.br->SetColor(D2D1::ColorF(1, 1, 1, 0.72f));
            c.dc->FillEllipse(D2D1::Ellipse({ mcx, t.bottom - 18.f }, 4.5f, 4.5f), c.br);
            c.dc->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(mcx - 16.f, t.bottom - 10.f, mcx + 16.f, t.bottom - 7.f), 1.5f, 1.5f), c.br);
        }
        // 2-row grouped card: Wallpaper Name + Fit (row 1), Show on all Spaces toggle (row 2)
        c.br->SetColor(c.group);
        c.dc->FillRoundedRectangle(D2D1::RoundedRect(box, 10, 10), c.br);
        float midY = box.top + 37.f;
        D2D1_RECT_F r1 = D2D1::RectF(box.left, box.top, box.right, midY);
        D2D1_RECT_F r2 = D2D1::RectF(box.left, midY, box.right, box.bottom);
        std::wstring n = PathFindFileNameW(cur.c_str());
        size_t dot = n.rfind(L'.'); if (dot != std::wstring::npos) n = n.substr(0, dot);
        std::wstring fit = FIT_NAMES[std::clamp(sys::WallpaperFit(), 0, 5)];
        float fw = 0;
        IDWriteTextLayout* tl = nullptr;
        if (SUCCEEDED(gfx::dw->CreateTextLayout(fit.c_str(), (UINT32)fit.size(), c.body, 400, 30, &tl))) { DWRITE_TEXT_METRICS m{}; tl->GetMetrics(&m); fw = m.width; tl->Release(); }
        Text(c, n.empty() ? L"Imagem de fundo" : n, D2D1::RectF(r1.left + 12, r1.top, r1.right - fw - 50, r1.bottom), c.body, c.text);
        Text(c, fit, D2D1::RectF(r1.right - 38 - fw, r1.top, r1.right - 30, r1.bottom), c.body, c.text);
        PopupBadge(c, r1.right - 18, (r1.top + r1.bottom) * 0.5f);
        // Divider between row 1 and row 2
        c.br->SetColor(c.line);
        c.dc->FillRectangle(D2D1::RectF(box.left + 12, midY, box.right - 12, midY + 1.f), c.br);
        // Row 2: Show on all Spaces toggle
        Text(c, TrPick(L"Mostrar em todos os Spaces", L"Show on all Spaces"), D2D1::RectF(r2.left + 12, r2.top, r2.right - 56, r2.bottom), c.body, c.text);
        bool allSp = Setting(L"wallpaper_all_spaces", L"0") == L"1";
        D2D1_RECT_F sw = D2D1::RectF(r2.right - 46, (r2.top + r2.bottom) * 0.5f - 10.f, r2.right - 12, (r2.top + r2.bottom) * 0.5f + 10.f);
        c.br->SetColor(allSp ? c.accent : (c.dark ? D2D1::ColorF(1, 1, 1, 0.18f) : D2D1::ColorF(0, 0, 0, 0.16f)));
        c.dc->FillRoundedRectangle(D2D1::RoundedRect(sw, 10.f, 10.f), c.br);
        float kx = allSp ? sw.right - 10.f : sw.left + 10.f;
        c.br->SetColor(D2D1::ColorF(1, 1, 1, 1));
        c.dc->FillEllipse(D2D1::Ellipse({ kx, (sw.top + sw.bottom) * 0.5f }, 8.f, 8.f), c.br);

        // Two Tahoe rounded-rectangle buttons
        RectButtonFace(c, b1, L"Protetor de Tela…");
        RectButtonFace(c, b2, TrPick(L"Aparência do Relógio…", L"Clock Appearance…"));

        // Clean horizontal divider separating header from Wallpaper sections
        c.br->SetColor(c.line);
        c.dc->FillRectangle(D2D1::RectF(rr.left, rr.bottom - 2.f, rr.right, rr.bottom - 1.f), c.br);
    };
    head.clickAt = [layout](D2D1_POINT_2F pt, D2D1_RECT_F rr) {
        D2D1_RECT_F t, box, b1, b2; layout(rr, t, box, b1, b2);
        auto in = [&](D2D1_RECT_F r) { return pt.x >= r.left && pt.x < r.right && pt.y >= r.top && pt.y < r.bottom; };
        float midY = box.top + 37.f;
        if (in(D2D1::RectF(box.left, box.top, box.right, midY))) {
            int k = Menu(D2D1::RectF(box.right - 160, box.top, box.right, midY), std::vector<std::wstring>(std::begin(FIT_NAMES), std::end(FIT_NAMES)), sys::WallpaperFit());
            if (k >= 0) { sys::SetWallpaperFit(k); Rebuild(); }
        } else if (in(D2D1::RectF(box.left, midY, box.right, box.bottom))) {
            bool allSp = Setting(L"wallpaper_all_spaces", L"0") == L"1";
            SetSetting(L"wallpaper_all_spaces", allSp ? L"0" : L"1");
            if (!allSp) sys::SetWallpaper(sys::Wallpaper());
            Redraw();
        } else if (in(b1)) Push(L"Protetor de Tela", Protetor);
        else if (in(b2)) OpenClockPopover(b2);
    };
    p.groups.push_back(Plain(head));
    // seções como no Ajustes do macOS 26: Papéis de Parede Dinâmicos (um por versão do sistema, do mais novo
    // ao mais antigo; "Mostrar Todas" abre todos), Suas Fotos (com "Adicionar Foto…" primeiro), os Aerials por
    // categoria (Paisagem, Cidades, Debaixo d'Água, Terra) e Mac. Os do sistema ficam em
    // Pictures\Wallpapers macOS\<versão> e os Aerials em Pictures\Wallpapers macOS\Aerials\<categoria>.
    struct Item { std::wstring path, label, dark, asset; };
    struct Sec { std::wstring title; std::vector<Item> items; };
    static std::vector<Sec> secs;
    static DWORD at = 0;
    if (secs.empty() || GetTickCount() - at > 30000) {
        secs.clear();
        at = GetTickCount();
        // na pasta Pictures do perfil (fora do OneDrive: são ~2 GB que não precisam ir para a nuvem); se não
        // existir, na pasta Imagens do Windows
        std::wstring macDir;
        wchar_t prof[MAX_PATH];
        if (GetEnvironmentVariableW(L"USERPROFILE", prof, MAX_PATH)) {
            std::wstring d = std::wstring(prof) + L"\\Pictures\\Wallpapers macOS";
            if (GetFileAttributesW(d.c_str()) != INVALID_FILE_ATTRIBUTES) macDir = d;
        }
        PWSTR pics = nullptr;
        if (macDir.empty() && SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Pictures, 0, nullptr, &pics))) { macDir = std::wstring(pics) + L"\\Wallpapers macOS"; CoTaskMemFree(pics); }
        auto list = [](const std::wstring& dir) {
            std::vector<std::wstring> files;
            WIN32_FIND_DATAW fd;
            HANDLE h = FindFirstFileW((dir + L"\\*").c_str(), &fd);
            if (h != INVALID_HANDLE_VALUE) {
                do {
                    if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
                    std::wstring ext = PathFindExtensionW(fd.cFileName);
                    for (auto& ch : ext) ch = towlower(ch);
                    if (ext == L".jpg" || ext == L".jpeg" || ext == L".png") files.push_back(dir + L"\\" + fd.cFileName);
                } while (FindNextFileW(h, &fd));
                FindClose(h);
            }
            std::sort(files.begin(), files.end());
            return files;
        };
        auto stem = [](const std::wstring& f) {
            std::wstring n = PathFindFileNameW(f.c_str());
            size_t dot = n.rfind(L'.');
            return dot == std::wstring::npos ? n : n.substr(0, dot);
        };
        auto variant = [stem](const std::wstring& path, std::wstring& base, bool& dark) {
            std::wstring n = stem(path), low = n;
            for (auto& ch : low) ch = towlower(ch);
            for (auto& td : { std::pair<const wchar_t*, bool>{ L"dark", true }, { L"light", false }, { L"white", false } }) {
                size_t pos = low.find(td.first);
                if (pos == std::wstring::npos) continue;
                std::wstring b = low.substr(0, pos) + low.substr(pos + wcslen(td.first));
                base.clear();
                for (wchar_t ch : b) if (iswalnum(ch)) base += ch;
                dark = td.second;
                return !base.empty();
            }
            return false;
        };
        auto pairUp = [stem, variant](std::vector<Item> in) {
            std::vector<Item> out;
            std::vector<bool> used(in.size(), false);
            for (size_t i = 0; i < in.size(); i++) {
                if (used[i] || (!in[i].path.empty() && in[i].path[0] == L'*')) continue;
                Item item = in[i];
                std::wstring base; bool isDark = false;
                if (variant(in[i].path, base, isDark)) {
                    for (size_t j = 0; j < in.size(); j++) {
                        if (j == i || used[j]) continue;
                        std::wstring b2; bool d2 = false;
                        if (!variant(in[j].path, b2, d2) || b2 != base || d2 == isDark) continue;
                        used[j] = true;
                        const Item& light = isDark ? in[j] : in[i];
                        const Item& dark = isDark ? in[i] : in[j];
                        item.path = light.path; item.dark = dark.path;
                        std::wstring lab = stem(light.path), ll = lab;
                        for (auto& ch : ll) ch = towlower(ch);
                        for (auto* tok : { L"light", L"white" }) {
                            size_t pos = ll.find(tok);
                            if (pos != std::wstring::npos) {
                                lab.erase(pos, wcslen(tok));
                                while (!lab.empty() && !iswalnum(lab.front())) lab.erase(lab.begin());
                                while (!lab.empty() && !iswalnum(lab.back())) lab.pop_back();
                                break;
                            }
                        }
                        if (!lab.empty()) item.label = lab;
                        break;
                    }
                }
                used[i] = true; out.push_back(std::move(item));
            }
            for (size_t i = 0; i < in.size(); i++) if (!used[i] && !in[i].path.empty() && in[i].path[0] == L'*') out.insert(out.begin(), in[i]);
            return out;
        };
        // dinâmicos: o primeiro de cada versão vem antes (a fileira fechada mostra Tahoe, Sequoia, Sonoma…)
        static const wchar_t* VERS[] = { L"Tahoe", L"macOS 27", L"Sequoia", L"Sonoma", L"Ventura", L"Monterey", L"Big Sur", L"Catalina", L"Mojave",
                                         L"High Sierra", L"Sierra", L"El Capitan", L"Yosemite", L"Mavericks", L"Mountain Lion", L"Lion",
                                         L"Snow Leopard", L"Leopard", L"Tiger", L"Panther", L"Jaguar", L"Cheetah" };
        Sec dyn{ L"Papéis de Parede Dinâmicos", {} };
        std::vector<Item> rest;
        for (auto* v : VERS) {
            auto files = list(macDir + L"\\" + v);
            for (size_t k = 0; k < files.size(); k++) (k == 0 ? dyn.items : rest).push_back({ files[k], k == 0 ? std::wstring(v) : stem(files[k]) });
        }
        for (auto& f : list(macDir + L"\\Dynamic")) {
            auto name = stem(f);
            if (std::none_of(dyn.items.begin(), dyn.items.end(), [&](const Item& i){ return !_wcsicmp(i.label.c_str(), name.c_str()); }))
                dyn.items.push_back({ f, name });
        }
        dyn.items.insert(dyn.items.end(), rest.begin(), rest.end());
        if (!dyn.items.empty()) secs.push_back(dyn);
        // suas fotos: as outras pastas de papel de parede (sem as do macOS); "Adicionar Foto…" é o primeiro quadro
        Sec mine{ L"Suas Fotos", { { L"*adicionar*", L"Adicionar Foto…" } } };
        for (auto& f : sys::WallpaperChoices())
            if (macDir.empty() || _wcsnicmp(f.c_str(), macDir.c_str(), macDir.size())) mine.items.push_back({ f, stem(f) });
        mine.items = pairUp(std::move(mine.items));
        secs.push_back(mine);
        const wchar_t* cats[]={L"Landscape",L"Cityscape",L"Underwater",L"Earth",L"Mac"};
        std::map<std::wstring,Sec> aerial;
        for(auto* cat:cats)aerial.emplace(cat,Sec{cat,{}});
        FILE* catalog=nullptr;
        if(!macDir.empty()&&_wfopen_s(&catalog,(macDir+L"\\Catalog\\gallery-v2.tsv").c_str(),L"rt, ccs=UTF-8")==0&&catalog){
            wchar_t line[1024];
            while(fgetws(line,1024,catalog)){
                std::wstring row(line);
                if(!row.empty()&&row[0]==0xFEFF)row.erase(0,1);
                auto t=row.find(L'\t'),u=t==std::wstring::npos?t:row.find(L'\t',t+1);
                if(t!=36||u==std::wstring::npos)continue;
                auto id=row.substr(0,t),cat=row.substr(t+1,u-t-1),label=row.substr(u+1);
                if(id.size()!=36||id[8]!=L'-'||id[13]!=L'-'||id[18]!=L'-'||id[23]!=L'-')continue;
                bool hexOk=true;for(size_t hi=0;hi<36&&hexOk;++hi)if(hi!=8&&hi!=13&&hi!=18&&hi!=23)hexOk=iswxdigit(id[hi])!=0;
                if(!hexOk)continue;
                while(!label.empty()&&(label.back()==L'\n'||label.back()==L'\r'))label.pop_back();
                auto it=aerial.find(cat);if(it==aerial.end()||label.empty())continue;
                auto preview=macDir+L"\\Catalog\\thumbnails\\"+id+L".png";
                if(GetFileAttributesW(preview.c_str())!=INVALID_FILE_ATTRIBUTES)it->second.items.push_back({preview,label,L"",id});
            }fclose(catalog);
        }
        // Retain user-imported local wallpapers in their original category.
        const wchar_t* dirs[]={L"Paisagem",L"Cidades",L"Debaixo d'Agua",L"Terra",L"Mac"};
        std::map<std::wstring, std::vector<std::wstring>> catThumbs;
        for(size_t k=0;k<5;++k){
            auto& sec=aerial[cats[k]];
            auto path=k==4?macDir+L"\\Mac":macDir+L"\\Aerials\\"+dirs[k];
            for(auto& f:list(path)){
                auto name=stem(f);
                if(std::none_of(sec.items.begin(),sec.items.end(),[&](const Item& i){return !_wcsicmp(i.label.c_str(),name.c_str());}))sec.items.push_back({f,name});
            }
            if(!sec.items.empty()){
                for (size_t ti = 0; ti < std::min<size_t>(4, sec.items.size()); ++ti) catThumbs[cats[k]].push_back(sec.items[ti].path);
                secs.push_back(std::move(sec));
            }
        }
        // Shuffle Aerials (2x2 collage previews + shuffle icon, matching macOS)
        {
            auto join4 = [](const std::vector<std::wstring>& v) -> std::wstring {
                if (v.empty()) return L"";
                std::wstring out = L"*shuffle*|";
                for (size_t i = 0; i < 4; ++i) { if (i) out += L"|"; out += v[i % v.size()]; }
                return out;
            };
            Sec shuf{ L"Shuffle Aerials", {} };
            std::vector<std::wstring> all4;
            for (auto* c : { L"Landscape", L"Cityscape", L"Underwater", L"Earth" })
                if (!catThumbs[c].empty()) all4.push_back(catThumbs[c][0]);
            if (!all4.empty()) shuf.items.push_back({ join4(all4), L"Shuffle All" });
            if (!catThumbs[L"Landscape"].empty()) shuf.items.push_back({ join4(catThumbs[L"Landscape"]), L"Shuffle Landscape" });
            if (!catThumbs[L"Cityscape"].empty()) shuf.items.push_back({ join4(catThumbs[L"Cityscape"]), L"Shuffle Cityscape" });
            if (!catThumbs[L"Underwater"].empty()) shuf.items.push_back({ join4(catThumbs[L"Underwater"]), L"Shuffle Underwater" });
            if (!catThumbs[L"Earth"].empty()) shuf.items.push_back({ join4(catThumbs[L"Earth"]), L"Shuffle Earth" });
            if (!shuf.items.empty()) secs.push_back(std::move(shuf));
        }
        // Pictures (after Shuffle Aerials, before Colors, matching macOS)
        {
            Sec pics{ L"Pictures", {} };
            for (auto& f : list(macDir + L"\\Pictures")) pics.items.push_back({ f, stem(f) });
            if (!pics.items.empty()) secs.push_back(std::move(pics));
        }
    }
    static std::set<std::wstring> openSecs;  // seções abertas ("Mostrar Todas")
    const float TW = 104, TH = 64, LABEL = 20, GAP = 12, HEAD = 30;
    for (size_t si = 0; si < secs.size(); si++) {
        std::wstring title = secs[si].title;
        auto items=std::make_shared<const std::vector<Item>>(secs[si].items);
        int perRow = 4;
        bool open = openSecs.count(title) > 0;
        size_t count = open ? items->size() : std::min<size_t>(items->size(), perRow*2);
        Row grid; grid.kind = Kind::Custom;
        grid.height = HEAD + ((float)((count + perRow - 1) / perRow)) * (TH + LABEL + GAP) + 10;
        grid.draw = [cur, TW, TH, LABEL, GAP, HEAD, count, title, items, open](Ctx& c, D2D1_RECT_F rr) {
            Text(c, title, D2D1::RectF(rr.left + 2, rr.top, rr.right - 160, rr.top + 24), c.bold, c.text);
            if (items->size() > 8) {
                c.body->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_TRAILING);
                Text(c, open ? std::wstring(L"Show Less") : L"Show All", D2D1::RectF(rr.right - 200, rr.top, rr.right, rr.top + 24), c.body, c.text2);
                c.body->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
            }
            rr.top += HEAD;
            int perRow = 4;
            float tw = (rr.right - rr.left - (perRow - 1) * GAP) / perRow, th = TH;
            for (size_t i = 0; i < count; i++) {
                float x = rr.left + (i % perRow) * (tw + GAP), y = rr.top + (i / perRow) * (th + LABEL + GAP);
                if (y + th + LABEL < 0 || y > 1100) continue;
                D2D1_RECT_F t = D2D1::RectF(x, y, x + tw, y + th);
                c.br->SetColor(c.dark ? D2D1::ColorF(1, 1, 1, 0.06f) : D2D1::ColorF(0, 0, 0, 0.05f));
                c.dc->FillRoundedRectangle(D2D1::RoundedRect(t, 6, 6), c.br);
                const Item& it = (*items)[i];
                if (it.path == L"*adicionar*") {  // quadro "Adicionar Foto…": foto com um + no meio
                    float cx = (t.left + t.right) / 2, cy = (t.top + t.bottom) / 2;
                    c.br->SetColor(c.text2);
                    c.dc->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx - 13, cy - 10, cx + 11, cy + 8), 3, 3), c.br, 1.5f);
                    c.dc->FillEllipse(D2D1::Ellipse({ cx + 11, cy + 8 }, 7, 7), c.br);
                    c.br->SetColor(c.dark ? D2D1::ColorF(0.2f, 0.2f, 0.21f, 1) : D2D1::ColorF(1, 1, 1, 1));
                    c.dc->FillRectangle(D2D1::RectF(cx + 10.2f, cy + 4.5f, cx + 11.8f, cy + 11.5f), c.br);
                    c.dc->FillRectangle(D2D1::RectF(cx + 7.5f, cy + 7.2f, cx + 14.5f, cy + 8.8f), c.br);
                    Text(c, it.label, D2D1::RectF(t.left, t.bottom + 3, t.right, t.bottom + LABEL), c.noteCenter, c.text);
                    continue;
                }
                if (it.path.rfind(L"*shuffle*|", 0) == 0) {
                    // 2x2 collage of 4 category thumbnails + centered white circular shuffle icon
                    std::vector<std::wstring> parts;
                    size_t pos = 10;
                    while (pos < it.path.size()) {
                        size_t sep = it.path.find(L'|', pos);
                        parts.push_back(sep == std::wstring::npos ? it.path.substr(pos) : it.path.substr(pos, sep - pos));
                        if (sep == std::wstring::npos) break;
                        pos = sep + 1;
                    }
                    float hw = tw * 0.5f, hh = th * 0.5f;
                    for (size_t q = 0; q < std::min<size_t>(4, parts.size()); ++q) {
                        if (ID2D1Bitmap* b = BitmapFromFile(parts[q], 160)) {
                            D2D1_RECT_F qr = D2D1::RectF(t.left + (q % 2) * hw, t.top + (q / 2) * hh, t.left + (q % 2 + 1) * hw, t.top + (q / 2 + 1) * hh);
                            c.dc->DrawBitmap(b, qr, 1, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
                        }
                    }
                    float cx = (t.left + t.right) * 0.5f, cy = (t.top + t.bottom) * 0.5f, r = 13.f;
                    c.br->SetColor(D2D1::ColorF(0, 0, 0, 0.35f));
                    c.dc->FillEllipse(D2D1::Ellipse({ cx, cy }, r + 3.f, r + 3.f), c.br);
                    c.br->SetColor(D2D1::ColorF(1, 1, 1, 0.95f));
                    c.dc->DrawEllipse(D2D1::Ellipse({ cx, cy }, r, r), c.br, 2.2f);
                    // Two opposing arrowheads on the shuffle ring
                    c.dc->DrawLine({ cx + r - 3.5f, cy - 3.5f }, { cx + r, cy }, c.br, 2.f);
                    c.dc->DrawLine({ cx + r + 3.5f, cy - 3.5f }, { cx + r, cy }, c.br, 2.f);
                    c.dc->DrawLine({ cx - r - 3.5f, cy + 3.5f }, { cx - r, cy }, c.br, 2.f);
                    c.dc->DrawLine({ cx - r + 3.5f, cy + 3.5f }, { cx - r, cy }, c.br, 2.f);
                    Text(c, it.label, D2D1::RectF(t.left, t.bottom + 3, t.right, t.bottom + LABEL), c.noteCenter, c.text);
                    continue;
                }
                if (ID2D1Bitmap* b = BitmapFromFile(it.path, 256)) {
                    c.dc->DrawBitmap(b, t, 1, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
                }
                if (_wcsicmp(it.path.c_str(), cur.c_str()) == 0 || (!it.dark.empty() && _wcsicmp(it.dark.c_str(), cur.c_str()) == 0)) {
                    c.br->SetColor(c.accent);
                    c.dc->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(t.left - 2.5f, t.top - 2.5f, t.right + 2.5f, t.bottom + 2.5f), 8, 8), c.br, 2.5f);
                }
                if (!it.dark.empty()) {
                    float bx = t.left + 12, by = t.bottom - 12;
                    c.br->SetColor(D2D1::ColorF(0, 0, 0, 0.45f));
                    c.dc->FillEllipse(D2D1::Ellipse({ bx, by }, 8, 8), c.br);
                    c.br->SetColor(D2D1::ColorF(1, 1, 1, 0.95f));
                    c.dc->DrawEllipse(D2D1::Ellipse({ bx, by }, 5.5f, 5.5f), c.br, 1.2f);
                    c.dc->FillRectangle(D2D1::RectF(bx - 5.5f, by - 5.5f, bx, by + 5.5f), c.br);
                }
                Text(c, it.label, D2D1::RectF(t.left, t.bottom + 3, t.right, t.bottom + LABEL), c.noteCenter, c.text);
            }
        };
        grid.clickAt = [TW, TH, LABEL, GAP, HEAD, count, title, items](D2D1_POINT_2F pt, D2D1_RECT_F rr) {
            if (pt.y < rr.top + HEAD) {
                if (pt.x > rr.right - 200 && items->size() > 8) { if (openSecs.count(title)) openSecs.erase(title); else openSecs.insert(title); Rebuild(); }
                return;
            }
            rr.top += HEAD;
            int perRow = 4;
            float tw = (rr.right - rr.left - (perRow - 1) * GAP) / perRow, th = TH;
            int col = (int)((pt.x - rr.left) / (tw + GAP)), row = (int)((pt.y - rr.top) / (th + LABEL + GAP));
            size_t i = (size_t)row * perRow + col;
            if (pt.x<rr.left||pt.y<rr.top||col<0||col>=perRow||i>=count)return;
            if ((*items)[i].path == L"*adicionar*") { AddPhoto(); return; }
            const Item& it = (*items)[i];
            if (!it.asset.empty()) {
                bool validId=it.asset.size()==36&&it.asset[8]==L'-'&&it.asset[13]==L'-'&&it.asset[18]==L'-'&&it.asset[23]==L'-';
                for(size_t hi=0;hi<36&&validId;++hi)if(hi!=8&&hi!=13&&hi!=18&&hi!=23)validId=iswxdigit(it.asset[hi])!=0;
                if(!validId){MessageBoxW(Window(),L"This wallpaper entry has an invalid Apple Aerial asset ID.",L"WacOS",MB_OK|MB_ICONWARNING);return;}
                int k = Menu(D2D1::RectF(pt.x, pt.y, pt.x + 180.f, pt.y + 22.f),
                    {L"Still wallpaper", L"Live wallpaper", L"Download only"}, -1);
                if (k < 0 || k > 2) return;
                wchar_t user[MAX_PATH]{}, sysdir[MAX_PATH]{};
                if (!GetEnvironmentVariableW(L"USERPROFILE", user, MAX_PATH) || !GetSystemDirectoryW(sysdir, MAX_PATH)) return;
                auto script = std::wstring(user) + L"\\Pictures\\Wallpapers macOS\\Catalog\\Import-AppleAerial.ps1";
                auto exe = std::wstring(sysdir) + L"\\WindowsPowerShell\\v1.0\\powershell.exe";
                if (GetFileAttributesW(script.c_str()) == INVALID_FILE_ATTRIBUTES) return;
                const wchar_t* modes[] = {L"Still", L"Live", L"Import"};
                auto args = L"-NoProfile -File \"" + script + L"\" -Id \"" + it.asset + L"\" -Mode \"" + modes[k] + L"\"";
                auto h = ShellExecuteW(Window(), L"open", exe.c_str(), args.c_str(), nullptr, SW_SHOWNORMAL);
                if ((INT_PTR)h <= 32) MessageBoxW(Window(), L"Could not start Apple wallpaper importer.", L"WacOS", MB_OK|MB_ICONWARNING);
                return;
            }
            // Resolve Apple DesktopPicture full-res wallpaper (Dynamic / Pictures / Sonoma) so 480px previews are never applied directly
            if (!it.path.empty() && it.path[0] != L'*') {
                wchar_t user[MAX_PATH]{}, sysdir[MAX_PATH]{};
                if (GetEnvironmentVariableW(L"USERPROFILE", user, MAX_PATH) && GetSystemDirectoryW(sysdir, MAX_PATH)) {
                    std::wstring catRoot = std::wstring(user) + L"\\Pictures\\Wallpapers macOS\\Catalog";
                    std::wstring tsvPath = catRoot + L"\\desktop-pictures.tsv";
                    std::wstring impScript = catRoot + L"\\Import-AppleDesktopPicture.ps1";
                    std::wstring matchedName;
                    FILE* fp = nullptr;
                    if (_wfopen_s(&fp, tsvPath.c_str(), L"rt, ccs=UTF-8") == 0 && fp) {
                        wchar_t line[1024];
                        std::wstring candLabel = it.label;
                        std::wstring candStem = it.path;
                        if (auto sl = candStem.find_last_of(L"\\/"); sl != std::wstring::npos) candStem = candStem.substr(sl + 1);
                        if (auto dt = candStem.find_last_of(L'.'); dt != std::wstring::npos) candStem = candStem.substr(0, dt);
                        while (fgetws(line, 1024, fp)) {
                            std::wstring row(line);
                            if (!row.empty() && row[0] == 0xFEFF) row.erase(0, 1);
                            auto tab = row.find(L'\t');
                            if (tab == std::wstring::npos) continue;
                            std::wstring nm = row.substr(0, tab);
                            if (!_wcsicmp(nm.c_str(), candLabel.c_str()) || !_wcsicmp(nm.c_str(), candStem.c_str())) {
                                matchedName = nm;
                                break;
                            }
                        }
                        fclose(fp);
                    }
                    if (!matchedName.empty()) {
                        std::wstring fullDir = (GetFileAttributesW(L"F:\\") != INVALID_FILE_ATTRIBUTES)
                            ? L"F:\\WacOS-Wallpapers\\Stills-Full"
                            : (std::wstring(user) + L"\\Pictures\\Wallpapers macOS\\Stills-Full");
                        std::wstring lightFull = fullDir + L"\\" + matchedName + L".jpg";
                        std::wstring darkFull  = fullDir + L"\\" + matchedName + L" Dark.jpg";
                        std::wstring schedFull = fullDir + L"\\" + matchedName + L"-Frames\\schedule.txt";
                        if (GetFileAttributesW(schedFull.c_str()) != INVALID_FILE_ATTRIBUTES) {
                            SetSetting(L"fundo_dinamico", L"solar:" + schedFull);
                            SetSetting(L"fundo_dyn_tema", L"");
                            Rebuild();
                            return;
                        }
                        WIN32_FILE_ATTRIBUTE_DATA fad{};
                        bool hasFull = GetFileAttributesExW(lightFull.c_str(), GetFileExInfoStandard, &fad) && fad.nFileSizeLow > 100000;
                        if (hasFull) {
                            bool hasDark = GetFileAttributesW(darkFull.c_str()) != INVALID_FILE_ATTRIBUTES;
                            DWORD claro = 1, cb = sizeof(claro);
                            RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize", L"AppsUseLightTheme", RRF_RT_REG_DWORD, nullptr, &claro, &cb);
                            if (hasDark) {
                                sys::SetWallpaper(claro ? lightFull : darkFull);
                                SetSetting(L"fundo_dinamico", lightFull + L"|" + darkFull);
                                SetSetting(L"fundo_dyn_tema", claro ? L"1" : L"0");
                            } else {
                                SetSetting(L"fundo_dinamico", L"");
                                sys::SetWallpaper(lightFull);
                            }
                            Rebuild();
                            return;
                        }
                        if (GetFileAttributesW(impScript.c_str()) != INVALID_FILE_ATTRIBUTES) {
                            std::wstring exe = std::wstring(sysdir) + L"\\WindowsPowerShell\\v1.0\\powershell.exe";
                            std::wstring args = L"-NoProfile -ExecutionPolicy Bypass -File \"" + impScript + L"\" -Name \"" + matchedName + L"\"";
                            auto h = ShellExecuteW(Window(), L"open", exe.c_str(), args.c_str(), nullptr, SW_SHOWNORMAL);
                            if ((INT_PTR)h <= 32) MessageBoxW(Window(), L"Could not start Apple wallpaper downloader.", L"WacOS", MB_OK | MB_ICONWARNING);
                            return;
                        }
                    }
                }
            }
            if (!it.dark.empty()) {
                DWORD claro = 1, cb = sizeof(claro);
                RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize", L"AppsUseLightTheme", RRF_RT_REG_DWORD, nullptr, &claro, &cb);
                sys::SetWallpaper(claro ? it.path : it.dark);
                SetSetting(L"fundo_dinamico", it.path + L"|" + it.dark);
                SetSetting(L"fundo_dyn_tema", claro ? L"1" : L"0");
            } else {
                SetSetting(L"fundo_dinamico", L"");
                sys::SetWallpaper(it.path);
            }
            Rebuild();
        };
        Group g; g.box = false; g.rows.push_back(grid);
        p.groups.push_back(g);
    }
    {
        static const UINT32 PAL_COLS[] = {
            0x000000, 0x6E6E9E, 0x1B9EC2, 0xD55F67, 0x465FE5, 0xF2DCC8, 0x537B87,
            0x7FA8B4, 0x3E7B59, 0xB18963, 0x8A9B9E, 0x2C4C7E, 0x6E4C7E, 0x3F464C,
            0x585E4E, 0xD9D9DC, 0x9B4B44, 0xB39A72, 0x233349, 0x4A6370, 0x705848
        };
        static bool colorsOpen = false;
        size_t cnt = colorsOpen ? _countof(PAL_COLS) : 7;
        size_t rows = (cnt + 6) / 7;
        Row crow; crow.kind = Kind::Custom;
        crow.height = 30.f + (float)rows * 56.f + 6.f;
        crow.draw = [cur, cnt](Ctx& c, D2D1_RECT_F rr) {
            Text(c, L"Colors", D2D1::RectF(rr.left + 2, rr.top, rr.right - 160, rr.top + 24), c.bold, c.text);
            c.body->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_TRAILING);
            Text(c, colorsOpen ? std::wstring(L"Show Less") : L"Show All", D2D1::RectF(rr.right - 200, rr.top, rr.right, rr.top + 24), c.body, c.text2);
            c.body->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
            float r0 = 20.f, gap = (rr.right - rr.left - 7 * (2 * r0)) / 6.f;
            for (size_t i = 0; i < cnt; ++i) {
                float cx = rr.left + r0 + (i % 7) * (2 * r0 + gap);
                float cy = rr.top + 30.f + r0 + (i / 7) * 56.f;
                UINT32 col = PAL_COLS[i];
                c.br->SetColor(D2D1::ColorF(((col >> 16) & 255) / 255.f, ((col >> 8) & 255) / 255.f, (col & 255) / 255.f, 1.f));
                c.dc->FillEllipse(D2D1::Ellipse({ cx, cy }, r0, r0), c.br);
                c.br->SetColor(c.dark ? D2D1::ColorF(1, 1, 1, 0.14f) : D2D1::ColorF(0, 0, 0, 0.12f));
                c.dc->DrawEllipse(D2D1::Ellipse({ cx, cy }, r0, r0), c.br, 1.f);
            }
        };
        crow.clickAt = [cnt](D2D1_POINT_2F pt, D2D1_RECT_F rr) {
            if (pt.y < rr.top + 30.f) {
                if (pt.x > rr.right - 200) { colorsOpen = !colorsOpen; Rebuild(); }
                return;
            }
            float r0 = 20.f, gap = (rr.right - rr.left - 7 * (2 * r0)) / 6.f;
            for (size_t i = 0; i < cnt; ++i) {
                float cx = rr.left + r0 + (i % 7) * (2 * r0 + gap);
                float cy = rr.top + 30.f + r0 + (i / 7) * 56.f;
                if (std::hypot(pt.x - cx, pt.y - cy) <= r0 + 2.f) {
                    UINT32 col = PAL_COLS[i];
                    wchar_t pics[MAX_PATH]{}; SHGetFolderPathW(nullptr, CSIDL_MYPICTURES, nullptr, 0, pics);
                    std::wstring dir = std::wstring(pics) + L"\\Wallpapers macOS\\Colors";
                    CreateDirectoryW((std::wstring(pics) + L"\\Wallpapers macOS").c_str(), nullptr);
                    CreateDirectoryW(dir.c_str(), nullptr);
                    wchar_t fn[64]; swprintf_s(fn, L"\\Color-%06X.bmp", col);
                    std::wstring outPath = dir + fn;
                    const int W = 32, H = 32;
                    BITMAPFILEHEADER bfh{}; bfh.bfType = 0x4D42; bfh.bfOffBits = sizeof(bfh) + sizeof(BITMAPINFOHEADER); bfh.bfSize = bfh.bfOffBits + W * H * 3;
                    BITMAPINFOHEADER bih{}; bih.biSize = sizeof(bih); bih.biWidth = W; bih.biHeight = H; bih.biPlanes = 1; bih.biBitCount = 24; bih.biCompression = BI_RGB;
                    BYTE px[W * H * 3];
                    BYTE R = (col >> 16) & 255, G = (col >> 8) & 255, B = col & 255;
                    for (int k = 0; k < W * H; ++k) { px[k * 3] = B; px[k * 3 + 1] = G; px[k * 3 + 2] = R; }
                    FILE* fp = nullptr;
                    if (_wfopen_s(&fp, outPath.c_str(), L"wb") == 0 && fp) {
                        fwrite(&bfh, 1, sizeof(bfh), fp); fwrite(&bih, 1, sizeof(bih), fp); fwrite(px, 1, sizeof(px), fp); fclose(fp);
                        SetSetting(L"fundo_dinamico", L"");
                        sys::SetWallpaper(outPath);
                        Rebuild();
                    }
                    return;
                }
            }
        };
        Group cg; cg.box = false; cg.rows.push_back(crow);
        p.groups.push_back(cg);
    }
    return p;
}

// ================= Notificações
Page Notificacoes() {
    Page p;
    const wchar_t* key = L"Software\\Microsoft\\Windows\\CurrentVersion\\PushNotifications";
    p.groups.push_back(G({ Toggle(L"Permitir notificações",
                                  [key] { DWORD v = 1, cb = sizeof(v); RegGetValueW(HKEY_CURRENT_USER, key, L"ToastEnabled", RRF_RT_REG_DWORD, nullptr, &v, &cb); return v != 0; },
                                  [key](bool on) { DWORD v = on; RegSetKeyValueW(HKEY_CURRENT_USER, key, L"ToastEnabled", REG_DWORD, &v, sizeof(v)); },
                                  L"Desligado, os aplicativos não mostram avisos (pode ser preciso reiniciar a sessão).") }));
    p.groups.push_back(G({ Uri(L"Notificações por Aplicativo", L"ms-settings:notifications", 0xEA8F, C_RED) }, L"Notificações dos Aplicativos"));
    // banners e Central de Notificações do WacOS (notificacoes.cpp)
    Row dur = Slider(L"Tempo do banner na tela", 2, 30, [] { return NumSetting(L"notif_duracao", 5); }, SetNum(L"notif_duracao"), L"2 s", L"30 s");
    dur.hasDef = true; dur.def = 5;
    p.groups.push_back(G({ Flag(L"Banners do Mac", L"banners_mac", L"1", L"Os avisos dos aplicativos aparecem no canto de cima, no visual do Mac."), dur,
                           Note(L"Use Edit Widgets in Notification Center to choose widgets and sizes.") }, L"Central de Notificações"));
    return p;
}

// ================= Som
int g_soundTab = 0;
const wchar_t* MacAlerts[] = {L"Basso",L"Blow",L"Bottle",L"Frog",L"Funk",L"Glass",L"Hero",L"Morse",L"Ping",L"Pop",L"Purr",L"Sosumi",L"Submarine",L"Tink"};
const wchar_t* AlertEvents[] = {L".Default",L"SystemAsterisk",L"SystemExclamation",L"SystemHand",L"SystemQuestion"};
std::wstring AlertKey(const wchar_t* event, const wchar_t* scheme) {
    return std::wstring(L"AppEvents\\Schemes\\Apps\\.Default\\")+event+L"\\"+scheme;
}
std::wstring AlertPath(const wchar_t* name) {
    auto bin=BinDir(); auto root=bin.substr(0,bin.find_last_of(L"\\/"));
    auto file=root+L"\\sons\\mac\\"+name+L".wav";
    if (GetFileAttributesW(file.c_str())!=INVALID_FILE_ATTRIBUTES) return file;
    wchar_t local[MAX_PATH]={}; GetEnvironmentVariableW(L"LOCALAPPDATA",local,_countof(local));
    file=std::wstring(local)+L"\\Programs\\WacOS\\sons\\mac\\"+name+L".wav";
    return GetFileAttributesW(file.c_str())!=INVALID_FILE_ATTRIBUTES ? file : L"";
}
bool ReadAlert(const std::wstring& key,std::wstring& value) {
    DWORD bytes=0;
    if (RegGetValueW(HKEY_CURRENT_USER,key.c_str(),nullptr,RRF_RT_REG_SZ|RRF_RT_REG_EXPAND_SZ|RRF_NOEXPAND,nullptr,nullptr,&bytes)!=ERROR_SUCCESS) return false;
    std::vector<wchar_t> buf(bytes/sizeof(wchar_t)+1);
    if (RegGetValueW(HKEY_CURRENT_USER,key.c_str(),nullptr,RRF_RT_REG_SZ|RRF_RT_REG_EXPAND_SZ|RRF_NOEXPAND,nullptr,buf.data(),&bytes)!=ERROR_SUCCESS) return false;
    value=buf.data(); return true;
}
int CurrentAlert() {
    std::wstring path; ReadAlert(AlertKey(L".Default",L".Current"),path);
    auto name=path.substr(path.find_last_of(L"\\/")+1);
    for (int i=0;i<(int)_countof(MacAlerts);++i)
        if (!_wcsicmp(name.c_str(),(std::wstring(MacAlerts[i])+L".wav").c_str())) return i+1;
    return 0;
}
bool ApplyMacAlert(int i) {
    if (i<0 || i>(int)_countof(MacAlerts)) return false;
    std::wstring path=i?AlertPath(MacAlerts[i-1]):L"";
    if (i && path.empty()) return false;
    // Pre-read all values; if writing fails, restore every successfully changed event.
    std::vector<std::wstring> keys, before, next;
    for (auto event:AlertEvents) {
        auto k=AlertKey(event,L".Current"); std::wstring old, desired;
        if (!ReadAlert(k,old)) return false;
        if (i) desired=path; else if (!ReadAlert(AlertKey(event,L".Default"),desired)) return false;
        keys.push_back(k); before.push_back(old); next.push_back(desired);
    }
    auto write=[](const std::wstring& k,const std::wstring& v) {
        return RegSetKeyValueW(HKEY_CURRENT_USER,k.c_str(),nullptr,REG_EXPAND_SZ,v.c_str(),(DWORD)((v.size()+1)*sizeof(wchar_t)))==ERROR_SUCCESS;
    };
    for (size_t n=0;n<keys.size();++n) if (!write(keys[n],next[n])) {
        while(n>0) { --n; write(keys[n],before[n]); }
        return false;
    }
    if (!next[0].empty()) {
        wchar_t expanded[32768]; DWORD n=ExpandEnvironmentStringsW(next[0].c_str(),expanded,_countof(expanded));
        if (n && n<=_countof(expanded)) PlaySoundW(expanded,nullptr,SND_FILENAME|SND_ASYNC|SND_NODEFAULT);
    }
    return true;
}
Group SoundEffects() {
    std::vector<std::wstring> names{TrPick(L"Padrão do Windows",L"Windows Default")};
    for (auto name:MacAlerts) names.push_back(name);
    Row select=Popup(TrPick(L"Som de alerta",L"Alert Sound"),names,CurrentAlert,[](int i) {
        if (!ApplyMacAlert(i)) MessageBoxW(Window(),TrPick(L"Não foi possível alterar o som de alerta.",L"Could not change the alert sound."),L"WacOS",MB_OK|MB_ICONWARNING);
        Rebuild();
    });
    return G({select, Link(L"Sons de alerta", [] { ShellExecuteW(nullptr,L"open",L"control.exe",L"mmsys.cpl,,2",nullptr,SW_SHOWNORMAL); })},L"Efeitos Sonoros");
}
Page Som() {
    Page p;
    p.groups.push_back(SoundEffects());
    Row tabs; tabs.kind = Kind::Custom; tabs.height = 44;
    tabs.draw = [](Ctx& c, D2D1_RECT_F rr) {
        float w = 160, cx = (rr.left + rr.right) / 2;
        D2D1_RECT_F seg = D2D1::RectF(cx - w / 2, rr.top + 10, cx + w / 2, rr.top + 34);
        c.br->SetColor(c.dark ? D2D1::ColorF(1, 1, 1, 0.08f) : D2D1::ColorF(0, 0, 0, 0.06f));
        c.dc->FillRoundedRectangle(D2D1::RoundedRect(seg, 6, 6), c.br);
        D2D1_RECT_F on = g_soundTab == 0 ? D2D1::RectF(seg.left + 2, seg.top + 2, cx - 1, seg.bottom - 2) : D2D1::RectF(cx + 1, seg.top + 2, seg.right - 2, seg.bottom - 2);
        c.br->SetColor(c.dark ? D2D1::ColorF(1, 1, 1, 0.22f) : D2D1::ColorF(1, 1, 1, 1));
        c.dc->FillRoundedRectangle(D2D1::RoundedRect(on, 5, 5), c.br);
        Text(c, L"Saída", D2D1::RectF(seg.left, seg.top, cx, seg.bottom), c.center, c.text);
        Text(c, L"Entrada", D2D1::RectF(cx, seg.top, seg.right, seg.bottom), c.center, c.text);
    };
    tabs.clickAt = [](D2D1_POINT_2F pt, D2D1_RECT_F rr) { g_soundTab = pt.x < (rr.left + rr.right) / 2 ? 0 : 1; Rebuild(); };
    Group io = G({ tabs }, L"Saída e Entrada");
    bool out = g_soundTab == 0;
    for (auto& d : sys::AudioDevices(out)) {
        Row r; r.kind = Kind::Custom; r.height = 34;
        std::wstring id = d.id, name = d.name; bool def = d.isDefault;
        r.draw = [name, def](Ctx& c, D2D1_RECT_F rr) {
            D2D1_RECT_F b = D2D1::RectF(rr.left + 6, rr.top + 2, rr.right - 6, rr.bottom - 2);
            if (def) { c.br->SetColor(c.accent); c.dc->FillRoundedRectangle(D2D1::RoundedRect(b, 5, 5), c.br); }
            Text(c, name, D2D1::RectF(b.left + 10, b.top, b.right - 10, b.bottom), c.body, def ? D2D1::ColorF(1, 1, 1, 1) : c.text);
        };
        r.clickAt = [id](D2D1_POINT_2F, D2D1_RECT_F) { sys::SetDefaultAudio(id); Rebuild(); };
        io.rows.push_back(r);
    }
    if (out) {
        Row vol = Slider(L"Volume de saída", 0, 1, [] { return sys::Volume(); }, [](float v) { sys::SetVolume(v); }, std::wstring(1, (wchar_t)0xE993), std::wstring(1, (wchar_t)0xE995));
        Row mute = Toggle(L"Mudo", [] { return sys::Muted(); }, [](bool m) { sys::SetMuted(m); });
        io.rows.push_back(vol);
        io.rows.push_back(mute);
    } else if (sys::InputVolume() >= 0) {
        io.rows.push_back(Slider(L"Volume de entrada", 0, 1, [] { return std::max(0.f, sys::InputVolume()); }, [](float v) { sys::SetInputVolume(v); },
                                 std::wstring(1, (wchar_t)0xE720), std::wstring(1, (wchar_t)0xE720)));
    }
    p.groups.push_back(io);
    if (out) {
        std::vector<Row> mixer;
        for (auto& app : sys::AppAudioSessions()) mixer.push_back(Slider(app.name, 0, 1, app.volume, app.setVolume));
        if (mixer.empty()) mixer.push_back(Note(TrPick(L"Nenhum aplicativo com sessão de áudio.", L"No applications with an audio session.")));
        mixer.push_back(Button(TrPick(L"Aplicativos", L"Applications"), TrPick(L"Atualizar", L"Refresh"), [] { Rebuild(); }));
        p.groups.push_back(G(mixer, TrPick(L"Volume por aplicativo", L"Per-app Volume")));
    }
    p.groups.push_back(Plain(Buttons({ { L"Mais Ajustes de Som…", [] { OpenUri(L"ms-settings:sound"); } } })));
    return p;
}

// ================= Foco, Tempo de Uso
Page Foco() {
    Page p;
    p.groups.push_back(Plain(Hero(0xE708, C_INDIGO, L"Foco", L"O Foco silencia notificações enquanto você trabalha. No Windows ele se chama Não Incomodar e Sessões de Foco.")));
    p.groups.push_back(G({ Uri(L"Não Incomodar", L"ms-settings:notifications", 0xE708, C_INDIGO), Uri(L"Sessões de Foco", L"ms-clock:", 0xE916, C_INDIGO) }));
    return p;
}
Page TempoUso() {
    Page p;
    p.groups.push_back(Plain(Hero(0xE916, C_INDIGO, L"Tempo de Uso", L"O tempo de uso e os limites ficam no Microsoft Family Safety.")));
    p.groups.push_back(G({ Uri(L"Família e Limites", L"ms-settings:family-group", 0xE716, C_INDIGO), Uri(L"Histórico de Atividades", L"ms-settings:privacy-activityhistory", 0xE81C, C_GRAY) }));
    return p;
}

// ================= Tela Bloqueada
Page TelaBloqueada() {
    Page p;
    p.groups.push_back(G({ Toggle(L"WacOS visual lock screen (Win+L for secure lock)", [] { return Setting(L"bloqueio", L"1") != L"0"; },
                                  [](bool on) { SetSetting(L"bloqueio", on ? L"1" : L"0"); }) }));
    p.groups.push_back(G({Link(L"Screen Saver",[]{Push(L"Screen Saver",Protetor);}),Uri(L"Windows lock screen appearance",L"ms-settings:lockscreen"),Uri(L"Windows sign-in options",L"ms-settings:signinoptions")},L"Windows secure lock screen"));
    // a imagem de fundo da tela de bloqueio do WacOS saiu junto com ela (21/11/2026); fica o que é do Windows
    p.groups.push_back(G({
        Popup(L"Desligar a tela quando inativo", MinuteLabels(L"Após "), [] { return MinuteIndex(sys::DisplayOffMinutes()); }, [](int i) { sys::SetDisplayOffMinutes(MINUTES[i]); }),
        Toggle(L"Exigir senha ao sair do protetor de tela",
               [] { wchar_t v[8] = L"0"; DWORD cb = sizeof(v); RegGetValueW(HKEY_CURRENT_USER, L"Control Panel\\Desktop", L"ScreenSaverIsSecure", RRF_RT_REG_SZ, nullptr, v, &cb); return v[0] == L'1'; },
               [](bool on) { const wchar_t* v = on ? L"1" : L"0"; RegSetKeyValueW(HKEY_CURRENT_USER, L"Control Panel\\Desktop", L"ScreenSaverIsSecure", REG_SZ, v, 4); }),
    }));
    return p;
}

// ================= Privacidade e Segurança
Page Privacidade() {
    Page p;
    p.groups.push_back(G({ Uri(L"Serviços de Localização", L"ms-settings:privacy-location", 0xE707, C_BLUE),
                           Uri(L"Câmera", L"ms-settings:privacy-webcam", 0xE722, C_GRAY),
                           Uri(L"Microfone", L"ms-settings:privacy-microphone", 0xE720, C_ORANGE),
                           Uri(L"Contatos", L"ms-settings:privacy-contacts", 0xE77B, C_GRAY),
                           Uri(L"Calendários", L"ms-settings:privacy-calendar", 0xE787, C_RED),
                           Uri(L"Fotos", L"ms-settings:privacy-pictures", 0xE8B9, C_PINK),
                           Uri(L"Arquivos e Pastas", L"ms-settings:privacy-documents", 0xE8B7, C_BLUE),
                           Uri(L"Acesso Total ao Disco", L"ms-settings:privacy-broadfilesystemaccess", 0xEDA2, C_GRAY) }, L"Privacidade"));
    p.groups.push_back(G({ Uri(L"Análise e Melhorias", L"ms-settings:privacy-feedback", 0xE9D9, C_BLUE),
                           Uri(L"Publicidade", L"ms-settings:privacy-general", 0xE789, C_BLUE) }));
    p.groups.push_back(G({ Uri(L"Segurança do Windows", L"windowsdefender:", 0xE83D, C_BLUE),
                           Uri(L"Encontrar Meu Dispositivo", L"ms-settings:findmydevice", 0xE707, C_GREEN) }, L"Segurança"));
    return p;
}

// ================= Touch ID e Senha → Windows Hello
Page Senha() {
    Page p;
    p.groups.push_back(Plain(Hero(0xE928, C_PINK, L"Windows Hello e Senha", L"Digital, rosto, PIN e a senha de início de sessão.")));
    p.groups.push_back(G({ Uri(L"Opções de Início de Sessão", L"ms-settings:signinoptions", 0xE928, C_PINK),
                           Uri(L"Configurar Digital", L"ms-settings:signinoptions-launchfingerprintenrollment", 0xE928, C_PINK),
                           Uri(L"Configurar Rosto", L"ms-settings:signinoptions-launchfaceenrollment", 0xE77B, C_GRAY) }));
    return p;
}

// ================= Usuários e Grupos
Page Usuarios() {
    Page p;
    const sys::Info& inf = sys::About();
    Group g = G({});
    for (auto& u : sys::LocalUsers()) {
        Row r = Value(u, _wcsicmp(u.c_str(), inf.user.c_str()) == 0 ? L"Você" : L"");
        r.icon = 0xE77B; r.iconColor = C_GRAY;
        g.rows.push_back(r);
    }
    if (g.rows.empty()) g.rows.push_back(Value(inf.fullName, L"Você"));
    p.groups.push_back(g);
    p.groups.push_back(Plain(Buttons({ { L"Adicionar Usuário…", [] { OpenUri(L"ms-settings:otherusers"); } } })));
    return p;
}

Page ContasInternet() {
    Page p;
    p.groups.push_back(G({ Uri(L"E-mail e Contas", L"ms-settings:emailandaccounts", L'@', C_BLUE), Uri(L"Contas de Trabalho ou Escola", L"ms-settings:workplace", 0xE821, C_GRAY) }));
    return p;
}
Page Jogos() {
    Page p;
    p.groups.push_back(G({ Uri(L"Barra de Jogo", L"ms-settings:gaming-gamebar", 0xE7FC, C_GREEN), Uri(L"Capturas", L"ms-settings:gaming-gamedvr", 0xE714, C_GRAY),
                           Uri(L"Modo de Jogo", L"ms-settings:gaming-gamemode", 0xE945, C_GREEN) }));
    return p;
}
Page Nuvem() {
    Page p;
    p.groups.push_back(Plain(Hero(0xE753, C_CYAN, L"OneDrive", L"No Windows, a nuvem dos seus arquivos e fotos é o OneDrive.")));
    p.groups.push_back(G({ Uri(L"Backup do Windows", L"ms-settings:backup", 0xE753, C_CYAN) }));
    return p;
}

// ================= Teclado, Mouse, Trackpad, Impressoras
// Captura de Tela: onde as capturas vão (issue #8, 21/11/2026: "não encontrei a opção na configuração"). O app de
// captura guarda as opções em %APPDATA%\Shell\captura.txt (destino=0 Mesa, 1 Documentos, 2 Área de Transferência,
// 3 Imagens › Capturas de Tela (o padrão), 4 Outro Local com outro=<pasta>); aqui lê e grava só essas duas linhas.
static std::wstring CapturaTxt() {
    PWSTR p = nullptr; std::wstring d;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, 0, nullptr, &p))) { d = std::wstring(p) + L"\\Shell\\captura.txt"; CoTaskMemFree(p); }
    return d;
}
static std::vector<std::wstring> CapturaLinhas() {
    std::vector<std::wstring> v;
    FILE* f = nullptr;
    if (_wfopen_s(&f, CapturaTxt().c_str(), L"r, ccs=UTF-8") || !f) return v;
    wchar_t line[1024];
    while (fgetws(line, 1024, f)) {
        std::wstring l = line;
        while (!l.empty() && (l.back() == L'\n' || l.back() == L'\r')) l.pop_back();
        if (!l.empty() && l[0] == 0xFEFF) l.erase(0, 1);
        if (!l.empty()) v.push_back(l);
    }
    fclose(f);
    return v;
}
static std::wstring CapturaValor(const wchar_t* key, const wchar_t* def) {
    std::wstring k = std::wstring(key) + L"=";
    for (auto& l : CapturaLinhas()) if (l.rfind(k, 0) == 0) return l.substr(k.size());
    return def;
}
static void CapturaGravar(int dest, const std::wstring* outro) {
    auto v = CapturaLinhas();
    v.erase(std::remove_if(v.begin(), v.end(), [&](const std::wstring& l) { return l.rfind(L"destino=", 0) == 0 || (outro && l.rfind(L"outro=", 0) == 0); }), v.end());
    v.push_back(L"destino=" + std::to_wstring(dest));
    if (outro) v.push_back(L"outro=" + *outro);
    std::wstring path = CapturaTxt();
    SHCreateDirectoryExW(nullptr, path.substr(0, path.find_last_of(L'\\')).c_str(), nullptr);
    FILE* f = nullptr;
    if (_wfopen_s(&f, path.c_str(), L"w, ccs=UTF-8") || !f) return;
    for (auto& l : v) fwprintf(f, L"%ls\n", l.c_str());
    fclose(f);
}
static bool EscolherPastaCaptura(std::wstring& out) {
    IFileOpenDialog* d = nullptr;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&d)))) return false;
    DWORD o = 0; d->GetOptions(&o); d->SetOptions(o | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM);
    d->SetTitle(Tr(L"Salvar Capturas de Tela em"));
    bool ok = false;
    if (SUCCEEDED(d->Show(Window()))) {
        IShellItem* it = nullptr;
        if (SUCCEEDED(d->GetResult(&it))) {
            PWSTR p = nullptr;
            if (SUCCEEDED(it->GetDisplayName(SIGDN_FILESYSPATH, &p))) { out = p; CoTaskMemFree(p); ok = true; }
            it->Release();
        }
    }
    d->Release();
    return ok;
}

Page Teclado() {
    Page p;
    {
        // ordem do menu: Mesa, Documentos, Imagens › Capturas de Tela, Área de Transferência, Outro Local
        static const int kDest[5] = { 0, 1, 3, 2, 4 };
        std::wstring outro = CapturaValor(L"outro", L"");
        std::wstring outroNome = outro.empty() ? std::wstring(Tr(L"Outro Local…")) : std::wstring(PathFindFileNameW(outro.c_str()));
        p.groups.push_back(G({ Popup(L"Salvar em", { L"Mesa", L"Documentos", L"Imagens › Capturas de Tela", L"Área de Transferência", outroNome },
                                     [] {
                                         int d = _wtoi(CapturaValor(L"destino", L"3").c_str());
                                         for (int i = 0; i < 5; i++) if (kDest[i] == d) return i;
                                         return 2;
                                     },
                                     [](int i) {
                                         int d = kDest[std::clamp(i, 0, 4)];
                                         if (d == 4) {
                                             std::wstring pasta;
                                             if (!EscolherPastaCaptura(pasta)) { Rebuild(); return; }
                                             CapturaGravar(4, &pasta);
                                         } else CapturaGravar(d, nullptr);
                                         Rebuild();
                                     }),
                               Note(L"Win+Shift+3 tela inteira, Win+Shift+4 região, Win+Shift+5 a barra de Captura de Tela (com as mesmas opções em Opções). Segure Ctrl para copiar em vez de salvar.") },
                             L"Capturas de Tela"));
    }
    p.groups.push_back(G({
        Slider(L"Repetição de tecla", 0, 31, [] { return (float)sys::KeyRepeat(); }, [](float v) { sys::SetKeyRepeat((int)std::lround(v)); }, L"Lenta", L"Rápida"),
        Slider(L"Atraso até repetir", 0, 3, [] { return (float)(3 - sys::KeyDelay()); }, [](float v) { sys::SetKeyDelay(3 - (int)std::lround(v)); }, L"Longo", L"Curto"),
    }));
    p.groups.push_back(G({ Uri(L"Fontes de Entrada", L"ms-settings:keyboard", 0xE765, C_GRAY), Uri(L"Ditado", L"ms-settings:speech", 0xE720, C_GRAY),
                           Uri(L"Digitação", L"ms-settings:typing", 0xE765, C_GRAY) }, L"Entrada de Texto"));
    p.groups.push_back(G({ Toggle(L"Atalhos do Mac para apps", [] { return Setting(L"atalhos_mac", L"1") == L"1"; },
                                  [](bool on) { SetSetting(L"atalhos_mac", on ? L"1" : L"0"); }),
                           Toggle(L"Alt+Tab: seletor de apps do Mac", [] { return Setting(L"seletor_mac", L"1") != L"0"; },
                                  [](bool on) { SetSetting(L"seletor_mac", on ? L"1" : L"0"); }),
                           Popup(L"Win+H", { L"Ocultar o app", L"Digitação por voz do Windows" },
                                 [] { return Setting(L"atalho_win_h", L"ocultar") == L"voz" ? 1 : 0; },
                                 [](int i) { SetSetting(L"atalho_win_h", i == 1 ? L"voz" : L"ocultar"); }),
                           Note(L"Win+Q encerra o app, Win+H oculta o app e Win+W fecha a janela, como Command no Mac. Desligado, esses atalhos voltam ao Windows.") },
                         L"Atalhos"));
    return p;
}
Page Mouse() {
    Page p;
    p.groups.push_back(G({
        Slider(L"Velocidade de rastreamento", 1, 20, [] { return (float)sys::MouseSpeed(); }, [](float v) { sys::SetMouseSpeed((int)std::lround(v)); }, L"Lenta", L"Rápida"),
        Slider(L"Velocidade do clique duplo", 200, 900, [] { return (float)(1100 - sys::DoubleClickMs()); }, [](float v) { sys::SetDoubleClickMs(1100 - (int)std::lround(v)); }, L"Lenta", L"Rápida"),
        Slider(L"Velocidade de rolagem", 1, 20, [] { return (float)sys::WheelLines(); }, [](float v) { sys::SetWheelLines((int)std::lround(v)); }, L"Lenta", L"Rápida"),
        Popup(L"Clique secundário", { L"Clicar no Lado Direito", L"Clicar no Lado Esquerdo" }, [] { return sys::ButtonsSwapped() ? 1 : 0; }, [](int i) { sys::SetButtonsSwapped(i == 1); }),
    }));
    {
        auto mouseAct = [](const wchar_t* label, const wchar_t* key) {
            return Popup(label, { L"Desativado", L"Mission Control", L"Launchpad", L"Spotlight", L"Mostrar Mesa" },
                [key] {
                    auto v = Setting(key, L"nenhum");
                    return v == L"mission" ? 1 : v == L"launchpad" ? 2 : v == L"spotlight" ? 3 : v == L"mesa" ? 4 : 0;
                },
                [key](int i) {
                    static const wchar_t* k[] = { L"nenhum", L"mission", L"launchpad", L"spotlight", L"mesa" };
                    SetSetting(key, k[std::clamp(i, 0, 4)]);
                });
        };
        p.groups.push_back(G({
            mouseAct(L"Botão do meio do mouse", L"mouse_meio"),
            mouseAct(L"Botão lateral 1 (Voltar)", L"mouse_x1"),
            mouseAct(L"Botão lateral 2 (Avançar)", L"mouse_x2"),
        }, L"Atalhos do Mouse"));
    }
    p.groups.push_back(Plain(Buttons({ { L"Avançado…", [] { OpenUri(L"ms-settings:mousetouchpad"); } } })));
    return p;
}
Page Trackpad() {
    Page p;
    p.groups.push_back(G({ Uri(L"Toque e Gestos", L"ms-settings:devices-touchpad", 0xEFA5, C_GRAY) }));
    return p;
}
Page Impressoras() {
    Page p;
    auto list = sys::Printers();
    if (!list.empty()) {
        std::vector<std::wstring> opts = list;
        p.groups.push_back(G({ Popup(L"Impressora padrão", opts, [list] { auto d = sys::DefaultPrinter(); for (int i = 0; i < (int)list.size(); i++) if (list[i] == d) return i; return -1; },
                                     [list](int i) { sys::SetPrinterDefault(list[i]); }) }));
        Group g = G({}, L"Impressoras");
        for (auto& n : list) { Row r = Value(n, L""); r.icon = 0xE749; r.iconColor = C_GRAY; g.rows.push_back(r); }
        p.groups.push_back(g);
    } else p.groups.push_back(G({ Note(L"Nenhuma impressora.") }));
    p.groups.push_back(Plain(Buttons({ { L"Adicionar Impressora, Scanner ou Fax…", [] { OpenUri(L"ms-settings:printers"); } } })));
    return p;
}

}  // namespace

// ================= Experimental: o que ainda está em teste, num lugar só (pedido do usuário, 23/11/2026)
static void ReiniciaShell() {
    static UINT msg = RegisterWindowMessageW(L"ShellReiniciar");
    HWND sh = FindWindowExW(HWND_MESSAGE, nullptr, L"ShellMensagens", nullptr);
    if (!sh) sh = FindWindowW(L"ShellMensagens", nullptr);
    if (sh) PostMessageW(sh, msg, 0, 0);
}
Page Experimental() {
    Page p;
    p.groups.push_back(Plain(Hero(0xE945, C_ORANGE, L"Experimental", L"Recursos que ainda estão em teste. Podem mudar ou ter falhas: ligue para experimentar e conte o que achou no GitHub do WacOS.")));
    // a barra de título do Mac nos programas do Windows (WacOSWindow.dll): ligada por padrão; desligar reinicia o Shell
    Row tit = Toggle(L"Barra de título do Mac em todos os apps", [] { return Setting(L"janelas_mac", L"1") != L"0"; },
                     [](bool v) { SetSetting(L"janelas_mac", v ? L"1" : L"0"); ReiniciaShell(); },
                     L"Os programas do Windows ganham a barra de título e os três botões do Mac. Ao mudar, o WacOS reinicia (os apps continuam abertos).");
    // Edge, Chrome, Figma, Discord, VS Code...: os três botões do Mac na barra deles; desligado por padrão (22/11/2026)
    Row propria = Toggle(L"Botões do Mac nos apps com barra própria", [] { return Setting(L"barra_mac_propria", L"0") == L"1"; },
                         [](bool v) { SetSetting(L"barra_mac_propria", v ? L"1" : L"0"); },
                         L"Edge, Chrome, Figma, Discord, VS Code e outros apps que desenham a própria barra ganham os botões do Mac no lugar dos do Windows. Vale para as janelas abertas depois de mudar.");
    p.groups.push_back(G({ tit, propria }, L"Janelas"));
    p.groups.push_back(G({
        Flag(TrPick(L"Janela Executar do Mac", L"Mac-style Run dialog"), L"executar_mac", L"0"),
        Flag(TrPick(L"Obter Informacoes do Mac", L"Mac-style Get Info"), L"propriedades_mac", L"0"),
        Flag(TrPick(L"Conflitos de arquivos do Mac", L"Mac-style file conflicts"), L"conflitos_mac", L"0"),
        Flag(TrPick(L"Painel de Cores do Mac", L"Mac-style Colors panel"), L"cores_mac", L"0"),
        Flag(TrPick(L"Painel de Fontes do Mac", L"Mac-style Fonts panel"), L"fontes_mac", L"0"),
        Flag(TrPick(L"Menu Win+X do Mac", L"Mac-style Win+X menu"), L"winx_mac", L"0"),
        Flag(TrPick(L"Menu Win+P do Mac", L"Mac-style Win+P menu"), L"projetar_mac", L"0")
    }, TrPick(L"Menus do Windows", L"Windows menus")));
    Row shellWin = Toggle(L"Abrir no lugar da área de trabalho do Windows", [] { return ShellDoWindows(); }, [](bool on) { SetShellDoWindows(on); Rebuild(); },
                          L"O WacOS abre já no login, sem a área de trabalho do Windows piscar antes. Vale no próximo login.");
    // Issue #159: esconde o nome do Windows no Sobre deste Mac (Ajustes e a janela "Sobre Este Mac")
    Row semWin = Toggle(L"Ocultar menções ao Windows", [] { return Setting(L"ocultar_windows", L"0") == L"1"; },
                        [](bool v) { SetSetting(L"ocultar_windows", v ? L"1" : L"0"); Rebuild(); },
                        L"Tira a versão e a compilação do Windows do Sobre. Reabra a janela \"Sobre Este Mac\" para ver a mudança.");
    p.groups.push_back(G({ shellWin, semWin }, L"Sistema"));
    // BETA-TEST (27/11/2026): trocar para a edição em Rust pelo WacOSTroca (feito na edição Rust: --para-rust troca a
    // tarefa do login, reaponta o Abrir/Salvar e abre o Shell em Rust; sem ele subir bem em 90 s, ou com duas quedas em
    // 10 min, volta sozinho). Aqui o estado é sempre "desligado": com o beta ligado, quem roda é o Ajustes do Rust.
    {
        Row beta = Toggle(L"Usar a edição em Rust", [] { return false; }, [](bool on) {
            if (!on) return;
            int r = MessageBoxW(GetActiveWindow(),
                Tr(L"O WacOS vai fechar e a versão nova, em Rust, abre no lugar dele, com os mesmos ajustes. Ela também passa a abrir no login. Para voltar, desligue esta opção nos Ajustes dela."),
                Tr(L"Trocar para o WacOS em Rust?"), MB_OKCANCEL | MB_ICONQUESTION | MB_DEFBUTTON2);
            if (r != IDOK) { Rebuild(); return; }
            wchar_t loc[MAX_PATH] = {};
            GetEnvironmentVariableW(L"LOCALAPPDATA", loc, MAX_PATH);
            std::wstring rust = std::wstring(loc) + L"\\Programs\\WacOS-Rust\\bin\\WacOSTroca.exe";
            std::wstring cmd = GetFileAttributesW(rust.c_str()) != INVALID_FILE_ATTRIBUTES
                ? L"\"" + rust + L"\" --para-rust"
                : L"\"" + BinDir() + L"\\WacOSTroca.exe\" --instalar --para-rust";  // ainda não instalada: baixa da release
            STARTUPINFOW si{ sizeof(si) }; PROCESS_INFORMATION pi{};
            if (CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW | DETACHED_PROCESS, nullptr, nullptr, &si, &pi)) {
                CloseHandle(pi.hThread); CloseHandle(pi.hProcess);  // solto: o Ajustes pode fechar
            }
            Rebuild();
        }, L"Versão nova do WacOS, reescrita em Rust: mais leve e em teste. Se ela não abrir direito, ou fechar sozinha duas vezes em 10 minutos, o WacOS de sempre volta sozinho.");
        std::vector<Row> linhas{ beta };
        // por que voltou sozinho da última vez (WacOSTroca grava ultima_volta= no %APPDATA%\Shell\beta.txt)
        PWSTR ad = nullptr;
        if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, 0, nullptr, &ad))) {
            std::wstring f = std::wstring(ad) + L"\\Shell\\beta.txt";
            CoTaskMemFree(ad);
            FILE* fp = nullptr;
            if (!_wfopen_s(&fp, f.c_str(), L"r, ccs=UTF-8") && fp) {
                wchar_t line[512];
                while (fgetws(line, 512, fp)) {
                    std::wstring s = line;
                    while (!s.empty() && iswspace(s.back())) s.pop_back();
                    if (s.rfind(L"ultima_volta=", 0) != 0) continue;
                    std::wstring m = s.substr(13);
                    if (!m.empty() && m != L"pedido do usuário")
                        linhas.push_back(Note(std::wstring(Tr(L"Da última vez, o WacOS voltou sozinho para a versão de sempre:")) + L" " + Tr(m.c_str()) + L"."));
                }
                fclose(fp);
            }
        }
        p.groups.push_back(G(linhas, L"BETA-TEST"));
    }
    return p;
}

std::vector<SideItem>& SidebarItems() {
    static std::vector<SideItem> items;
    if (!items.empty()) return items;
    bool battery = sys::HasBattery(nullptr, nullptr);
    items = {
        { L"Wi‑Fi", 0xE701, C_BLUE, WiFi, 0, L"wifi rede sem fio internet", L"wifi" },
        { L"Bluetooth", 0xE702, C_BLUE, Bluetooth, 0, L"fone mouse teclado dispositivos", L"bluetooth" },
        { L"Rede", 0xE774, C_BLUE, Rede, 0, L"ethernet internet ip firewall vpn proxy", L"rede" },
        { battery ? L"Bateria" : L"Energia", (wchar_t)(battery ? 0xE83F : 0xE945), C_GREEN, Energia, 0, L"energia bateria repouso suspender modo desempenho", L"energia" },
        { L"Geral", 0xE713, C_GRAY, Geral, 1, L"sobre atualização armazenamento data hora idioma início", L"geral" },
        { L"Acessibilidade", 0xE776, C_BLUE, Acessibilidade, 1, L"narrador lupa legendas", L"acessibilidade" },
        { L"Aparência", 1, 0x1C1C1E, Aparencia, 1, L"tema escuro claro destaque cor", L"aparencia" },
        { L"Mesa e Dock", 0xE7F4, 0x1C1C1E, MesaDock, 1, L"dock tamanho ampliação ocultar janelas", L"dock" },
        { L"Telas", 0xE706, C_BLUE, Telas, 1, L"monitor brilho resolução escala night shift", L"telas" },
        { L"Menu Bar", 0xE9E9, C_GRAY, CentralControle, 1, L"barra de menus relógio ícones microfone câmera", L"central" },
        { L"Siri", 0xE720, C_PURPLE, Inteligencia, 1, L"copilot fala voz assistente", L"inteligencia" },
        { L"Spotlight", 0xE721, C_GRAY, Spotlight, 1, L"pesquisa busca índice atalhos palavra-chave keyword shortcuts", L"spotlight" },
        { L"Imagem de Fundo", 0xE771, C_TEAL, Fundo, 1, L"papel de parede wallpaper", L"fundo" },
        { L"Notificações", 0xEA8F, C_RED, Notificacoes, 2, L"avisos alertas", L"notificacoes" },
        { L"Som", 0xE767, C_PINK, Som, 2, L"volume saída entrada alto-falante microfone", L"som" },
        { L"Foco", 0xE708, C_INDIGO, Foco, 2, L"não incomodar", L"foco" },
        { L"Tempo de Uso", 0xE916, C_INDIGO, TempoUso, 2, L"família limites", L"tempo" },
        { L"Tela Bloqueada", 0xE72E, 0x1C1C1E, TelaBloqueada, 3, L"bloqueio senha protetor", L"bloqueio" },
        { L"Privacidade e Segurança", 0xE8D7, C_BLUE, Privacidade, 3, L"localização câmera microfone permissões segurança", L"privacidade" },
        { L"Login Password", 0xE928, C_PINK, Senha, 3, L"windows hello digital pin senha", L"senha" },
        { L"Usuários e Grupos", 0xE716, C_BLUE, Usuarios, 3, L"contas usuários", L"usuarios" },
        { L"Contas de Internet", L'@', C_BLUE, ContasInternet, 4, L"email e-mail contas", L"contas" },
        { L"Game Center", 0xE7FC, C_GREEN, Jogos, 4, L"jogos xbox", L"jogos" },
        { L"iCloud", 0xE753, C_CYAN, Nuvem, 4, L"onedrive nuvem backup", L"nuvem" },
        { L"Teclado", 0xE765, C_GRAY, Teclado, 5, L"repetição teclas digitação", L"teclado" },
        { L"Mouse", 0xE962, C_GRAY, Mouse, 5, L"rastreamento clique rolagem", L"mouse" },
        { L"Trackpad", 0xEFA5, C_GRAY, Trackpad, 5, L"touchpad gestos", L"trackpad" },
        { L"Impressoras e Scanners", 0xE749, C_GRAY, Impressoras, 5, L"imprimir scanner", L"impressoras" },
        { L"WacOS Experimental", 0xE945, C_ORANGE, Experimental, 6, L"experimental teste beta barra de título botões shell login", L"experimental" },
        { L"WacOS Dynamic Island", 0xE7F4, 0x1C1C1E, IlhaDinamica, 8, L"notch ilha dinâmica música timer copiado estante", L"ilha" },
        { L"Screen Saver", 0xE8B9, C_CYAN, Protetor, 8, L"proteção de tela", L"protetor" },
        { L"Conta", 0xE77B, C_GRAY, Conta, 9, L"conta usuário perfil", L"conta" },
    };
    return items;
}

// SF Symbol usado no Ajustes do Sequoia para cada item (nome do .svg em icones\simbolos)
std::wstring SymbolFor(const std::wstring& label) {
    static const std::map<std::wstring, std::wstring> m = {
        { L"Wi‑Fi", L"wifi" }, { L"Rede", L"network" }, { L"Energia", L"bolt.fill" }, { L"Bateria", L"battery.100percent" },
        { L"Geral", L"gearshape.fill" }, { L"Experimental", L"sparkles" }, { L"Acessibilidade", L"accessibility" }, { L"Aparência", L"circle.lefthalf.filled" },
        { L"Apple Intelligence e Siri", L"apple.intelligence" }, { L"Siri", L"apple.intelligence" }, { L"Assistente e Fala", L"apple.intelligence" }, { L"Central de Controle", L"switch.2" }, { L"Menu Bar", L"switch.2" }, { L"Login Password", L"lock.fill" }, { L"WacOS Dynamic Island", L"menubar.dock.rectangle" }, { L"Screen Saver", L"photo.on.rectangle.angled" },
        { L"Ilha Dinâmica", L"menubar.dock.rectangle" }, { L"Mostrar o uso do microfone e da câmera", L"microphone.fill" },
        { L"Mesa e Dock", L"dock.rectangle" }, { L"Telas", L"sun.max.fill" }, { L"Protetor de Tela", L"photo.on.rectangle.angled" },
        { L"Spotlight", L"magnifyingglass" }, { L"Imagem de Fundo", L"photo.on.rectangle.angled" }, { L"Notificações", L"bell.badge.fill" },
        { L"Som", L"speaker.wave.3.fill" }, { L"Foco", L"moon.fill" }, { L"Tempo de Uso", L"hourglass" }, { L"Tela Bloqueada", L"lock.fill" },
        { L"Privacidade e Segurança", L"hand.raised.fill" }, { L"Touch ID e Senha", L"touchid" }, { L"Windows Hello e Senha", L"touchid" },
        { L"Usuários e Grupos", L"person.2.fill" }, { L"Contas de Internet", L"at" }, { L"Game Center", L"gamecontroller.fill" },
        { L"iCloud", L"icloud.fill" }, { L"OneDrive", L"icloud.fill" }, { L"Teclado", L"keyboard.fill" }, { L"Mouse", L"computermouse.fill" },
        { L"Trackpad", L"rectangle.and.hand.point.up.left.fill" }, { L"Impressoras e Scanners", L"printer.fill" },
        // linhas das páginas
        { L"Sobre", L"desktopcomputer" }, { L"Atualização de Software", L"gear.badge" }, { L"Armazenamento", L"internaldrive.fill" },
        { L"Compartilhamento por Proximidade", L"airplay.audio" }, { L"Itens de Início", L"list.bullet" }, { L"Idioma e Região", L"globe" },
        { L"Data e Hora", L"calendar.badge.clock" }, { L"Compartilhamento", L"square.and.arrow.up.fill" },
        { L"Histórico de Arquivos", L"clock.arrow.trianglehead.counterclockwise.rotate.90" }, { L"Transferir ou Redefinir", L"arrow.counterclockwise" },
        { L"Narrador", L"person.wave.2.fill" }, { L"Lupa", L"plus.magnifyingglass" }, { L"Tela", L"display" }, { L"Tamanho do Texto", L"textformat.size" },
        { L"Filtros de Cor", L"camera.filters" }, { L"Áudio", L"speaker.wave.2.fill" }, { L"Legendas", L"captions.bubble.fill" },
        { L"Controle por Voz", L"microphone.fill" }, { L"Ponteiro do Mouse", L"cursorarrow.rays" },
        { L"Transparência e Efeitos", L"sparkles" }, { L"Copilot", L"apple.intelligence" }, { L"Fala", L"microphone.fill" },
        { L"Spotlight ", L"magnifyingglass" }, { L"Ícones dos aplicativos", L"square.grid.2x2.fill" }, { L"Relógio", L"clock.arrow.trianglehead.counterclockwise.rotate.90" },
        { L"Firewall", L"shield.lefthalf.filled" }, { L"VPN", L"network" }, { L"Proxies", L"network" },
        { L"Informações Pessoais", L"person.fill" }, { L"Início de Sessão e Segurança", L"lock.shield.fill" }, { L"E-mail e Contas", L"at" },
        { L"Família", L"person.2.fill" }, { L"Backup do Windows (OneDrive)", L"icloud.fill" }, { L"Backup do Windows", L"icloud.fill" },
        { L"Serviços de Localização", L"location.fill" }, { L"Câmera", L"camera.fill" }, { L"Microfone", L"microphone.fill" },
        { L"Contatos", L"person.crop.circle" }, { L"Calendários", L"calendar" }, { L"Fotos", L"photo.fill" }, { L"Arquivos e Pastas", L"folder.fill" },
        { L"Acesso Total ao Disco", L"externaldrive.fill" }, { L"Análise e Melhorias", L"chart.bar.fill" }, { L"Publicidade", L"megaphone.fill" },
        { L"Segurança do Windows", L"lock.shield.fill" }, { L"Encontrar Meu Dispositivo", L"location.circle.fill" },
        { L"Opções de Início de Sessão", L"touchid" }, { L"Configurar Digital", L"touchid" }, { L"Configurar Rosto", L"faceid" },
        { L"Imagem e Mensagem da Tela de Bloqueio", L"lock.rectangle.fill" }, { L"Notificações por Aplicativo", L"bell.badge.fill" },
        { L"Não Incomodar", L"moon.fill" }, { L"Sessões de Foco", L"timer" }, { L"Família e Limites", L"hourglass" },
        { L"Histórico de Atividades", L"clock.arrow.trianglehead.counterclockwise.rotate.90" },
        { L"Contas de Trabalho ou Escola", L"briefcase.fill" }, { L"Barra de Jogo", L"gamecontroller.fill" }, { L"Capturas", L"record.circle.fill" },
        { L"Modo de Jogo", L"bolt.fill" }, { L"Fontes de Entrada", L"keyboard.fill" }, { L"Ditado", L"microphone.fill" }, { L"Digitação", L"keyboard" },
        { L"Toque e Gestos", L"rectangle.and.hand.point.up.left.fill" },
    };
    auto it = m.find(label);
    if (it != m.end()) return it->second;
    return L"";
}

// --pagina=atualizacao (o aviso de versão nova do Shell): Geral > Atualização de Software
void OpenUpdatePage() { aj::Push(L"Atualização de Software", Atualizacao); }

int SidebarIndexFor(const std::wstring& idOrUri) {
    auto& items = SidebarItems();
    std::wstring id = idOrUri;
    // links ms-settings: → página equivalente
    static const std::pair<const wchar_t*, const wchar_t*> uris[] = {
        { L"ms-settings:network-wifi", L"wifi" }, { L"ms-settings:bluetooth", L"bluetooth" }, { L"ms-settings:network", L"rede" },
        { L"ms-settings:powersleep", L"energia" }, { L"ms-settings:batterysaver", L"energia" }, { L"ms-settings:about", L"geral" },
        { L"ms-settings:easeofaccess", L"acessibilidade" }, { L"ms-settings:colors", L"aparencia" }, { L"ms-settings:personalization-colors", L"aparencia" },
        { L"ms-settings:taskbar", L"dock" }, { L"ms-settings:display", L"telas" }, { L"ms-settings:lockscreen", L"bloqueio" },
        { L"ms-settings:personalization-background", L"fundo" }, { L"ms-settings:personalization", L"fundo" }, { L"ms-settings:notifications", L"notificacoes" },
        { L"ms-settings:sound", L"som" }, { L"ms-settings:quiethours", L"foco" }, { L"ms-settings:privacy", L"privacidade" },
        { L"ms-settings:signinoptions", L"senha" }, { L"ms-settings:otherusers", L"usuarios" }, { L"ms-settings:yourinfo", L"conta" },
        { L"ms-settings:emailandaccounts", L"contas" }, { L"ms-settings:gaming", L"jogos" }, { L"ms-settings:typing", L"teclado" },
        { L"ms-settings:keyboard", L"teclado" }, { L"ms-settings:mousetouchpad", L"mouse" }, { L"ms-settings:devices-touchpad", L"trackpad" },
        { L"ms-settings:printers", L"impressoras" }, { L"ms-settings:dateandtime", L"geral" }, { L"ms-settings:windowsupdate", L"geral" },
        { L"ms-settings:storagesense", L"geral" }, { L"ms-settings:search", L"spotlight" } };
    if (id.rfind(L"ms-settings:", 0) == 0) {
        std::wstring best;
        size_t len = 0;
        for (auto& [u, pid] : uris) { size_t n = wcslen(u); if (id.compare(0, n, u) == 0 && n > len) { len = n; best = pid; } }
        id = best.empty() ? L"geral" : best;
    }
    for (int i = 0; i < (int)items.size(); i++) if (items[i].id == id) return i;
    return -1;
}
