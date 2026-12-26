// Shell.exe: barra de menus + Dock + bandeja no estilo do macOS Sequoia, por cima do Explorador.
// Enquanto roda, esconde a barra de tarefas do Windows e ajusta a área de trabalho; ao sair
// (menu do logo → Sair do Shell, Ctrl+Alt+Shift+F12, ou erro), devolve tudo como estava.
#include "shell.h"
#include "display-policy-local.h"
#include "../comum/mackeys-local.h"
#include "../comum/graphics-recovery-local.h"
#include <wtsapi32.h>
#pragma comment(lib,"wtsapi32.lib")
#include "../comum/simbolos.h"
#include "../comum/ajustes_arquivo.h"
#include "../comum/idioma.h"
#include "../comum/nuvem.h"
#include "../menu/context_menu.h"
#include <shlobj.h>
#include <propkey.h>
#include <dwmapi.h>
#include <share.h>
#include <cstdarg>
#include <cmath>
#include <map>
#include <thread>
#include <atomic>
#include <mutex>
#include <condition_variable>
#include <mmsystem.h>
#pragma comment(lib, "winmm.lib")

HINSTANCE shell::inst;
std::wstring shell::dir;
bool shell::nativo;

DWORD shell::SemProprio() { return nativo ? 0 : WINEVENT_SKIPOWNPROCESS; }

// Gancho global (WH_MOUSE_LL / WH_KEYBOARD_LL): o Windows segura cada tecla e cada clique do PC INTEIRO até a thread do
// gancho responder. Numa CPU fraca e ocupada (i3, notebook na bateria) uma thread de prioridade normal esperava a vez
// atrás do resto e o ponteiro/teclado engasgavam (issues #10 e #33). No modo jogo o processo vai para o EcoQoS (núcleos
// lentos, jogo.cpp): a thread do gancho fica fora dele, senão cada tecla do jogo esperava um núcleo de eficiência acordar.
void shell::ThreadDeGancho() {
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);
    THREAD_POWER_THROTTLING_STATE s{ THREAD_POWER_THROTTLING_CURRENT_VERSION, THREAD_POWER_THROTTLING_EXECUTION_SPEED, 0 };
    SetThreadInformation(GetCurrentThread(), ThreadPowerThrottling, &s, sizeof(s));
}

// Janela do próprio Shell. Fora do modo nativo: qualquer janela deste processo. No nativo o processo é o
// explorer.exe: as janelas dele (pastas, Executar, avisos de copiar/apagar) são de app; nossas são só as
// criadas com o módulo do Shell (a MacBarra.dll).
bool shell::Nossa(HWND h) {
    DWORD pid = 0; GetWindowThreadProcessId(h, &pid);
    if (pid != GetCurrentProcessId()) return false;
    if (!nativo) return true;
    return (HINSTANCE)GetWindowLongPtrW(h, GWLP_HINSTANCE) == inst || apps::IsShellWindow(h);
}

static FILE* g_log;
static HWND g_msg;
static UINT WM_SHELLHOOK;
static RECT g_origWork;
static std::vector<HWND> g_hiddenBars;
static std::map<std::wstring, std::wstring> g_settings;
static bool g_quitting;
static std::mutex g_graphicsMx;
static localgraphics::FaultWindow g_graphicsFaults;
static ULONGLONG g_graphicsAttempt=0;
void localgraphics::Report(HRESULT hr){
    if(!Lost(hr))return;
    std::lock_guard<std::mutex> lock(g_graphicsMx);
    g_graphicsFaults.Note(hr,GetTickCount64());
}
static bool GraphicsSessionReady(){
    if(bloqueio::Active())return false;
    LPWSTR info=nullptr;DWORD bytes=0;
    if(!WTSQuerySessionInformationW(WTS_CURRENT_SERVER_HANDLE,WTS_CURRENT_SESSION,WTSConnectState,&info,&bytes))return false;
    bool active=bytes>=sizeof(WTS_CONNECTSTATE_CLASS)&&*(WTS_CONNECTSTATE_CLASS*)info==WTSActive;
    WTSFreeMemory(info);
    if(!active)return false;
    HDESK d=OpenInputDesktop(0,FALSE,DESKTOP_READOBJECTS);
    if(!d)return false;
    wchar_t name[64]{};DWORD needed=0;
    bool normal=GetUserObjectInformationW(d,UOI_NAME,name,sizeof(name),&needed)&&!_wcsicmp(name,L"Default");
    CloseDesktop(d);
    if(!normal)return false;
    bool busy=false;
    EnumWindows([](HWND h,LPARAM param)->BOOL{
        if(!IsWindowVisible(h))return TRUE;
        wchar_t cls[80]{};GetClassNameW(h,cls,80);
        if(!wcscmp(cls,L"OperationStatusWindow")||!wcscmp(cls,L"ShellProgresso")||
           !wcscmp(cls,L"WacOSFileOperationProgress")||!wcscmp(cls,L"ShellAlerta")||!wcscmp(cls,L"#32770")){
            *reinterpret_cast<bool*>(param)=true;return FALSE;
        }
        return TRUE;
    },reinterpret_cast<LPARAM>(&busy));
    return !busy;
}
static const wchar_t* GraphicsRecoveryKey=L"Software\\WacOS\\DeviceLocalRecovery";
static std::wstring GraphicsRecoveryValue(){
    DWORD session=0;ProcessIdToSessionId(GetCurrentProcessId(),&session);
    return L"GraphicsRestartTick-"+std::to_wstring(session);
}
static bool GraphicsRecoveryDue(){
    if(g_quitting||shell::nativo)return false;
    ULONGLONG now=GetTickCount64();
    {std::lock_guard<std::mutex> lock(g_graphicsMx);if(!g_graphicsFaults.Due(now))return false;}
    if(localgraphics::Cooldown(g_graphicsAttempt,now))return false;
    ULONGLONG prev=0;DWORD cb=sizeof(prev);
    RegGetValueW(HKEY_CURRENT_USER,GraphicsRecoveryKey,GraphicsRecoveryValue().c_str(),RRF_RT_REG_QWORD,nullptr,&prev,&cb);
    if(localgraphics::Cooldown(prev,now)||!GraphicsSessionReady())return false;
    if(ctxmenu::IsOpen()){ctxmenu::Close();return false;}
    g_graphicsAttempt=now;
    return true;
}
static bool g_crashed, g_sessionEnding;  // Restore() sem abrir o Explorador (o vigia ou o logoff cuidam)

// ---- tecla Windows: sozinha abre o Launchpad; com outra tecla (Win+E, Win+D, Win+L...) segue para o
// Windows normalmente. O gancho roda numa thread própria para nunca atrasar o teclado.
const ULONG_PTR KEY_MARK = 0x53484C4C;  // teclas que nós mesmos injetamos
const UINT WM_APP_LAUNCHPAD = WM_APP + 30, WM_APP_SETTINGS = WM_APP + 31, WM_APP_MISSION = WM_APP + 32, WM_APP_SNAP = WM_APP + 33, WM_APP_SPOTLIGHT = WM_APP + 34, WM_APP_MONITOR = WM_APP + 35, WM_APP_SWITCH = WM_APP + 36, WM_APP_SWITCH_KEY = WM_APP + 37, WM_APP_SWITCH_END = WM_APP + 38;
static std::atomic<bool> g_altTab;  // seletor de apps aberto (Alt seguro desde o primeiro Tab)
static HHOOK g_kbHook;
static bool g_winDown, g_winCombo, g_winEaten, g_spaceHeld, g_tabHeld;  // eaten: a combinação foi nossa (Win+I)
static DWORD g_winVk, g_winAt;  // At: quando a tecla Win desceu (ms do gancho)
static bool g_winPassed;        // uma tecla de combinação foi para o Windows (Win+V, Win+.): ele não abre o Iniciar ao soltar


static void Inject(DWORD vk, bool up) {
    INPUT in{ INPUT_KEYBOARD };
    in.ki.wVk = (WORD)vk;
    in.ki.dwFlags = (up ? KEYEVENTF_KEYUP : 0) | (vk == VK_LWIN || vk == VK_RWIN ? KEYEVENTF_EXTENDEDKEY : 0);
    in.ki.dwExtraInfo = KEY_MARK;
    SendInput(1, &in, sizeof(in));
}

const UINT WM_APP_LOCK = WM_APP + 39, WM_APP_WINKEY = WM_APP + 40, WM_APP_CAPTURA = WM_APP + 41;
static bool g_capturaExe;   // WacOSScreenshot.exe existe: Win+Shift+3/4/5/S são dela
// Win+Q / Win+H / Win+W = Cmd+Q / Cmd+H / Cmd+W do Mac (encerrar o app, ocultar, fechar a janela).
// Ajustes > Teclado > "Atalhos do Mac para apps" (atalhos_mac); desligado, os atalhos voltam ao Windows
const UINT WM_APP_MACKEY = WM_APP + 43, WM_APP_QL_NAV = WM_APP + 144;
const UINT WM_APP_EXPOSE = WM_APP + 44;  // Ctrl+Win+↓: Exposé do app da frente (Ctrl+↓ no Mac)
static volatile bool g_macKeys = true;
// issue #64: Win+H no Windows é a digitação por voz; com os atalhos do Mac ele ocultava o app (Cmd+H). atalho_win_h=voz
// deixa o Win+H para o Windows (Ajustes > Teclado), mantendo Win+Q e Win+W.
static volatile bool g_winHVoz = false;
// issue #91: Ajustes > Teclado > "Alt+Tab: seletor de apps do Mac" (seletor_mac=0 deixa o Alt+Tab para o Windows)
static volatile bool g_seletorMac = true;
// issue #50: o atalho do Spotlight (ajuste atalho_spotlight): 0 Win+Espaço (o do Mac, Cmd+Espaço), 1 Alt+Espaço, 2 Ctrl+Espaço
static volatile int g_spotAtalho = 0;
static bool g_spotSegura;  // o Espaço do atalho apertado (a repetição e o soltar também são nossos)
static int LeAtalhoSpot() { std::wstring v = shell::Setting(L"atalho_spotlight", L"win"); return v == L"alt" ? 1 : v == L"ctrl" ? 2 : 0; }
static volatile bool g_macSpaceArrows=false;
static DWORD g_spaceNavKey;
const UINT WM_APP_SPACE_NAV=WM_APP+146;
static DWORD g_macKeyVk;    // a tecla do atalho: soltar também é nosso (o app não vê uma letra solta)
static DWORD g_capKey;      // tecla do atalho da Captura de Tela ainda segurada
static bool g_fullHook = true;  // false: o gancho só existe para a tela de bloqueio (tecla Windows do Launchpad desligada)
const UINT WM_APP_VOLUME = WM_APP + 42;
const UINT WM_APP_SIRI = WM_APP + 45;  // Win+S
static bool g_volumeKeys = true;  // ajuste volume_mac: teclas de volume com o aviso do Mac (0 = o Windows trata)

static LRESULT CALLBACK KeyHook(int code, WPARAM w, LPARAM l) {
    if (code == HC_ACTION && w == WM_KEYDOWN && ((KBDLLHOOKSTRUCT*)l)->vkCode == VK_CAPITAL) ilha::CapsLock();  // Ilha Dinâmica: aviso do Caps Lock
    if (code == HC_ACTION && g_volumeKeys && !bloqueio::Active()) {
        // teclas de volume (Fn + F-teclas): o Shell muda o volume em 16 passos e mostra o aviso do Mac
        // (o painel do Windows não aparece). Só essas três teclas: os atalhos Ctrl+Alt+Shift+F11/F12 seguem livres.
        auto* k = (KBDLLHOOKSTRUCT*)l;
        // F14/F15: as teclas de brilho do teclado do Mac (e um atalho para teclados de PC com teclas programáveis); issue #38
        // sem nenhuma tela com brilho controlável (já conferido), elas passam: F13-F24 são atalhos comuns de teclas de
        // macro (cenas do OBS...) e antes sumiam no PC inteiro sem fazer nada
        if (k->dwExtraInfo != KEY_MARK && (k->vkCode == VK_F14 || k->vkCode == VK_F15) && !central::SemBrilho()) {
            if (w == WM_KEYDOWN || w == WM_SYSKEYDOWN) PostMessageW(g_msg, WM_APP_VOLUME, k->vkCode, 0);
            return 1;
        }
        if (k->dwExtraInfo != KEY_MARK && (k->vkCode == VK_VOLUME_UP || k->vkCode == VK_VOLUME_DOWN || k->vkCode == VK_VOLUME_MUTE)) {
            if (w == WM_KEYDOWN || w == WM_SYSKEYDOWN) {
                bool fine = GetAsyncKeyState(VK_SHIFT) < 0 && GetAsyncKeyState(VK_MENU) < 0;
                PostMessageW(g_msg, WM_APP_VOLUME, k->vkCode, fine);
            }
            return 1;
        }
    }
    if (code == HC_ACTION && !bloqueio::Active()) {
        // teclas de mídia (issue #37: com o WacOS aberto não faziam nada): o Shell manda o comando à sessão de mídia
        // atual do Windows (a mesma que a Ilha mostra), sem depender do caminho do Explorador
        auto* k = (KBDLLHOOKSTRUCT*)l;
        DWORD vk = k->vkCode;
        // issue #50: Alt+Espaço ou Ctrl+Espaço abrem o Spotlight (quando escolhidos em Ajustes > Spotlight)
        if (g_spotAtalho && k->dwExtraInfo != KEY_MARK && vk == VK_SPACE) {
            bool down = w == WM_KEYDOWN || w == WM_SYSKEYDOWN;
            bool alt = (k->flags & LLKHF_ALTDOWN) != 0, ctrl = GetAsyncKeyState(VK_CONTROL) < 0, shift = GetAsyncKeyState(VK_SHIFT) < 0;
            bool win = GetAsyncKeyState(VK_LWIN) < 0 || GetAsyncKeyState(VK_RWIN) < 0;
            bool combina = !shift && !win && (g_spotAtalho == 1 ? alt && !ctrl : ctrl && !alt);
            if (down && combina) {
                if (!g_spotSegura) {
                    // a tecla muda (0xE8): o Alt solto depois não vira um "Alt sozinho" (que abre o menu do app da frente)
                    if (alt) { Inject(0xE8, false); Inject(0xE8, true); }
                    PostMessageW(g_msg, WM_APP_SPOTLIGHT, 0, 0);
                }
                g_spotSegura = true;
                return 1;
            }
            if (!down && g_spotSegura) { g_spotSegura = false; return 1; }
        }
        if (k->dwExtraInfo != KEY_MARK && (vk == VK_MEDIA_PLAY_PAUSE || vk == VK_MEDIA_NEXT_TRACK || vk == VK_MEDIA_PREV_TRACK || vk == VK_MEDIA_STOP)) {
            if (w == WM_KEYDOWN || w == WM_SYSKEYDOWN) PostMessageW(g_msg, WM_APP_VOLUME, vk, 0);
            return 1;
        }
    }
    if (code == HC_ACTION && bloqueio::Active()) {
        // tela travada: nada de Iniciar, Alt+Tab, Ctrl+Esc, Alt+Esc, Alt+F4, Ctrl+Shift+Esc (Ctrl+Alt+Del não dá para barrar)
        auto* k = (KBDLLHOOKSTRUCT*)l;
        bool alt = (k->flags & LLKHF_ALTDOWN) != 0, ctrl = GetAsyncKeyState(VK_CONTROL) < 0;
        DWORD vk = k->vkCode;
        if (vk == VK_LWIN || vk == VK_RWIN) { g_winDown = false; return CallNextHookEx(g_kbHook, code, w, l); }
        if (vk == VK_APPS) return 1;
        if ((alt && (vk == VK_TAB || vk == VK_ESCAPE || vk == VK_F4 || vk == VK_SPACE)) || (ctrl && vk == VK_ESCAPE)) return 1;
        g_altTab = false;
        return CallNextHookEx(g_kbHook, code, w, l);
    }
    if (!g_fullHook) return CallNextHookEx(g_kbHook, code, w, l);
    if (code == HC_ACTION) {
        auto* k = (KBDLLHOOKSTRUCT*)l;
        if (k->dwExtraInfo != KEY_MARK) {
            bool down = w == WM_KEYDOWN || w == WM_SYSKEYDOWN;
            bool win = k->vkCode == VK_LWIN || k->vkCode == VK_RWIN;
            // issue #60: o "soltar" do Win às vezes não passa por aqui (solto numa janela de administrador, no UAC, na
            // tela do Ctrl+Alt+Del...). Aí o gancho achava que o Win seguia apertado: Shift+S abria a Captura de Tela e
            // ←/→ jogavam a janela para a metade da tela. O Win desce sempre para o Windows (CallNextHookEx), então o
            // estado real dele vale aqui; o mesmo para o Alt do seletor de apps.
            if (!win && g_winDown && GetAsyncKeyState(VK_LWIN) >= 0 && GetAsyncKeyState(VK_RWIN) >= 0) {
                g_winDown = false; g_capKey = 0; g_macKeyVk = 0;
            }
            if (g_altTab && k->vkCode != VK_LMENU && k->vkCode != VK_RMENU && k->vkCode != VK_MENU && GetAsyncKeyState(VK_MENU) >= 0) {
                g_altTab = false;
                PostMessageW(g_msg, WM_APP_SWITCH_END, 0, 0);
            }
            if(!down&&g_spaceNavKey==k->vkCode){g_spaceNavKey=0;return 1;}
            if(down&&!g_winDown&&GetAsyncKeyState(VK_LWIN)>=0&&GetAsyncKeyState(VK_RWIN)>=0&&GetAsyncKeyState(VK_CONTROL)<0&&GetAsyncKeyState(VK_SHIFT)>=0&&GetAsyncKeyState(VK_MENU)>=0&&
               (k->vkCode==VK_LEFT||k->vkCode==VK_RIGHT||k->vkCode==VK_UP||k->vkCode==VK_DOWN)&&g_macKeys&&!shell::nativo&&g_macSpaceArrows){
                if(g_spaceNavKey!=k->vkCode)PostMessageW(g_msg,k->vkCode==VK_UP?WM_APP_MISSION:k->vkCode==VK_DOWN?WM_APP_EXPOSE:WM_APP_SPACE_NAV,k->vkCode,0);
                g_spaceNavKey=k->vkCode;return 1;
            }
            if(!win&&g_winDown&&GetAsyncKeyState(VK_CONTROL)<0&&GetAsyncKeyState(VK_SHIFT)>=0&&GetAsyncKeyState(VK_MENU)>=0&&(k->vkCode==VK_LEFT||k->vkCode==VK_RIGHT)){
                g_winCombo=true;g_winPassed=true;return CallNextHookEx(g_kbHook,code,w,l);
            }
            if (win) {
                auto mods = [] { return GetAsyncKeyState(VK_CONTROL) < 0 || GetAsyncKeyState(VK_SHIFT) < 0 || GetAsyncKeyState(VK_MENU) < 0; };
                if (shell::nativo) {
                    // modo nativo (dentro do explorer): a tecla segue para o Windows; o atalho reinjetado daqui não
                    // valia (Win+R não abria). Sozinha, ao soltar, abre o Launchpad
                    if (down) {
                        if (!g_winDown) { g_winDown = true; g_winCombo = mods(); g_winEaten = false; g_spaceHeld = false; g_tabHeld = false; g_winVk = k->vkCode; g_winAt = k->time; }
                    } else if (g_winDown) {
                        g_winDown = false;
                        if (!g_winCombo && k->time - g_winAt <= 1000) PostMessageW(g_msg, WM_APP_LAUNCHPAD, 0, 0);
                    }
                    return CallNextHookEx(g_kbHook, code, w, l);
                }
                // A tecla segue para o Windows desde que desce (como no modo nativo): AltSnap e afins (Win + arrastar) a veem
                // segurada, sem atraso e sem o Shell mexer no clique (issue #21: segurar o clique e devolver dava um tranco,
                // o cursor não mudava e o clique direito às vezes travava). Os nossos atalhos (Win+Espaço, Win+I...) comem só a
                // letra. Ao soltar, a tecla muda (0xE8) antes do Win: o Windows não vê um Win "sozinho" e o Iniciar não abre.
                if (down) {
                    if (!g_winDown) {
                        g_winDown = true; g_winCombo = mods(); g_winEaten = false; g_spaceHeld = false; g_tabHeld = false; g_winVk = k->vkCode; g_winAt = k->time;
                        g_winPassed = false;
                    }
                    return CallNextHookEx(g_kbHook, code, w, l);
                }
                if (g_winDown) {
                    g_winDown = false;
                    if (!g_winCombo && k->time - g_winAt <= 1000) PostMessageW(g_msg, WM_APP_LAUNCHPAD, 0, 0);  // sozinha: Launchpad/Spotlight
                    // Combinação que foi para o Windows (Win+V, Win+.): ele mesmo não abre o Iniciar, e a tecla muda chegava
                    // ao painel que acabou de abrir: o histórico da Área de Transferência piscava e fechava (issue #27, 22/11/2026)
                    if (g_winPassed && !g_winEaten) return CallNextHookEx(g_kbHook, code, w, l);
                    // a tecla muda e o soltar do Win vão juntos, nesta ordem: deixando o soltar de verdade passar, a muda
                    // (mandada daqui de dentro) chegava depois dele e o Iniciar abria
                    Inject(0xE8, false); Inject(0xE8, true);
                    Inject(k->vkCode, true);
                    return 1;
                }
                return CallNextHookEx(g_kbHook, code, w, l);
            } else if (g_macKeys && g_winDown && down && GetAsyncKeyState(VK_CONTROL)>=0 &&
                       localkeys::Accept(localkeys::Scope(GetForegroundWindow()),k->vkCode,GetAsyncKeyState(VK_SHIFT)<0,GetAsyncKeyState(VK_MENU)<0)) {
                if(g_macKeyVk!=k->vkCode)PostMessageW(GetForegroundWindow(),localkeys::Message(),k->vkCode,
                    (GetAsyncKeyState(VK_SHIFT)<0?1:0)|(GetAsyncKeyState(VK_MENU)<0?2:0));
                g_macKeyVk=k->vkCode;g_winCombo=g_winEaten=true;return 1;
            } else if (k->vkCode == VK_F3 && down && !g_winDown && GetAsyncKeyState(VK_CONTROL)>=0 &&
                       GetAsyncKeyState(VK_MENU)>=0 && GetAsyncKeyState(VK_SHIFT)>=0 && localkeys::Scope(GetForegroundWindow())==3) {
                if(g_macKeyVk!=VK_F3)PostMessageW(g_msg,WM_APP_MISSION,0,0);g_macKeyVk=VK_F3;return 1;
            } else if (g_seletorMac && k->vkCode == VK_TAB && down && !g_winDown && GetAsyncKeyState(VK_MENU) < 0 && GetAsyncKeyState(VK_CONTROL) >= 0) {
                // Alt+Tab: o seletor de apps do Mac no lugar do Alternar Tarefas do Windows. A tecla "muda"
                // (0xE8) evita que o app da frente veja um Alt sozinho ao soltar e abra o menu dele
                if (!g_altTab) { Inject(0xE8, false); Inject(0xE8, true); }
                g_altTab = true;
                PostMessageW(g_msg, WM_APP_SWITCH, GetAsyncKeyState(VK_SHIFT) < 0 ? (WPARAM)-1 : 1, 0);
                return 1;
            } else if (g_altTab && down && (k->vkCode == 'Q' || k->vkCode == 'H' || k->vkCode == VK_ESCAPE || k->vkCode == VK_LEFT || k->vkCode == VK_RIGHT)) {
                if (k->vkCode == VK_ESCAPE) g_altTab = false;
                PostMessageW(g_msg, WM_APP_SWITCH_KEY, k->vkCode, 0);
                return 1;
            } else if (g_altTab && !down && (k->vkCode == VK_LMENU || k->vkCode == VK_RMENU || k->vkCode == VK_MENU)) {
                g_altTab = false;
                PostMessageW(g_msg, WM_APP_SWITCH_END, 0, 0);  // o Alt solto segue para o Windows normalmente
            } else if (k->vkCode == VK_ESCAPE && down && GetAsyncKeyState(VK_CONTROL) < 0 && GetAsyncKeyState(VK_SHIFT) < 0 && GetAsyncKeyState(VK_MENU) >= 0) {
                // Ctrl+Shift+Esc: o nosso Monitor de Atividade no lugar do Gerenciador de Tarefas
                PostMessageW(g_msg, WM_APP_MONITOR, 0, 0);
                return 1;
            } else if (k->vkCode == VK_ESCAPE && down && GetAsyncKeyState(VK_CONTROL) < 0 && GetAsyncKeyState(VK_MENU) < 0 && GetAsyncKeyState(VK_SHIFT) >= 0) {
                // Ctrl+Alt+Esc: Forçar Encerrar Aplicativos (Command+Option+Esc do Mac)
                PostMessageW(g_msg, WM_APP_MONITOR, 1, 0);
                return 1;
            } else if (down && !g_winDown && (k->vkCode == VK_LEFT || k->vkCode == VK_RIGHT || k->vkCode == VK_UP || k->vkCode == VK_DOWN) &&
                       GetAsyncKeyState(VK_CONTROL) >= 0 && quicklook::IsOpen() &&
                       [] {
                           HWND f = GetForegroundWindow();
                           if (!f) return true;
                           wchar_t c[64] = {}; GetClassNameW(GetAncestor(f, GA_ROOT), c, 64);
                           return !wcscmp(c, L"ShellQuickLook") || !wcscmp(c, L"SequoiaMesa");
                       }()) {
                int dx = (k->vkCode == VK_RIGHT) ? 1 : (k->vkCode == VK_LEFT) ? -1 : 0;
                int dy = (k->vkCode == VK_DOWN)  ? 1 : (k->vkCode == VK_UP)   ? -1 : 0;
                PostMessageW(g_msg, WM_APP_QL_NAV, (WPARAM)dx, (LPARAM)dy);
                return 1;
            } else if (k->vkCode == VK_SPACE && g_winDown && (!g_winCombo || g_winEaten) && g_spotAtalho == 0) {
                // Win+Espaço: o Spotlight (Cmd+Espaço no Mac; no Windows trocaria o idioma do teclado).
                // Segurando o Win, cada Espaço abre/fecha de novo; repetição de tecla segurada não conta e
                // nenhum Espaço chega ao app de baixo
                if (down && !g_spaceHeld) PostMessageW(g_msg, WM_APP_SPOTLIGHT, 0, 0);
                g_spaceHeld = down;
                g_winCombo = g_winEaten = true;
                return 1;
            } else if (k->vkCode == VK_TAB && g_winDown && (!g_winCombo || g_winEaten)) {
                // Win+Tab: o Mission Control (no lugar da Visão de Tarefas). Segurando o Win, cada Tab abre/fecha
                // de novo (igual ao Espaço); repetição de tecla segurada não conta
                if (down && !g_tabHeld) PostMessageW(g_msg, WM_APP_MISSION, 0, 0);
                g_tabHeld = down;
                g_winCombo = g_winEaten = true;
                return 1;
            } else if (g_winDown && down && (k->vkCode == VK_F12 || k->vkCode == VK_F8) && liquid::Leopard()) {
                // Leopard: Win+F12 = Dashboard (o F12 do Mac), Win+F8 = Spaces (o F8 do Mac). Só com o Win: o F12 sozinho
                // continua dos apps (ferramentas do navegador)
                static UINT openPanel = RegisterWindowMessageW(L"ShellAbrirPainel");
                PostMessageW(g_msg, openPanel, k->vkCode == VK_F12 ? 16 : 17, 0);
                g_winCombo = g_winEaten = true;
                return 1;
            } else if (g_winDown && down && !g_winCombo && k->vkCode == 'S' && GetAsyncKeyState(VK_SHIFT) >= 0 && GetAsyncKeyState(VK_CONTROL) >= 0 &&
                       GetAsyncKeyState(VK_MENU) >= 0 && siri::Pronta()) {
                // Win+S: a Siri com o campo para digitar (no Windows, o atalho da busca/assistente); de novo fecha
                g_winCombo = g_winEaten = true;
                PostMessageW(g_msg, WM_APP_SIRI, 0, 0);
                return 1;
            } else if (g_winDown && down && !g_winCombo && (k->vkCode == 'I' || k->vkCode == VK_TAB)) {
                // Win+I: o nosso Ajustes do Sistema; Win+Tab: o Mission Control (no lugar da Visão de Tarefas)
                g_winCombo = g_winEaten = true;
                PostMessageW(g_msg, k->vkCode == VK_TAB ? WM_APP_MISSION : WM_APP_SETTINGS, 0, 0);
                return 1;
            } else if (!shell::nativo && g_winDown && down && (k->vkCode == 'A' || k->vkCode == 'N') &&
                       GetAsyncKeyState(VK_SHIFT) >= 0 && GetAsyncKeyState(VK_CONTROL) >= 0 && GetAsyncKeyState(VK_MENU) >= 0) {
                // issue #173: Win+A abre a nossa Central de Controle e Win+N a Central de Notificações (no lugar das
                // Configurações Rápidas e da central do Windows 11). A repetição da tecla segurada também é engolida:
                // com o "!g_winCombo" ela passava para o Windows e abria a central dele junto (achado no teste do Rust)
                if (!g_winCombo) {
                    static UINT openPanel2 = RegisterWindowMessageW(L"ShellAbrirPainel");
                    PostMessageW(g_msg, openPanel2, k->vkCode == 'A' ? 9 : 10, 0);
                }
                g_winCombo = g_winEaten = true;
                return 1;
            } else if (!shell::nativo && g_winDown && down && (k->vkCode == VK_LEFT || k->vkCode == VK_RIGHT) && GetAsyncKeyState(VK_CONTROL) >= 0 &&
                       GetAsyncKeyState(VK_SHIFT) >= 0 && GetAsyncKeyState(VK_MENU) >= 0) {
                // Win+←/→: metade da tela (o encaixe do Windows fica desligado enquanto o Shell roda: encaixe.cpp)
                if (!g_winCombo) g_winCombo = g_winEaten = true;
                PostMessageW(g_msg, WM_APP_SNAP, k->vkCode, 0);
                return 1;
            } else if (g_winDown && down && !g_winCombo && GetAsyncKeyState(VK_CONTROL)>=0 && (k->vkCode == VK_UP || k->vkCode == VK_DOWN) &&
                       GetPropW(GetForegroundWindow(), L"MacJanela")) {
                // Win+↑/↓ em janela com a barra do Mac: sem o botão de maximizar o Windows ignora; fazemos nós
                g_winCombo = g_winEaten = true;
                PostMessageW(g_msg, WM_APP_SNAP, k->vkCode, 0);
                return 1;
            } else if (!shell::nativo && g_winDown && down && k->vkCode == 'Q' && GetAsyncKeyState(VK_CONTROL) < 0 && GetAsyncKeyState(VK_MENU) >= 0) {
                // Ctrl+Win+Q: o atalho do Mac (Control+Command+Q) para bloquear (o bloqueio do Windows)
                if (!g_winCombo) g_winCombo = g_winEaten = true;
                PostMessageW(g_msg, WM_APP_LOCK, 0, 0);
                return 1;
            } else if (g_winDown && (k->vkCode == VK_UP || k->vkCode == VK_DOWN) && GetAsyncKeyState(VK_CONTROL) < 0 &&
                       GetAsyncKeyState(VK_MENU) >= 0 && GetAsyncKeyState(VK_SHIFT) >= 0) {
                // Ctrl+Win+↑ / ↓ = Ctrl+↑ / ↓ do Mac: Mission Control / Exposé do app da frente (Ctrl+Win+←/→
                // já trocam de Mesa, como Ctrl+←/→ no Mac). A repetição da tecla segurada não abre de novo
                if (down && g_macKeyVk != k->vkCode) PostMessageW(g_msg, k->vkCode == VK_UP ? WM_APP_MISSION : WM_APP_EXPOSE, 0, 0);
                g_macKeyVk = down ? k->vkCode : 0;
                if (!g_winCombo) g_winCombo = g_winEaten = true;
                return 1;
            } else if (g_macKeyVk && k->vkCode == g_macKeyVk && !down) {
                g_macKeyVk = 0;
                return 1;
            } else if (g_macKeys && g_winDown && down && (!g_winCombo || g_winEaten) && (k->vkCode == 'Q' || (k->vkCode == 'H' && !g_winHVoz) || k->vkCode == 'W') &&
                       GetAsyncKeyState(VK_CONTROL) >= 0 && GetAsyncKeyState(VK_SHIFT) >= 0 && GetAsyncKeyState(VK_MENU) >= 0 &&
                       localkeys::Scope(GetForegroundWindow()) != 2) {
                // Win+Q encerra o app da frente, Win+H oculta, Win+W fecha a janela (como Cmd no Mac). Segurando o
                // Win, cada toque vale de novo; a repetição da tecla segurada não conta
                if (g_macKeyVk != k->vkCode) PostMessageW(g_msg, WM_APP_MACKEY, k->vkCode, 0);
                g_macKeyVk = k->vkCode;
                g_winCombo = g_winEaten = true;
                return 1;
            } else if (g_macKeys && g_winDown && down && k->vkCode == 'F' && GetAsyncKeyState(VK_SHIFT) >= 0 && GetAsyncKeyState(VK_MENU) >= 0 &&
                       [] { wchar_t c[32] = {}; HWND f = GetForegroundWindow(); return f && GetClassNameW(f, c, 32) && !wcscmp(c, L"QuickTimeJanela"); }()) {
                // issue #155: Cmd+F e Ctrl+Cmd+F (Win+F e Ctrl+Win+F) põem o QuickTime em tela cheia; antes o Windows
                // ficava com o Win+F (Hub de Comentários) e nada acontecia. O mesmo aviso que o botão de tela cheia manda.
                if (g_macKeyVk != k->vkCode) PostMessageW(GetForegroundWindow(), WM_KEYDOWN, 'F', 1);
                g_macKeyVk = k->vkCode;
                g_winCombo = g_winEaten = true;
                return 1;
            } else if (g_capKey && k->vkCode == g_capKey && !down) {
                g_capKey = 0;  // fim do atalho da Captura de Tela: a tecla solta também é nossa
                return 1;
            } else if (g_winDown && down && GetAsyncKeyState(VK_SHIFT) < 0 && GetAsyncKeyState(VK_MENU) >= 0 &&
                       (k->vkCode == '3' || k->vkCode == '4' || k->vkCode == '5' || k->vkCode == 'S') && g_capturaExe) {
                // Win+Shift+3/4/5 (Cmd+Shift+3/4/5 do Mac) e Win+Shift+S: a nossa Captura de Tela
                // (WacOSScreenshot.exe) no lugar da Ferramenta de Captura; com Ctrl, só área de transferência.
                // A tecla segurada (repetição) não abre de novo; a tecla muda (0xE8) faz o Windows não ver
                // um Win sozinho ao soltar (o Win e o Shift já foram devolvidos a ele: combinação)
                if (g_capKey != k->vkCode) {
                    g_capKey = k->vkCode;
                    Inject(0xE8, false); Inject(0xE8, true);
                    int kind = k->vkCode == 'S' ? 4 : (int)(k->vkCode - '0');
                    PostMessageW(g_msg, WM_APP_CAPTURA, kind, GetAsyncKeyState(VK_CONTROL) < 0 ? 1 : 0);
                }
                return 1;
            } else if (g_winDown && down && k->vkCode == 'S' && GetAsyncKeyState(VK_SHIFT) < 0 && GetAsyncKeyState(VK_CONTROL) >= 0 && mesa::Standalone()) {
                // Win+Shift+S sem a nossa Captura de Tela: a Ferramenta de Captura do Windows (quem atende é
                // o Explorador quando ele é o shell; sem ele, fazemos nós)
                PostMessageW(g_msg, WM_APP_WINKEY, 'S', 0);
                return 1;
            } else if (g_winDown && down && !g_winCombo && !shell::nativo && k->vkCode == 'E' && GetAsyncKeyState(VK_SHIFT) >= 0 && GetAsyncKeyState(VK_CONTROL) >= 0) {
                // Win+E com o Explorador rodando (explorer=fundo): ele abria a página "Início" dele, que não é pasta de
                // disco e o Finder não trocava (17/11/2026). O Shell atende sempre: Finder (ou o Explorador, se
                // "Abrir pastas no Finder" estiver desligado — mesa::WinKey decide)
                g_winCombo = g_winEaten = true;
                PostMessageW(g_msg, WM_APP_WINKEY, 'E', 0);
                return 1;
            } else if (g_winDown && down && !g_winCombo && !shell::nativo && k->vkCode == 'D') {
                // Win+D é sempre nosso: com o Explorador de fundo, o "mostrar a área de trabalho" dele punha a mesa
                // DELE na frente e a nossa voltava por cima em seguida (piscava, os widgets sumiam e voltavam)
                g_winCombo = g_winEaten = true;
                PostMessageW(g_msg, WM_APP_WINKEY, 'D', 0);
                return 1;
            } else if (g_winDown && down && !g_winCombo && mesa::Standalone() && (k->vkCode == 'E' || k->vkCode == 'R' || k->vkCode == 'D')) {
                // sem o Explorador ninguém trata Win+E/R/D: fazemos nós (Finder, Executar, mostrar a mesa)
                g_winCombo = g_winEaten = true;
                PostMessageW(g_msg, WM_APP_WINKEY, k->vkCode, 0);
                return 1;
            } else if (g_winDown && down && !g_winCombo && shell::nativo) {
                g_winCombo = true;  // nativo: a tecla Windows já foi para o Windows; esta segue também
            } else if (g_winDown && down && !g_winCombo) {
                // combinação do Windows: a tecla Win já foi para ele; esta segue também
                g_winCombo = true;
                g_winPassed = true;
            }
        }
    }
    return CallNextHookEx(g_kbHook, code, w, l);
}

static void KeyThread() {
    shell::ThreadDeGancho();
    g_kbHook = SetWindowsHookExW(WH_KEYBOARD_LL, KeyHook, GetModuleHandleW(nullptr), 0);
    MSG m;
    while (GetMessageW(&m, nullptr, 0, 0)) {}
    if (g_kbHook) UnhookWindowsHookEx(g_kbHook);
}

// O log vai para o disco numa thread própria. Gravando direto (fwprintf + fflush a cada linha), a thread da interface
// ficava presa no WriteFile quando o disco demorava (torrent, antivírus, agente de monitoramento): o vigia via o Shell
// sem responder por 5 s e o reiniciava, várias vezes seguidas (22/11/2026: as duas pilhas tiradas no travamento
// estavam no Log -> fflush -> WriteFile, chamado pelo vidro real).
static std::mutex g_logMx, g_logDisco;
static std::condition_variable g_logCv;
static std::wstring g_logFila;
static void LogGrava() {  // o que está na fila vai para o arquivo (só uma thread grava de cada vez)
    std::wstring s;
    { std::lock_guard<std::mutex> l(g_logMx); s.swap(g_logFila); }
    if (s.empty() || !g_log) return;
    std::lock_guard<std::mutex> d(g_logDisco);
    fputws(s.c_str(), g_log); fflush(g_log);
}
static void EsperaAjustes();
static void LogDescarrega() { EsperaAjustes(); LogGrava(); }  // fim do Shell: o que faltou vai junto (log e ajustes.txt)

void Log(const wchar_t* fmt, ...) {
    if (!g_log) return;
    SYSTEMTIME st; GetLocalTime(&st);
    wchar_t pre[16]; swprintf_s(pre, L"%02d:%02d:%02d ", st.wHour, st.wMinute, st.wSecond);
    va_list a; va_start(a, fmt);
    va_list b; va_copy(b, a);
    int n = _vscwprintf(fmt, a);
    std::wstring linha;
    if (n > 0) { linha.resize((size_t)n + 1); vswprintf_s(linha.data(), linha.size(), fmt, b); linha.resize((size_t)n); }
    va_end(b); va_end(a);
    static std::once_flag once;
    std::call_once(once, [] {
        std::thread([] {
            for (;;) {
                { std::unique_lock<std::mutex> l(g_logMx); g_logCv.wait(l, [] { return !g_logFila.empty(); }); }
                LogGrava();
            }
        }).detach();
    });
    {
        std::lock_guard<std::mutex> l(g_logMx);
        if (g_logFila.size() < 4 * 1024 * 1024) { g_logFila += pre; g_logFila += linha; g_logFila += L'\n'; }  // disco parado de vez: não cresce sem fim
    }
    g_logCv.notify_one();
}

// g_settings é lido de várias threads (vidro, índice, ilha, widgets...) enquanto a interface relê o arquivo
// (LoadSettings troca o mapa inteiro): sem trava, a leitura podia pegar o mapa no meio da troca e derrubar o Shell
static SRWLOCK g_settingsLock = SRWLOCK_INIT;
std::wstring shell::Setting(const wchar_t* key, const wchar_t* def) {
    AcquireSRWLockShared(&g_settingsLock);
    auto it = g_settings.find(key);
    std::wstring r = it != g_settings.end() ? it->second : (def ? def : L"");
    ReleaseSRWLockShared(&g_settingsLock);
    return r;
}

static std::wstring SettingsPath() {
    PWSTR p = nullptr;
    std::wstring f;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, 0, nullptr, &p))) { f = std::wstring(p) + L"\\Shell"; CoTaskMemFree(p); }
    CreateDirectoryW(f.c_str(), nullptr);
    return f + L"\\ajustes.txt";
}

// O ajustes.txt vai para o disco numa thread (como o log). Gravando aqui, cada mudança (Dock, Central de Controle,
// Launchpad, widgets...) esperava o disco na thread da interface: num HD com o antivírus olhando, 20 a 200 ms de tela
// parada a cada clique (issue #10, Core i3 com HD). O valor vale na hora (g_settings); o arquivo segue logo depois, e
// várias mudanças seguidas viram uma gravação só. Quem relê o arquivo (LoadSettings) e a saída do Shell esperam a fila.
static std::mutex g_ajMx;
static std::condition_variable g_ajCv;
// só as chaves mudadas (issue #258): a gravação relê o arquivo e aplica as mudanças por cima. Gravar o mapa inteiro da
// memória apagava as linhas postas no arquivo depois de o Shell ler (à mão, por outro app ou por uma versão mais nova)
static std::map<std::wstring, std::wstring> g_ajMapa;
static bool g_ajTem = false, g_ajOcupado = false;
static void EsperaAjustes() {
    std::unique_lock<std::mutex> l(g_ajMx);
    g_ajCv.wait_for(l, std::chrono::seconds(3), [] { return !g_ajTem && !g_ajOcupado; });
}
void shell::SetSetting(const wchar_t* key, const std::wstring& value) {
    AcquireSRWLockExclusive(&g_settingsLock);
    g_settings[key] = value;
    ReleaseSRWLockExclusive(&g_settingsLock);
    // na thread de gravação, atômico (.tmp + troca): quem lê no meio não vê o arquivo vazio
    { std::lock_guard<std::mutex> l(g_ajMx); g_ajMapa[key] = value; g_ajTem = true; }
    static std::once_flag umaVez;
    std::call_once(umaVez, [] {
        std::thread([] {
            for (;;) {
                std::map<std::wstring, std::wstring> m;
                {
                    std::unique_lock<std::mutex> l(g_ajMx);
                    g_ajCv.wait(l, [] { return g_ajTem; });
                    m.swap(g_ajMapa); g_ajTem = false; g_ajOcupado = true;
                }
                std::map<std::wstring, std::wstring> tudo;
                if (!ajarq::Ler(SettingsPath(), tudo)) { AcquireSRWLockShared(&g_settingsLock); tudo = g_settings; ReleaseSRWLockShared(&g_settingsLock); }
                for (auto& kv : m) tudo[kv.first] = kv.second;
                ajarq::Gravar(SettingsPath(), tudo);
                { std::lock_guard<std::mutex> l(g_ajMx); g_ajOcupado = false; }
                g_ajCv.notify_all();
            }
        }).detach();
    });
    g_ajCv.notify_all();
}

// Calculadora (Calculadora.exe) no lugar da Calculadora do Windows: Launchpad, Spotlight e Dock passam
// o alvo (AUMID, atalho ou .exe) por aqui. Sem o Calculadora.exe, segue a do Windows (devolve false).
bool shell::OpenCalculator(const std::wstring& target) {
    std::wstring t = target;
    for (auto& c : t) c = towlower(c);
    auto ends = [&](const wchar_t* s) { size_t n = wcslen(s); return t.size() >= n && t.compare(t.size() - n, n, s) == 0; };
    bool calc = t.find(L"microsoft.windowscalculator") != std::wstring::npos || t == L"calc.exe" || t == L"calc" ||
                ends(L"\\calc.exe") || ends(L"calculatorapp.exe") || ends(L"\\calculadora.exe") || ends(L"\\wacoscalculator.exe");
    if (!calc) return false;
    std::wstring exe = shell::dir + L"\\" EXE_CALCULATOR;
    if (GetFileAttributesW(exe.c_str()) == INVALID_FILE_ATTRIBUTES) return false;
    shell::Abrir(L"open", exe.c_str());
    return true;
}

// Monitor de Atividade (MonitorAtividade.exe); sem ele, o Gerenciador de Tarefas do Windows
void shell::OpenMonitor() {
    std::wstring exe = shell::dir + L"\\" EXE_MONITOR;
    if (GetFileAttributesW(exe.c_str()) == INVALID_FILE_ATTRIBUTES) exe = L"taskmgr.exe";
    shell::Abrir(L"open", exe.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}

// Forçar Encerrar Aplicativos (WacOSForceQuit.exe); sem ele, o Monitor de Atividade
void shell::OpenForceQuit(bool memory) {
    std::wstring exe = shell::dir + L"\\" EXE_FORCEQUIT;
    if (GetFileAttributesW(exe.c_str()) == INVALID_FILE_ATTRIBUTES) { shell::OpenMonitor(); return; }
    AllowSetForegroundWindow(ASFW_ANY);  // aberta pela pressão de memória, sem clique: precisa vir para a frente
    shell::Abrir(L"open", exe.c_str(), memory ? L"--memoria" : nullptr, nullptr, SW_SHOWNORMAL);
}

bool shell::PastaProtegida(const std::wstring& path0) {
    std::wstring p = path0;
    while (p.size() > 3 && (p.back() == L'\\' || p.back() == L'/')) p.pop_back();
    if (p.size() <= 3) return true;  // "C:\\", "C:" ou vazio
    for (const KNOWNFOLDERID* id : { &FOLDERID_Profile, &FOLDERID_Desktop, &FOLDERID_Documents, &FOLDERID_Downloads, &FOLDERID_Pictures,
                                     &FOLDERID_Music, &FOLDERID_Videos, &FOLDERID_SkyDrive, &FOLDERID_Public, &FOLDERID_PublicDesktop,
                                     &FOLDERID_PublicDocuments, &FOLDERID_PublicDownloads, &FOLDERID_RoamingAppData, &FOLDERID_LocalAppData,
                                     &FOLDERID_Windows, &FOLDERID_ProgramFiles, &FOLDERID_ProgramFilesX86, &FOLDERID_UserProfiles }) {
        PWSTR k = nullptr;
        if (SUCCEEDED(SHGetKnownFolderPath(*id, 0, nullptr, &k)) && k) {
            bool igual = !_wcsicmp(k, p.c_str());
            CoTaskMemFree(k);
            if (igual) return true;
        }
    }
    for (auto& c : nuvem::PastasOneDrive()) if (!_wcsicmp(c.caminho.c_str(), p.c_str())) return true;
    return false;
}

void shell::Sound(const wchar_t* name) {
    std::wstring root = shell::dir.substr(0, shell::dir.find_last_of(L'\\'));  // a pasta do projeto (bin fica dentro dela)
    PlaySoundW((root + L"\\sons\\mac\\" + name + L".wav").c_str(), nullptr, SND_FILENAME | SND_ASYNC | SND_NODEFAULT);
}

void shell::OpenSettings(const std::wstring& page) {
    std::wstring args = page.empty() ? L"" : (page.rfind(L"ms-settings:", 0) == 0 ? page : L"--pagina=" + page);
    shell::Abrir(L"open", (shell::dir + L"\\" EXE_SETTINGS).c_str(), args.c_str());
}

// ShellExecute numa thread: na thread da interface ele chegou a segurar o Shell 3,2 s (abrir o Ajustes pela Ilha com o
// disco ocupado; pilha de 22/11/2026 19:54, issue #32). A thread espera o ShellExecute terminar (SEE_MASK_NOASYNC).
std::wstring shell::PastaDoApp(const std::wstring& alvo) {
    auto pastaDoExe = [](std::wstring p) -> std::wstring {
        if (p.size() > 1 && p.front() == L'"') p = p.substr(1, p.find(L'"', 1) - 1);
        if (p.size() < 5 || _wcsicmp(p.c_str() + p.size() - 4, L".exe") || p.find(L":\\") == std::wstring::npos) return L"";
        size_t b = p.find_last_of(L'\\');
        return b == std::wstring::npos ? L"" : p.substr(0, b);
    };
    if (std::wstring d = pastaDoExe(alvo); !d.empty()) return d;
    // item da pasta Aplicativos ou atalho: o caminho do programa que ele abre (System.Link.TargetParsingPath)
    std::wstring r;
    IShellItem2* it = nullptr;
    if (SUCCEEDED(SHCreateItemFromParsingName(alvo.c_str(), nullptr, IID_PPV_ARGS(&it)))) {
        PWSTR t = nullptr;
        if (SUCCEEDED(it->GetString(PKEY_Link_TargetParsingPath, &t)) && t) { r = pastaDoExe(t); CoTaskMemFree(t); }
        it->Release();
    }
    return r;
}

void shell::Abrir(const wchar_t* verb, const wchar_t* file, const wchar_t* args, const wchar_t* dir, int show) {
    if (!file) return;
    AllowSetForegroundWindow(ASFW_ANY);  // o app aberto pela thread vem para a frente como antes
    std::wstring v = verb ? verb : L"", f = file, a = args ? args : L"", d = dir ? dir : L"";
    if (d.empty() && f.size() > 4 && !_wcsicmp(f.c_str() + f.size() - 4, L".exe")) d = shell::PastaDoApp(f);  // a pasta do programa (issue #38)
    bool temVerbo = verb != nullptr;
    std::thread([v, f, a, d, show, temVerbo] {
        HRESULT ci = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
        SHELLEXECUTEINFOW se{ sizeof(se) };
        se.fMask = SEE_MASK_NOASYNC;
        se.lpVerb = temVerbo ? v.c_str() : nullptr;
        se.lpFile = f.c_str();
        se.lpParameters = a.empty() ? nullptr : a.c_str();
        se.lpDirectory = d.empty() ? nullptr : d.c_str();
        se.nShow = show;
        if (!ShellExecuteExW(&se)) Log(L"abrir: não abriu %ls (%lu)", f.c_str(), GetLastError());
        if (SUCCEEDED(ci)) CoUninitialize();
    }).detach();
}

// trabalho feito numa thread devolve o resultado para a interface (dock: a Lixeira cheia ou vazia)
static const UINT WM_NA_INTERFACE = WM_APP + 60;
void shell::NaInterface(std::function<void()> f) {
    auto* p = new std::function<void()>(std::move(f));
    if (!g_msg || !PostMessageW(g_msg, WM_NA_INTERFACE, 0, (LPARAM)p)) delete p;
}

static void SyncWindhawkCornerRadius() {
    const bool liquid = shell::Setting(L"liquid_glass", L"0") == L"1";
    const bool golden = liquid && shell::Setting(L"golden_gate", L"0") == L"1";
    const bool leopard = !liquid && shell::Setting(L"leopard", L"0") == L"1";

    DWORD targetRadius = 12, targetSmall = 6;
    const wchar_t* themeName = L"Sequoia";
    if (liquid && !golden) { targetRadius = 26; targetSmall = 12; themeName = L"Tahoe"; }
    else if (liquid && golden) { targetRadius = 16; targetSmall = 8; themeName = L"Golden Gate"; }
    else if (leopard) { targetRadius = 4; targetSmall = 4; themeName = L"Leopard"; }

    const wchar_t* modPath = L"SOFTWARE\\Windhawk\\Engine\\Mods\\custom-corner-radius";
    const wchar_t* settingsPath = L"SOFTWARE\\Windhawk\\Engine\\Mods\\custom-corner-radius\\Settings";

    HKEY hSettingsRead = nullptr;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, settingsPath, 0, KEY_QUERY_VALUE, &hSettingsRead) != ERROR_SUCCESS)
        return;  // Windhawk or custom-corner-radius mod not installed

    DWORD curRadius = 0xFFFFFFFFu, curSmall = 0xFFFFFFFFu, sz = sizeof(DWORD), type = 0;
    bool haveCur =
        RegQueryValueExW(hSettingsRead, L"radius", nullptr, &type, (LPBYTE)&curRadius, &sz) == ERROR_SUCCESS && type == REG_DWORD;
    sz = sizeof(DWORD);
    bool haveSmall =
        RegQueryValueExW(hSettingsRead, L"smallRadius", nullptr, &type, (LPBYTE)&curSmall, &sz) == ERROR_SUCCESS && type == REG_DWORD;
    RegCloseKey(hSettingsRead);

    if (haveCur && haveSmall && curRadius == targetRadius && curSmall == targetSmall)
        return;

    HKEY hSettings = nullptr;
    LSTATUS st = RegOpenKeyExW(HKEY_LOCAL_MACHINE, settingsPath, 0, KEY_SET_VALUE, &hSettings);
    if (st != ERROR_SUCCESS) {
        static bool loggedDenied = false;
        if (!loggedDenied) {
            loggedDenied = true;
            Log(L"windhawk: sem permissão para gravar custom-corner-radius (err=%ld); execute Enable-WindhawkThemeSync.ps1 como Admin", (long)st);
        }
        return;
    }
    RegSetValueExW(hSettings, L"radius", 0, REG_DWORD, (const BYTE*)&targetRadius, sizeof(targetRadius));
    RegSetValueExW(hSettings, L"smallRadius", 0, REG_DWORD, (const BYTE*)&targetSmall, sizeof(targetSmall));
    RegCloseKey(hSettings);

    HKEY hMod = nullptr;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, modPath, 0, KEY_QUERY_VALUE | KEY_SET_VALUE, &hMod) == ERROR_SUCCESS) {
        FILETIME ft{};
        GetSystemTimeAsFileTime(&ft);
        ULARGE_INTEGER uli{};
        uli.LowPart = ft.dwLowDateTime;
        uli.HighPart = ft.dwHighDateTime;
        DWORD nowUnix = (DWORD)((uli.QuadPart - 116444736000000000ULL) / 10000000ULL);
        DWORD prevTime = 0, psz = sizeof(prevTime), ptype = 0;
        if (RegQueryValueExW(hMod, L"SettingsChangeTime", nullptr, &ptype, (LPBYTE)&prevTime, &psz) == ERROR_SUCCESS && ptype == REG_DWORD && nowUnix <= prevTime)
            nowUnix = prevTime + 1;
        RegSetValueExW(hMod, L"SettingsChangeTime", 0, REG_DWORD, (const BYTE*)&nowUnix, sizeof(nowUnix));
        RegCloseKey(hMod);
    }
    Log(L"windhawk: custom-corner-radius -> %ls (radius=%lu, smallRadius=%lu)", themeName, (unsigned long)targetRadius, (unsigned long)targetSmall);
}

static void LoadSettings(bool apply=true) {
    EsperaAjustes();  // uma gravação nossa ainda na fila: ela vai antes (senão a releitura traria o valor antigo)
    PWSTR p = nullptr;
    if (FAILED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, 0, nullptr, &p))) return;
    std::wstring f = std::wstring(p) + L"\\Shell\\ajustes.txt";
    CoTaskMemFree(p);
    // Do zero a cada leitura: uma linha tirada do arquivo (ajuste de volta ao padrão) continuava valendo com o valor
    // antigo até reiniciar o Shell (23/11/2026: ocultar=1 apagado deixava o Dock sem reserva na área de trabalho).
    // Linhas de qualquer tamanho (apps_ordem passava de 512 caracteres e era cortada).
    std::map<std::wstring, std::wstring> novo;
    if (!ajarq::Ler(f, novo)) return;
    AcquireSRWLockExclusive(&g_settingsLock);
    g_settings.swap(novo);
    ReleaseSRWLockExclusive(&g_settingsLock);
    if(apply) {
        backdrop::Reload();  // Transparência e Efeitos (Liquid Glass, reduzir transparência, tinta)
        SyncWindhawkCornerRadius();
    }
    anim::reduceMotion = shell::Setting(L"reduzir_movimento", L"0") == L"1";
    int pct = _wtoi(shell::Setting(L"anim_velocidade", L"100").c_str());
    anim::speedScale = std::clamp(pct > 0 ? pct / 100.0f : 1.0f, 0.25f, 3.0f);
    cantos_tela::Sync(nullptr);
    sem_windows::Sync();
    falhas::Sync();
    mouse_atalhos::Sync();
}

// ---- barra de tarefas do Windows: escondida enquanto o shell roda
static void HideTaskbars() {
    if (shell::nativo) return;  // nativo: a barra do Windows é o próprio Shell (a MacBarra a mantém escondida)
    EnumWindows([](HWND h, LPARAM) -> BOOL {
        wchar_t c[64]; GetClassNameW(h, c, 64);
        if ((!wcscmp(c, L"Shell_TrayWnd") || !wcscmp(c, L"Shell_SecondaryTrayWnd")) && !apps::IsShellWindow(h)) {
            // sem esperar o Explorador: travado ou ainda subindo, ele segurava o Shell aqui (o vigia reiniciava o
            // Shell em ciclo, 09/11/2026)
            if (IsWindowVisible(h)) ShowWindowAsync(h, SW_HIDE);
            if (std::find(g_hiddenBars.begin(), g_hiddenBars.end(), h) == g_hiddenBars.end()) g_hiddenBars.push_back(h);
        }
        return TRUE;
    }, 0);
}

// A barra do Explorador que ele mostra de novo (Win, notificação, Explorador reiniciado) some na hora. Antes só o tique de
// 1 s a escondia: ela "aparecia às vezes" por até um segundo (issue #40)
static void CALLBACK OnBarraWindows(HWINEVENTHOOK, DWORD, HWND h, LONG obj, LONG child, DWORD, DWORD) {
    if (obj != OBJID_WINDOW || child != CHILDID_SELF || g_quitting || shell::nativo || !h) return;
    wchar_t c[32] = {}; GetClassNameW(h, c, 32);
    if (wcscmp(c, L"Shell_TrayWnd") && wcscmp(c, L"Shell_SecondaryTrayWnd")) return;
    DWORD pid = 0; GetWindowThreadProcessId(h, &pid);
    if (pid == GetCurrentProcessId() || apps::IsShellWindow(h)) return;
    ShowWindowAsync(h, SW_HIDE);
    if (std::find(g_hiddenBars.begin(), g_hiddenBars.end(), h) == g_hiddenBars.end()) g_hiddenBars.push_back(h);
}

static void ShowTaskbars() {
    for (HWND h : g_hiddenBars) if (IsWindow(h)) ShowWindowAsync(h, SW_SHOWNOACTIVATE);
    g_hiddenBars.clear();
    // issue #37 (a barra do Windows sumia ao sair): o Explorador que reiniciou com o Shell aberto cria uma barra nova,
    // que não está na lista acima. Toda barra do Explorador escondida volta.
    EnumWindows([](HWND h, LPARAM) -> BOOL {
        wchar_t c[64] = {}; GetClassNameW(h, c, 64);
        if ((!wcscmp(c, L"Shell_TrayWnd") || !wcscmp(c, L"Shell_SecondaryTrayWnd")) && !apps::IsShellWindow(h) && !IsWindowVisible(h)) {
            DWORD pid = 0; GetWindowThreadProcessId(h, &pid);
            if (pid != GetCurrentProcessId()) ShowWindowAsync(h, SW_SHOWNOACTIVATE);
        }
        return TRUE;
    }, 0);
}

// Barra do Windows nos outros monitores: só esconder não segurava (o Explorador a mostrava de novo e ela
// reservava espaço). Enquanto o Shell roda, desliga "Mostrar a barra de tarefas em todos os monitores"
// (HKCU ...\Explorer\Advanced\MMTaskbarEnabled = 0, a mesma chave da Configuração do Windows). O valor de antes
// fica em ajustes.txt (barra_windows_monitores_antes: 0, 1 ou "x" = não existia) e volta ao sair.
static const wchar_t* MM_KEY = L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\Advanced";

static void TellExplorerTray() {  // o Explorador relê o ajuste da barra (como a Configuração faz)
    std::thread([] {
        EnumWindows([](HWND h, LPARAM) -> BOOL {
            wchar_t c[64] = {}; GetClassNameW(h, c, 64);
            if (!wcscmp(c, L"Shell_TrayWnd") && !apps::IsShellWindow(h))
                SendMessageTimeoutW(h, WM_SETTINGCHANGE, 0, (LPARAM)L"TraySettings", SMTO_ABORTIFHUNG, 1000, nullptr);
            return TRUE;
        }, 0);
    }).detach();
}

// Barra do Windows em "ocultar automaticamente" (issue #37): com ela escondida pelo Shell, o Explorador devolvia a área
// de trabalho para a tela inteira ~6 vezes por segundo, o Shell punha a dele de volta, e as janelas maximizadas eram
// reencaixadas a cada vez (as travadas). Ao sair, a barra ficava num estado estranho e não voltava. Enquanto o Shell
// roda, o ocultar automático fica desligado (a barra está escondida de qualquer jeito) e volta ao sair; o estado de
// antes fica em ajustes.txt (barra_windows_ocultar_antes).
static UINT_PTR EstadoDaBarra(bool set, UINT_PTR estado) {
    APPBARDATA d{ sizeof(d) };
    d.lParam = (LPARAM)estado;
    return SHAppBarMessage(set ? ABM_SETSTATE : ABM_GETSTATE, &d);
}
static void OcultarAutomaticoOff() {
    UINT_PTR st = EstadoDaBarra(false, 0);
    if (!(st & ABS_AUTOHIDE)) return;
    if (shell::Setting(L"barra_windows_ocultar_antes", L"").empty())
        shell::SetSetting(L"barra_windows_ocultar_antes", std::to_wstring((unsigned)st));
    EstadoDaBarra(true, st & ~(UINT_PTR)ABS_AUTOHIDE);
    Log(L"barra do Windows: ocultar automaticamente desligado enquanto o Shell roda (estado %u)", (unsigned)st);
}
static void OcultarAutomaticoRestore() {
    std::wstring before = shell::Setting(L"barra_windows_ocultar_antes", L"");
    if (before.empty()) return;
    EstadoDaBarra(true, (UINT_PTR)_wtoi(before.c_str()));
    shell::SetSetting(L"barra_windows_ocultar_antes", L"");
    Log(L"barra do Windows: ocultar automaticamente devolvido (estado %ls)", before.c_str());
}

static void SecondaryTaskbarsOff() {
    if (shell::nativo) return;
    OcultarAutomaticoOff();
    DWORD v = 0, cb = sizeof(v);
    bool had = RegGetValueW(HKEY_CURRENT_USER, MM_KEY, L"MMTaskbarEnabled", RRF_RT_REG_DWORD, nullptr, &v, &cb) == ERROR_SUCCESS;
    if (had && v == 0) return;  // já desligado (pelo usuário ou por nós antes)
    if (shell::Setting(L"barra_windows_monitores_antes", L"").empty())
        shell::SetSetting(L"barra_windows_monitores_antes", had ? std::to_wstring(v) : L"x");
    DWORD zero = 0;
    if (RegSetKeyValueW(HKEY_CURRENT_USER, MM_KEY, L"MMTaskbarEnabled", REG_DWORD, &zero, sizeof(zero)) == ERROR_SUCCESS) {
        Log(L"registro: HKCU\\%ls\\MMTaskbarEnabled = 0 (antes: %ls) - barra do Windows só no monitor principal", MM_KEY, had ? std::to_wstring(v).c_str() : L"não existia");
        TellExplorerTray();
    }
}

static void SecondaryTaskbarsRestore() {
    OcultarAutomaticoRestore();
    std::wstring before = shell::Setting(L"barra_windows_monitores_antes", L"");
    if (before.empty()) return;
    if (before == L"x") RegDeleteKeyValueW(HKEY_CURRENT_USER, MM_KEY, L"MMTaskbarEnabled");
    else { DWORD v = (DWORD)_wtoi(before.c_str()); RegSetKeyValueW(HKEY_CURRENT_USER, MM_KEY, L"MMTaskbarEnabled", REG_DWORD, &v, sizeof(v)); }
    shell::SetSetting(L"barra_windows_monitores_antes", L"");
    Log(L"registro: MMTaskbarEnabled devolvido (%ls)", before == L"x" ? L"apagado, não existia" : before.c_str());
    TellExplorerTray();
}

// Área de trabalho de cada monitor: a barra de menus em cima (todos têm a sua) e o Dock embaixo (só no
// monitor dele). O SPI_SETWORKAREA vale para o monitor que contém o retângulo.
std::vector<HWND> shell::AlheiasNoTopo() {
    std::vector<HWND> v;  // de cima para baixo
    DWORD eu = GetCurrentProcessId();
    for (HWND w = GetTopWindow(nullptr); w && v.size() < 32; w = GetWindow(w, GW_HWNDNEXT)) {
        if (!(GetWindowLongW(w, GWL_EXSTYLE) & WS_EX_TOPMOST)) break;  // acabou a faixa das "sempre por cima"
        if (!IsWindowVisible(w)) continue;
        DWORD pid = 0; GetWindowThreadProcessId(w, &pid);
        if (pid == eu) break;  // daqui para baixo já estavam abaixo das nossas
        DWORD cloak = 0; DwmGetWindowAttribute(w, DWMWA_CLOAKED, &cloak, sizeof(cloak));
        if (cloak) continue;
        wchar_t c[64] = {}; GetClassNameW(w, c, 64);
        if (!wcscmp(c, L"tooltips_class32") || !wcscmp(c, L"#32768") || !wcscmp(c, L"Shell_TrayWnd") || !wcscmp(c, L"Shell_SecondaryTrayWnd")) continue;
        if (!wcscmp(c, L"Windows.UI.Core.CoreWindow")) {
            wchar_t t[128] = {}; GetWindowTextW(w, t, 128); _wcslwr_s(t);
            if (wcsstr(t, L"notification") || wcsstr(t, L"notifica")) continue;
        }
        RECT r; if (!GetWindowRect(w, &r) || r.right - r.left < 2 || r.bottom - r.top < 2) continue;
        v.push_back(w);
    }
    return v;
}

void shell::DevolveAlheias(const std::vector<HWND>& v) {
    for (auto it = v.rbegin(); it != v.rend(); ++it)  // de baixo para cima: a de cima termina por cima
        if (IsWindow(*it) && IsWindowVisible(*it))
            SetWindowPos(*it, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER | SWP_ASYNCWINDOWPOS);
}

RECT shell::WorkAreaFor(HMONITOR hm) {
    MONITORINFO mi{ sizeof(mi) };
    if (!GetMonitorInfoW(hm, &mi)) return {};
    RECT want = mi.rcMonitor;
    want.top += menubar::ReservedOn(hm);  // secundário sem barra (barra_todos_monitores=0): o topo é das janelas
    if (hm == dock::MonitorHandle()) {  // o Dock na borda escolhida (Ajustes > Posição na tela)
        int r = dock::ReservedHeight();
        if (dock::Posicao() == 1) want.left += r;
        else if (dock::Posicao() == 2) want.right -= r;
        else want.bottom -= std::max(r, menubar::ReservedBottom(hm));  // barra embaixo: com o Dock oculto, a altura dela
    }
    return want;
}

void shell::ApplyWorkArea() {
    if (g_quitting) return;
    // Keep the work area stable during the short native desktop slide; the
    // periodic shell tick reapplies it after the transition.
    if(mesas::SwitchVisualPending()&&!bloqueio::Active())return;
    static ULONGLONG lastTrayCheck=0;auto now=GetTickCount64();
    if(!shell::nativo&&!mesa::Standalone()&&now-lastTrayCheck>=1000){lastTrayCheck=now;OcultarAutomaticoOff();}
    struct Ctx { HMONITOR dock; bool changed; } ctx{ dock::MonitorHandle(), false };
    EnumDisplayMonitors(nullptr, nullptr, [](HMONITOR hm, HDC, LPRECT, LPARAM p) -> BOOL {
        auto* c = (Ctx*)p;
        MONITORINFO mi{ sizeof(mi) };
        if (!GetMonitorInfoW(hm, &mi)) return TRUE;
        RECT want=displaypolicy::Work(mi.rcMonitor,shell::WorkAreaFor(hm)),cur=mi.rcWork;
        (void)c;
        if (EqualRect(&want, &cur)) return TRUE;
        static int times;
        Log(L"área de trabalho estava %d,%d-%d,%d; agora %d,%d-%d,%d (vez %d)", cur.left, cur.top, cur.right, cur.bottom,
            want.left, want.top, want.right, want.bottom, ++times);
        // Sem SPIF_SENDCHANGE: o aviso geral fazia o Explorador recalcular e desfazer (briga a cada 2 s).
        SystemParametersInfoW(SPI_SETWORKAREA, 0, &want, 0);
        c->changed = true;
        return TRUE;
    }, (LPARAM)&ctx);
    if (!ctx.changed) return;
    // Avisa só as janelas dos apps: o DefWindowProc reencaixa as maximizadas na área nova.
    EnumWindows([](HWND h, LPARAM) -> BOOL {
        if (!IsWindowVisible(h) || apps::IsShellWindow(h)) return TRUE;
        wchar_t c[64]; GetClassNameW(h, c, 64);
        if (!wcscmp(c, L"Shell_TrayWnd") || !wcscmp(c, L"Shell_SecondaryTrayWnd") || mesa::IsDeskClass(c)) return TRUE;
        // estacionada pelo Organizador Visual: reencaixada, a maximizada voltaria para a tela
        DWORD cloak=0;DwmGetWindowAttribute(h,DWMWA_CLOAKED,&cloak,sizeof(cloak));
        if (!cloak && IsZoomed(h) && !palco::Estacionada(h) && !mesas::Busy()) PostMessageW(h,WM_SETTINGCHANGE,SPI_SETWORKAREA,0);
        return TRUE;
    }, 0);
}

static void Restore() {
    if (g_quitting) return;
    g_quitting = true;
    tray::Stop();
    menus::Stop();
    dialogs::Stop();
    janelas::Stop();
    encaixe::Stop();
    memoria::Stop();
    barras::Stop();
    sombras::Stop();
    alertas::Stop();
    progresso::Stop();  // as janelas de progresso do Windows voltam para a tela
    if (!shell::nativo) {  // no nativo a tela de bloqueio continua do Windows (não foi trocada)
        bloqueio::Stop();  // Win+L volta para o Windows (política apagada)
        mesa::Stop(!g_crashed && !g_sessionEnding);  // sem Explorador: ele volta (ao cair, quem abre é o vigia)
    } else mesa::Stop(true);  // nativo: a nossa mesa some e a do Explorador (que ficou atrás) reaparece
    revelar::Stop();  // janelas que estavam nas bordas voltam
    ponteiro::Stop();  // o cursor volta ao tamanho do esquema
    palco::Stop();    // Organizador Visual: as janelas escondidas por ele voltam
    genio::Stop();    // a animação de minimizar do Windows volta como estava
    cantos_tela::Stop();
    falhas::Stop();
    aviso_jogo::Stop();
    mouse_atalhos::Stop();
    copiados::Stop();
    emoji::Stop();
    sem_windows::DevolverTudo();
    notificacoes::Stop();  // o banner de notificação do Windows volta
    ShowTaskbars();
    SecondaryTaskbarsRestore();
    // os outros monitores voltam inteiros (a barra do Windows, se voltar lá, reserva o espaço dela)
    EnumDisplayMonitors(nullptr, nullptr, [](HMONITOR hm, HDC, LPRECT, LPARAM) -> BOOL {
        MONITORINFO mi{ sizeof(mi) };
        if (GetMonitorInfoW(hm, &mi) && !(mi.dwFlags & MONITORINFOF_PRIMARY)) SystemParametersInfoW(SPI_SETWORKAREA, 0, &mi.rcMonitor, 0);
        return TRUE;
    }, 0);
    SystemParametersInfoW(SPI_SETWORKAREA, 0, &g_origWork, SPIF_SENDCHANGE);
    Log(L"saindo: barra do Windows e área de trabalho devolvidas");
}

// Saindo de verdade (não o reiniciar): o WacOS fecha por inteiro (issue #37: depois de sair, o Win+E e as pastas
// ainda abriam o Finder, e o Finder reserva e a Captura residente continuavam abertos, escondidos).
// As pastas voltam para o Explorador e finder_volta=1 faz o Shell, ao abrir de novo, devolvê-las ao Finder (o mesmo
// caminho do "Desligar o WacOS"). Quem desligou "Abrir pastas no Finder" à mão (finder_padrao=0) não é mexido.
static void SaiPorInteiro() {
    static UINT capMsg = RegisterWindowMessageW(L"SequoiaCaptura");
    if (HWND w = FindWindowW(L"SequoiaCapturaMsg", nullptr)) PostMessageW(w, capMsg, 0, 0);  // wParam 0 = sair
    if (HWND w = FindWindowW(L"ArquivosJanela", L"​ArquivosReserva"))  // a reserva nunca foi usada: não tem nada do usuário
        PostThreadMessageW(GetWindowThreadProcessId(w, nullptr), WM_QUIT, 0, 0);
    std::wstring finder = shell::dir + L"\\" EXE_FINDER;
    if (shell::Setting(L"finder_padrao", L"1") == L"1" && GetFileAttributesW(finder.c_str()) != INVALID_FILE_ATTRIBUTES) {
        shell::SetSetting(L"finder_volta", L"1");
        std::wstring cmd = L"\"" + finder + L"\" --padrao off --quieto";
        STARTUPINFOW si{ sizeof(si) }; si.dwFlags = STARTF_USESHOWWINDOW; si.wShowWindow = SW_HIDE;
        PROCESS_INFORMATION pi{};
        if (CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, shell::dir.c_str(), &si, &pi)) {
            WaitForSingleObject(pi.hProcess, 3000);  // antes de uma atualização abrir o Shell novo (que religa)
            CloseHandle(pi.hThread); CloseHandle(pi.hProcess);
            Log(L"saindo: pastas e Win+E de volta ao Explorador (o Finder volta ao abrir o WacOS)");
        }
    }
}

void shell::Quit(const wchar_t* why) {
    Log(L"pedido para sair: %ls", why);
    mesas::EndSplit();
    if(mesas::SplitInProgress()){Log(L"split: exit pending; shell quit deferred, retry after pair restoration");return;}
    if (wcscmp(why, L"reiniciar")) SaiPorInteiro();
    pastas::Stop();
    limites::Stop();
    bloqueio::Fallback();  // saiu com a tela travada (ex.: Ctrl+Alt+Shift+F12): o Windows bloqueia
    Restore();
    PostQuitMessage(0);
}

static LONG WINAPI OnCrash(EXCEPTION_POINTERS* ep) {
    HMODULE mod = nullptr;
    void* at = ep->ExceptionRecord->ExceptionAddress;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCWSTR)at, &mod);
    wchar_t name[MAX_PATH] = L"?"; if (mod) GetModuleFileNameW(mod, name, MAX_PATH);
    Log(L"ERRO 0x%08X em %ls+0x%llX", ep->ExceptionRecord->ExceptionCode, name, (unsigned long long)((BYTE*)at - (BYTE*)mod));
    bloqueio::Fallback();  // caiu com a tela travada: o Windows bloqueia de verdade
    g_crashed = true;
    Restore();  // nunca deixar o usuário sem barra de tarefas
    return EXCEPTION_CONTINUE_SEARCH;
}

// Finder reserva: um Arquivos.exe já inicializado e escondido. Abrir uma pasta, o Win+E ou a janela
// de Abrir/Salvar entregam o pedido a ele (aparece na hora); quando é usado, preparamos outro.
// Captura de Tela (WacOSScreenshot.exe) sempre aberta e escondida: a mira do Win+Shift+4 aparece na hora
bool shell::SoDock() { static int v = -1; if (v < 0) v = shell::Setting(L"modo", L"completo") == L"dock" ? 1 : 0; return v == 1; }

static void EnsureScreenshot() {
    static DWORD lastSpawn;
    if (g_quitting || !g_capturaExe || FindWindowW(L"SequoiaCapturaMsg", nullptr)) return;
    if (lastSpawn && GetTickCount() - lastSpawn < 10000) return;
    lastSpawn = GetTickCount();
    std::wstring cmd = L"\"" + shell::dir + L"\\" EXE_SCREENSHOT L"\" /residente";
    STARTUPINFOW si{ sizeof(si) };
    PROCESS_INFORMATION pi{};
    std::thread([cmd, si, pi]() mutable {  // como o Finder reserva: abrir programa espera o disco
        if (CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) {
            CloseHandle(pi.hProcess); CloseHandle(pi.hThread);
            Log(L"Captura de Tela residente aberta");
        }
    }).detach();
}

// pedido do atalho: 3 tela inteira, 4 região/janela, 5 barra de ferramentas; clip = Ctrl seguro
static void Screenshot(int kind, bool clip) {
    static UINT msg = RegisterWindowMessageW(L"SequoiaCaptura");
    if (HWND w = FindWindowW(L"SequoiaCapturaMsg", nullptr)) {
        DWORD pid = 0; GetWindowThreadProcessId(w, &pid);
        AllowSetForegroundWindow(pid);
        PostMessageW(w, msg, kind, clip ? 1 : 0);
        return;
    }
    std::wstring args = L"/" + std::to_wstring(kind) + (clip ? L" /c" : L"");
    shell::Abrir(L"open", (shell::dir + L"\\" EXE_SCREENSHOT).c_str(), args.c_str(), nullptr, SW_SHOWNORMAL);
    Log(L"Captura de Tela aberta agora (%ls)", args.c_str());
}

void shell::AbrirFinder(const std::wstring& args) {
    if (shell::nativo) {
        HMODULE m = GetModuleHandleW(L"MacFinder.dll");
        auto pedir = m ? (BOOL(WINAPI*)(const wchar_t*))GetProcAddress(m, "FinderPedir") : nullptr;
        if (pedir && pedir(args.c_str())) { Log(L"Finder (nativo): %ls", args.c_str()); return; }
        Log(L"Finder nativo indisponível, abrindo o exe: %ls", args.c_str());
    }
    shell::Abrir(L"open", (shell::dir + L"\\" EXE_FINDER).c_str(), args.c_str(), nullptr, SW_SHOWNORMAL);
}

static void EnsureReserve() {
    if (shell::nativo) return;  // no nativo a reserva é a janela do Finder dentro do explorer (MacFinder.dll)
    static DWORD lastSpawn;
    if (g_quitting || FindWindowW(L"ArquivosJanela", L"​ArquivosReserva")) return;
    if (lastSpawn && GetTickCount() - lastSpawn < 4000) return;  // um por vez
    lastSpawn = GetTickCount();
    std::wstring cmd = L"\"" + shell::dir + L"\\" EXE_FINDER L"\" --reserva";
    STARTUPINFOW si{ sizeof(si) };
    si.dwFlags = STARTF_USESHOWWINDOW; si.wShowWindow = SW_HIDE;
    PROCESS_INFORMATION pi{};
    // numa thread: com o disco cheio o CreateProcess levou 2,9 s e a interface esperava (pilha de 22/11/2026, 15:25)
    std::thread([cmd, si, pi]() mutable {
        if (CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) {
            CloseHandle(pi.hProcess); CloseHandle(pi.hThread);
            Log(L"Finder reserva preparado");
        }
    }).detach();
}

// Pré-carga: lê os .exe dos outros apps do projeto para o cache de arquivos do Windows (memória de
// espera, que o sistema devolve quando precisa). Assim o primeiro clique abre como se já tivesse sido
// aberto antes, sem deixar nenhum processo rodando. Prioridade de fundo, depois que o Shell está pronto.
// os painéis que montam coisa cara na primeira abertura: prepara com o Shell já parado, na thread
// principal (o compositor e a GPU são dela)
static void CALLBACK WarmPanels(HWND, UINT, UINT_PTR id, DWORD) {
    KillTimer(nullptr, id);
    missioncontrol::Warm();
    launchpad::Warm();
}

static void PreloadApps() {
    SetTimer(nullptr, 0, 4000, WarmPanels);
    std::thread([] {
        SetThreadPriority(GetCurrentThread(), THREAD_MODE_BACKGROUND_BEGIN);
        Sleep(3000);
        static const wchar_t* files[] = { EXE_SETTINGS, EXE_NOTES, EXE_CALCULATOR, EXE_TERMINAL, EXE_MONITOR, DLL_WINDOW32 };
        std::vector<char> buf(1 << 20);
        size_t total = 0;
        for (auto* f : files) {
            HANDLE h = CreateFileW((shell::dir + L"\\" + f).c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr,
                                   OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
            if (h == INVALID_HANDLE_VALUE) continue;
            DWORD got = 0;
            while (ReadFile(h, buf.data(), (DWORD)buf.size(), &got, nullptr) && got) total += got;
            CloseHandle(h);
        }
        Log(L"pré-carga: %zu KB dos apps no cache", total / 1024);
        SetThreadPriority(GetCurrentThread(), THREAD_MODE_BACKGROUND_END);
    }).detach();
}

// App da frente cobrindo o monitor inteiro (vídeo, jogo, F11): Dock e barra de menus somem, como no Mac.
// Per-monitor Z-order, not global foreground focus. Ignore shell and nonactivating overlays.
static bool FullCandidate(HWND h){
    if(!h||!IsWindowVisible(h)||IsIconic(h)||GetAncestor(h,GA_ROOT)!=h)return false;
    DWORD cloak=0;if(SUCCEEDED(DwmGetWindowAttribute(h,DWMWA_CLOAKED,&cloak,sizeof(cloak)))&&cloak)return false;
    auto ex=GetWindowLongPtrW(h,GWL_EXSTYLE);
    return !(ex&(WS_EX_TRANSPARENT|WS_EX_NOACTIVATE|WS_EX_TOOLWINDOW));
}
using FullMap=std::map<HMONITOR,HWND>;
static FullMap ScanFullscreen(){
    struct Monitor {HMONITOR id;RECT screen;bool decided=false;};
    struct Scan {std::vector<Monitor> monitors;FullMap full;HWND fg;};
    Scan c{};c.fg=GetAncestor(GetForegroundWindow(),GA_ROOT);
    EnumDisplayMonitors(nullptr,nullptr,[](HMONITOR hm,HDC,LPRECT r,LPARAM l)->BOOL{
        ((Scan*)l)->monitors.push_back({hm,*r,false});return TRUE;
    },(LPARAM)&c);
    EnumWindows([](HWND h,LPARAM l)->BOOL{
        auto& c=*(Scan*)l;
        if(!IsWindowVisible(h)||IsIconic(h))return TRUE;
        wchar_t cls[64]{};GetClassNameW(h,cls,64);
        if(!wcscmp(cls,L"Shell_TrayWnd")||!wcscmp(cls,L"Shell_SecondaryTrayWnd"))return TRUE;
        bool desk=mesa::IsDeskClass(cls);
        if(!desk&&(!FullCandidate(h)||shell::Nossa(h)||apps::IsShellWindow(h)))return TRUE;
        RECT r{};if(!GetWindowRect(h,&r))return TRUE;
        bool maximized=IsZoomed(h)||GetPropW(h,L"MacJanelaAmpliada")||GetPropW(h,L"WacOS.SpaceFrame.v1");
        bool all=true;
        for(auto& m:c.monitors){
            if(m.decided)continue;
            bool focusHere=h==c.fg&&MonitorFromWindow(h,MONITOR_DEFAULTTONEAREST)==m.id;
            auto state=displaypolicy::Classify(r,m.screen,desk,maximized,focusHere);
            if(state==displaypolicy::State::Full)c.full.emplace(m.id,h);
            if(state!=displaypolicy::State::Skip)m.decided=true;
            if(!m.decided)all=false;
        }
        return all?FALSE:TRUE;
    },(LPARAM)&c);
    return c.full;
}
// Jogo/vídeo em tela cheia no monitor `mon` (ou o Windows em modo "não incomodar": Direct3D exclusivo,
// apresentação): os banners de notificação não aparecem, só vão para a Central. Uma janela "sempre no topo" por cima
// do jogo tirava ele da tela cheia (17/11/2026, Fortnite caindo a cada notificação).
bool shell::DisplayFullscreen(HMONITOR mon){return mon&&(mesas::SplitFullscreen(mon)||ScanFullscreen().count(mon)!=0);}
bool shell::NaoIncomodar(HMONITOR mon) {
    QUERY_USER_NOTIFICATION_STATE q{};
    if (SUCCEEDED(SHQueryUserNotificationState(&q)) && (q == QUNS_RUNNING_D3D_FULL_SCREEN || q == QUNS_PRESENTATION_MODE || q == QUNS_BUSY))
        return true;
    auto full=ScanFullscreen();return mon?full.count(mon)!=0:!full.empty();
}

// Com mais de um monitor, só some o que está no monitor do app em tela cheia (a barra daquele monitor; o Dock
// se ele estiver lá). Tela travada: tudo some.
// Maximize and green-button zoom are menu-bar presentation states, not
// exclusive fullscreen: keep smart Dock and notification policy independent.
static bool IsMenuMaximized(HWND h) {
    if(!h||!IsWindowVisible(h)||IsIconic(h)||apps::IsShellWindow(h)||shell::Nossa(h))return false;
    wchar_t cls[64]={};GetClassNameW(h,cls,64);
    if(mesa::IsDeskClass(cls)||!wcscmp(cls,L"Shell_TrayWnd")||!wcscmp(cls,L"Shell_SecondaryTrayWnd"))return false;
    DWORD cloak=0;if(SUCCEEDED(DwmGetWindowAttribute(h,DWMWA_CLOAKED,&cloak,sizeof(cloak)))&&cloak)return false;
    if(GetWindowLongPtrW(h,GWL_EXSTYLE)&(WS_EX_TOOLWINDOW|WS_EX_NOACTIVATE))return false;
    return IsZoomed(h)||GetPropW(h,L"MacJanelaAmpliada")||GetPropW(h,L"WSM.WacOS.Fullscreen.v1")||GetPropW(h,L"WacOS.SpaceFrame.v1");
}
static void CheckFullscreen() {
    HWND fg=GetForegroundWindow();
    bool locked=bloqueio::Active();
    if(!locked&&mesas::SwitchVisualPending())return;
    static HWND lastFull=nullptr,lastFocus=nullptr;
    static ULONGLONG lastScan=0;static FullMap scanned;
    auto now=GetTickCount64();
    if(locked){scanned.clear();lastScan=0;}
    else if(fg!=lastFocus||now-lastScan>=200){scanned=ScanFullscreen();lastScan=now;}
    auto full=scanned;
    lastFocus=fg;
    if(!locked)if(auto hm=mesas::SplitMonitor())if(auto h=mesas::SplitFullscreen(hm))full[hm]=h;
    wchar_t cls[64]{};GetClassNameW(fg,cls,64);
    bool transient=!wcscmp(cls,L"ShellBarraDeMenus")||!wcscmp(cls,L"MenuTahoePopup")||!wcscmp(cls,L"MenuTestePopup")||!wcscmp(cls,L"ShellMenuMac");
    if(transient&&lastFull&&IsWindow(lastFull))fg=lastFull;
    if(shell::Nossa(fg)||apps::IsShellWindow(fg)||!fg)if(auto app=mesas::CurrentApp())fg=app;
    HMONITOR fm=fg?MonitorFromWindow(fg,MONITOR_DEFAULTTONEAREST):nullptr;
    const bool wsmFullscreen=fg&&GetPropW(fg,L"WSM.WacOS.Fullscreen.v1");
    // WSM keeps its fullscreen state while the visible top edge is being moved.
    if(wsmFullscreen&&full.count(fm)&&full.at(fm)==fg)full.erase(fm);
    bool fs=!locked&&full.count(fm)!=0;
    if(fs)fg=full.at(fm);
    bool maxbar=!locked&&!fs&&IsMenuMaximized(fg)&&shell::Setting(L"barra_tela_cheia",L"1")==L"1";
    lastFull=maxbar?fg:nullptr;
    if(!maxbar)fm=nullptr;
    std::vector<std::pair<HMONITOR,HWND>> monitors;for(auto& [hm,h]:full)monitors.emplace_back(hm,h);
    bool managedFs = maxbar && fm == dock::MonitorHandle() && (mesas::Managed(fg) || GetPropW(fg, L"WacOS.SpaceFrame.v1"));
    dock::SetFullscreen(locked||full.count(dock::MonitorHandle())!=0||
                        (wsmFullscreen&&fm==dock::MonitorHandle())||managedFs);
    menubar::SetFullscreenMonitors(locked||maxbar,fm,fg,monitors);
    ilha::SetFullscreen(locked);
}

static void CALLBACK OnWinEvent(HWINEVENTHOOK, DWORD ev, HWND h, LONG obj, LONG, DWORD, DWORD) {
    // maximizada por cima da barra/do Dock (issue #24): qualquer janela de topo (a conferência é barata e sai cedo)
    if (ev == EVENT_OBJECT_LOCATIONCHANGE && obj == OBJID_WINDOW && !mesas::Busy() && !shell::nativo && h && GetAncestor(h, GA_ROOT) == h) limites::Maximizada(h);
    if (ev == EVENT_OBJECT_LOCATIONCHANGE && (obj != OBJID_WINDOW || h != GetForegroundWindow())) return;
    if (ev == EVENT_SYSTEM_FOREGROUND) { revelar::Foreground(h); jogo::Foreground(h); }
    CheckFullscreen();
}

static void Changed() {
    if (apps::Refresh()) dock::Update();
    menubar::Update();
}

// Aparência "Automático" (Ajustes do Sistema): claro das 7h às 19h, escuro no resto do dia.
static void AutoAppearance() {
    if (shell::Setting(L"aparencia_auto", L"0") != L"1") return;
    SYSTEMTIME st; GetLocalTime(&st);
    DWORD want = st.wHour >= 7 && st.wHour < 19 ? 1 : 0, cur = 1, cb = sizeof(cur);
    const wchar_t* key = L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize";
    RegGetValueW(HKEY_CURRENT_USER, key, L"AppsUseLightTheme", RRF_RT_REG_DWORD, nullptr, &cur, &cb);
    if (cur == want) return;
    RegSetKeyValueW(HKEY_CURRENT_USER, key, L"AppsUseLightTheme", REG_DWORD, &want, sizeof(want));
    RegSetKeyValueW(HKEY_CURRENT_USER, key, L"SystemUsesLightTheme", REG_DWORD, &want, sizeof(want));
    Log(L"aparência automática: %ls", want ? L"clara" : L"escura");
    // numa thread, como na Central (central.cpp): para todas as janelas, o limite de 200 ms vale para CADA uma ocupada,
    // e a interface do Shell ficava parada esse tempo todo
    std::thread([] { SendMessageTimeoutW(HWND_BROADCAST, WM_SETTINGCHANGE, 0, (LPARAM)L"ImmersiveColorSet", SMTO_ABORTIFHUNG, 200, nullptr); }).detach();
}

// Read user latitude/longitude from WacOS Weather cache (%APPDATA%\Shell\tempo.json),
// falling back to timezone longitude if unavailable.
static void GetUserLatLon(double& latDeg, double& lonDeg) {
    static ULONGLONG lastRead = 0;
    static double cachedLat = 30.0444, cachedLon = 31.2357;
    ULONGLONG now = GetTickCount64();
    if (lastRead && now - lastRead < 600000ULL) { latDeg = cachedLat; lonDeg = cachedLon; return; }
    lastRead = now;
    // Default from Windows timezone offset
    TIME_ZONE_INFORMATION tzi{};
    if (GetTimeZoneInformation(&tzi) != TIME_ZONE_ID_INVALID) {
        cachedLon = -(double)tzi.Bias / 60.0 * 15.0;
    }
    wchar_t appData[MAX_PATH]{};
    if (GetEnvironmentVariableW(L"APPDATA", appData, MAX_PATH)) {
        std::wstring p = std::wstring(appData) + L"\\Shell\\tempo.json";
        FILE* fp = nullptr;
        if (_wfopen_s(&fp, p.c_str(), L"rb") == 0 && fp) {
            char buf[512]{};
            size_t n = fread(buf, 1, sizeof(buf) - 1, fp);
            fclose(fp);
            buf[n] = '\0';
            if (const char* la = strstr(buf, "\"latitude\":")) {
                double v = strtod(la + 11, nullptr);
                if (v >= -90.0 && v <= 90.0) cachedLat = v;
            }
            if (const char* lo = strstr(buf, "\"longitude\":")) {
                double v = strtod(lo + 12, nullptr);
                if (v >= -180.0 && v <= 180.0) cachedLon = v;
            }
        }
    }
    latDeg = cachedLat; lonDeg = cachedLon;
}

// Standard NOAA solar position: returns solar altitude (deg) and azimuth (deg, 0=N, 90=E, 180=S, 270=W).
static void SolarAltAz(double latDeg, double lonDeg, const SYSTEMTIME& utc, double& altDeg, double& azDeg) {
    constexpr double kPi = 3.14159265358979323846;
    constexpr double kDeg = kPi / 180.0;
    int y = utc.wYear, m = utc.wMonth, d = utc.wDay;
    if (m <= 2) { y -= 1; m += 12; }
    int A = y / 100;
    int B = 2 - A + A / 4;
    double dayFrac = (utc.wHour + utc.wMinute / 60.0 + utc.wSecond / 3600.0) / 24.0;
    double jd = floor(365.25 * (y + 4716)) + floor(30.6001 * (m + 1)) + d + dayFrac + B - 1524.5;
    double jc = (jd - 2451545.0) / 36525.0;
    double L0 = fmod(280.46646 + jc * (36000.76983 + 0.0003032 * jc), 360.0);
    if (L0 < 0.0) L0 += 360.0;
    double M = 357.52911 + jc * (35999.05029 - 0.0001537 * jc);
    double e = 0.016708634 - jc * (0.000042037 + 0.0000001267 * jc);
    double Mr = M * kDeg;
    double C = sin(Mr) * (1.914602 - jc * (0.004817 + 0.000014 * jc))
             + sin(2.0 * Mr) * (0.019993 - 0.000101 * jc)
             + sin(3.0 * Mr) * 0.000289;
    double sunLon = L0 + C;
    double omega = 125.04 - 1934.136 * jc;
    double lambda = sunLon - 0.00569 - 0.00478 * sin(omega * kDeg);
    double eps0 = 23.0 + (26.0 + (21.448 - jc * (46.815 + jc * (0.00059 - 0.001813 * jc))) / 60.0) / 60.0;
    double eps = eps0 + 0.00256 * cos(omega * kDeg);
    double epsR = eps * kDeg, lamR = lambda * kDeg, L0r = L0 * kDeg;
    double decl = asin(sin(epsR) * sin(lamR));
    double ty = tan(epsR * 0.5); ty *= ty;
    double eqTime = 4.0 * (180.0 / kPi) * (
        ty * sin(2.0 * L0r) - 2.0 * e * sin(Mr)
        + 4.0 * e * ty * sin(Mr) * cos(2.0 * L0r)
        - 0.5 * ty * ty * sin(4.0 * L0r) - 1.25 * e * e * sin(2.0 * Mr)
    );
    double utcMin = utc.wHour * 60.0 + utc.wMinute + utc.wSecond / 60.0;
    double tst = fmod(utcMin + eqTime + 4.0 * lonDeg, 1440.0);
    if (tst < 0.0) tst += 1440.0;
    double haDeg = tst * 0.25 - 180.0;
    double haR = haDeg * kDeg, latR = latDeg * kDeg;
    double sinAlt = sin(latR) * sin(decl) + cos(latR) * cos(decl) * cos(haR);
    if (sinAlt > 1.0) sinAlt = 1.0; else if (sinAlt < -1.0) sinAlt = -1.0;
    double altR = asin(sinAlt);
    double denom = cos(latR) * cos(altR);
    if (fabs(denom) < 1e-6) denom = 1e-6;
    double cosAz = (sin(decl) - sin(latR) * sinAlt) / denom;
    if (cosAz > 1.0) cosAz = 1.0; else if (cosAz < -1.0) cosAz = -1.0;
    azDeg = acos(cosAz) / kDeg;
    if (haDeg > 0.0) azDeg = 360.0 - azDeg;
    altDeg = altR / kDeg;
}

// Apply wallpaper immediately to WacOS desktop (mesa) and sync Windows SPI_SETDESKWALLPAPER asynchronously
// so 6K JPEGs never block the Shell UI thread for 1-3 seconds.
static std::atomic<uint64_t> g_dynWallSeq{ 0 };
static std::atomic<int> g_spiInFlight{ 0 };
static void ApplyDynamicWallpaperFast(const std::wstring& target) {
    mesa::WallpaperNow(target);
    uint64_t seq = ++g_dynWallSeq;
    g_spiInFlight.fetch_add(1);
    std::thread([target, seq]() {
        static std::mutex spiMx;
        std::lock_guard<std::mutex> lk(spiMx);
        if (seq == g_dynWallSeq.load()) {
            SystemParametersInfoW(SPI_SETDESKWALLPAPER, 0, (void*)target.c_str(), SPIF_UPDATEINIFILE | SPIF_SENDCHANGE);
        }
        g_spiInFlight.fetch_sub(1);
    }).detach();
}

// Auto-switch dynamic wallpaper:
//   - "solar:<path-to-schedule.txt>": 8-16 frame Solar (sun altitude/azimuth) or 24-hour time-of-day progression
//   - "<light>|<dark>": 2-frame Light/Dark automatic theme switch
static void SyncDynamicWallpaper() {
    std::wstring dyn = shell::Setting(L"fundo_dinamico", L"");
    if (dyn.empty()) return;

    if (dyn.rfind(L"solar:", 0) == 0) {
        std::wstring schedPath = dyn.substr(6);
        if (schedPath.empty()) return;

        struct SolarEntry { double a = 0, z = 0, t = 0; int idx = 0; };
        static std::wstring cachedPath;
        static bool cachedIsH24 = false;
        static std::vector<SolarEntry> cachedEntries;
        static ULONGLONG lastEval = 0;

        std::wstring curTag = shell::Setting(L"fundo_dyn_tema", L"");
        ULONGLONG now = GetTickCount64();
        bool force = (schedPath != cachedPath) || curTag.empty();
        if (!force && lastEval && (now - lastEval < 60000ULL)) return;
        lastEval = now;

        if (schedPath != cachedPath) {
            cachedPath = schedPath;
            cachedIsH24 = false;
            cachedEntries.clear();
            FILE* fp = nullptr;
            if (_wfopen_s(&fp, schedPath.c_str(), L"rt") == 0 && fp) {
                char line[256];
                while (fgets(line, sizeof(line), fp)) {
                    const char* p = line;
                    if ((unsigned char)p[0] == 0xEF && (unsigned char)p[1] == 0xBB && (unsigned char)p[2] == 0xBF) p += 3;
                    if (strncmp(p, "type=h24", 8) == 0) cachedIsH24 = true;
                    else if (p[0] == 's' && p[1] == ' ') {
                        SolarEntry e{};
                        if (sscanf_s(p + 2, "%lf %lf %d", &e.a, &e.z, &e.idx) == 3) cachedEntries.push_back(e);
                    } else if (p[0] == 't' && p[1] == ' ') {
                        SolarEntry e{};
                        if (sscanf_s(p + 2, "%lf %d", &e.t, &e.idx) == 2) cachedEntries.push_back(e);
                    }
                }
                fclose(fp);
            }
        }
        if (cachedEntries.empty()) return;

        std::wstring framesDir = schedPath;
        if (auto sl = framesDir.find_last_of(L"\\/"); sl != std::wstring::npos) framesDir.resize(sl);

        // If we already applied a frame from this schedule and the user manually switched to an unrelated wallpaper, stop tracking.
        if (curTag.rfind(L"frame_", 0) == 0 && g_spiInFlight.load() == 0) {
            wchar_t curW[MAX_PATH]{};
            SystemParametersInfoW(SPI_GETDESKWALLPAPER, MAX_PATH, curW, 0);
            if (curW[0] && _wcsnicmp(curW, framesDir.c_str(), framesDir.size()) != 0) {
                shell::SetSetting(L"fundo_dinamico", L"");
                cachedPath.clear();
                return;
            }
        }

        int bestIdx = cachedEntries[0].idx;
        double altDeg = 0.0, azDeg = 0.0;
        if (cachedIsH24) {
            SYSTEMTIME lt{}; GetLocalTime(&lt);
            double frac = (lt.wHour * 3600.0 + lt.wMinute * 60.0 + lt.wSecond) / 86400.0;
            double bestT = -1.0, maxT = -1.0; int maxIdx = bestIdx;
            for (const auto& e : cachedEntries) {
                if (e.t > maxT) { maxT = e.t; maxIdx = e.idx; }
                if (e.t <= frac && e.t > bestT) { bestT = e.t; bestIdx = e.idx; }
            }
            if (bestT < 0.0) bestIdx = maxIdx;
        } else {
            double lat = 30.0444, lon = 31.2357;
            GetUserLatLon(lat, lon);
            SYSTEMTIME utc{}; GetSystemTime(&utc);
            SolarAltAz(lat, lon, utc, altDeg, azDeg);
            constexpr double kDeg = 3.14159265358979323846 / 180.0;
            double a1 = altDeg * kDeg, z1 = azDeg * kDeg;
            double bestDot = -2.0;
            for (const auto& e : cachedEntries) {
                double a2 = e.a * kDeg, z2 = e.z * kDeg;
                double dot = sin(a1) * sin(a2) + cos(a1) * cos(a2) * cos(z1 - z2);
                if (dot > bestDot) { bestDot = dot; bestIdx = e.idx; }
            }
        }

        wchar_t tagBuf[32]; swprintf_s(tagBuf, L"frame_%02d", bestIdx);
        if (curTag == tagBuf) return;
        std::wstring target = framesDir + L"\\" + tagBuf + L".jpg";
        if (GetFileAttributesW(target.c_str()) == INVALID_FILE_ATTRIBUTES) return;
        shell::SetSetting(L"fundo_dyn_tema", tagBuf);
        ApplyDynamicWallpaperFast(target);
        if (cachedIsH24) Log(L"fundo dinamico (24h): %ls (%ls)", tagBuf, target.c_str());
        else Log(L"fundo solar: alt=%.1f az=%.1f -> %ls (%ls)", altDeg, azDeg, tagBuf, target.c_str());
        return;
    }

    size_t bar = dyn.find(L'|');
    if (bar == std::wstring::npos || bar == 0 || bar + 1 >= dyn.size()) return;
    std::wstring lightP = dyn.substr(0, bar), darkP = dyn.substr(bar + 1);
    DWORD claro = 1, cb = sizeof(claro);
    RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                 L"AppsUseLightTheme", RRF_RT_REG_DWORD, nullptr, &claro, &cb);
    std::wstring wantTema = claro ? L"1" : L"0";
    if (shell::Setting(L"fundo_dyn_tema", L"") == wantTema) return;
    if (g_spiInFlight.load() == 0) {
        wchar_t curW[MAX_PATH]{};
        SystemParametersInfoW(SPI_GETDESKWALLPAPER, MAX_PATH, curW, 0);
        // If user switched to a different wallpaper outside dynamic pair, stop tracking this pair.
        if (curW[0] && _wcsicmp(curW, lightP.c_str()) != 0 && _wcsicmp(curW, darkP.c_str()) != 0) {
            shell::SetSetting(L"fundo_dinamico", L"");
            return;
        }
    }
    const std::wstring& target = claro ? lightP : darkP;
    if (GetFileAttributesW(target.c_str()) == INVALID_FILE_ATTRIBUTES) return;
    shell::SetSetting(L"fundo_dyn_tema", wantTema);
    ApplyDynamicWallpaperFast(target);
    Log(L"fundo dinamico: trocado para %ls (%ls)", claro ? L"claro" : L"escuro", target.c_str());
}

static LRESULT CALLBACK MsgProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == WM_NA_INTERFACE) { auto* p = (std::function<void()>*)l; if (p) { (*p)(); delete p; } return 0; }
    // Outro programa (o Explorador, com a barra do Windows escondida ou em ocultar automaticamente) devolveu a área de
    // trabalho para a tela inteira: reaplica a nossa NA HORA. Antes esperava o tique de 1 s, e nesse meio-tempo as
    // janelas maximizadas e os ícones da mesa subiam para baixo da barra de menus e voltavam (issue #1: "a área
    // pula sem parar"). O nosso próprio SPI_SETWORKAREA vai sem aviso (sem SPIF_SENDCHANGE), então não volta aqui.
    if (m == WM_SETTINGCHANGE && !g_quitting && l && _wcsicmp((const wchar_t*)l, L"ImmersiveColorSet") == 0) {
        SyncDynamicWallpaper();
    }
    if (m == WM_SETTINGCHANGE && w == SPI_SETWORKAREA && !g_quitting) {
        static DWORD win = 0; static int n = 0;
        DWORD now = GetTickCount();
        if (now - win > 1000) { win = now; n = 0; }
        if (++n <= 8) shell::ApplyWorkArea();  // no máximo 8 por segundo (se alguém brigar sem parar, não gira em laço)
        // issue #62: a barra do Windows em "ocultar automaticamente" ligada DEPOIS do início (ou no primeiro início, com o
        // Explorador ainda subindo e o estado dela lido vazio) brigava pela área de trabalho: maximizar o Chrome fazia a tela
        // inteira "piscar". A conferência do início (#37) só rodava uma vez e não no modo nativo; agora a briga mesmo
        // (3 ou mais trocas em 1 s) desliga o ocultar automático até o Shell sair (volta sozinho ao sair).
        if (n == 3) OcultarAutomaticoOff();
    }
    static UINT reload = RegisterWindowMessageW(L"ShellAjustesMudaram");
    static UINT openCC = RegisterWindowMessageW(L"ShellAbrirCentral");  // abre/fecha a Central de Controle de fora
    static UINT restart = RegisterWindowMessageW(L"ShellReiniciar");    // reiniciar: sai sem abrir o Explorador e abre o Shell de novo
    if (m == restart && restart) {
        if(g_quitting||shell::nativo)return 0;
        const bool graphicsRecovery=w==0x47505552;
        // o Shell novo abre já (no mesmo caminho: depois de compilar, é a versão nova) e espera este sair
        wchar_t exe[MAX_PATH]; GetModuleFileNameW(nullptr, exe, MAX_PATH);
        std::wstring dir = exe; dir = dir.substr(0, dir.find_last_of(L'\\'));
        std::wstring cmd = std::wstring(L"\"") + exe + L"\" --depois-de " + std::to_wstring(GetCurrentProcessId());
        STARTUPINFOW si{ sizeof(si) }; PROCESS_INFORMATION pi{};
        if (CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, dir.c_str(), &si, &pi)) { CloseHandle(pi.hThread); CloseHandle(pi.hProcess); }
        else {Log(L"reiniciar: não abriu o Shell novo (%lu)", GetLastError());return 0;}
        if(graphicsRecovery){
            ULONGLONG now=GetTickCount64();
            RegSetKeyValueW(HKEY_CURRENT_USER,GraphicsRecoveryKey,GraphicsRecoveryValue().c_str(),REG_QWORD,&now,sizeof(now));
            Log(L"graphics recovery: restarting shell after sustained device/target loss");
        }
        mesa::NoExplorerOnExit();
        tray::SemAvisoAoSair();
        janelas::ManterAoReiniciar();  // as janelas ficam com a barra do Mac (o Shell novo assume; ver janelas::Stop)
        shell::Quit(L"reiniciar");
        return 0;
    }
    if (m == openCC && openCC) { central::Toggle(); return 0; }
    static UINT openNC = RegisterWindowMessageW(L"ShellAbrirNotificacoes");  // abre/fecha a Central de Notificações de fora
    if (m == openNC && openNC) { notificacoes::Toggle(); return 0; }
    static UINT openSP = RegisterWindowMessageW(L"ShellAbrirSpotlight");  // abre/fecha o Spotlight de fora (como o Win+Espaço)
    if (m == openSP && openSP) { PostMessageW(h, WM_APP_SPOTLIGHT, 0, 0); return 0; }
    // abre um painel de fora (fotos do README, testes): 1 Launchpad/Apps, 2 Mission Control, 3..6 Spotlight no modo 1..4,
    // 7 Spotlight, 8 Sobre Este Mac
    static UINT openPanel = RegisterWindowMessageW(L"ShellAbrirPainel");
    if (m == openPanel && openPanel) {
        // pedido de fora: o Windows não deixa o Shell vir para a frente sozinho (o Spotlight e o Launchpad fechavam na
        // hora, sem foco). Entra na fila de entrada da janela da frente enquanto abre, como os alertas fazem.
        HWND fg = GetForegroundWindow();
        DWORD ft = fg ? GetWindowThreadProcessId(fg, nullptr) : 0, me = GetCurrentThreadId();
        bool att = ft && ft != me && AttachThreadInput(me, ft, TRUE);
        if (w == 1) launchpad::Toggle();
        else if (w == 2) missioncontrol::Toggle();
        else if (w >= 3 && w <= 6) spotlight::OpenMode((int)w - 2);
        else if (w == 7) spotlight::Toggle();
        else if (w == 8) sobre::Show();  // Sobre Este Mac
        else if (w == 9) central::Toggle();        // Central de Controle (testes)
        else if (w == 10) notificacoes::Toggle();  // Central de Notificações (testes)
        else if (w == 12) dock::OpenAppsStack();   // Leopard: a pilha Aplicativos (testes)
        else if (w == 13) seletor::Step(1);        // o seletor de apps sem segurar o Alt (testes; 14 fecha)
        else if (w == 14) seletor::Key(VK_ESCAPE);
        else if (w == 15) dock::OpenDownloadsStack();  // a pilha Downloads (testes)
        else if (w == 16) dashboard::Toggle();         // Leopard: Dashboard (Win+F12)
        else if (w == 17) espacos::Toggle();           // Leopard: Spaces (Win+F8)
        else if (w == 18) tempo::Enter();              // Leopard: a viagem no tempo do Time Machine
        else if (w == 11) {  // Quick Look de uma foto do macOS 27 (testes)
            wchar_t p[MAX_PATH] = {}; GetEnvironmentVariableW(L"USERPROFILE", p, MAX_PATH);
            quicklook::Toggle(std::wstring(p) + L"\\Pictures\\Wallpapers macOS\\macOS 27\\macos-27-golden-4096x2160-27635.jpg");
        }
        if (att) AttachThreadInput(me, ft, FALSE);
        return 0;
    }
    if (atualizacao::Handle(m)) return 0;
    if (LRESULT mr; menus::VidroMsg(m, w, l, &mr)) return mr;  // menu de contexto de um app nosso pedindo o vidro
    // Ajustes > Aparência > "Reiniciar o Liquid Glass": refaz o vidro real do zero (se ele desistiu ou travou)
    static UINT redoGlass = RegisterWindowMessageW(L"ShellReiniciarVidro");
    if (m == redoGlass && redoGlass) { backdrop::Restart(); return 1; }
    static UINT capVis = RegisterWindowMessageW(L"ShellCapturaVisivel");  // a Captura de Tela vai tirar a foto
    if (m == capVis && capVis) { backdrop::CaptureVisible(w != 0); return 1; }
    static UINT capDone = RegisterWindowMessageW(L"ShellCapturaFeita");  // a Captura salvou (0) ou copiou (1): aviso na ilha
    if (m == capDone && capDone) { ilha::Captura(w != 0); return 0; }
    if (m == WM_COPYDATA && l && ((COPYDATASTRUCT*)l)->dwData == 0x4C504150 /*'PAPL'*/) {  // Ajustes: papel de parede escolhido
        auto* cd = (COPYDATASTRUCT*)l;
        if (!cd->lpData || cd->cbData < sizeof(wchar_t) || cd->cbData > 4096) return FALSE;
        std::wstring p((const wchar_t*)cd->lpData, cd->cbData / sizeof(wchar_t));
        while (!p.empty() && !p.back()) p.pop_back();
        bool perSpace = shell::Setting(L"wallpaper_all_spaces", L"0") != L"1";
        bool ok = mesas::SetWallpaperForCurrent(p);
        return (perSpace && ok) ? 2 : TRUE;
    }
    if (m == WM_COPYDATA && l && ((COPYDATASTRUCT*)l)->dwData == 0x514C4F4B /*'QLOK'*/) {  // Finder: Quick Look (vazio = fechar)
        auto* cd = (COPYDATASTRUCT*)l;
        if (cd->cbData > 8192) return FALSE;
        std::wstring p = cd->lpData ? std::wstring((const wchar_t*)cd->lpData, cd->cbData / sizeof(wchar_t)) : L"";
        while (!p.empty() && !p.back()) p.pop_back();
        // responde já e abre logo depois: o vídeo leva mais que o tempo de espera do Finder (0,8 s), e ele achava
        // que tinha falhado e abria também o painel antigo dele
        auto* copy = new std::wstring(p);
        PostMessageW(h, WM_APP + 77, 0, (LPARAM)copy);
        return TRUE;
    }
    // 'SIRI': pergunta à Siri (texto UTF-16) vinda de fora (atalhos, scripts, testes); 'BRIL': mostra o brilho n (0-100)
    // na Ilha como se a tela tivesse mudado (teste do aviso num PC de mesa, que não manda o evento do WMI)
    if (m == WM_COPYDATA && l && (((COPYDATASTRUCT*)l)->dwData == 0x49524953 /*'SIRI'*/ || ((COPYDATASTRUCT*)l)->dwData == 0x54524953 /*'SIRT': teste, sem pegar a frente*/ || ((COPYDATASTRUCT*)l)->dwData == 0x41524953 /*'SIRA': abre o campo (teste)*/ || ((COPYDATASTRUCT*)l)->dwData == 0x4C495242 /*'BRIL'*/)) {
        auto* cd = (COPYDATASTRUCT*)l;
        if (!cd->lpData || cd->cbData < sizeof(wchar_t) || cd->cbData > 16384) return FALSE;
        std::wstring t((const wchar_t*)cd->lpData, cd->cbData / sizeof(wchar_t));
        while (!t.empty() && !t.back()) t.pop_back();
        if (cd->dwData == 0x4C495242) { ilha::Brilho(_wtoi(t.c_str())); return TRUE; }
        if (cd->dwData == 0x41524953) { PostMessageW(h, WM_APP + 79, 0, 0); return TRUE; }
        PostMessageW(h, WM_APP + 78, cd->dwData == 0x54524953, (LPARAM)new std::wstring(t));  // depois de responder: quem mandou não fica esperando
        return TRUE;
    }
    if (m == WM_APP + 79) { siri::Abrir(true); return 0; }
    if (m == WM_APP + 78 && l) { std::unique_ptr<std::wstring> q((std::wstring*)l); siri::Perguntar(*q, w != 0); return 0; }
    if (m == WM_APP + 77 && l) {  // o Quick Look pedido pelo Finder (acima)
        std::unique_ptr<std::wstring> p((std::wstring*)l);
        if (p->empty()) quicklook::Close();
        else quicklook::Toggle(*p, false);  // o Finder fica com o foco
        return 0;
    }
    if (m == WM_COPYDATA && l && ((COPYDATASTRUCT*)l)->dwData == 0x414D504C /*'AMPL'*/) {  // MacJanela.dll: ampliar animado
        struct Msg { unsigned long long hwnd; RECT from, to; int flags; COLORREF cap; };
        auto* cd = (COPYDATASTRUCT*)l;
        if (cd->cbData != sizeof(Msg) || !cd->lpData) return FALSE;
        auto* mm = (Msg*)cd->lpData;
        // nativo: janelas de barra própria (flags 8: Chrome, Edge, Electron...) têm a barra do Mac por fora (barras.cpp).
        // A animação usa uma foto da janela de verdade, com a barra e os botões do Windows: por meio segundo as
        // bolinhas sumiam e apareciam os botões antigos (vídeo do usuário de 12/11/2026). Sem animação: muda na hora.
        if (shell::nativo && (mm->flags & 8)) return FALSE;
        if(mesas::Busy()||mesas::Managed((HWND)(UINT_PTR)mm->hwnd))return FALSE;
        return ampliar::Start((HWND)(UINT_PTR)mm->hwnd, mm->from, mm->to, mm->flags, mm->cap) ? TRUE : FALSE;
    }
    static UINT spaceZoom=RegisterWindowMessageW(L"WacOSSpaceZoomLocal");
    if(m==spaceZoom&&spaceZoom)return mesas::QueueZoom((HWND)w)?1:0;
    static UINT ampFoto = RegisterWindowMessageW(L"ShellAmpliarFoto");  // MacJanela.dll: a janela já mudou de tamanho
    if (m == ampFoto && ampFoto) { ampliar::SecondPhoto((HWND)w); return 0; }
    static UINT iconeMudou = RegisterWindowMessageW(L"ShellIconeMudou");  // ícone próprio de um app escolhido/restaurado (apps.cpp)
    if (m == iconeMudou && iconeMudou) { apps::ReloadIcons(); Log(L"ícone próprio: Dock, Alt+Tab e Launchpad recarregados"); return 0; }
    static UINT ampPronto = RegisterWindowMessageW(L"ShellAmpliarPronto");  // a janela já reapareceu
    if (m == ampPronto && ampPronto) { ampliar::Shown((HWND)w); return 0; }
    static UINT menuVerde = RegisterWindowMessageW(L"ShellMenuVerde");  // ponteiro parado no botão verde (DLL ou app nosso)
    if (m == menuVerde && menuVerde) { verde::Show((HWND)w, POINT{ (short)LOWORD(l), (short)HIWORD(l) }); return 0; }
    static UINT taskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");
    if (m == taskbarCreated && taskbarCreated) {
        RegisterShellHookWindow(g_msg);
        HideTaskbars();
        SecondaryTaskbarsOff();
        shell::ApplyWorkArea();
        mesas::PinShell();
        menubar::Displays();
        menubar::Update();
        dock::ReloadSettings();
        Changed();
        Log(L"startup: TaskbarCreated received; re-synced shell hook, work area, Spaces pins, and bars");
        return 0;
    }
    static UINT jAbrir = RegisterWindowMessageW(L"ShellJanelaAbrir");    // WacOSWindow.dll: janela nova, escondida e pintada
    if (m == jAbrir && jAbrir) { abrir::Open((HWND)w, (HWND)l); return 0; }
    static UINT jFechar = RegisterWindowMessageW(L"ShellJanelaFechar");  // WacOSWindow.dll: a janela vai sumir agora
    if (m == jFechar && jFechar) return ampliar::Fechar((HWND)w, l) ? 1 : 0;
    if (m == WM_COPYDATA && l) {  // o Ajustes do Sistema manda "chave=valor": o Shell grava no arquivo que ele mesmo lê
        // (o Ajustes pode estar num contêiner que desvia o %APPDATA% dele para outra cópia do ajustes.txt)
        auto* cd = (COPYDATASTRUCT*)l;
        if (cd->dwData == 0x534A5354 /*'SJST'*/ && cd->lpData && cd->cbData >= sizeof(wchar_t)) {
            std::wstring kv((const wchar_t*)cd->lpData, cd->cbData / sizeof(wchar_t));
            while (!kv.empty() && !kv.back()) kv.pop_back();
            size_t eq = kv.find(L'=');
            if (eq != std::wstring::npos && eq > 0 && eq < 128 && kv.find(L'\n') == std::wstring::npos) {
                shell::SetSetting(kv.substr(0, eq).c_str(), kv.substr(eq + 1));
                PostMessageW(h, reload, 0, 0);
            }
            return TRUE;
        }
    }
    if (m == reload && reload) {  // o Ajustes do Sistema gravou ajustes.txt
        g_macKeys = !shell::SoDock() && shell::Setting(L"atalhos_mac", L"1") == L"1"; g_winHVoz = shell::Setting(L"atalho_win_h", L"ocultar") == L"voz"; g_seletorMac = shell::Setting(L"seletor_mac", L"1") != L"0";
        g_spotAtalho = LeAtalhoSpot(); g_macSpaceArrows = shell::Setting(L"spaces_mac_arrows_local",L"0")==L"1";
        static int lastLiquid = -1;
        if (lastLiquid < 0) lastLiquid = liquid::Leopard() ? 3 : liquid::Golden() ? 2 : liquid::On();
        static int lastTheme = -1;  // 0 Sequoia, 1 Tahoe, 2 Golden Gate, 3 Leopard
        auto themeNow = [] { return liquid::Leopard() ? 3 : liquid::Golden() ? 2 : (int)liquid::On(); };
        if (lastTheme < 0) lastTheme = themeNow();
        LoadSettings();
        SyncDynamicWallpaper();
        ilha::Reload();
        {   // barra_todos_monitores mudou: cria ou tira as barras dos monitores secundários (e a área de trabalho deles)
            static std::wstring lastAll = L"?";
            std::wstring all = shell::Setting(L"barra_todos_monitores", L"1");
            if (lastAll != L"?" && all != lastAll) { menubar::Displays(); dock::ReloadSettings(); }
            lastAll = all;
            static std::wstring lastBaixo = L"?";  // barra de menus em cima ou na linha do Dock (issue #29)
            std::wstring baixo = shell::Setting(L"barra_embaixo", L"0");
            if (baixo != lastBaixo) { menubar::Displays(); dock::ReloadSettings(); }
            lastBaixo = baixo;
            static std::wstring lastAltura = L"?";  // altura da barra de menus (issue #68): a área de trabalho muda junto
            std::wstring altura = shell::Setting(L"barra_altura", L"padrao");
            if (lastAltura != L"?" && altura != lastAltura) { menubar::Displays(); dock::ReloadSettings(); shell::ApplyWorkArea(); }
            lastAltura = altura;
            static std::wstring lastOcultar = L"?";  // ocultar a barra de menus automaticamente (issue #40)
            std::wstring ocultar = shell::Setting(L"barra_ocultar", L"0");
            if (lastOcultar != L"?" && ocultar != lastOcultar) { menubar::Displays(); dock::ReloadSettings(); }
            lastOcultar = ocultar;
            static std::wstring lastLogo = L"?";  // logo da barra (issue #150): maçã ou Windows
            std::wstring logo = shell::Setting(L"logo_barra", L"apple");
            if (lastLogo != L"?" && logo != lastLogo) menubar::Displays();
            lastLogo = logo;
        }
        static int lastLang = -1;
        if (lastLang < 0) lastLang = idioma::Current();
        if (int lang = idioma::FromCode(shell::Setting(L"idioma", L"en")); lang != lastLang) {  // Ajustes > Geral > Idioma
            lastLang = lang;
            idioma::Set(lang);
            apps::Relabel();
            dock::IconsChanged();
            Log(L"idioma: %ls", idioma::Code());
        }
        if ((liquid::Leopard() ? 3 : liquid::Golden() ? 2 : (int)liquid::On()) != lastLiquid) {  // tema Sequoia/Tahoe/Golden Gate/Leopard: outro pacote de ícones
            lastLiquid = liquid::Leopard() ? 3 : liquid::Golden() ? 2 : liquid::On();
            for (auto& a : apps::list) { a.icon.clear(); a.iw = a.ih = 0; a.mac = false; }
            dock::IconsChanged();
            seletor::IconsChanged();
            Log(L"tema mudou: ícones do Dock e do seletor recarregados");
        }
        if (themeNow() != lastTheme) {
            // tema trocado: as janelas com a barra do Mac (WacOSWindow.dll) redesenham já (barra metálica e botões de gel
            // do Leopard, ou de volta) em vez de esperar a próxima ativação
            lastTheme = themeNow();
            EnumWindows([](HWND w, LPARAM msg) -> BOOL {
                if (GetPropW(w, L"MacJanela")) PostMessageW(w, (UINT)msg, 0, 0);
                return TRUE;
            }, (LPARAM)reload);
            Log(L"tema: %d (janelas avisadas)", lastTheme);
            ponteiro::TemaLeopard(lastTheme == 3);  // Leopard: cursor do Mac OS X; saindo, o cursor de antes
        }
        dock::ReloadSettings();
        dock::ApplyTheme();
        menubar::ApplyTheme();
        menubar::Update();
        shell::ApplyWorkArea();
        mesa::SettingsChanged();
        widgets::SettingsChanged();  // Personalizar a Mesa: widgets ligados/desligados
        jogo::Reload();  // modo_jogo e jogos.txt
        palco::Sync();
        // "Clicar no papel de parede para mostrar a mesa" saiu de "Nunca": com o Shell aberto em "Nunca" o gancho do mouse
        // nunca era criado e a opção nova só valia depois de reiniciar (Start não faz nada se já estiver ligado)
        if (!shell::SoDock() && !jogo::Ativo()) revelar::Start();
        return 0;
    }
    if (m == WM_SHELLHOOK && WM_SHELLHOOK) {
        switch (w & 0x7FFF) {
        case HSHELL_WINDOWCREATED: case HSHELL_WINDOWDESTROYED: case HSHELL_WINDOWACTIVATED: case HSHELL_REDRAW:
            if(!g_quitting){static ULONGLONG last=0;auto now=GetTickCount64();if(now-last>=80){last=now;Changed();}else SetTimer(g_msg,8,100,nullptr);}
            if ((w & 0x7FFF) == HSHELL_REDRAW && (w & 0x8000)) {  // HSHELL_FLASH: app pedindo atenção
                apps::Refresh();
                if (App* a = apps::OfWindow((HWND)l)) { a->attentionAt = GetTickCount(); dock::Update(); }
            }
            break;
        case HSHELL_GETMINRECT: {  // para onde a janela encolhe ao minimizar: o Dock, antes da Lixeira
            auto* shi = (SHELLHOOKINFO*)l;
            RECT r{};
            if (shi && genio::OnMinRect(shi->hwnd, &r)) { shi->rc = r; return TRUE; }  // o gênio já começou, com a janela ainda na tela
            r = dock::MinimizeTarget(shi ? shi->hwnd : nullptr);
            if (shi && r.right > r.left) { shi->rc = r; SetTimer(g_msg, 7, 450, nullptr); return TRUE; }  // e o Dock se atualiza logo depois
            break;
        }
        }
        return 0;
    }
    switch (m) {
    case WM_TIMER:
        if(w==8){KillTimer(g_msg,8);Changed();return 0;}
        if (w == 7) { KillTimer(g_msg, 7); Changed(); return 0; }
        if (w == 1) {
            if(GraphicsRecoveryDue()){PostMessageW(h,restart,0x47505552,0);return 0;}
            static int ticks;
            if (ticks++ % 60 == 0) AutoAppearance();
            SyncDynamicWallpaper();
            Changed(); CheckFullscreen(); HideTaskbars(); shell::ApplyWorkArea(); if (shell::Setting(L"finder_reserva", L"1") == L"1") EnsureReserve(); EnsureScreenshot();
        }
        if (w == 2) {tray::Keepalive();mesas::Pulse();dock::DisplayPulse();dock::PreviewPulse();static bool verified=false;if(!verified&&wcsstr(GetCommandLineW(),L"--spaces-verify-local")){verified=true;mesas::Verify();}}
        if (w == 9) {  // extensões do menu de contexto carregadas cedo: o 1º botão direito na mesa/Spotlight/Launchpad sai rápido
            KillTimer(g_msg, 9);
            wchar_t* p = nullptr; std::wstring desk;
            if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Desktop, 0, nullptr, &p))) { desk = p; CoTaskMemFree(p); }
            std::wstring file;
            WIN32_FIND_DATAW fd; HANDLE fh = desk.empty() ? INVALID_HANDLE_VALUE : FindFirstFileW((desk + L"\\*").c_str(), &fd);
            if (fh != INVALID_HANDLE_VALUE) {
                do if (!(fd.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_HIDDEN))) { file = desk + L"\\" + fd.cFileName; break; }
                while (FindNextFileW(fh, &fd));
                FindClose(fh);
            }
            if (!desk.empty()) ctxmenu::WarmupAsync(desk, file);
        }
        if (w == 12) {  // post-login settle re-sync: fixes first-login races with Explorer/DWM/ImmersiveShell
            KillTimer(g_msg, 12);
            RegisterShellHookWindow(g_msg);
            HideTaskbars();
            SecondaryTaskbarsOff();
            shell::ApplyWorkArea();
            mesas::PinShell();
            tray::Keepalive();
            menubar::Update();
            Changed();
            Log(L"startup: post-login settle re-sync completed");
        }
        return 0;
    case WM_HOTKEY:
        if (w == 2) { copiados::Toggle(); return 0; }
        if (w == 3) { emoji::Toggle(); return 0; }
        shell::Quit(L"atalho Ctrl+Alt+Shift+F12"); return 0;
    case WM_APP_SETTINGS: shell::OpenSettings(L""); return 0;
    case WM_APP_SNAP: {
        HWND fg = GetForegroundWindow();
        if (!fg) return 0;
        if (w == VK_LEFT || w == VK_RIGHT) {
            HWND root = GetAncestor(fg, GA_ROOT);
            if (root && !apps::IsShellWindow(root) && (GetWindowLongW(root, GWL_STYLE) & WS_THICKFRAME)) encaixe::Half(root, w == VK_RIGHT);
            return 0;
        }
        // o "ampliar" do Mac (MacJanela.dll): ocupa a área de trabalho e mantém cantos e sombra
        static UINT zoom = RegisterWindowMessageW(L"MacJanelaAmpliar");
        HWND root=GetAncestor(fg,GA_ROOT);
        if(!root||apps::IsShellWindow(root))return 0;
        bool ampliada = GetPropW(root, L"MacJanelaAmpliada") != nullptr;
        bool nativeMax=IsZoomed(root)!=FALSE;
        bool decorated=GetPropW(root,L"MacJanela")!=nullptr;
        if(w==VK_UP){
            if(!ampliada&&!nativeMax){
                if(mesas::QueueZoom(root))return 0;
                if(decorated)PostMessageW(root,zoom,0,0);
                else if(GetWindowLongW(root,GWL_STYLE)&WS_MAXIMIZEBOX)ShowWindowAsync(root,SW_MAXIMIZE);
            }
        }else if(ampliada)PostMessageW(root,zoom,0,0);
        else if(nativeMax){if(!mesas::QueueZoom(root))ShowWindowAsync(root,SW_RESTORE);}
        else {genio::PrepareMinimize(root);ShowWindowAsync(root,SW_MINIMIZE);}
        return 0;
    }
    case WM_APP_SPACE_NAV: { int dir=(w==VK_LEFT?-1:1); if(missioncontrol::IsOpen())missioncontrol::StepSpace(dir); else mesas::Step(dir); return 0; }
    case WM_APP_MISSION:
        if (launchpad::IsOpen()) launchpad::Toggle();
        missioncontrol::Toggle();
        return 0;
    case WM_APP_EXPOSE: {
        HWND fg = GetForegroundWindow();
        HWND root = fg ? GetAncestor(fg, GA_ROOTOWNER) : nullptr;
        apps::Refresh();
        App* a = root && !apps::IsShellWindow(root) ? apps::OfWindow(root) : nullptr;
        if (!a) { Log(L"Exposé do app: a janela da frente não é de um app do Dock"); return 0; }
        if (launchpad::IsOpen()) launchpad::Toggle();
        missioncontrol::ToggleApp(a->id, a->name);
        return 0;
    }
    case WM_APP_MACKEY: {
        HWND fg = GetForegroundWindow();
        HWND root = fg ? GetAncestor(fg, GA_ROOT) : nullptr;
        if (!root || apps::IsShellWindow(root) || apps::IsShellWindow(GetAncestor(root, GA_ROOTOWNER))) return 0;  // Dock, mesa, painéis
        if (w == 'W') {  // fecha só a janela da frente (o app continua aberto)
            Log(L"atalho Win+W: fechando a janela %p", root);
            PostMessageW(root, WM_SYSCOMMAND, SC_CLOSE, 0);
            return 0;
        }
        apps::Refresh();
        App* a = apps::OfWindow(GetAncestor(root, GA_ROOTOWNER));
        if (!a) a = apps::OfWindow(root);
        if (!a) { Log(L"atalho Win+%lc: janela da frente sem app no Dock", (wchar_t)w); return 0; }
        if (w == 'Q') {
            if (a->finder) return 0;  // como no Mac: o Finder não se encerra
            Log(L"atalho Win+Q: encerrando %ls", a->name.c_str());
            apps::Quit(*a);
        } else {
            Log(L"atalho Win+H: ocultando %ls", a->name.c_str());
            apps::Hide(*a);
        }
        dock::Update();
        return 0;
    }
    case WM_APP_LOCK:
        bloqueio::Lock();  // o bloqueio do Windows (a tela do WacOS saiu)
        return 0;
    case WM_APP_MONITOR:
        apps::EsperaAbrir();  // a tecla foi engolida pelo gancho: o app aberto não ganhava a frente (issue #268)
        if (w == 1) shell::OpenForceQuit(false); else shell::OpenMonitor();
        return 0;
    case WM_APP_SWITCH: seletor::Step((int)(INT_PTR)w); return 0;
    case WM_APP_SWITCH_KEY: seletor::Key((UINT)w); return 0;
    case WM_APP_SWITCH_END: seletor::Release(); return 0;
    case WM_APP_SIRI:
        if (launchpad::IsOpen()) launchpad::Toggle();
        if (spotlight::IsOpen()) spotlight::Toggle();
        shell::LiberaFrente();
        siri::Abrir();
        return 0;
    case WM_APP_SPOTLIGHT:
        if (launchpad::IsOpen()) launchpad::Toggle();
        shell::LiberaFrente();  // permite ao Spotlight vir para a frente e receber o teclado
        spotlight::Toggle();
        return 0;
    case WM_APP_LAUNCHPAD:
        shell::LiberaFrente();  // permite ao Launchpad vir para a frente
        launchpad::Toggle();
        return 0;
    case WM_APP_WINKEY: mesa::WinKey((UINT)w); return 0;
    case WM_APP_QL_NAV: quicklook::Navigate((int)(intptr_t)w, (int)(intptr_t)l); return 0;
    case WM_APP_CAPTURA: Screenshot((int)w, l != 0); return 0;
    case WM_APP_VOLUME:
        if (w == VK_F14 || w == VK_F15) { central::BrilhoPasso(w == VK_F15 ? 1 : -1); return 0; }  // brilho (issue #38)
        if (w == VK_MEDIA_PLAY_PAUSE || w == VK_MEDIA_NEXT_TRACK || w == VK_MEDIA_PREV_TRACK || w == VK_MEDIA_STOP) {  // issue #37
            atalhos::MediaCommand(L"", L"", w == VK_MEDIA_NEXT_TRACK ? 1 : w == VK_MEDIA_PREV_TRACK ? 2 : w == VK_MEDIA_STOP ? 3 : 0);
            return 0;
        }
        som::Key((UINT)w, l != 0); return 0;
    case WM_SYSCOMMAND:
        if ((w & 0xFFF0) == SC_TASKLIST) {  // Ctrl+Esc com o Shell como Taskman (sem Explorador): Launchpad
            shell::LiberaFrente();
            launchpad::Toggle();
            return 0;
        }
        break;
    case WM_QUERYENDSESSION: return TRUE;
    case WM_ENDSESSION: if (w) { Log(L"fim da sessão do Windows"); g_sessionEnding = true; Restore(); } return 0;
    }
    return DefWindowProcW(h, m, w, l);
}

int AjudanteRodar(const wchar_t* cmd);  // ajudante.cpp: --sair, --aplicar-cursor... (para os scripts do instalador)

// On a fresh Explorer-backed logon, wait before creating any composition surfaces or hooks.
static void WaitForExplorerGraphics(){
    wchar_t configured[512]{};DWORD cb=sizeof(configured);
    if(RegGetValueW(HKEY_LOCAL_MACHINE,L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\Winlogon",L"Shell",RRF_RT_REG_SZ,nullptr,configured,&cb)==ERROR_SUCCESS
        &&_wcsicmp(configured,L"explorer.exe")&&_wcsicmp(configured,L"explorer"))return;
    if(shell::Setting(L"explorer",L"fundo")==L"0")return;
    auto age=[](DWORD pid)->ULONGLONG{
        FILETIME c{},e{},k{},u{},now{};HANDLE p=OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION,FALSE,pid);
        if(!p)return 0;BOOL ok=GetProcessTimes(p,&c,&e,&k,&u);CloseHandle(p);if(!ok)return 0;
        GetSystemTimeAsFileTime(&now);ULARGE_INTEGER a{},b{};a.LowPart=c.dwLowDateTime;a.HighPart=c.dwHighDateTime;b.LowPart=now.dwLowDateTime;b.HighPart=now.dwHighDateTime;
        return b.QuadPart>a.QuadPart?(b.QuadPart-a.QuadPart)/10000000:0;
    };
    auto start=GetTickCount64();DWORD previous=0;RECT prev{};int stable=0;
    while(GetTickCount64()-start<45000){
        HWND desk=GetShellWindow();DWORD pid=0;GetWindowThreadProcessId(desk,&pid);
        HWND tray=FindWindowW(L"Shell_TrayWnd",nullptr);DWORD tp=0;GetWindowThreadProcessId(tray,&tp);
        BOOL comp=FALSE;MONITORINFO mi{sizeof(mi)};
        bool ready=desk&&pid&&pid==tp&&age(pid)>=8&&SUCCEEDED(DwmIsCompositionEnabled(&comp))&&comp&&
          GetMonitorInfoW(MonitorFromPoint({0,0},MONITOR_DEFAULTTOPRIMARY),&mi)&&mi.rcMonitor.right>mi.rcMonitor.left;
        if(ready&&pid==previous&&EqualRect(&prev,&mi.rcMonitor))++stable;else stable=0;
        previous=pid;prev=mi.rcMonitor;
        if(stable>=3){Log(L"startup: Explorer and display stable after %llu ms",GetTickCount64()-start);return;}
        Sleep(500);
    }
    Log(L"startup: readiness timeout; starting with bounded fallback");
}
int WINAPI wWinMain(HINSTANCE hi, HINSTANCE, PWSTR, int) {
    if (int r = AjudanteRodar(GetCommandLineW()); r >= 0) return r;
    if (migrar::TrocarPeloNovo()) return 0;  // nome velho (SequoiaShell.exe): o WacOSShell.exe ao lado assume
    if (const wchar_t* a = wcsstr(GetCommandLineW(), L"--depois-de ")) {  // reinício: espera o Shell antigo sair (até 20 s)
        if (HANDLE old = OpenProcess(SYNCHRONIZE, FALSE, wcstoul(a + 12, nullptr, 10))) { WaitForSingleObject(old, 20000); CloseHandle(old); }
    }
    if (bloqueio::Watchdog(GetCommandLineW())) return 0;  // vigia da tela de bloqueio (outro processo)
    if (mesa::Watchdog(GetCommandLineW())) return 0;      // vigia da mesa: Shell caiu sem Explorador → abre o Explorador
    if (wcsstr(GetCommandLineW(), L"--bloqueio-png ")) {  // imagem de teste da tela de bloqueio
        SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
        OleInitialize(nullptr);
        LoadSettings();  // o tema (Tahoe/Sequoia) e o idioma valem também na imagem de teste
        if (ui::Init()) bloqueio::RenderPng(GetCommandLineW());
        return 0;
    }
    if (wcsstr(GetCommandLineW(), L"--senha-bloqueio")) {  // define a senha própria da tela de bloqueio
        SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
        return bloqueio::SetPasswordUi(hi);
    }
    if (wcsstr(GetCommandLineW(), L"--testar-bloqueio")) {  // a tela de bloqueio por ~3,5 s, sem conferir senha
        SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
        OleInitialize(nullptr);
        LoadSettings(false);
        if (!ui::Init()) return 1;
        LoadSettings();
        return bloqueio::Preview(hi);
    }
    if (wcsstr(GetCommandLineW(), L"--testar-boot")) { SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2); return boot::Preview(hi); }
    HANDLE single = CreateMutexW(nullptr, TRUE, L"ShellProprioUmaInstancia");
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        // reinício: o Shell antigo ainda não largou (preso no relatório de erro do Windows, por exemplo).
        // Antes o novo desistia e ficava sem Shell nenhum; agora espera ele sair (até 60 s)
        DWORD w = wcsstr(GetCommandLineW(), L"--depois-de ") && single ? WaitForSingleObject(single, 60000) : WAIT_TIMEOUT;
        if (w != WAIT_OBJECT_0 && w != WAIT_ABANDONED) return 0;
    }
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    shell::inst = hi;
    wchar_t exe[MAX_PATH]; GetModuleFileNameW(nullptr, exe, MAX_PATH);
    shell::dir = exe; shell::dir = shell::dir.substr(0, shell::dir.find_last_of(L'\\'));
    // o log da sessão anterior fica em shell-anterior.log (o vigia escreve lá o motivo de um reinício)
    MoveFileExW((shell::dir + L"\\shell.log").c_str(), (shell::dir + L"\\shell-anterior.log").c_str(), MOVEFILE_REPLACE_EXISTING);
    g_log = _wfsopen((shell::dir + L"\\shell.log").c_str(), L"w, ccs=UTF-8", _SH_DENYNO);
    Log(L"Shell iniciando");
    LoadSettings(false);
    WaitForExplorerGraphics();
    OleInitialize(nullptr);
    ctxmenu::Init(hi, nullptr);  // sem log: o menu gravava e esperava o disco na thread da interface (mesma trava do arquivo do Log)
    if (!ui::Init()) { Log(L"erro: Direct2D/DirectWrite"); return 1; }
    LoadSettings();
    migrar::Registro();  // caminhos com o nome velho (Sequoia) no registro do Windows (depois dos ajustes: grava um)
    // Voltando depois de "Desligar o WacOS" (Ajustes > Geral): o desligar mandou as pastas e o Win+E de volta para o
    // Explorador (finder_padrao=0). Abrir o WacOS de novo devolve ao Finder; antes o 0 ficava e o Win+E abria o
    // Explorador até apagar os ajustes (issue #1). Quem desligar "Abrir pastas no Finder" à mão continua com o 0.
    if (shell::Setting(L"finder_volta", L"") == L"1") {
        shell::SetSetting(L"finder_volta", L"");
        std::wstring finder = shell::dir + L"\\" EXE_FINDER;
        if (GetFileAttributesW(finder.c_str()) != INVALID_FILE_ATTRIBUTES) {
            shell::SetSetting(L"finder_padrao", L"1");
            shell::Abrir(L"open", finder.c_str(), L"--quieto --padrao on", nullptr, SW_HIDE);
            Log(L"finder: de volta depois do Desligar (finder_padrao=1, --padrao on)");
        }
    }
    boot::Show(hi);  // tela de inicialização do Mac (só logo depois do login)
    SetUnhandledExceptionFilter(OnCrash);
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &g_origWork, 0);

    simbolo::Dir() = shell::dir.substr(0, shell::dir.find_last_of(L'\\')) + L"\\icones\\simbolos";  // SF Symbols da barra de menus
    apps::Load(shell::dir + L"\\" EXE_FINDER);
    apps::Refresh();

    WNDCLASSW mc{}; mc.lpfnWndProc = MsgProc; mc.hInstance = hi; mc.lpszClassName = L"ShellMensagens";
    RegisterClassW(&mc);
    g_msg = CreateWindowExW(WS_EX_TOOLWINDOW, mc.lpszClassName, L"", WS_POPUP, 0, 0, 0, 0, nullptr, nullptr, hi, nullptr);
    apps::ours.push_back(g_msg);
    // os menus de contexto dos apps (Finder...) pedem o vidro mesmo com o Shell como administrador
    ChangeWindowMessageFilterEx(g_msg, RegisterWindowMessageW(L"WacOSMenuVidro"), MSGFLT_ALLOW, nullptr);
    atualizacao::Start(g_msg);  // aviso de versão nova no GitHub (90 s depois e a cada 6 h)
    boot::Progress(0.2f);

    if (!menubar::Create(hi) || !dock::Create(hi) || !launchpad::Create(hi) || !missioncontrol::Create(hi) || !central::Create(hi) || !spotlight::Create(hi) || !alertas::Create(hi) || !sobre::Create(hi) || !seletor::Create(hi) || !som::Create(hi)) { Log(L"erro criando as janelas"); Restore(); return 1; }
    // "Só Dock e barra de menus" (Reddit, anybody001): o que não é a barra nem o Dock fica de fora (ver shell::SoDock)
    const bool soDock = shell::SoDock();
    if (soDock) Log(L"modo: só Dock e barra de menus (a área de trabalho, o Alt+Tab, as pastas e as barras de título ficam com o Windows)");
    instalados::Start();  // programa instalado ou removido: o Spotlight e o Launchpad releem os apps
    indice::Start();  // índice de arquivos do Spotlight (thread de fundo)
    if (!soDock) revelar::Start();  // clique no vazio da área de trabalho mostra a mesa
    if (!soDock) ponteiro::Start();  // sacudir o mouse: o ponteiro cresce para achar
    ponteiro::TemaLeopard(liquid::Leopard());  // tema Leopard: o cursor do Mac OS X (ou devolve o de antes)
    genio::Create(hi);  // efeito gênio ao minimizar
    cantos_tela::Sync(hi);
    sem_windows::Iniciar();
    falhas::Sync();
    aviso_jogo::Start();
    mouse_atalhos::Sync();
    copiados::Create(hi);
    emoji::Create(hi);
    palco::Recupera();  // o Shell caiu com janelas estacionadas: voltam antes de tudo
    if (!soDock) palco::Sync();  // Organizador Visual (Stage Manager), se ligado
    if (!soDock) widgets::Create(hi);  // widgets na mesa (abaixo de todas as janelas)
    if (!soDock) bloqueio::Create(hi); // optional custom lock; native Win+L remains untouched
    notificacoes::Create(hi);  // Central de Notificações (clique no relógio da barra de menus)
    ilha::Create(hi);  // Ilha Dinâmica (ajuste ilha=1)
    if (!soDock) notarapida::Create(hi);  // canto inferior direito: Nota Rápida
    if (!soDock) progresso::Create(hi);  // copiar/mover/apagar: a janela de progresso do Finder no lugar da do Windows
    if (!soDock) cantos::Start();         // Cantos Ativos (Mission Control, mesa, Launchpad... por canto)
    jogo::Start();           // Modo Jogo: jogo na frente desliga o que mais pesa (vidro real, ganchos do mouse...)
    leve::Start();           // Modo leve: PC fraco ou na bateria (sem vidro real, ~60 quadros/s); vigia tomada/bateria
    brilho::Start();         // brilho da tela do notebook na Ilha (issue #39)
    boot::Progress(0.7f);
    tray::Start([] { menubar::Update(); });
    mesa::Start(hi, g_msg);  // ajuste explorer=0: a mesa é nossa e o explorer.exe sai (só Dock: a do Windows, mas o vigia fica)
    menus::Start();
    if (!soDock) dialogs::Start();
    if (!soDock && GetFileAttributesW(L"C:\\Users\\Public\\MacInjecao-desligada.txt")==INVALID_FILE_ATTRIBUTES) janelas::Start();
    if (!soDock) barras::Start();  // Full Shell also needs external fallback for custom title bars.
    if (!soDock) encaixe::Start();  // arrastar até a borda: metade, quarto, preencher (com a prévia)
    if (!soDock) memoria::Start();  // pressão de memória, soneca de apps (App Nap), memória descartável
    if (!soDock) pastas::Start();  // janelas de pasta do Explorador viram o Finder
    limites::Start();  // janelas não cruzam a barra de menus nem o Dock
    if (!soDock) sombras::Start();
    HideTaskbars();
    if (!shell::nativo) SetWinEventHook(EVENT_OBJECT_SHOW, EVENT_OBJECT_SHOW, nullptr, OnBarraWindows, 0, 0, WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
    SecondaryTaskbarsOff();  // barra do Windows nos outros monitores: desligada enquanto o Shell roda
    shell::ApplyWorkArea();

    WM_SHELLHOOK = RegisterWindowMessageW(L"SHELLHOOK");
    RegisterShellHookWindow(g_msg);
    RegisterHotKey(g_msg, 1, MOD_CONTROL | MOD_ALT | MOD_SHIFT | MOD_NOREPEAT, VK_F12);  // era Q: fácil de apertar sem querer
    RegisterHotKey(g_msg, 2, MOD_CONTROL | MOD_ALT | MOD_NOREPEAT, 'V');  // Histórico da Área de Transferência
    RegisterHotKey(g_msg, 3, MOD_CONTROL | MOD_ALT | MOD_NOREPEAT, 'E');  // Emojis e Símbolos
    // só Dock: a tecla Windows, o Alt+Tab e a captura de tela ficam com o Windows (o gancho só deixa passar)
    g_fullHook = !soDock && shell::Setting(L"tecla_windows_launchpad", L"1") == L"1";
    g_macKeys = !soDock && shell::Setting(L"atalhos_mac", L"1") == L"1"; g_winHVoz = shell::Setting(L"atalho_win_h", L"ocultar") == L"voz"; g_seletorMac = shell::Setting(L"seletor_mac", L"1") != L"0";
    g_spotAtalho = LeAtalhoSpot(); g_macSpaceArrows = shell::Setting(L"spaces_mac_arrows_local",L"0")==L"1";
    g_capturaExe = !soDock && GetFileAttributesW((shell::dir + L"\\" EXE_SCREENSHOT).c_str()) != INVALID_FILE_ATTRIBUTES;
    if (!soDock) EnsureScreenshot();
    g_volumeKeys = shell::Setting(L"volume_mac", L"1") == L"1";
    if (g_fullHook || g_volumeKeys || (!soDock && shell::Setting(L"bloqueio", L"1") != L"0")) std::thread(KeyThread).detach();  // sem o Launchpad: só barra teclas com a tela travada
    SetWinEventHook(EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND, nullptr, OnWinEvent, 0, 0, WINEVENT_OUTOFCONTEXT);
    jogo::GanchoPosicao(OnWinEvent, WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);  // sai no modo jogo (jogo.cpp)
    SetTimer(g_msg, 1, 1000, nullptr);
    SetTimer(g_msg, 2, 200, nullptr);
    SetTimer(g_msg, 9, 3000, nullptr);  // pré-carregar o menu de contexto (depois que o Shell já apareceu)
    SetTimer(g_msg, 12, 8000, nullptr); // post-login settle re-sync
    Log(L"pronto: %zu apps no Dock", apps::list.size());
    boot::Done();
    mesa::RunStartupApps();  // só quando o Shell é o shell do Windows (o Explorador não abre no login)
    PreloadApps();

    MSG msg;
    sentinela::Start(g_msg);  // interface parada 1 s ou mais: o shell.log diz onde (issue #32)
    while (GetMessageW(&msg, nullptr, 0, 0)) { mesa::Pulse(); sentinela::ultimaMsg = msg.message; sentinela::ultimaJanela = msg.hwnd; TranslateMessage(&msg); DispatchMessageW(&msg); }  // pulso: ver mesa::Pulse
    Restore();
    DeregisterShellHookWindow(g_msg);
    // Sai daqui direto (TerminateProcess), com tudo já devolvido ao Windows. Voltar do wWinMain roda o
    // encerramento do C++ (fecha todos os arquivos, inclusive o log; OleUninitialize desmonta o COM) com as
    // threads de fundo (vidro real, índice, notificações) ainda rodando: elas escreviam no log fechado e o
    // Shell caía ao reiniciar (0xC0000005), e o Windows segurava o processo morto no relatório de erro.
    LogDescarrega();
    if (g_log) fflush(g_log);
    ReleaseMutex(single);
    TerminateProcess(GetCurrentProcess(), 0);
    return 0;
}

// ---- modo nativo: o Shell como a barra de tarefas do Windows (barra-nativa\MacBarra.dll, dentro do explorer.exe).
// A MacBarra chama numa thread própria quando o explorer cria a barra (ITrayUI::OnCreate) e esta função só
// volta quando a barra é destruída. Mesmas peças do WacOSShell.exe, menos as que são de processo:
// mutex de instância única, DPI do processo, tela de inicialização, filtro de falhas, TerminateProcess,
// mesa própria (a mesa é do explorer), tela de bloqueio própria (é o AuthUX), ganchos com DLL nos outros
// programas (janelas.cpp) e esconder a barra do Windows (ela somos nós).
int shell::RodarNativo(HINSTANCE hi, const std::wstring& dirBin, const std::wstring& logPath) {
    nativo = true;
    SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    shell::inst = hi;
    shell::dir = dirBin;
    g_log = _wfsopen(logPath.c_str(), L"w, ccs=UTF-8", _SH_DENYNO);
    Log(L"Shell nativo iniciando dentro do explorer (pid %lu), pasta %ls", GetCurrentProcessId(), dirBin.c_str());
    OleInitialize(nullptr);
    ctxmenu::Init(hi, nullptr);  // sem log: o menu gravava e esperava o disco na thread da interface (mesma trava do arquivo do Log)
    if (!ui::Init()) { Log(L"erro: Direct2D/DirectWrite"); return 1; }
    LoadSettings();
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &g_origWork, 0);

    simbolo::Dir() = shell::dir.substr(0, shell::dir.find_last_of(L'\\')) + L"\\icones\\simbolos";
    simbolo::Preload();  // os SF Symbols numa thread: desenhar nunca espera o disco (simbolos.h)
    apps::Load(shell::dir + L"\\" EXE_FINDER);
    apps::Refresh();

    WNDCLASSW mc{}; mc.lpfnWndProc = MsgProc; mc.hInstance = hi; mc.lpszClassName = L"ShellMensagens";
    RegisterClassW(&mc);
    g_msg = CreateWindowExW(WS_EX_TOOLWINDOW, mc.lpszClassName, L"", WS_POPUP, 0, 0, 0, 0, nullptr, nullptr, hi, nullptr);
    apps::ours.push_back(g_msg);
    ChangeWindowMessageFilterEx(g_msg, RegisterWindowMessageW(L"WacOSMenuVidro"), MSGFLT_ALLOW, nullptr);
    atualizacao::Start(g_msg);  // aviso de versão nova no GitHub (90 s depois e a cada 6 h)

    if (!menubar::Create(hi) || !dock::Create(hi) || !launchpad::Create(hi) || !missioncontrol::Create(hi) || !central::Create(hi) || !spotlight::Create(hi) || !alertas::Create(hi) || !sobre::Create(hi) || !seletor::Create(hi) || !som::Create(hi)) { Log(L"erro criando as janelas"); Restore(); return 1; }
    instalados::Start();
    indice::Start();
    revelar::Start();
    ponteiro::Start();
    ponteiro::TemaLeopard(liquid::Leopard());
    genio::Create(hi);
    widgets::Create(hi);
    notificacoes::Create(hi);
    ilha::Create(hi);
    notarapida::Create(hi);
    progresso::Create(hi);
    cantos::Start();
    tray::Start([] { menubar::Update(); });  // nativo: sem janela; os ícones chegam por tray::DoExplorer
    menus::Start();
    dialogs::Start();
    pastas::Start();
    if (GetFileAttributesW(L"C:\\Users\\Public\\MacMesa-desligada.txt") == INVALID_FILE_ATTRIBUTES)
        mesa::Start(hi, g_msg);  // nativo: a mesa do projeto por cima da do Explorador (mesmo processo)
    else Log(L"MacMesa-desligada.txt: a mesa fica com o Windows");
    limites::Start();
    sombras::Start();
    // Cantos do Mac (maiores que os 8 px do Windows), sombra e animações nas janelas com a barra padrão: só a
    // WacOSWindow.dll DENTRO dos programas consegue (autorizado pelo usuário em 12/11/2026, "pode injetar").
    // Ela cuida das janelas de barra padrão; as de barra própria (Chrome, Bloco de Notas...) continuam com barras.cpp.
    // C:\Users\Public\MacInjecao-desligada.txt volta a não carregar nada nos outros programas.
    if (GetFileAttributesW(L"C:\\Users\\Public\\MacInjecao-desligada.txt") == INVALID_FILE_ATTRIBUTES) janelas::Start();
    else Log(L"MacInjecao-desligada.txt: nada é carregado nos outros programas (cantos de 8 px)");
    barras::Start();  // nativo: barra de título do Mac por fora (sem nada dentro dos outros programas)
    shell::ApplyWorkArea();

    WM_SHELLHOOK = RegisterWindowMessageW(L"SHELLHOOK");
    RegisterShellHookWindow(g_msg);
    g_fullHook = shell::Setting(L"tecla_windows_launchpad", L"1") == L"1";
    g_macKeys = shell::Setting(L"atalhos_mac", L"1") == L"1"; g_winHVoz = shell::Setting(L"atalho_win_h", L"ocultar") == L"voz"; g_seletorMac = shell::Setting(L"seletor_mac", L"1") != L"0";
    g_capturaExe = GetFileAttributesW((shell::dir + L"\\" EXE_SCREENSHOT).c_str()) != INVALID_FILE_ATTRIBUTES;
    EnsureScreenshot();
    g_volumeKeys = shell::Setting(L"volume_mac", L"1") == L"1";
    if (g_fullHook || g_volumeKeys) std::thread(KeyThread).detach();
    SetWinEventHook(EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND, nullptr, OnWinEvent, 0, 0, WINEVENT_OUTOFCONTEXT);
    jogo::GanchoPosicao(OnWinEvent, WINEVENT_OUTOFCONTEXT);  // sai no modo jogo (jogo.cpp)
    SetTimer(g_msg, 1, 1000, nullptr);
    SetTimer(g_msg, 9, 3000, nullptr);
    Log(L"pronto (nativo): %zu apps no Dock", apps::list.size());
    PreloadApps();

    MSG msg;
    sentinela::Start(g_msg);  // interface parada 1 s ou mais: o shell.log diz onde (issue #32)
    while (GetMessageW(&msg, nullptr, 0, 0)) { mesa::Pulse(); sentinela::ultimaMsg = msg.message; sentinela::ultimaJanela = msg.hwnd; TranslateMessage(&msg); DispatchMessageW(&msg); }  // pulso: ver mesa::Pulse
    Restore();
    DeregisterShellHookWindow(g_msg);
    Log(L"Shell nativo encerrado");
    LogDescarrega();
    if (g_log) fflush(g_log);
    return 0;
}
