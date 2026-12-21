#include "pch.h"
#include "logonframe.h"
#include <vector>
#include <string>
#include <algorithm>

#include <WtsApi32.h>

#include "logoninterfaces.h"
#include "userlist.h"
#include "usertileelement.h"
#include "advisablebutton.h"
#include "backgroundfetcher.h"
#include "duiutil.h"
#include "macidioma.h"
#include "logonguids.h"
#include "slpublic.h"
#include "powrprof.h"

static bool g_macCompOk = false;   // camada estilo Mac (Composition) pronta
static bool g_macPedidoLista = false;  // Trocar Usuário/Esc pediram a lista (o refazer do Windows não conta)
#include <sddl.h>
#pragma comment(lib, "wtsapi32.lib")
#include <lm.h>
#pragma comment(lib, "netapi32.lib")

// estilo Mac: fundo, data e relógio desenhados com Direct2D
#include <d2d1_1.h>
#include <d2d1effects.h>
#include <dwrite.h>
#include <wincodec.h>
#pragma comment(lib, "d2d1.lib")
#pragma comment(lib, "dwrite.lib")
#pragma comment(lib, "windowscodecs.lib")

#define MAC_SAFERELEASE
template <class T> static void SafeRelease(T** p)
{
	if (*p)
	{
		(*p)->Release();
		*p = nullptr;
	}
}

using namespace Microsoft::WRL;

DirectUI::IClassInfo* CLogonFrame::Class = nullptr;
CLogonFrame* CLogonFrame::_pSingleton = nullptr;

CLogonFrame::~CLogonFrame()
{
	if (m_xmlParser)
		m_xmlParser->Destroy();

	if (m_nativeHost)
	{
		m_nativeHost->Destroy();
		DestroyWindow(m_nativeHost->GetHWND());
	}

	UnregisterClassW(L"AUTHUI.DLL: LogonUI MainFrame Timer Window", HINST_THISCOMPONENT);

	DirectUI::HWNDElement::~HWNDElement();
}

DirectUI::IClassInfo* CLogonFrame::GetClassInfoW()
{
	return Class;
}

DirectUI::IClassInfo* CLogonFrame::GetClassInfoPtr()
{
	return Class;
}

HRESULT CLogonFrame::Create(HWND hParent, bool fDblBuffer, UINT nCreate, Element* pParent, DWORD* pdwDeferCookie,
	DirectUI::Element** ppElement)
{
	return DirectUI::CreateAndInit<CLogonFrame, HWND, bool, UINT>(hParent, fDblBuffer,nCreate, pParent, pdwDeferCookie,ppElement);
}

HRESULT CLogonFrame::Create(CLogonNativeHWNDHost* host)
{
	_pSingleton = DirectUI::HNew<CLogonFrame>();
	if (!_pSingleton)
	{
		DestroyWindow(host->GetHWND());
		return E_OUTOFMEMORY;
	}

	DWORD defer;
	HRESULT hr = _pSingleton->_Initialize(host, nullptr, &defer);
	_pSingleton->EndDefer(defer);
	return hr;
}

HRESULT CLogonFrame::Register()
{
	return DirectUI::ClassInfo<CLogonFrame, DirectUI::HWNDElement, DirectUI::EmptyCreator<CLogonFrame>>::RegisterGlobal(HINST_THISCOMPONENT, L"MainFrame", nullptr, 0);
}

CLogonFrame* CLogonFrame::GetSingleton()
{
	return _pSingleton;
}

static void MacLog(const wchar_t* fmt, ...)
{
	wchar_t msg[1024];
	va_list args;
	va_start(args, fmt);
	_vsnwprintf_s(msg, _TRUNCATE, fmt, args);
	va_end(args);
	SYSTEMTIME st;
	GetLocalTime(&st);
	wchar_t line[1200];
	// ms e quanto tempo depois de o Windows abrir o LogonUI (+N ms): para medir o preto ao bloquear
	static ULONGLONG s_criado = 0;
	if (!s_criado)
	{
		FILETIME c, e, k, u;
		if (GetProcessTimes(GetCurrentProcess(), &c, &e, &k, &u))
			s_criado = ((ULONGLONG)c.dwHighDateTime << 32) | c.dwLowDateTime;
	}
	FILETIME agoraFt;
	GetSystemTimeAsFileTime(&agoraFt);
	ULONGLONG agora = ((ULONGLONG)agoraFt.dwHighDateTime << 32) | agoraFt.dwLowDateTime;
	int n = swprintf_s(line, L"[%02d:%02d:%02d.%03d +%llu] %s\r\n", st.wHour, st.wMinute, st.wSecond, st.wMilliseconds,
		s_criado ? (agora - s_criado) / 10000 : 0, msg);
	CreateDirectoryW(L"C:\\ProgramData\\AuthUX", nullptr);
	CreateDirectoryW(L"C:\\ProgramData\\AuthUX\\logs", nullptr);
	HANDLE f = CreateFileW(L"C:\\ProgramData\\AuthUX\\logs\\AuthUX-mac.log", FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_ALWAYS, 0, nullptr);
	if (f == INVALID_HANDLE_VALUE)
		return;
	char utf8[2400];
	int len = WideCharToMultiByte(CP_UTF8, 0, line, n, utf8, sizeof(utf8), nullptr, nullptr);
	DWORD written;
	WriteFile(f, utf8, len, &written, nullptr);
	CloseHandle(f);
}

#define MAC_TRY(expr) do { HRESULT _hr = (expr); MacLog(L"%S -> 0x%08X", #expr, (unsigned)_hr); if (FAILED(_hr)) return _hr; } while (0)

static HHOOK g_macMsgHook = nullptr;
static LRESULT CALLBACK MacMsgHook(int code, WPARAM wParam, LPARAM lParam);

HRESULT CLogonFrame::CreateStyleParser(DirectUI::DUIXmlParser** outParser)
{
	*outParser = nullptr;
	// investigação da travada ao bloquear: quem pede os estilos de novo (2ª vez em diante) e por qual caminho
	{
		static int s_vezes = 0;
		if (!g_macMsgHook)
			g_macMsgHook = SetWindowsHookExW(WH_CALLWNDPROC, MacMsgHook, nullptr, GetCurrentThreadId());
		if (++s_vezes > 1)
		{
			void* quadros[12] = {};
			USHORT n = CaptureStackBackTrace(1, 12, quadros, nullptr);
			wchar_t pilha[900] = L"";
			for (USHORT i = 0; i < n; ++i)
			{
				HMODULE m = nullptr;
				wchar_t nome[MAX_PATH] = L"?";
				if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCWSTR)quadros[i], &m))
					GetModuleFileNameW(m, nome, MAX_PATH);
				const wchar_t* curto = wcsrchr(nome, L'\\');
				size_t len = wcslen(pilha);
				swprintf_s(pilha + len, ARRAYSIZE(pilha) - len, L" %s+%llx", curto ? curto + 1 : nome, (unsigned long long)((BYTE*)quadros[i] - (BYTE*)m));
			}
			MacLog(L"estilos pedidos de novo (%dª vez); pilha:%s", s_vezes, pilha);
		}
	}

	UINT buttonSet;
	RETURN_IF_FAILED(CBackground::GetButtonSet(&buttonSet));

	DirectUI::DUIXmlParser* parser = nullptr;
	RETURN_IF_FAILED(DirectUI::DUIXmlParser::Create(&parser, 0, 0, 0, 0));

	// estilo Mac: erros do layout vão para C:\Users\Public\AuthUX-mac.log
	parser->SetParseErrorCallback([](const WCHAR* pszError, const WCHAR* pszToken, int dLine, void* pContext) {
		MacLog(L"erro no layout: %s; token: %s; linha %d", pszError ? pszError : L"", pszToken ? pszToken : L"", dLine);
		}, nullptr);

	auto cleaner = wil::scope_exit([&] { parser->Destroy(); });

	MAC_TRY(parser->SetXMLFromResource((UIFILE_LOGON + buttonSet),HINST_THISCOMPONENT,nullptr));

	cleaner.release();

	*outParser = parser;
	return S_OK;
}

void CLogonFrame::OnEvent(DirectUI::Event* pEvent)
{
	if (pEvent->uidType == DirectUI::Button::Click() && pEvent->nStage == DirectUI::GMF_BUBBLED) //non window specific buttons
	{
		if (pEvent->peTarget->GetID() == DirectUI::StrToID(L"ShutDownOptions"))
		{
			_HandleShutdownChoices();
			return DirectUI::HWNDElement::OnEvent(pEvent);
		}
		else if (pEvent->peTarget->GetID() == DirectUI::StrToID(L"ShutDown"))
		{
			if (m_CurrentWindow == m_SecurityOptions && (GetKeyState(VK_CONTROL) & 0x8000) != 0)
			{
				m_bIsInEmergencyRestartDialog = true;
				_OnEmergencyRestart();
			}
			else if (g_macCompOk)
			{
				// como no Mac: o botão de energia abre o menu (Repouso, Reiniciar, Desligar) em vez de desligar
				// direto num clique sem querer
				_HandleShutdownChoices();
			}
			else
			{
				_ShutdownCommon(_IsInstallUpdatesAndShutdownAllowed() ? 0x20002 : SHUTDOWN_FORCE_SELF);
			}

			return DirectUI::HWNDElement::OnEvent(pEvent);
		}
		else if (pEvent->peTarget->GetID() == DirectUI::StrToID(L"Accessibility") && g_macCompOk)
		{
			// estilo Mac: o botão não aparece (espaço vazio); um clique ali não faz nada. Win+U abre a acessibilidade
			return DirectUI::HWNDElement::OnEvent(pEvent);
		}
		else if (pEvent->peTarget->GetID() == DirectUI::StrToID(L"Accessibility"))
		{
			//there is a proper way to this, but this works just as well, so IDGAF!!
			ShellExecuteW(0, L"open", L"utilman.exe", L"-debug", 0, SW_SHOWNORMAL);
			return DirectUI::HWNDElement::OnEvent(pEvent);
		}
	}

	if (pEvent->uidType == DirectUI::Button::Click() && m_CurrentWindow == m_MessageFrame && pEvent->nStage == DirectUI::GMF_BUBBLED)
	{
		MessageOptionFlag flag;
		if (pEvent->peTarget == m_Ok)
			flag = MessageOptionFlag::Ok;
		else if (pEvent->peTarget == m_Cancel)
			flag = MessageOptionFlag::Cancel;
		else if (pEvent->peTarget == m_No)
			flag = MessageOptionFlag::No;
		else if (pEvent->peTarget == m_Yes)
			flag = MessageOptionFlag::Yes;
		else
			flag = MessageOptionFlag::None;

		if (flag != MessageOptionFlag::None)
		{
			if (m_MessageDisplayResultCompletion.get() != nullptr)
			{
				OnMessageOptionPressed(flag);
			}
			else
			{
				if (!m_bIsInEmergencyRestartDialog)
					m_consoleUIManager->ShowCredentialView();
				else
				{
					if (flag == MessageOptionFlag::Yes || flag == MessageOptionFlag::Ok)
					{
						ConfirmEmergencyShutdown();
					}
					else if (flag == MessageOptionFlag::No || flag == MessageOptionFlag::Cancel)
					{
						OnSecurityOptionSelected(LC::LogonUISecurityOptions_Cancel);
						m_bIsInEmergencyRestartDialog = false;
					}

					DirectUI::HWNDElement::OnEvent(pEvent);
				}
			}
		}
	}

	if (pEvent->uidType == DirectUI::Button::Click() && m_CurrentWindow == m_activeUserList && pEvent->nStage == DirectUI::GMF_BUBBLED)
	{
		if (IsElementOfClass(pEvent->peTarget,L"UserTile"))
		{
			CDUIUserTileElement* tile = static_cast<CDUIUserTileElement*>(pEvent->peTarget);
			if (tile->m_dataSourceCredential.Get())
			{
				ComPtr<IInspectable> inspectable;
				LOG_IF_FAILED(tile->m_dataSourceCredential.As(&inspectable));
				//m_consoleUIManager->m_credProvDataModel->put_SelectedUserOrV1Credential(tile->m_dataSourceUser.Get());
				m_consoleUIManager->m_credProvDataModel->put_SelectedUserOrV1Credential(tile->m_dataSourceUser.Get() ? tile->m_dataSourceUser.Get() : inspectable.Get());
				LOG_HR_MSG(E_FAIL,"PUTTING THING");
				//HRESULT hr = BeginInvoke(m_consoleUIManager->m_Dispatcher.Get(), [=]() -> void
				//{
				//	UNREFERENCED_PARAMETER(this);
				//	thisRef->m_credProvDataModel->put_SelectedUserOrV1Credential(tile->m_dataSourceCredential.Get());
				//});
			}
			else
			{
				LOG_HR_MSG(E_FAIL,"TILE HAD NO CREDENTIAL DATASOURCE");
			}
		}

		if (pEvent->peTarget == m_Cancel && m_currentReason == LC::LogonUIRequestReason_LogonUIChange)
		{
			LOG_HR_IF_NULL_MSG(E_FAIL,m_consoleUIManager.Get(),"m_consoleUIManager IS NULL!!!");
			if (m_consoleUIManager.Get() && m_consoleUIManager->m_requestCredentialsComplete.get())
			{
				ComPtr<LogonViewManager> thisRef = m_consoleUIManager;
				HRESULT hr = BeginInvoke(m_consoleUIManager->m_Dispatcher.Get(), [=]() -> void
				{
					UNREFERENCED_PARAMETER(this);
					thisRef->m_requestCredentialsComplete->Complete(HRESULT_FROM_WIN32(ERROR_CANCELLED));
					thisRef->ClearCredentialStateUIThread();
					thisRef->m_requestCredentialsComplete.reset();
				});

				//m_consoleUIManager->m_requestCredentialsComplete = nullptr;
			}
		}
		else if (pEvent->peTarget == m_SwitchUser)
		{
			MacSwitchUser();
		}

		return DirectUI::HWNDElement::OnEvent(pEvent);
	}

	if (pEvent->uidType == DirectUI::Button::Click() && m_CurrentWindow == m_SecurityOptions && m_SecurityOptionsCompletion && pEvent->nStage == DirectUI::GMF_BUBBLED)
	{
		LC::LogonUISecurityOptions options;
		if (pEvent->peTarget->GetID() == DirectUI::StrToID(L"SecurityLock"))
			options = LC::LogonUISecurityOptions_Lock;
		else if (pEvent->peTarget->GetID() == DirectUI::StrToID(L"SecuritySwitchUser"))
			options = LC::LogonUISecurityOptions_SwitchUser;
		else if (pEvent->peTarget->GetID() == DirectUI::StrToID(L"SecurityLogOff"))
			options = LC::LogonUISecurityOptions_LogOff;
		else if (pEvent->peTarget->GetID() == DirectUI::StrToID(L"SecurityChange"))
			options = LC::LogonUISecurityOptions_ChangePassword;
		else if (pEvent->peTarget->GetID() == DirectUI::StrToID(L"SecurityTaskManager"))
			options = LC::LogonUISecurityOptions_TaskManager;
		else if (pEvent->peTarget->GetID() == DirectUI::StrToID(L"Cancel"))
			options = LC::LogonUISecurityOptions_Cancel;
		else
		{
			return DirectUI::HWNDElement::OnEvent(pEvent);
		}

		if (m_bIsInEmergencyRestartDialog == false)
			OnSecurityOptionSelected(options);
	}

	return DirectUI::HWNDElement::OnEvent(pEvent);
}

bool CLogonFrame::_ShowBackgroundBitmap()
{
	return GetSystemMetrics(SM_REMOTESESSION) != 0; //7 authui creates a com object of CSystemSettings and calls CSystemSettings::IsLogonWallpaperShown which does this.
}

BOOL SHWindowsPolicy(REFGUID rpolid)
{
	static BOOL(WINAPI* fSHWindowsPolicy)(REFGUID) = decltype(fSHWindowsPolicy)(GetProcAddress(LoadLibrary(L"SHLWAPI.dll"), MAKEINTRESOURCEA(618)));
	return fSHWindowsPolicy(rpolid);
}

// diagnóstico: onde está a lista de usuários (visível? posição/tamanho de cada nível até a janela)
static void MacDumpList()
{
	auto frame = CLogonFrame::GetSingleton();
	if (!frame || !frame->m_LogonUserList)
		return;
	MacLog(L"lista: janela atual=%p lista=%p ativa=%p", frame->m_CurrentWindow, frame->m_LogonUserList, frame->m_activeUserList);
	int depth = 0;
	for (DirectUI::Element* e = frame->m_LogonUserList; e && depth < 12; e = e->GetParent(), ++depth)
	{
		DirectUI::Value* v1 = nullptr;
		DirectUI::Value* v2 = nullptr;
		const POINT* p = e->GetLocation(&v1);
		const SIZE* s = e->GetExtent(&v2);
		MacLog(L"  nível %d: visível=%d pos=%d,%d tam=%dx%d layoutpos=%d", depth, (int)e->GetVisible(), p ? p->x : -1, p ? p->y : -1,
			s ? s->cx : -1, s ? s->cy : -1, e->GetLayoutPos());
		if (v1) v1->Release();
		if (v2) v2->Release();
	}
	DirectUI::Value* cv = nullptr;
	DirectUI::Element* sel = frame->m_LogonUserList->FindDescendent(DirectUI::StrToID(L"UserList"));
	if (auto kids = sel ? sel->GetChildren(&cv) : nullptr)
		for (UINT i = 0; i < kids->GetSize(); ++i)
		{
			auto k = kids->GetItem(i);
			DirectUI::Value* v1 = nullptr;
			DirectUI::Value* v2 = nullptr;
			const POINT* p = k->GetLocation(&v1);
			const SIZE* s = k->GetExtent(&v2);
			MacLog(L"  bloco %u: visível=%d pos=%d,%d tam=%dx%d", i, (int)k->GetVisible(), p ? p->x : -1, p ? p->y : -1, s ? s->cx : -1, s ? s->cy : -1);
			if (v1) v1->Release();
			if (v2) v2->Release();
		}
	if (cv)
		cv->Release();
}

// Trocar Usuário (botão do Windows ou a barra de baixo do estilo Mac). Na tela de bloqueio: desconecta a sessão
// e o Windows abre uma tela de logon nova (que começa na lista de usuários); na tela de logon: volta para a lista.
void CLogonFrame::MacSwitchUser()
{
	g_macPedidoLista = true;  // a pessoa pediu a lista: aí a pílula fecha (MacUnreveal)
	if (GetSystemMetrics(SM_REMOTESESSION) || !m_consoleUIManager)
		return;
	ComPtr<LogonViewManager> thisRef = m_consoleUIManager;
	LC::LogonUIRequestReason reason = m_currentReason;
	MacLog(L"trocar usuário (motivo %d)", (int)reason);
	if (reason == LC::LogonUIRequestReason_LogonUILogon)
		MacSetListaAberta(true);  // (no bloqueio a sessão desconecta e vem uma tela nova, que já começa na lista)
	SetTimer(nullptr, 0, 1500, [](HWND, UINT, UINT_PTR id, DWORD) { KillTimer(nullptr, id); MacDumpList(); });
	LOG_IF_FAILED(BeginInvoke(m_consoleUIManager->m_Dispatcher.Get(), [thisRef, reason]() -> void
	{
		if (reason == LC::LogonUIRequestReason_LogonUIUnlock)
		{
			if (SUCCEEDED(thisRef->m_userSettingManager->put_IsLockScreenAllowed(FALSE)))
				WTSDisconnectSession(nullptr, WTS_CURRENT_SESSION, FALSE);
		}
		else if (reason == LC::LogonUIRequestReason_LogonUILogon)
		{
			thisRef->m_credProvDataModel->put_SelectedUserOrV1Credential(nullptr);
		}
	}));
}

// barra de baixo do estilo Mac: quais botões mostrar agora (0 = nenhum). Só na tela de usuários (logon ou
// desbloqueio), nunca em Ctrl+Alt+Del, mensagens, status ou troca de senha.
int CLogonFrame::MacBarMask()
{
	if (m_currentReason != LC::LogonUIRequestReason_LogonUILogon && m_currentReason != LC::LogonUIRequestReason_LogonUIUnlock)
		return 0;
	static int s_switchAllowed = -1;  // não muda durante a tela; consulta uma vez
	if (s_switchAllowed < 0)
		s_switchAllowed = _IsSwitchUserAllowed() ? 1 : 0;
	if (!s_switchAllowed)
		return 0;
	if (m_currentReason == LC::LogonUIRequestReason_LogonUIUnlock)
		return (m_CurrentWindow == m_Locked || (m_CurrentWindow == m_LogonUserList && m_LogonUserList && m_LogonUserList->GetZoomedTile())) ? 1 : 0;
	if (!m_CurrentWindow || m_CurrentWindow != m_activeUserList || m_activeUserList != m_LogonUserList)
		return 0;
	return (m_LogonUserList && m_LogonUserList->GetZoomedTile()) ? 1 : 0;
}

// retângulo de um elemento em pixels da janela (soma as posições até a raiz)
static RECT MacElementRect(DirectUI::Element* el)
{
	RECT r = {};
	DirectUI::Value* vs = nullptr;
	const SIZE* s = el->GetExtent(&vs);
	LONG x = 0, y = 0;
	for (DirectUI::Element* e = el; e; e = e->GetParent())
	{
		DirectUI::Value* vp = nullptr;
		if (const POINT* p = e->GetLocation(&vp))
		{
			x += p->x;
			y += p->y;
		}
		if (vp)
			vp->Release();
	}
	if (s)
		r = { x, y, x + s->cx, y + s->cy };
	if (vs)
		vs->Release();
	return r;
}

// junta os ícones visíveis (teclado, acessibilidade, energia...) dentro de "Options". O contêiner ocupa a largura
// toda da tela, então desce nos filhos largos até achar os ícones de verdade.
static void MacUnionIcons(DirectUI::Element* el, LONG screenW, RECT* acc, int depth, LONG maxTop = 0x7FFFFFFF)
{
	DirectUI::Value* cv = nullptr;
	auto kids = el->GetChildren(&cv);
	if (kids)
		for (UINT i = 0; i < kids->GetSize(); ++i)
		{
			DirectUI::Element* k = kids->GetItem(i);
			if (!k || !k->GetVisible())
				continue;
			RECT r = MacElementRect(k);
			if (r.right - r.left <= 0 || r.bottom - r.top <= 0)
				continue;
			if (r.top > maxTop)
				continue;
			if (r.right - r.left > screenW / 3)
			{
				if (depth < 8)
					MacUnionIcons(k, screenW, acc, depth + 1, maxTop);
				continue;
			}
			if (r.left < screenW / 2)  // só o canto direito
				continue;
			if (IsRectEmpty(acc))
				*acc = r;
			else
				UnionRect(acc, acc, &r);
		}
	if (cv)
		cv->Release();
}

// onde estão os ícones do canto de cima (teclado, acessibilidade, energia), em pixels da janela
RECT CLogonFrame::MacOptionsRect()
{
	RECT r = {};
	if (!m_Options || !m_Options->GetVisible())
		return r;
	RECT all = MacElementRect(m_Options);
	MacUnionIcons(m_Options, all.right - all.left, &r, 0);
	if (IsRectEmpty(&r))
		return r;
	// o "Brasileiro ⌨" ao lado não é elemento nem janela daqui (o sistema desenha por cima): MacCompBar desconta
	// a largura dele pelo nome do teclado
	return r;
}

void CLogonFrame::MacBarAction(int i)
{
	MacLog(L"barra de baixo: item %d", i);
	switch (i)
	{
	case 0: MacSwitchUser(); break;
	case 1: _ShutdownCommon(0x10); break;  // repouso (SetSuspendState)
	case 2: _ShutdownCommon(SHUTDOWN_RESTART); break;
	case 3: _ShutdownCommon(_IsInstallUpdatesAndShutdownAllowed() ? 0x20002 : SHUTDOWN_FORCE_SELF); break;  // igual ao botão do Windows
	}
}

bool CLogonFrame::_IsSwitchUserAllowed()
{
	if ( !GetSystemMetrics(SM_REMOTESESSION) )
	{
		DWORD allowMultipleSessions;
		if (SUCCEEDED(SLGetWindowsInformationDWORD(L"TerminalServices-RemoteConnectionManager-AllowMultipleSessions", &allowMultipleSessions)))
		{
			if ( allowMultipleSessions != 0 )
				return !SHWindowsPolicy(POLID_HideFastUserSwitching);
		}

	}
	return false;
}

// estilo Mac: desfoque barato (reduz e amplia) com um véu escuro opcional; usado no vidro do campo de senha
static HBITMAP MacBlurBackground(HBITMAP src, BYTE darken = 0)
{
	Gdiplus::GdiplusStartupInput gpStartupInput;
	ULONG_PTR gpToken;
	if (Gdiplus::GdiplusStartup(&gpToken, &gpStartupInput, NULL) != Gdiplus::Ok)
		return src;

	HBITMAP result = nullptr;
	{
		Gdiplus::Bitmap* b = Gdiplus::Bitmap::FromHBITMAP(src, nullptr);
		if (b && b->GetLastStatus() == Gdiplus::Ok)
		{
			INT w = (INT)b->GetWidth(), h = (INT)b->GetHeight();
			INT sw = max(1, w / 28), sh = max(1, h / 28);
			Gdiplus::Bitmap miniatura(sw, sh, PixelFormat32bppRGB);
			{
				Gdiplus::Graphics g(&miniatura);
				g.SetInterpolationMode(Gdiplus::InterpolationModeHighQualityBicubic);
				g.DrawImage(b, Gdiplus::Rect(0, 0, sw, sh));
			}
			Gdiplus::Bitmap out(w, h, PixelFormat32bppRGB);
			{
				Gdiplus::Graphics g(&out);
				g.SetInterpolationMode(Gdiplus::InterpolationModeHighQualityBicubic);
				g.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHighQuality);
				Gdiplus::ImageAttributes ia;
				ia.SetWrapMode(Gdiplus::WrapModeTileFlipXY);
				g.DrawImage(&miniatura, Gdiplus::Rect(0, 0, w, h), 0, 0, sw, sh, Gdiplus::UnitPixel, &ia);
				if (darken)
				{
					Gdiplus::SolidBrush dark(Gdiplus::Color(darken, 0, 0, 0));
					g.FillRectangle(&dark, 0, 0, w, h);
				}
			}
			out.GetHBITMAP(Gdiplus::Color(255, 0, 0, 0), &result);
		}
		delete b;
	}
	Gdiplus::GdiplusShutdown(gpToken);

	if (!result)
		return src;
	DeleteObject(src);
	return result;
}

// estilo Mac: o campo de senha. A pílula (36% de branco, como na tela de bloqueio do Shell) é desenhada no próprio
// fundo; o EDIT nativo fica por cima e pinta o fundo com o mesmo pedaço da imagem, então some na pílula.
static HBITMAP g_macBackground = nullptr;  // cópia do último fundo montado
static const int MAC_GLASS_ALPHA = 0;      // a pílula já vem pintada no fundo
struct MacPill { HWND edit; RECT r; };
static MacPill g_macPills[4] = {};         // pílulas (coordenadas da janela) que o fundo desenha
static int g_macPillCount = 0;
static UINT_PTR g_macRecomposeTimer = 0;
static bool g_macRevealed = false;      // a pílula do PIN só aparece depois de digitar ou clicar (como no Mac)
static UINT_PTR g_macHideTimer = 0;
static HHOOK g_macMouseHook = nullptr;
static DWORD g_macShownAt = 0;
static bool g_macStatus = false;   // tela de status do Windows (verificando/Welcome) à mostra
static bool g_macStatusPreto = false;  // esse status escureceu a tela (sem PIN enviado: bloquear/desligar/sair)
// animações: o bloco do usuário fica MacLift() mais baixo e sobe ao revelar; a pílula treme ao errar
static DirectUI::Element* g_macBloco = nullptr;
static int g_macBaseTop = 0;
static float g_macDy = 0, g_macDx = 0;
static UINT_PTR g_macAnimTimer = 0;
static int g_macAnimKind = 0;            // 1 subir, 2 tremer
static DWORD g_macAnimStart = 0;
static int g_macFails = 0;
static DWORD g_macLastFail = 0;
struct MacEditReg { HWND hwnd; DirectUI::Element* el; };
static MacEditReg g_macEdits[16] = {};
static HBRUSH g_macPillBrush = nullptr;  // fundo do EDIT quando a pílula está à mostra
static BYTE* g_macPillPix = nullptr;      // pílula pronta (BGRA opaco, de cima para baixo)
static int g_macPillW = 0, g_macPillH = 0;
static float g_macPillAlpha = 1.f;        // 0 = só o fundo, 1 = pílula inteira (para ela surgir suave)
static void MacUpdatePillBrush();
bool MacCompInit(HWND host);
void MacCompSetUser(const wchar_t* name, const BYTE* avatarPbgra, int avatarSize);
void MacCompSetGlass(const BYTE* pbgra, int w, int h);
void MacCompLayout(RECT pillClient, bool visible);
void MacCompDots(int n);
void MacCompReveal(bool reveal);
void MacCompShake();
void MacCompLeave();
void MacCompFadeBlack(bool on);
void MacCompVideo(const wchar_t* path);
void MacCompSetAerialDir(const wchar_t* aerialDir, const wchar_t* movPath);
void MacCompTop(const BYTE* pbgra, int w, int h, bool show);
void MacCompLimpo(const BYTE* pbgra, int w, int h);
void MacCompSaida();
// senha aceita (logonviewmanager.cpp, ReportResult com sucesso): a saída do macOS 27
void MacSaidaDesbloqueio()
{
	if (g_macCompOk)
		MacCompSaida();
}
void MacCompShowLink(bool show);
bool MacCompLinkHit(POINT pt);
bool MacCompProfileHit(POINT pt);
void MacCompAviso(const wchar_t* texto);
void MacCompBar(int mask, RECT options);
void MacCompMenu(const wchar_t* const* items, int n, int sepAfter, POINT anchor, bool centerX = false);
void MacCompSecurity(const wchar_t* const* items, const wchar_t* const* glyphs, int n, const wchar_t* name, HBITMAP photo);
// Ctrl+Alt+Del no estilo Mac: uma tela própria (maccomp.cpp) faz as vezes dos botões do Windows
static bool g_macSegMenu = false;
static std::vector<LC::LogonUISecurityOptions> g_macSegOpts;
static bool g_macInputMenu = false;
static std::vector<HKL> g_macInputHkls;
bool MacCompMenuOpen();
void MacCompMenuClose();
int MacCompMenuHit(POINT pt);
void MacCompMenuSetHot(int i);
int MacCompMenuHot();
int MacCompMenuCount();
HRESULT GetBitmapFromUserSID(CoTaskMemNativeString& SID, HBITMAP* outBitmap);  // usertileelement.cpp

// quem está nesta sessão (a do Ctrl+Alt+Del): nome completo da conta (senão o nome de logon) e a foto dela
static void MacSessaoUsuario(std::wstring& nome, HBITMAP& foto)
{
	foto = nullptr;
	DWORD sessao = 0;
	ProcessIdToSessionId(GetCurrentProcessId(), &sessao);
	// nome de logon pela sessão (o WTSQueryUserToken falha aqui: visto na VM)
	wchar_t conta[256] = L"", dom[256] = L"";
	LPWSTR q = nullptr;
	DWORD qb = 0;
	if (WTSQuerySessionInformationW(WTS_CURRENT_SERVER_HANDLE, sessao, WTSUserName, &q, &qb) && q)
	{
		wcsncpy_s(conta, q, _TRUNCATE);
		WTSFreeMemory(q);
	}
	q = nullptr;
	if (WTSQuerySessionInformationW(WTS_CURRENT_SERVER_HANDLE, sessao, WTSDomainName, &q, &qb) && q)
	{
		wcsncpy_s(dom, q, _TRUNCATE);
		WTSFreeMemory(q);
	}
	MacLog(L"Ctrl+Alt+Del: sessão %u, conta \"%s\\%s\"", sessao, dom, conta);
	if (!*conta)
		return;
	nome = conta;
	wchar_t qual[520];
	swprintf_s(qual, L"%s\\%s", dom, conta);
	BYTE buf[SECURITY_MAX_SID_SIZE];
	DWORD cbSid = sizeof(buf);
	wchar_t dom2[256];
	DWORD cd = ARRAYSIZE(dom2);
	SID_NAME_USE uso;
	if (LookupAccountNameW(nullptr, *dom ? qual : conta, buf, &cbSid, dom2, &cd, &uso))
	{
		PSID psid = (PSID)buf;
		USER_INFO_10* ui = nullptr;
		if (*conta && NetUserGetInfo(nullptr, conta, 10, (LPBYTE*)&ui) == NERR_Success && ui)
		{
			if (ui->usri10_full_name && *ui->usri10_full_name)
				nome = ui->usri10_full_name;
			NetApiBufferFree(ui);
		}
		LPWSTR s = nullptr;
		if (ConvertSidToStringSidW(psid, &s))
		{
			CoTaskMemNativeString ns;
			ns.Initialize(s);
			if (FAILED(GetBitmapFromUserSID(ns, &foto)))
				foto = nullptr;
			LocalFree(s);
		}
	}
}
static std::vector<DWORD> g_macMenuChoices;  // escolhas do Windows na ordem do menu estilo Mac
void MacCompAlert(const wchar_t* title, const wchar_t* msg, const wchar_t* cancel, const wchar_t* ok);
bool MacCompAlertOpen();
void MacCompAlertClose();
int MacCompAlertHit(POINT pt);
// (g_macCompOk: declarado no início do arquivo)
static int g_macAlertResult = -1;  // aviso estilo Mac: 0 Cancelar, 1 confirmar

// aviso estilo Mac que espera a resposta (como uma caixa de mensagem: roda as mensagens até escolher)
static bool MacPerguntar(const wchar_t* titulo, const wchar_t* msg, const wchar_t* cancelar, const wchar_t* ok)
{
	if (!g_macCompOk)
		return MessageBoxW(nullptr, msg, titulo, MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) == IDYES;
	g_macAlertResult = -1;
	MacCompAlert(titulo, msg, cancelar, ok);
	MSG m;
	while (g_macAlertResult < 0 && GetMessageW(&m, nullptr, 0, 0) > 0)
	{
		TranslateMessage(&m);
		DispatchMessageW(&m);
	}
	MacCompAlertClose();
	return g_macAlertResult == 1;
}
int MacCompBarHit(POINT pt);
void MacCompBusy(bool busy);
// opções de segurança (Ctrl+Alt+Del) à mostra: os botões são do DirectUI, e a camada da Composition (vídeo e
// relógio) fica por cima de tudo; nessa tela ela sai e o fundo é a imagem estática (papel desfocado + relógio)
static bool g_macSeguranca = false;

void MacOverlayDraw();
static void MacBuildPills();
static void MacHideLinks();
static void MacClearPills();
static void MacAnimate(int kind);
static void MacApplyOffset(float dy, float dx);
static int MacDp(int v) { UINT d = GetDpiForSystem(); return MulDiv(v, d ? d : 96, 96); }
static int MacLift() { return MacDp(40); }          // quando a tela apareceu: as teclas do Win+L que chegam logo depois não contam

static void MacKeepBackground(HBITMAP composed)
{
	if (g_macBackground)
		DeleteObject(g_macBackground);
	g_macBackground = (HBITMAP)CopyImage(composed, IMAGE_BITMAP, 0, 0, LR_CREATEDIBSECTION);
}

struct MacGlassCache { HWND edit; POINT pt; SIZE size; HBRUSH brush; };
static MacGlassCache g_macGlass[8] = {};

static void MacForgetBrushes()
{
	for (auto& c : g_macGlass)
	{
		if (c.brush)
			DeleteObject(c.brush);
		c.brush = nullptr;
		c.pt = { -1, -1 };
		if (c.edit)
			InvalidateRect(c.edit, nullptr, TRUE);
	}
}

static VOID CALLBACK MacRecomposeTimer(HWND, UINT, UINT_PTR id, DWORD)
{
	KillTimer(nullptr, id);
	g_macRecomposeTimer = 0;
	if (auto frame = CLogonFrame::GetSingleton())
		frame->SetBackgroundGraphics(__LINE__);
}

bool MacRevealed() { return g_macRevealed; }

// lista de usuários na tela: liga no Trocar Usuário e ao mostrar a lista, desliga só quando um usuário abre
// (o Windows às vezes mantém o usuário anterior "aberto" com a lista visível, então não dá para deduzir)
static bool g_macListaAberta = false;
void MacSetListaAberta(bool aberta)
{
	bool mudou = aberta != g_macListaAberta;
	if (mudou)
		MacLog(L"lista de usuários %s", aberta ? L"aberta" : L"fechada");
	g_macListaAberta = aberta;
	// a lista foi montada (fotos e nomes: 300-350 ms no PC, na mesma thread das animações): agora o fade de entrada
	// pode sair do preto sem parar no meio. Só quando muda: antes disso ela é "fechada" de novo sem ter aberto
	if (g_macCompOk && mudou)
	{
		void MacCompListaPronta();
		MacCompListaPronta();
	}
}
bool MacListaAberta() { return g_macListaAberta; }

static VOID CALLBACK MacHideTimer(HWND, UINT, UINT_PTR id, DWORD)
{
	KillTimer(nullptr, id);
	g_macHideTimer = 0;
	// 30 s sem mexer e o campo vazio: volta para a foto e a dica
	for (auto& p : g_macPills)
		if (p.edit && IsWindow(p.edit) && GetWindowTextLengthW(p.edit) > 0)
			return;
	g_macRevealed = false;
	MacClearPills();
	g_macPillAlpha = 0.f;
	MacApplyOffset((float)MacLift(), 0);
	if (g_macCompOk)
		MacCompReveal(false);
	MacEditChanged();
}

void MacReveal(const wchar_t* why);

// volta para a foto e a dica (tela nova de bloqueio/logon)
void MacUnreveal()
{
	g_macStatus = false;
	MacLog(L"MacUnreveal (aberto=%d, último erro há %d ms)", g_macRevealed ? 1 : 0, g_macLastFail ? (int)(GetTickCount() - g_macLastFail) : -1);
	// depois de errar o PIN o Windows refaz a tela de credenciais: o campo continua aberto
	if (g_macLastFail && GetTickCount() - g_macLastFail < 6000)
		return;
	// o Windows refaz a lista sozinho a cada ~31 s (visto na VM, tela parada). Na tela de bloqueio é sempre a mesma
	// conta (trocar de usuário desconecta e abre outra tela): a pílula continua aberta. Antes fechava e reabria
	// 1,3 s depois, piscando. (O "lista aberta" do refazer não serve de sinal: o Windows marca por um instante.)
	if (g_macRevealed && !g_macPedidoLista && !g_macStatusPreto)
	{
		MacLog(L"  (lista refeita pelo Windows: pílula continua aberta)");
		return;
	}
	g_macShownAt = GetTickCount();
	g_macRevealed = true;
	g_macPillAlpha = 1.f;
	if (g_macAnimTimer)
	{
		KillTimer(nullptr, g_macAnimTimer);
		g_macAnimTimer = 0;
		g_macAnimKind = 0;
	}
	MacApplyOffset(0.f, 0);
	if (g_macCompOk)
		MacCompReveal(true);
	MacOverlayDraw();
	return;
}

void MacReveal(const wchar_t* why)
{
	if (!g_macRevealed)
		MacLog(L"PIN revelado por: %s", why);
	// (a pílula não fecha mais sozinha depois de 30 s parada: fica sempre à mostra)
	if (g_macRevealed)
		return;
	g_macRevealed = true;
	g_macPedidoLista = false;
	MacHideLinks();
	DWORD t0 = GetTickCount();
	g_macPillAlpha = 0.f;
	if (auto frame = CLogonFrame::GetSingleton())
		frame->SetBackgroundGraphics(__LINE__);  // sem a dica
	MacLog(L"pílula e fundo montados em %d ms", (int)(GetTickCount() - t0));
	// Esperar 10 s não bastava: trocar de usuário logo depois de bloquear fecha a tela sem saída normal e contava
	// como falha. Uma queda depois daqui é pega pelo vigia (3 quedas em 2 min).
	DeleteFileW(L"C:\\ProgramData\\AuthUX\\falhas");
	MacOverlayDraw();
	if (g_macCompOk)
	if (g_macCompOk)
		MacCompReveal(true);
	else
		MacAnimate(1);
}

static void MacInvokeForgotPin()
{
	auto frame = CLogonFrame::GetSingleton();
	if (!frame)
		return;
	auto link = (CAdvisableButton*)frame->FindDescendent(DirectUI::StrToID(L"CommandLink"));
	Microsoft::WRL::ComPtr<LCPD::ICommandLinkField> field;
	if (link && link->m_FieldInfo.Get() && SUCCEEDED(link->m_FieldInfo->QueryInterface(IID_PPV_ARGS(&field))))
	{
		MacLog(L"esqueci o PIN: acionado");
		field->Invoke();
	}
}

// Esc nas opções de segurança (Ctrl+Alt+Del) = Cancelar, como no Windows
static HHOOK g_macKeyHook = nullptr;
static void MacPedirTelaPadrao();  // atalho de emergência (definido perto do relógio)
static void MacPedirTelaPadrao();  // atalho de emergência (definido perto do relógio)

// menu de energia estilo Mac: escolha (roda fora dos ganchos: pode desligar)
static HWND MacVisibleEdit();
static void MacMenuEscolher(int i)
{
	MacCompMenuClose();
	if (g_macInputMenu)
	{
		g_macInputMenu = false;
		if (i >= 0 && i < (int)g_macInputHkls.size())
		{
			static HKL s_hkl = nullptr;
			s_hkl = g_macInputHkls[i];
			SetTimer(nullptr, 0, 10, [](HWND, UINT, UINT_PTR id, DWORD) {
				KillTimer(nullptr, id);
				ActivateKeyboardLayout(s_hkl, KLF_SETFORPROCESS);
				if (HWND edit = MacVisibleEdit())
					PostMessageW(edit, WM_INPUTLANGCHANGEREQUEST, 0, (LPARAM)s_hkl);
				if (auto f = CLogonFrame::GetSingleton())
				{
					PostMessageW(f->GetHWND(), WM_INPUTLANGCHANGEREQUEST, 0, (LPARAM)s_hkl);
					f->MacUpdateClock();
					f->SetBackgroundGraphics(__LINE__);
				}
			});
		}
		return;
	}
	if (g_macSegMenu)  // Ctrl+Alt+Del: a escolha vai para o Windows como se fosse o botão dele
	{
		g_macSegMenu = false;
		static LC::LogonUISecurityOptions s_opt = LC::LogonUISecurityOptions_Cancel;
		s_opt = (i >= 0 && i < (int)g_macSegOpts.size()) ? g_macSegOpts[i] : LC::LogonUISecurityOptions_Cancel;
		MacLog(L"Ctrl+Alt+Del: escolha %d", (int)s_opt);
		SetTimer(nullptr, 0, 10, [](HWND, UINT, UINT_PTR id, DWORD) {
			KillTimer(nullptr, id);
			if (auto f = CLogonFrame::GetSingleton())
				f->OnSecurityOptionSelected(s_opt);
		});
		return;
	}
	if (i < 0 || i >= (int)g_macMenuChoices.size())
		return;
	static DWORD s_choice = 0;
	s_choice = g_macMenuChoices[i];
	MacLog(L"menu de energia: escolha 0x%X", s_choice);
	SetTimer(nullptr, 0, 10, [](HWND, UINT, UINT_PTR id, DWORD) {
		KillTimer(nullptr, id);
		if (auto f = CLogonFrame::GetSingleton())
			f->MacShutdown(s_choice);
	});
}

// investigação: mensagens de tema/tela que chegam nesta thread nos primeiros segundos (pedem redesenho geral)
static LRESULT CALLBACK MacMsgHook(int code, WPARAM wParam, LPARAM lParam)
{
	if (code == HC_ACTION)
	{
		const CWPSTRUCT* m = (const CWPSTRUCT*)lParam;
		switch (m->message)
		{
		case WM_THEMECHANGED: case WM_DISPLAYCHANGE: case WM_DPICHANGED: case WM_SYSCOLORCHANGE:  // (WM_SETTINGCHANGE vem às dezenas: fora)
		case WM_DWMCOMPOSITIONCHANGED:
		{
			wchar_t cls[64] = L"";
			GetClassNameW(m->hwnd, cls, ARRAYSIZE(cls));
			MacLog(L"mensagem 0x%04X para %s (wParam %llx)", m->message, cls, (unsigned long long)m->wParam);
			break;
		}
		}
	}
	return CallNextHookEx(g_macMsgHook, code, wParam, lParam);
}

// Travada ao bloquear: logo depois de a tela abrir, o Windows manda WM_SYSCOLORCHANGE (e WM_SETTINGCHANGE) para
// todas as janelas da tela segura sem nada ter mudado. O DirectUI então relê os estilos e redesenha a tela inteira:
// 60 ms na VM, 420 ms no PC (3440x1440), bem no meio do fade de entrada. A tela padrão do Windows (LockApp) não
// usa DirectUI e não sente. Ignora esse aviso quando o alto contraste continua igual (se mudar, passa).
static bool MacAltoContraste()
{
	HIGHCONTRAST hc = { sizeof(hc) };
	return SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(hc), &hc, 0) && (hc.dwFlags & HCF_HIGHCONTRASTON);
}
static bool g_macContrasteInicial = false;
static LRESULT CALLBACK MacCoresProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam, UINT_PTR id, DWORD_PTR)
{
	if ((msg == WM_SYSCOLORCHANGE || msg == WM_THEMECHANGED) && MacAltoContraste() == g_macContrasteInicial)
	{
		MacLog(L"aviso de cores/tema do Windows ignorado (0x%04X): nada mudou", msg);
		return 0;
	}
	if (msg == WM_NCDESTROY)
		RemoveWindowSubclass(hWnd, MacCoresProc, id);
	return DefSubclassProc(hWnd, msg, wParam, lParam);
}

static LRESULT CALLBACK MacKeyHook(int code, WPARAM wParam, LPARAM lParam)
{
	// atalho de emergência: Ctrl+Alt+Shift+W DUAS vezes em até 2 s -> o vigia volta a tela padrão do Windows.
	// Os modificadores são lidos na hora (GetAsyncKeyState), não do estado da fila, que podia ficar "preso"
	// depois de outros atalhos e disparar sozinho; e o W não pode ser repetição de tecla segurada (bit 30).
	if (code == HC_ACTION && wParam == 'W' && !(lParam & 0x80000000) && !(lParam & 0x40000000) &&
		(GetAsyncKeyState(VK_CONTROL) & 0x8000) && (GetAsyncKeyState(VK_MENU) & 0x8000) && (GetAsyncKeyState(VK_SHIFT) & 0x8000))
	{
		static DWORD s_primeiro = 0;
		DWORD agora = GetTickCount();
		if (s_primeiro && agora - s_primeiro <= 2000)
		{
			s_primeiro = 0;
			MacPedirTelaPadrao();
		}
		else
		{
			s_primeiro = agora;
			MacLog(L"atalho de emergência: 1ª vez (aperte de novo em até 2 s)");
		}
		return 1;
	}
	// aviso estilo Mac aberto: Enter confirma, Esc cancela; o resto do teclado fica parado
	if (code == HC_ACTION && MacCompAlertOpen())
	{
		if (!(lParam & 0x80000000))
		{
			if (wParam == VK_ESCAPE)
				g_macAlertResult = 0;
			else if (wParam == VK_RETURN)
				g_macAlertResult = 1;
		}
		return 1;
	}
	// menu de energia aberto: setas, Enter e Esc são dele
	if (code == HC_ACTION && MacCompMenuOpen())
	{
		if (!(lParam & 0x80000000))
		{
			int n = MacCompMenuCount(), h = MacCompMenuHot();
			if (wParam == VK_ESCAPE && g_macSegMenu)
				MacMenuEscolher(n - 1);  // Ctrl+Alt+Del: Esc = Cancelar (o último item)
			else if (wParam == VK_ESCAPE)
				MacCompMenuClose();
			else if (wParam == VK_DOWN || (g_macSegMenu && (wParam == VK_RIGHT || wParam == VK_TAB)))
				MacCompMenuSetHot(h < 0 ? 0 : (h + 1) % n);  // na tela do Ctrl+Alt+Del os botões ficam lado a lado
			else if (wParam == VK_UP || (g_macSegMenu && wParam == VK_LEFT))
				MacCompMenuSetHot(h <= 0 ? n - 1 : h - 1);
			else if (wParam == VK_RETURN || wParam == VK_SPACE)
				MacMenuEscolher(h);
		}
		return 1;
	}
	// bit 31 do lParam = tecla subindo; só reage ao apertar
	if (code == HC_ACTION && wParam == VK_ESCAPE && !(lParam & 0x80000000))
	{
		auto frame = CLogonFrame::GetSingleton();
		if (frame && frame->MacSecurityOptionsOpen())
		{
			MacLog(L"Ctrl+Alt+Del: Esc = Cancelar");
			frame->OnSecurityOptionSelected(LC::LogonUISecurityOptions_Cancel);
			return 1;
		}
		if (frame && frame->MacEscVoltaParaLista())
		{
			MacLog(L"Esc: volta para a lista de contas");
			frame->MacSwitchUser();
			return 1;
		}
	}
	return CallNextHookEx(g_macKeyHook, code, wParam, lParam);
}

static LRESULT CALLBACK MacMouseHook(int code, WPARAM wParam, LPARAM lParam)
{
	// aviso estilo Mac aberto: só os dois botões respondem
	if (code == HC_ACTION && g_macCompOk && MacCompAlertOpen())
	{
		if (wParam == WM_LBUTTONDOWN)
		{
			auto frame = CLogonFrame::GetSingleton();
			POINT pt = ((MOUSEHOOKSTRUCT*)lParam)->pt;
			if (frame && ScreenToClient(frame->GetHWND(), &pt))
			{
				int hit = MacCompAlertHit(pt);
				if (hit >= 0)
					g_macAlertResult = hit;
			}
		}
		if (wParam != WM_MOUSEMOVE)
			return 1;
	}
	// menu de energia aberto: o mouse é dele (destaque ao passar; clique escolhe; clique fora fecha)
	if (code == HC_ACTION && g_macCompOk && MacCompMenuOpen())
	{
		auto frame = CLogonFrame::GetSingleton();
		POINT pt = ((MOUSEHOOKSTRUCT*)lParam)->pt;
		if (frame && ScreenToClient(frame->GetHWND(), &pt))
		{
			int hit = MacCompMenuHit(pt);
			if (wParam == WM_MOUSEMOVE)
				MacCompMenuSetHot(hit >= 0 ? hit : -1);
			else if (wParam == WM_LBUTTONDOWN || wParam == WM_LBUTTONDBLCLK)
			{
				if (hit >= 0)
					MacMenuEscolher(hit);
				else if (hit == -2 && !g_macSegMenu)
				{
					g_macInputMenu = false;
					MacCompMenuClose();  // o clique fora só fecha (como no Mac); no Ctrl+Alt+Del não faz nada
				}
				return 1;
			}
			else if (wParam == WM_RBUTTONDOWN)
			{
				if (!g_macSegMenu)
					MacCompMenuClose();
				return 1;
			}
			if (wParam == WM_LBUTTONUP || wParam == WM_RBUTTONUP)
				return 1;
		}
	}
	if (code == HC_ACTION && wParam == WM_LBUTTONUP && g_macCompOk)
	{
		auto frame = CLogonFrame::GetSingleton();
		POINT pt = ((MOUSEHOOKSTRUCT*)lParam)->pt;
		if (frame && ScreenToClient(frame->GetHWND(), &pt))
		{
			if (MacCompLinkHit(pt))
				MacInvokeForgotPin();
			RECT frc = {};
			GetClientRect(frame->GetHWND(), &frc);
			float u = min(2.f, max(0.65f, frc.bottom / 889.f));
			static ULONGLONG s_lastTopClick = 0;
			if (!MacListaAberta() && !g_macSeguranca && !g_macStatus && MacCompProfileHit(pt))
			{
				if (GetTickCount64() - s_lastTopClick > 250)
				{
					s_lastTopClick = GetTickCount64();
					MacLog(L"clique no perfil (%ld,%ld) -> trocar usuario", pt.x, pt.y);
					SetTimer(nullptr, 0, 10, [](HWND, UINT, UINT_PTR id, DWORD) {
						KillTimer(nullptr, id);
						if (auto f = CLogonFrame::GetSingleton())
							f->MacSwitchUser();
					});
				}
			}
			if (pt.x >= frc.right - (LONG)(36.f * u) && pt.x <= frc.right && pt.y >= 0 && pt.y <= (LONG)(30.f * u))
			{
				if (GetTickCount64() - s_lastTopClick > 250)
				{
					s_lastTopClick = GetTickCount64();
					SetTimer(nullptr, 0, 10, [](HWND, UINT, UINT_PTR id, DWORD) {
						KillTimer(nullptr, id);
						if (auto f = CLogonFrame::GetSingleton())
							f->MacShowPowerMenu();
					});
				}
			}
			else if (pt.x >= frc.right - (LONG)(110.f * u) && pt.x < frc.right - (LONG)(36.f * u) && pt.y >= 0 && pt.y <= (LONG)(30.f * u))
			{
				if (GetTickCount64() - s_lastTopClick > 250)
				{
					s_lastTopClick = GetTickCount64();
					SetTimer(nullptr, 0, 10, [](HWND, UINT, UINT_PTR id, DWORD) {
						KillTimer(nullptr, id);
						if (auto f = CLogonFrame::GetSingleton())
							f->MacShowInputSwitch();
					});
				}
			}
			// barra de baixo: a ação roda fora do gancho do mouse (pode desconectar a sessão ou desligar)
			static int s_bar = -1;
			if ((s_bar = MacCompBarHit(pt)) >= 0)
				SetTimer(nullptr, 0, 10, [](HWND, UINT, UINT_PTR id, DWORD) {
					KillTimer(nullptr, id);
					if (auto f = CLogonFrame::GetSingleton())
						f->MacBarAction(s_bar);
				});
		}
	}
	if (code == HC_ACTION && (wParam == WM_LBUTTONDOWN || wParam == WM_RBUTTONDOWN))
	{
		MacReveal(L"clique");
		auto frame = CLogonFrame::GetSingleton();
		POINT pt = ((MOUSEHOOKSTRUCT*)lParam)->pt;
		if (frame && ScreenToClient(frame->GetHWND(), &pt))
		{
			RECT frc = {};
			GetClientRect(frame->GetHWND(), &frc);
			float u = min(2.f, max(0.65f, frc.bottom / 889.f));
			if ((pt.y >= 0 && pt.y <= (LONG)(30.f * u) && pt.x >= frc.right - (LONG)(145.f * u))
				|| (!MacListaAberta() && !g_macSeguranca && !g_macStatus && MacCompProfileHit(pt)))
				return CallNextHookEx(g_macMouseHook, code, wParam, lParam);
		}
		// a pílula desenhada não fica em cima do campo do Windows: o clique tirava o foco e não dava para digitar.
		// Depois do clique, o foco volta sempre para o campo do PIN.
		SetTimer(nullptr, 0, 30, [](HWND, UINT, UINT_PTR id, DWORD) {
			KillTimer(nullptr, id);
			for (auto& e : g_macEdits)
				if (e.hwnd && IsWindow(e.hwnd) && IsWindowVisible(e.hwnd) && e.el)
				{
					if (GetFocus() != e.hwnd)
						e.el->SetKeyFocus();
					break;
				}
		});
	}
	return CallNextHookEx(g_macMouseHook, code, wParam, lParam);
}

// o EDIT mudou de lugar ou sumiu: refaz o fundo daqui a pouco (junta vários avisos seguidos)
void MacEditChanged()
{
	// com o campo aberto o fundo não depende da posição dele (a pílula anda junto com o layout); durante a
	// animação também não: refazer o fundo a cada quadro travava tudo (era isso que comia as animações)
	if (g_macRevealed || g_macAnimTimer)
		return;
	if (g_macRecomposeTimer)
		KillTimer(nullptr, g_macRecomposeTimer);
	g_macRecomposeTimer = SetTimer(nullptr, 0, 60, MacRecomposeTimer);
}

static void MacPillFromEdit(RECT&)
{
	// o EDIT ocupa a pílula inteira
}

static bool MacPillVisible(const MacPill& p)
{
	auto frame = CLogonFrame::GetSingleton();
	if (!frame || !IsWindow(p.edit) || !IsWindowVisible(p.edit))
		return false;
	RECT r;
	GetClientRect(p.edit, &r);
	MapWindowPoints(p.edit, frame->GetHWND(), (POINT*)&r, 2);
	MacPillFromEdit(r);
	return EqualRect(&r, &p.r) != FALSE;
}

HBRUSH MacGetGlassBrush(HWND edit)
{
	auto frame = CLogonFrame::GetSingleton();
	if (g_macRevealed && g_macPillBrush)
		return g_macPillBrush;
	if (frame && edit && IsWindowVisible(edit))
	{
		// pílula do tamanho do elemento: o EDIT tem 10 de folga dos lados e 3 em cima e embaixo
		RECT r;
		GetClientRect(edit, &r);
		MapWindowPoints(edit, frame->GetHWND(), (POINT*)&r, 2);
		MacPillFromEdit(r);
		int slot = -1;
		for (int i = 0; i < g_macPillCount; ++i)
			if (g_macPills[i].edit == edit)
				slot = i;
		if (slot < 0 || !EqualRect(&g_macPills[slot].r, &r))
		{
			if (slot < 0)
			{
				if (g_macPillCount == ARRAYSIZE(g_macPills))
					g_macPillCount = 0;
				slot = g_macPillCount++;
			}
			g_macPills[slot] = { edit, r };
			MacEditChanged();
		}
	}
	if (!g_macBackground || !frame || !edit)
		return nullptr;
	HWND frameHwnd = frame->GetHWND();
	RECT rc, frc;
	GetClientRect(edit, &rc);
	GetClientRect(frameHwnd, &frc);
	int w = rc.right, h = rc.bottom, fw = frc.right, fh = frc.bottom;
	if (w <= 0 || h <= 0 || fw <= 0 || fh <= 0)
		return nullptr;
	POINT pt = { 0, 0 };
	MapWindowPoints(edit, frameHwnd, &pt, 1);

	MacGlassCache* slot = &g_macGlass[0];
	for (auto& c : g_macGlass)
	{
		if (c.edit == edit)
		{
			if (c.pt.x == pt.x && c.pt.y == pt.y && c.size.cx == w && c.size.cy == h && c.brush)
				return c.brush;
			slot = &c;
			break;
		}
		if (!c.edit)
			slot = &c;
	}

	BITMAP bm;
	if (!GetObjectW(g_macBackground, sizeof(bm), &bm))
		return nullptr;

	BITMAPINFO bi = {};
	bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
	bi.bmiHeader.biWidth = w;
	bi.bmiHeader.biHeight = -h;
	bi.bmiHeader.biPlanes = 1;
	bi.bmiHeader.biBitCount = 32;
	bi.bmiHeader.biCompression = BI_RGB;
	void* bits = nullptr;
	HBITMAP dib = CreateDIBSection(nullptr, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
	if (!dib)
		return nullptr;

	HDC screen = GetDC(nullptr);
	HDC src = CreateCompatibleDC(screen);
	HDC dst = CreateCompatibleDC(screen);
	HGDIOBJ oldSrc = SelectObject(src, g_macBackground);
	HGDIOBJ oldDst = SelectObject(dst, dib);
	SetStretchBltMode(dst, HALFTONE);
	SetBrushOrgEx(dst, 0, 0, nullptr);
	StretchBlt(dst, 0, 0, w, h, src,
		MulDiv(pt.x, bm.bmWidth, fw), MulDiv(pt.y, bm.bmHeight, fh),
		max(1, MulDiv(w, bm.bmWidth, fw)), max(1, MulDiv(h, bm.bmHeight, fh)), SRCCOPY);
	GdiFlush();
	BYTE* p = (BYTE*)bits;
	for (int i = 0; i < w * h; ++i, p += 4)
	{
		p[0] = (BYTE)(p[0] + (255 - p[0]) * MAC_GLASS_ALPHA / 255);
		p[1] = (BYTE)(p[1] + (255 - p[1]) * MAC_GLASS_ALPHA / 255);
		p[2] = (BYTE)(p[2] + (255 - p[2]) * MAC_GLASS_ALPHA / 255);
		p[3] = 255;
	}
	SelectObject(src, oldSrc);
	SelectObject(dst, oldDst);
	DeleteDC(src);
	DeleteDC(dst);
	ReleaseDC(nullptr, screen);

	HBRUSH brush = CreatePatternBrush(dib);
	DeleteObject(dib);
	if (slot->brush)
		DeleteObject(slot->brush);
	*slot = { edit, pt, { w, h }, brush };
	return brush;
}

// sinal de vida para o vigia (C:\AuthUX-backup\vigia.ps1, tarefa do SISTEMA): a cada segundo, na thread da tela,
// grava C:\ProgramData\AuthUX\vivo-<sessão>. Se a tela travar, o arquivo para de ser atualizado e o vigia volta a
// tela de logon padrão do Windows sozinho.
static void MacSinalDeVida()
{
	static wchar_t caminho[MAX_PATH] = L"";
	static int segundos = 0;
	if (!caminho[0])
	{
		DWORD sessao = 0;
		ProcessIdToSessionId(GetCurrentProcessId(), &sessao);
		CreateDirectoryW(L"C:\\ProgramData\\AuthUX", nullptr);
		swprintf_s(caminho, L"C:\\ProgramData\\AuthUX\\vivo-%u", sessao);
	}
	// a tela aguentou 10 s: zera o contador de cargas sem sucesso (dllmain.cpp, volta automática). Não zera
	// antes: na VM a tela chegou a cair 2-3 s depois de montada, em sequência.
	if (++segundos == 10)
		DeleteFileW(L"C:\\ProgramData\\AuthUX\\falhas");
	HANDLE f = CreateFileW(caminho, GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_ALWAYS, 0, nullptr);
	if (f == INVALID_HANDLE_VALUE)
		return;
	FILETIME agora;
	GetSystemTimeAsFileTime(&agora);
	SetFileTime(f, nullptr, nullptr, &agora);  // só a data de modificação: o vigia olha ela
	CloseHandle(f);
}

// atalho de emergência (Ctrl+Alt+Shift+W na tela de bloqueio/logon): pede ao vigia a tela padrão do Windows
static void MacPedirTelaPadrao()
{
	CreateDirectoryW(L"C:\\ProgramData\\AuthUX", nullptr);
	HANDLE f = CreateFileW(L"C:\\ProgramData\\AuthUX\\pedido-padrao", GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
	if (f != INVALID_HANDLE_VALUE)
		CloseHandle(f);
	MacLog(L"atalho de emergência: pedido de tela padrão do Windows");
}

static VOID CALLBACK MacClockTimer(HWND, UINT, UINT_PTR, DWORD)
{
	MacSinalDeVida();
	if (auto frame = CLogonFrame::GetSingleton())
		frame->MacUpdateClock();
}

#include "macfundo.h"
static HBITMAP g_macWallpaper = nullptr;
wchar_t g_macActiveUserSid[128] = L"";

// ---- animações e pílula do PIN como elemento (mexe junto com o layout)
static void MacApplyOffset(float dy, float dx)
{
	g_macDy = dy;
	g_macDx = dx;
	MacOverlayDraw();
	return;
	if (!g_macBloco)
		return;
	int ix = (int)lroundf(dx * 2);
	g_macBloco->SetPadding(ix > 0 ? ix : 0, g_macBaseTop + (int)lroundf(dy * 2), ix < 0 ? -ix : 0, 0);
}

static VOID CALLBACK MacAnimTimer(HWND, UINT, UINT_PTR, DWORD)
{
	float t = (float)(GetTickCount() - g_macAnimStart);
	auto frame = CLogonFrame::GetSingleton();
	DWORD cookie = 0;
	if (frame)
		frame->StartDefer(&cookie);
	bool done = false;
	if (g_macAnimKind == 1)
	{
		// sobe macio (mola amortecida, sem quique duro) e a pílula aparece por cima do fundo no caminho
		float u = min(1.f, t / 560.f);
		float e = 1 - expf(-6.5f * u) * cosf(4.2f * u);  // mola: passa de leve e assenta
		if (u >= 1)
			e = 1;
		MacApplyOffset(MacLift() * (1 - e), 0);
		float f = min(1.f, max(0.f, (u - 0.25f) / 0.6f));
		g_macPillAlpha = f * f * (3 - 2 * f);
		MacUpdatePillBrush();
		done = u >= 1;
	}
	else if (g_macAnimKind == 2)
	{
		// tremida do Mac: 4 idas e voltas em ~0,5 s, perdendo força
		float u = min(1.f, t / 520.f);
		float a = MacDp(16) * (1 - u);
		MacApplyOffset(g_macDy, a * sinf(u * 2 * 3.14159265f * 4));
		done = u >= 1;
		if (done)
			MacApplyOffset(g_macDy, 0);
	}
	else
		done = true;
	if (frame)
		frame->EndDefer(cookie);
	static int frames = 0;
	++frames;
	if (done && g_macAnimTimer)
	{
		MacLog(L"animação %d: %d quadros em %d ms (dy %d, base %d)", g_macAnimKind, frames, (int)t, (int)g_macDy, g_macBaseTop);
		frames = 0;
		KillTimer(nullptr, g_macAnimTimer);
		g_macAnimTimer = 0;
		g_macAnimKind = 0;
	}
}

static void MacAnimate(int kind)
{
	g_macAnimKind = kind;
	g_macAnimStart = GetTickCount();
	if (!g_macAnimTimer)
		g_macAnimTimer = SetTimer(nullptr, 0, 15, MacAnimTimer);
}

void MacRegisterEdit(HWND hwnd, DirectUI::Element* element)
{
	for (auto& e : g_macEdits)
		if (e.hwnd == hwnd || !e.hwnd || !IsWindow(e.hwnd))
		{
			e = { hwnd, element };
			return;
		}
}

void MacUnregisterEdit(HWND hwnd)
{
	for (auto& e : g_macEdits)
		if (e.hwnd == hwnd)
			e = {};
}

static void MacClearPills()
{
	free(g_macPillPix);
	g_macPillPix = nullptr;
	for (auto& e : g_macEdits)
		if (e.hwnd && e.el && IsWindow(e.hwnd))
			if (DirectUI::Element* holder = e.el->GetParent())
				holder->RemoveLocalValue(DirectUI::Element::BackgroundProp);
	if (g_macPillBrush)
		DeleteObject(g_macPillBrush);
	g_macPillBrush = nullptr;
}

// monta a pílula (vidro desfocado, véu, borda, seta) na posição final do campo e põe no próprio elemento do campo
static void MacBuildPills()
{
	auto frame = CLogonFrame::GetSingleton();
	if (!frame || !g_macWallpaper)
		return;
	HWND fh = frame->GetHWND();
	RECT frc;
	GetClientRect(fh, &frc);
	RECT pills[ARRAYSIZE(g_macEdits)];
	MacEditReg* regs[ARRAYSIZE(g_macEdits)];
	int n = 0;
	for (auto& e : g_macEdits)
	{
		if (!e.hwnd || !e.el || !IsWindow(e.hwnd) || !IsWindowVisible(e.hwnd))
			continue;
		RECT r;
		GetClientRect(e.hwnd, &r);
		MapWindowPoints(e.hwnd, fh, (POINT*)&r, 2);
		MacPillFromEdit(r);
		OffsetRect(&r, -(int)lroundf(g_macDx), -(int)lroundf(g_macDy));  // onde o campo vai parar
		pills[n] = r;
		regs[n] = &e;
		++n;
	}
	int registered = 0;
	for (auto& e : g_macEdits)
		if (e.hwnd)
			++registered;
	MacLog(L"pílula: %d campos registrados, %d visíveis; 1º em %d,%d %dx%d", registered, n,
		n ? pills[0].left : 0, n ? pills[0].top : 0, n ? pills[0].right - pills[0].left : 0, n ? pills[0].bottom - pills[0].top : 0);
	if (!n)
		return;
	HBITMAP full = MacComposeBackground(g_macWallpaper, frc.right, frc.bottom, pills, n, 1, nullptr);
	if (!full)
		return;
	DIBSECTION ds = {};
	GetObjectW(full, sizeof(ds), &ds);
	const BYTE* src = (const BYTE*)ds.dsBm.bmBits;
	int sw = ds.dsBm.bmWidth, sh = ds.dsBm.bmHeight, stride = ds.dsBm.bmWidthBytes;
	MacClearPills();
	for (int i = 0; i < n; ++i)
	{
		RECT r = pills[i];
		int w = r.right - r.left, h = r.bottom - r.top;
		if (w <= 0 || h <= 0 || !src)
			continue;
		BITMAPINFO bi = {};
		bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
		bi.bmiHeader.biWidth = w;
		bi.bmiHeader.biHeight = -h;
		bi.bmiHeader.biPlanes = 1;
		bi.bmiHeader.biBitCount = 32;
		bi.bmiHeader.biCompression = BI_RGB;
		void* bits = nullptr;
		HBITMAP dib = CreateDIBSection(nullptr, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
		if (!dib)
			continue;
		BYTE* dst = (BYTE*)bits;
		float rad = h / 2.f;
		for (int y = 0; y < h; ++y)
			for (int x = 0; x < w; ++x)
			{
				int sx = min(max(r.left + x, 0), sw - 1), sy = min(max(r.top + y, 0), sh - 1);
				const BYTE* s = src + sy * stride + sx * 4;
				BYTE* d = dst + (y * w + x) * 4;
				float px = x + 0.5f, py = y + 0.5f;
				float cx = min(max(px, rad), w - rad), cy = h / 2.f;
				float dist = sqrtf((px - cx) * (px - cx) + (py - cy) * (py - cy)) - rad;
				float a = min(1.f, max(0.f, 0.5f - dist));
				d[0] = s[0]; d[1] = s[1]; d[2] = s[2]; d[3] = (BYTE)(a * 255 + 0.5f);  // alfa direto (o DirectUI multiplica)
			}
		if (DirectUI::Value* graphic = DirectUI::Value::CreateGraphic(dib, 7, 0xFFFFFFFF, false, false, false))
		{
			if (DirectUI::Element* holder = regs[i]->el->GetParent())
				holder->SetValue(DirectUI::Element::BackgroundProp, 1, graphic);
			graphic->Release();
		}
		else
			DeleteObject(dib);

		if (!g_macPillBrush)
		{
			// pixels da pílula (com os cantos do fundo): o pincel do EDIT é feito deles em MacUpdatePillBrush
			free(g_macPillPix);
			g_macPillW = w;
			g_macPillH = h;
			g_macPillPix = (BYTE*)malloc((size_t)w * h * 4);
			if (g_macPillPix)
				for (int y = 0; y < h; ++y)
					for (int x = 0; x < w; ++x)
					{
						int sx = min(max(r.left + x, 0), sw - 1), sy = min(max(r.top + y, 0), sh - 1);
						const BYTE* s = src + sy * stride + sx * 4;
						BYTE* d = g_macPillPix + (y * w + x) * 4;
						d[0] = s[0]; d[1] = s[1]; d[2] = s[2]; d[3] = 255;
					}
			g_macPillAlpha = 0.f;
			MacUpdatePillBrush();
		}
	}
	DeleteObject(full);
	MacLog(L"pílula: pincel %s", g_macPillBrush ? L"ok" : L"faltou");
}

// pincel do EDIT: o fundo atual atrás do campo misturado com a pílula (g_macPillAlpha)
static void MacUpdatePillBrush()
{
	MacOverlayDraw();
	return;
	auto frame = CLogonFrame::GetSingleton();
	HWND edit = nullptr;
	for (auto& e : g_macEdits)
		if (e.hwnd && IsWindow(e.hwnd))
			edit = e.hwnd;
	if (!frame || !edit || !g_macPillPix)
		return;
	RECT er;
	GetClientRect(edit, &er);
	int w = min((int)er.right, g_macPillW), h = min((int)er.bottom, g_macPillH);
	if (w <= 0 || h <= 0)
		return;
	POINT pt = { 0, 0 };
	MapWindowPoints(edit, frame->GetHWND(), &pt, 1);

	const BYTE* bg = nullptr;
	int bw = 0, bh = 0, bstride = 0;
	bool bottomUp = false;
	DIBSECTION ds = {};
	if (g_macBackground && GetObjectW(g_macBackground, sizeof(ds), &ds) == sizeof(ds) && ds.dsBm.bmBits)
	{
		bg = (const BYTE*)ds.dsBm.bmBits;
		bw = ds.dsBm.bmWidth;
		bh = ds.dsBm.bmHeight;
		bstride = ds.dsBm.bmWidthBytes;
		bottomUp = ds.dsBmih.biHeight > 0;
	}

	BITMAPINFO bi = {};
	bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
	bi.bmiHeader.biWidth = w;
	bi.bmiHeader.biHeight = -h;
	bi.bmiHeader.biPlanes = 1;
	bi.bmiHeader.biBitCount = 32;
	bi.bmiHeader.biCompression = BI_RGB;
	void* bits = nullptr;
	HBITMAP dib = CreateDIBSection(nullptr, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
	if (!dib)
		return;
	int a = (int)(min(1.f, max(0.f, g_macPillAlpha)) * 256);
	for (int y = 0; y < h; ++y)
		for (int x = 0; x < w; ++x)
		{
			const BYTE* p = g_macPillPix + (y * g_macPillW + x) * 4;
			BYTE* d = (BYTE*)bits + (y * w + x) * 4;
			if (bg && a < 256)
			{
				int sx = min(max(pt.x + x, 0), bw - 1), sy = min(max(pt.y + y, 0), bh - 1);
				const BYTE* b = bg + (bottomUp ? (bh - 1 - sy) : sy) * bstride + sx * 4;
				for (int c = 0; c < 3; ++c)
					d[c] = (BYTE)((b[c] * (256 - a) + p[c] * a) >> 8);
			}
			else
			{
				d[0] = p[0]; d[1] = p[1]; d[2] = p[2];
			}
			d[3] = 255;
		}
	HBRUSH old = g_macPillBrush;
	g_macPillBrush = CreatePatternBrush(dib);
	DeleteObject(dib);
	if (old)
		DeleteObject(old);
	InvalidateRect(edit, nullptr, TRUE);
}

int MacFailCount() { return g_macFails; }

void MacLogChar(HWND hwnd, wchar_t c)
{
	UNREFERENCED_PARAMETER(hwnd);
	UNREFERENCED_PARAMETER(c);  // sem log por tecla
}

static void MacHideLinks()
{
	auto frame = CLogonFrame::GetSingleton();
	if (!frame)
		return;
	if (g_macFails < 3)
	{
		DirectUI::Element* link = frame->FindDescendent(DirectUI::StrToID(L"CommandLink"));
		if (link)
		{
			for (DirectUI::Element* e = link; e; e = (e == link ? link->GetParent() : nullptr))
			{
				if (!e->GetVisible() && e->GetLayoutPos() == -3)
					continue;
				e->SetLayoutPos(-3);
				e->SetVisible(false);
			}
		}
	}
	if (g_macCompOk)
	{
		const wchar_t* hideIds[] = { L"Options", L"ShutDownFrame", L"ShutDownOptions", L"Accessibility", L"ShowPLAP", L"DisconnectPLAP", L"SwitchUser", L"OtherTiles" };
		for (auto id : hideIds)
		{
			if (DirectUI::Element* el = frame->FindDescendent(DirectUI::StrToID(id)))
			{
				if (el->GetVisible() || el->GetLayoutPos() != -3)
				{
					el->SetLayoutPos(-3);
					el->SetVisible(false);
				}
			}
		}
	}
}


// PIN/senha errados: em vez da caixa do Windows, a pílula treme; o "esqueci o PIN" só aparece no 3º erro
static void MacWrongCredential();
static HWND MacVisibleEdit();  // em macoverlay.inl

bool MacOnCredentialError(LONG status, LONG subStatus)
{
	g_macStatus = false;
	MacLog(L"erro de credencial: 0x%08X / 0x%08X", (unsigned)status, (unsigned)subStatus);
	unsigned st = (unsigned)status, sub = (unsigned)subStatus;
	// senha errada (0xC000006D/6A) ou PIN errado (STATUS_SMARTCARD_WRONG_PIN / SCARD_W_WRONG_CHV)
	bool wrong = st == 0xC000006D || st == 0xC000006A || sub == 0xC000006A
		|| st == 0xC0000380 || sub == 0xC0000380 || st == 0x8010006B || sub == 0x8010006B;
	if (!wrong)
		return false;
	MacWrongCredential();
	return true;
}

// o PIN errado não passa pelo erro de credencial: o provedor do PIN confere antes e devolve só o texto
// ("O PIN está incorreto. Tente novamente."). Só esse caso vira tremida; PIN bloqueado etc. seguem com a mensagem.
bool MacOnSerializationError(const wchar_t* message)
{
	if (!message || !*message || !g_macCompOk)
		return false;
	MacLog(L"falha ao montar a credencial: %s", message);
	if (!MacMsgPinErrado(message))  // no idioma de exibição (macidioma.h)
		return false;
	g_macStatus = false;
	MacWrongCredential();
	// como no Mac, o campo volta vazio (o Windows às vezes devolve o PIN digitado)
	SetTimer(nullptr, 0, 150, [](HWND, UINT, UINT_PTR id, DWORD) {
		KillTimer(nullptr, id);
		if (HWND e = MacVisibleEdit())
			if (GetWindowTextLengthW(e) > 0)
				SetWindowTextW(e, L"");
	});
	return true;
}

static void MacWrongCredential()
{
	++g_macFails;
	g_macLastFail = GetTickCount();
	if (g_macFails >= 3 && g_macCompOk)
		MacCompShowLink(true);  // "esqueci o PIN" a partir do 3º erro (o bloqueio do Windows vem com outro código)
	if (!g_macRevealed)
		MacReveal(L"erro");
	if (g_macCompOk)
		MacCompShake();
	else
		MacAnimate(2);
	if (g_macFails >= 3)
		MacShowHiddenLinks();
}

static HBITMAP MacLoadJpg(const wchar_t* path);
static ULONGLONG MacCarimbo(const wchar_t* arq);
static ULONGLONG g_macPapelCarimbo = 0;
static wchar_t g_macLoadedWallpaperPath[MAX_PATH] = L"";

static bool MacResolveUserProfileAndSid(const wchar_t* userName, wchar_t* outProfile, size_t cchProfile, wchar_t* outSid, size_t cchSid)
{
	if (outProfile && cchProfile) outProfile[0] = L'\0';
	if (outSid && cchSid) outSid[0] = L'\0';

	auto readProfileBySid = [&](const wchar_t* sidStr, wchar_t* dstProf, size_t cchDstProf, wchar_t* dstSid, size_t cchDstSid) -> bool {
		if (!sidStr || !*sidStr) return false;
		if (dstSid && cchDstSid) wcscpy_s(dstSid, cchDstSid, sidStr);
		wchar_t key[256];
		swprintf_s(key, L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\ProfileList\\%s", sidStr);
		wchar_t rawPath[MAX_PATH] = L"";
		DWORD cb = sizeof(rawPath);
		if (RegGetValueW(HKEY_LOCAL_MACHINE, key, L"ProfileImagePath", RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ | RRF_NOEXPAND, nullptr, rawPath, &cb) == ERROR_SUCCESS && rawPath[0])
		{
			if (dstProf && cchDstProf)
				ExpandEnvironmentStringsW(rawPath, dstProf, (DWORD)cchDstProf);
			return true;
		}
		return false;
	};

	if (userName && *userName)
	{
		BYTE sidBuf[SECURITY_MAX_SID_SIZE];
		DWORD cbSid = sizeof(sidBuf);
		wchar_t dom[256];
		DWORD cbDom = ARRAYSIZE(dom);
		SID_NAME_USE use;
		if (LookupAccountNameW(nullptr, userName, sidBuf, &cbSid, dom, &cbDom, &use))
		{
			LPWSTR sidStr = nullptr;
			if (ConvertSidToStringSidW(sidBuf, &sidStr))
			{
				bool ok = readProfileBySid(sidStr, outProfile, cchProfile, outSid, cchSid);
				LocalFree(sidStr);
				if (ok) return true;
			}
		}

		HKEY hList = nullptr;
		if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\ProfileList", 0, KEY_READ, &hList) == ERROR_SUCCESS)
		{
			for (DWORD idx = 0;; ++idx)
			{
				wchar_t subName[128];
				DWORD cchSub = ARRAYSIZE(subName);
				if (RegEnumKeyExW(hList, idx, subName, &cchSub, nullptr, nullptr, nullptr, nullptr) != ERROR_SUCCESS)
					break;
				if (wcsncmp(subName, L"S-1-5-21-", 9) != 0)
					continue;
				wchar_t prof[MAX_PATH] = L"";
				if (!readProfileBySid(subName, prof, ARRAYSIZE(prof), nullptr, 0))
					continue;
				const wchar_t* base = wcsrchr(prof, L'\\');
				if (base && _wcsicmp(base + 1, userName) == 0)
				{
					if (outProfile && cchProfile) wcscpy_s(outProfile, cchProfile, prof);
					if (outSid && cchSid) wcscpy_s(outSid, cchSid, subName);
					RegCloseKey(hList);
					return true;
				}
				PSID pSid = nullptr;
				if (ConvertStringSidToSidW(subName, &pSid))
				{
					wchar_t acct[128], dom2[128];
					DWORD cchAcct = ARRAYSIZE(acct), cchDom2 = ARRAYSIZE(dom2);
					SID_NAME_USE use2;
					if (LookupAccountSidW(nullptr, pSid, acct, &cchAcct, dom2, &cchDom2, &use2))
					{
						LPBYTE uiBuf = nullptr;
						if (NetUserGetInfo(nullptr, acct, 2, &uiBuf) == NERR_Success && uiBuf)
						{
							USER_INFO_2* ui2 = (USER_INFO_2*)uiBuf;
							bool match = (_wcsicmp(acct, userName) == 0) || (ui2->usri2_full_name && _wcsicmp(ui2->usri2_full_name, userName) == 0);
							NetApiBufferFree(uiBuf);
							if (match)
							{
								LocalFree(pSid);
								if (outProfile && cchProfile) wcscpy_s(outProfile, cchProfile, prof);
								if (outSid && cchSid) wcscpy_s(outSid, cchSid, subName);
								RegCloseKey(hList);
								return true;
							}
						}
					}
					LocalFree(pSid);
				}
			}
			RegCloseKey(hList);
		}
	}

	HANDLE tok = nullptr;
	if (WTSQueryUserToken(WTSGetActiveConsoleSessionId(), &tok))
	{
		BYTE buf[256];
		DWORD got = 0;
		if (GetTokenInformation(tok, TokenUser, buf, sizeof(buf), &got))
		{
			LPWSTR sidStr = nullptr;
			if (ConvertSidToStringSidW(((TOKEN_USER*)buf)->User.Sid, &sidStr))
			{
				bool ok = readProfileBySid(sidStr, outProfile, cchProfile, outSid, cchSid);
				LocalFree(sidStr);
				CloseHandle(tok);
				if (ok) return true;
			}
		}
		CloseHandle(tok);
	}
	return false;
}

static bool MacResolveWacOSThemeWallpaper(wchar_t* outPath, size_t cchOut, const wchar_t** outThemeName = nullptr)
{
	if (outPath && cchOut) outPath[0] = L'\0';
	if (outThemeName) *outThemeName = L"Tahoe";

	wchar_t ajustesPath[MAX_PATH] = L"";
	auto trySid = [&](const wchar_t* sidStr) -> bool {
		if (!sidStr || !*sidStr) return false;
		wchar_t key[256], rawPath[MAX_PATH] = L"", prof[MAX_PATH] = L"";
		swprintf_s(key, L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\ProfileList\\%s", sidStr);
		DWORD cb = sizeof(rawPath);
		if (RegGetValueW(HKEY_LOCAL_MACHINE, key, L"ProfileImagePath", RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ | RRF_NOEXPAND, nullptr, rawPath, &cb) != ERROR_SUCCESS || !rawPath[0])
			return false;
		ExpandEnvironmentStringsW(rawPath, prof, ARRAYSIZE(prof));
		wchar_t cand[MAX_PATH];
		swprintf_s(cand, L"%s\\AppData\\Roaming\\Shell\\ajustes.txt", prof);
		if (GetFileAttributesW(cand) != INVALID_FILE_ATTRIBUTES)
		{
			wcscpy_s(ajustesPath, cand);
			return true;
		}
		return false;
	};

	if (!trySid(g_macActiveUserSid))
	{
		HKEY hList = nullptr;
		if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\ProfileList", 0, KEY_READ, &hList) == ERROR_SUCCESS)
		{
			for (DWORD idx = 0;; ++idx)
			{
				wchar_t subName[128];
				DWORD cchSub = ARRAYSIZE(subName);
				if (RegEnumKeyExW(hList, idx, subName, &cchSub, nullptr, nullptr, nullptr, nullptr) != ERROR_SUCCESS)
					break;
				if (wcsncmp(subName, L"S-1-5-21-", 9) == 0 && trySid(subName))
					break;
			}
			RegCloseKey(hList);
		}
	}

	bool liquidGlass = true;
	bool goldenGate = false;
	bool leopard = false;
	if (ajustesPath[0])
	{
		FILE* fp = nullptr;
		if (_wfopen_s(&fp, ajustesPath, L"rb") == 0 && fp)
		{
			fseek(fp, 0, SEEK_END);
			long sz = ftell(fp);
			fseek(fp, 0, SEEK_SET);
			if (sz > 0 && sz < 1024 * 1024)
			{
				std::string utf8((size_t)sz, '\0');
				size_t rd = fread(&utf8[0], 1, (size_t)sz, fp);
				utf8.resize(rd);
				int wlen = MultiByteToWideChar(CP_UTF8, 0, utf8.data(), (int)utf8.size(), nullptr, 0);
				if (wlen > 0)
				{
					std::wstring wtxt((size_t)wlen, L'\0');
					MultiByteToWideChar(CP_UTF8, 0, utf8.data(), (int)utf8.size(), &wtxt[0], wlen);
					size_t pos = (!wtxt.empty() && wtxt[0] == 0xFEFF) ? 1 : 0;
					while (pos < wtxt.size())
					{
						size_t eol = wtxt.find_first_of(L"\r\n", pos);
						std::wstring line = (eol == std::wstring::npos) ? wtxt.substr(pos) : wtxt.substr(pos, eol - pos);
						pos = (eol == std::wstring::npos) ? wtxt.size() : eol + 1;
						while (!line.empty() && (line.back() == L' ' || line.back() == L'\t')) line.pop_back();
						size_t eq = line.find(L'=');
						if (eq == std::wstring::npos || line.empty() || line[0] == L'#') continue;
						std::wstring k = line.substr(0, eq);
						std::wstring v = line.substr(eq + 1);
						if (k == L"liquid_glass") liquidGlass = (v == L"1");
						else if (k == L"golden_gate") goldenGate = (v == L"1");
						else if (k == L"leopard") leopard = (v == L"1");
					}
				}
			}
			fclose(fp);
		}
	}

	const wchar_t* fileName = L"tahoe.jpg";
	const wchar_t* themeName = L"Tahoe";
	if (liquidGlass && goldenGate) { fileName = L"goldengate.jpg"; themeName = L"Golden Gate"; }
	else if (liquidGlass)          { fileName = L"tahoe.jpg";      themeName = L"Tahoe"; }
	else if (leopard)              { fileName = L"leopard.jpg";    themeName = L"Leopard"; }
	else                           { fileName = L"sequoia.jpg";    themeName = L"Sequoia"; }

	wchar_t cand[MAX_PATH];
	swprintf_s(cand, L"C:\\ProgramData\\AuthUX\\wallpapers\\%s", fileName);
	if (GetFileAttributesW(cand) != INVALID_FILE_ATTRIBUTES)
	{
		if (outPath && cchOut) wcscpy_s(outPath, cchOut, cand);
		if (outThemeName) *outThemeName = themeName;
		return true;
	}
	return false;
}

static HBITMAP MacLoadThemeDefaultWallpaper()
{
	wchar_t themePath[MAX_PATH] = L"";
	const wchar_t* themeName = L"Tahoe";
	if (MacResolveWacOSThemeWallpaper(themePath, ARRAYSIZE(themePath), &themeName))
	{
		ULONGLONG stamp = MacCarimbo(themePath);
		if (stamp != 0)
		{
			if (HBITMAP bmp = MacLoadJpg(themePath))
			{
				wcscpy_s(g_macLoadedWallpaperPath, themePath);
				g_macPapelCarimbo = stamp;
				MacLog(L"papel do tema WacOS (%s) carregado: %s", themeName, themePath);
				return bmp;
			}
		}
	}
	return nullptr;
}

static HBITMAP MacLoadUserWallpaper(const wchar_t* userName)
{
	auto frameNow = CLogonFrame::GetSingleton();
	bool isUnlock = frameNow && frameNow->MacNoBloqueio();
	bool hasZoomed = frameNow && frameNow->m_LogonUserList && frameNow->m_LogonUserList->GetZoomedTile() != nullptr;
	if ((userName && *userName) || isUnlock || hasZoomed)
	{
		wchar_t prof[MAX_PATH] = L"";
		wchar_t sid[128] = L"";
		if (MacResolveUserProfileAndSid(userName, prof, ARRAYSIZE(prof), sid, ARRAYSIZE(sid)))
		{
			if (sid[0])
				wcscpy_s(g_macActiveUserSid, sid);
			if (prof[0])
			{
				wchar_t twPath[MAX_PATH];
				swprintf_s(twPath, L"%s\\AppData\\Roaming\\Microsoft\\Windows\\Themes\\TranscodedWallpaper", prof);
				ULONGLONG stamp = MacCarimbo(twPath);
				if (stamp != 0)
				{
					HBITMAP bmp = MacLoadJpg(twPath);
					if (bmp)
					{
						wcscpy_s(g_macLoadedWallpaperPath, twPath);
						g_macPapelCarimbo = stamp;
						MacLog(L"papel do usuario carregado: %s", twPath);
						return bmp;
					}
				}
			}
		}
	}
	if (HBITMAP themeBmp = MacLoadThemeDefaultWallpaper())
		return themeBmp;
	HBITMAP fetched = nullptr;
	CBackground::GetBackground(&fetched);
	if (fetched)
	{
		g_macLoadedWallpaperPath[0] = L'\0';
		g_macPapelCarimbo = 1;
	}
	return fetched;
}

void MacOnUserChanged(const wchar_t* name)
{
	auto f = CLogonFrame::GetSingleton();
	if (!f || (!f->MacNoBloqueio() && (!f->m_LogonUserList || !f->m_LogonUserList->GetZoomedTile())))
		return;
	wchar_t prof[MAX_PATH] = L"";
	wchar_t sid[128] = L"";
	if (!MacResolveUserProfileAndSid(name, prof, ARRAYSIZE(prof), sid, ARRAYSIZE(sid)))
		return;
	if (sid[0])
		wcscpy_s(g_macActiveUserSid, sid);
	if (!prof[0])
		return;
	wchar_t twPath[MAX_PATH];
	swprintf_s(twPath, L"%s\\AppData\\Roaming\\Microsoft\\Windows\\Themes\\TranscodedWallpaper", prof);
	ULONGLONG stamp = MacCarimbo(twPath);
	if (stamp == 0)
		return;
	if (_wcsicmp(g_macLoadedWallpaperPath, twPath) == 0 && stamp == g_macPapelCarimbo && g_macWallpaper)
		return;
	HBITMAP bmp = MacLoadJpg(twPath);
	if (!bmp)
		return;
	if (g_macWallpaper)
		DeleteObject(g_macWallpaper);
	g_macWallpaper = bmp;
	wcscpy_s(g_macLoadedWallpaperPath, twPath);
	g_macPapelCarimbo = stamp;
	g_macBackground = nullptr;
	f->SetBackgroundGraphics(__LINE__);
}

#include "macoverlay.inl"

void MacRefreshUserWallpaper()
{
	if (g_macUserName[0])
		MacOnUserChanged(g_macUserName);
}

static void MacRestoreThemeWallpaperIfNeeded()
{
	g_macUserName[0] = L'\0';
	wchar_t themePath[MAX_PATH] = L"";
	if (!MacResolveWacOSThemeWallpaper(themePath, ARRAYSIZE(themePath)))
		return;
	ULONGLONG stamp = MacCarimbo(themePath);
	if (stamp == 0)
		return;
	if (_wcsicmp(g_macLoadedWallpaperPath, themePath) == 0 && stamp == g_macPapelCarimbo && g_macWallpaper)
		return;
	HBITMAP bmp = MacLoadJpg(themePath);
	if (!bmp)
		return;
	if (g_macWallpaper)
		DeleteObject(g_macWallpaper);
	g_macWallpaper = bmp;
	wcscpy_s(g_macLoadedWallpaperPath, themePath);
	g_macPapelCarimbo = stamp;
	g_macBackground = nullptr;
	if (auto f = CLogonFrame::GetSingleton())
		f->SetBackgroundGraphics(__LINE__);
}

void CLogonFrame::MacUpdateClock()
{
	static WORD lastMinute = 0xFFFF;
	static HKL lastHkl = nullptr;
	SYSTEMTIME st;
	GetLocalTime(&st);
	HKL curHkl = GetKeyboardLayout(0);
	if (st.wMinute == lastMinute && curHkl == lastHkl)
		return;
	bool first = lastMinute == 0xFFFF;
	lastMinute = st.wMinute;
	lastHkl = curHkl;
	if (!first)
		SetBackgroundGraphics(__LINE__);
}


void CLogonFrame::MacShowInputSwitch()
{
	auto addUniqueHkl = [&](HKL h) {
		if (!h) return;
		for (HKL existing : g_macInputHkls)
			if (existing == h) return;
		g_macInputHkls.push_back(h);
	};

	g_macInputHkls.clear();
	HKL cur = GetKeyboardLayout(0);
	addUniqueHkl(cur);

	int cnt = GetKeyboardLayoutList(0, nullptr);
	if (cnt > 0 && cnt <= 32)
	{
		HKL list[32] = {};
		int got = GetKeyboardLayoutList(cnt, list);
		for (int i = 0; i < got; ++i)
			addUniqueHkl(list[i]);
	}

	const wchar_t* roots[2] = { g_macActiveUserSid[0] ? g_macActiveUserSid : nullptr, L".DEFAULT" };
	for (const wchar_t* root : roots)
	{
		if (!root) continue;
		wchar_t sub[256];
		swprintf_s(sub, L"%s\\Keyboard Layout\\Preload", root);
		HKEY hk = nullptr;
		if (RegOpenKeyExW(HKEY_USERS, sub, 0, KEY_READ, &hk) == ERROR_SUCCESS)
		{
			for (int idx = 1; idx <= 16; ++idx)
			{
				wchar_t valName[16], klid[32] = L"";
				swprintf_s(valName, L"%d", idx);
				DWORD cb = sizeof(klid);
				if (RegGetValueW(hk, nullptr, valName, RRF_RT_REG_SZ, nullptr, klid, &cb) != ERROR_SUCCESS || !klid[0])
					break;
				HKL loaded = LoadKeyboardLayoutW(klid, KLF_NOTELLSHELL);
				addUniqueHkl(loaded);
			}
			RegCloseKey(hk);
		}
		if (g_macInputHkls.size() > 1)
			break;
	}

	if (g_macInputHkls.empty())
		return;

	std::vector<std::wstring> labels;
	const wchar_t* ptrs[8] = {};
	int n = (int)(std::min)(g_macInputHkls.size(), (size_t)8);
	for (int i = 0; i < n; ++i)
	{
		HKL h = g_macInputHkls[i];
		LANGID lang = LOWORD((UINT_PTR)h);
		WORD dev = HIWORD((UINT_PTR)h);
		std::wstring name;
		if (PRIMARYLANGID(lang) == LANG_ENGLISH)
			name = L"U.S.";
		else if (PRIMARYLANGID(lang) == LANG_ARABIC)
			name = (dev == 0xd001 || dev == 0x0429) ? L"Arabic (102)" : L"Arabic";
		else if (PRIMARYLANGID(lang) == LANG_PORTUGUESE)
			name = L"Brasileiro";
		else if (PRIMARYLANGID(lang) == LANG_SPANISH)
			name = L"Español";
		else
		{
			wchar_t buf[64] = L"";
			if (GetLocaleInfoW(MAKELCID(lang, SORT_DEFAULT), LOCALE_SENGLISHLANGUAGENAME, buf, ARRAYSIZE(buf)) > 0 && buf[0])
				name = buf;
			else
				name = L"Keyboard";
		}
		std::wstring prefix = (h == cur) ? L"\u2713  " : L"     ";
		labels.push_back(prefix + name);
	}
	for (int i = 0; i < n; ++i)
		ptrs[i] = labels[i].c_str();

	HWND hwnd = GetHWND();
	RECT frc = {};
	GetClientRect(hwnd, &frc);
	float u = min(2.f, max(0.65f, frc.bottom / 889.f));
	float powerX = frc.right - 21.f * u, keyX = powerX - 37.f * u;
	g_macSegMenu = false;
	g_macInputMenu = true;
	MacCompMenu(ptrs, n, -1, POINT{ (LONG)(keyX + 12.f * u), (LONG)(26.f * u) });
}
// tema do Windows do usuário da sessão (SystemUsesLightTheme); na tela de logon sem usuário, o padrão (.DEFAULT)
static bool MacLightTheme()
{
	DWORD v = 1, cb = sizeof(v);
	HANDLE tok = nullptr;
	if (WTSQueryUserToken(WTSGetActiveConsoleSessionId(), &tok))
	{
		BYTE buf[256];
		DWORD got = 0;
		if (GetTokenInformation(tok, TokenUser, buf, sizeof(buf), &got))
		{
			LPWSTR sid = nullptr;
			if (ConvertSidToStringSidW(((TOKEN_USER*)buf)->User.Sid, &sid))
			{
				wchar_t key[300];
				swprintf_s(key, L"%s\\Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize", sid);
				LONG r = RegGetValueW(HKEY_USERS, key, L"SystemUsesLightTheme", RRF_RT_REG_DWORD, nullptr, &v, &cb);
				LocalFree(sid);
				CloseHandle(tok);
				if (r == ERROR_SUCCESS)
					return v != 0;
				return true;
			}
		}
		CloseHandle(tok);
	}
	cb = sizeof(v);
	if (RegGetValueW(HKEY_USERS, L".DEFAULT\\Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
		L"SystemUsesLightTheme", RRF_RT_REG_DWORD, nullptr, &v, &cb) == ERROR_SUCCESS)
		return v != 0;
	return true;
}

// papel dinâmico: C:\Windows\Web\Screen\macOS\tahoe-claro|escuro.mp4 (e .jpg com o 1º quadro, usado no vidro)
static HBITMAP MacLoadJpg(const wchar_t* path)
{
	HBITMAP out = nullptr;
	IWICImagingFactory* wic = nullptr;
	IWICBitmapDecoder* dec = nullptr;
	IWICBitmapFrameDecode* fr = nullptr;
	IWICFormatConverter* conv = nullptr;
	if (SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic)))
		&& SUCCEEDED(wic->CreateDecoderFromFilename(path, nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &dec))
		&& SUCCEEDED(dec->GetFrame(0, &fr)) && SUCCEEDED(wic->CreateFormatConverter(&conv))
		&& SUCCEEDED(conv->Initialize(fr, GUID_WICPixelFormat32bppBGR, WICBitmapDitherTypeNone, nullptr, 0, WICBitmapPaletteTypeCustom)))
	{
		UINT w = 0, h = 0;
		conv->GetSize(&w, &h);
		BITMAPINFO bi = {};
		bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
		bi.bmiHeader.biWidth = w;
		bi.bmiHeader.biHeight = -(LONG)h;
		bi.bmiHeader.biPlanes = 1;
		bi.bmiHeader.biBitCount = 32;
		void* bits = nullptr;
		out = CreateDIBSection(nullptr, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
		if (out && FAILED(conv->CopyPixels(nullptr, w * 4, w * h * 4, (BYTE*)bits)))
		{
			DeleteObject(out);
			out = nullptr;
		}
	}
	SafeRelease(&conv);
	SafeRelease(&fr);
	SafeRelease(&dec);
	SafeRelease(&wic);
	return out;
}

static void MacDrawTopIcons(HBITMAP top)
{
	auto frame = CLogonFrame::GetSingleton();
	DIBSECTION ds = {};
	if (!frame || GetObjectW(top, sizeof(ds), &ds) != sizeof(ds) || !ds.dsBm.bmBits)
		return;
	BYTE* dst = (BYTE*)ds.dsBm.bmBits;
	int W = ds.dsBm.bmWidth, H = abs(ds.dsBmih.biHeight);
	// sem a setinha ao lado da energia (ShutDownOptions): no Mac ela não existe e o botão de energia já abre o menu;
	// o lugar dela fica vazio nos authui*.xml para os ícones não andarem
	// a acessibilidade também saiu do canto: a tela do macOS 27 só tem teclado, (bateria, Wi-Fi) e energia. Ela
	// continua no Win+U; o lugar fica vazio nos authui*.xml para o "Brasileiro ⌨" não ficar coberto
	struct { const wchar_t* id; int res; } icons[] = { { L"ShutDown", 12215 } };
	for (auto& ic : icons)
	{
		DirectUI::Element* el = frame->FindDescendent(DirectUI::StrToID(ic.id));
		if (!el || !el->GetVisible())
			continue;
		POINT p0 = { 0, 0 }, p;
		frame->MapElementPoint(el, &p0, &p);
		int ew = el->GetWidth(), eh = el->GetHeight();
		HBITMAP g = (HBITMAP)LoadImageW(HINST_THISCOMPONENT, MAKEINTRESOURCEW(ic.res), IMAGE_BITMAP, 0, 0, LR_CREATEDIBSECTION);
		DIBSECTION gs = {};
		if (!g || GetObjectW(g, sizeof(gs), &gs) != sizeof(gs) || !gs.dsBm.bmBits)
		{
			if (g) DeleteObject(g);
			continue;
		}
		int gw = gs.dsBm.bmWidth, gh = abs(gs.dsBmih.biHeight);
		bool bottomUp = gs.dsBmih.biHeight > 0;
		// como no authui*.xml: 8rp de folga embaixo (de 30rp) põem o glifo na linha do "Brasileiro ⌨" (o Windows não
		// deixa mudar o lugar da caixa do botão: margem, altura e folga da linha não mexem nela)
		int ox = p.x + (ew - gw) / 2, oy = p.y + (eh - eh * 8 / 30 - gh) / 2;
		for (int y = 0; y < gh; ++y)
			for (int x = 0; x < gw; ++x)
			{
				int tx = ox + x, ty = oy + y;
				if (tx < 0 || ty < 0 || tx >= W || ty >= H)
					continue;
				const BYTE* s = (const BYTE*)gs.dsBm.bmBits + (bottomUp ? (gh - 1 - y) : y) * gs.dsBm.bmWidthBytes + x * 4;
				BYTE* d = dst + ty * ds.dsBm.bmWidthBytes + tx * 4;
				int a = s[3];
				for (int c = 0; c < 3; ++c)  // glifo branco (alfa direto) sobre a camada pré-multiplicada
					d[c] = (BYTE)(s[c] * a / 255 + d[c] * (255 - a) / 255);
				d[3] = (BYTE)(a + d[3] * (255 - a) / 255);
			}
		DeleteObject(g);
	}
}

static int g_macThemeLoaded = -1;  // tema do papel carregado (0 escuro, 1 claro, 2 personalizado)
// data e tamanho do arquivo do papel carregado: os Ajustes do WacOS trocam o personalizado.jpg (Escolher Imagem,
// papel da mesa) e apagam (Usar o Padrão) com a tela aberta, e a tela de logon do boot fica aberta entre sessões
static ULONGLONG MacCarimbo(const wchar_t* arq)
{
	WIN32_FILE_ATTRIBUTE_DATA fa;
	if (!GetFileAttributesExW(arq, GetFileExInfoStandard, &fa))
		return 0;
	ULONGLONG t = ((ULONGLONG)fa.ftLastWriteTime.dwHighDateTime << 32) | fa.ftLastWriteTime.dwLowDateTime;
	ULONGLONG n = ((ULONGLONG)fa.nFileSizeHigh << 32) | fa.nFileSizeLow;
	return (t ^ (n * 0x9E3779B97F4A7C15ull)) | 1;  // nunca 0 (0 = sem arquivo)
}

// marca "tela sendo montada" no começo e no fim (maccomp.cpp): o fade de entrada espera ela assentar
void MacCompOcupado();
struct MacMontando { MacMontando() { MacCompOcupado(); } ~MacMontando() { MacCompOcupado(); } };

void CLogonFrame::SetBackgroundGraphics(int linha)
{
	MacMontando montando;
	{
		static ULONGLONG s_ultimo = 0;
		ULONGLONG agora = GetTickCount64();
		if (agora - s_ultimo < 100)
			MacLog(L"fundo pedido de novo em %llu ms (linha %d)", agora - s_ultimo, linha);
		s_ultimo = agora;
	}
	// o fade de entrada está andando (são 250 ms): remontar o fundo agora (110-160 ms) parava o fade no meio. Remonta
	// logo depois dele; o que muda é só o vidro da pílula, que ainda nem apareceu.
	{
		bool MacCompEntrando();
		if (g_macCompOk && g_macWallpaper && MacCompEntrando())
		{
			static UINT_PTR s_depois = 0;
			if (!s_depois)
				s_depois = SetTimer(nullptr, 0, 60, [](HWND, UINT, UINT_PTR id, DWORD) {
					bool MacCompEntrando();
					if (MacCompEntrando())
						return;
					KillTimer(nullptr, id);
					s_depois = 0;
					if (auto f = CLogonFrame::GetSingleton())
						f->SetBackgroundGraphics(-1);
				});
			MacLog(L"fundo adiado para depois do fade de entrada (linha %d)", linha);
			return;
		}
	}
	auto InsideFrameElement = FindDescendent(DirectUI::StrToID(L"InsideFrame"));

	// Per-account opt-in live Aerial background; pre-account picker stays on theme wallpaper (dynamic=false).
	bool dynamic = false;
	wchar_t mp4[MAX_PATH] = {};
	{
		bool hasZoomed = (m_LogonUserList && m_LogonUserList->GetZoomedTile() != nullptr);
		bool perAccount = (MacNoBloqueio() || hasZoomed);
		if (perAccount)
		{
			bool optIn = false;
			{
				wchar_t iniVal[16] = L"";
				GetPrivateProfileStringW(L"Aerial", L"enabled", L"", iniVal, ARRAYSIZE(iniVal), L"C:\\ProgramData\\AuthUX\\aerial.ini");
				if (iniVal[0] == L'1') optIn = true;
			}
			wchar_t prof[MAX_PATH] = L"";
			if (g_macActiveUserSid[0])
			{
				wchar_t key[256], rawPath[MAX_PATH] = L"";
				swprintf_s(key, L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\ProfileList\\%s", g_macActiveUserSid);
				DWORD cb = sizeof(rawPath);
				if (RegGetValueW(HKEY_LOCAL_MACHINE, key, L"ProfileImagePath", RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ | RRF_NOEXPAND, nullptr, rawPath, &cb) == ERROR_SUCCESS && rawPath[0])
					ExpandEnvironmentStringsW(rawPath, prof, ARRAYSIZE(prof));
			}
			if (!optIn && prof[0])
			{
				wchar_t aj[MAX_PATH];
				swprintf_s(aj, L"%s\\AppData\\Roaming\\Shell\\ajustes.txt", prof);
				FILE* fp = nullptr;
				if (_wfopen_s(&fp, aj, L"rb") == 0 && fp)
				{
					char buf[8192];
					size_t rd = fread(buf, 1, sizeof(buf) - 1, fp);
					buf[rd] = '\0';
					fclose(fp);
					if (strstr(buf, "bloqueio_aerial=1") || strstr(buf, "aerial_lockscreen=1"))
						optIn = true;
				}
			}
			if (optIn && prof[0])
			{
				// Only play Aerial on lock screen if desktop wallpaper is an Aerial frame/import (not a normal still image)
				bool wpIsAerial = true;
				if (g_macActiveUserSid[0])
				{
					wchar_t wpKey[256], wpVal[MAX_PATH] = L"";
					swprintf_s(wpKey, L"%s\\Control Panel\\Desktop", g_macActiveUserSid);
					DWORD cb = sizeof(wpVal);
					if (RegGetValueW(HKEY_USERS, wpKey, L"WallPaper", RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ, nullptr, wpVal, &cb) == ERROR_SUCCESS && wpVal[0])
					{
						if (!wcsstr(wpVal, L"\\Shell\\Aerial\\Frozen-") && !wcsstr(wpVal, L"\\Wallpapers macOS\\Aerials\\"))
							wpIsAerial = false;
					}
				}
				wchar_t selPath[MAX_PATH];
				swprintf_s(selPath, L"%s\\AppData\\Roaming\\Shell\\Aerial\\selection.txt", prof);
				FILE* fp = nullptr;
				if (wpIsAerial && _wfopen_s(&fp, selPath, L"rb") == 0 && fp)
				{
					char line[1024] = "";
					if (fgets(line, sizeof(line), fp))
					{
						size_t len = strlen(line);
						while (len > 0 && (line[len - 1] == '\r' || line[len - 1] == '\n'))
							line[--len] = '\0';
						if (len > 0)
						{
							wchar_t wvid[MAX_PATH] = L"";
							if (MultiByteToWideChar(CP_UTF8, 0, line, -1, wvid, ARRAYSIZE(wvid)) > 0 &&
								GetFileAttributesW(wvid) != INVALID_FILE_ATTRIBUTES)
							{
								wchar_t proxy[MAX_PATH] = L"";
								FILE* rfp = nullptr;
								if (_wfopen_s(&rfp, L"F:\\WacOS-AuthUX\\state\\aerial-resume.json", L"rb") == 0 && rfp)
								{
									char jbuf[4096];
									size_t jrd = fread(jbuf, 1, sizeof(jbuf) - 1, rfp);
									jbuf[jrd] = '\0';
									fclose(rfp);
									// Verify resume json videoPath matches selection.txt before using its cached proxy
									bool sameAsset = false;
									const char* vp = strstr(jbuf, "\"videoPath\"");
									if (vp)
									{
										const char* p1 = strchr(vp + 11, '"');
										const char* p2 = p1 ? strchr(p1 + 1, '"') : nullptr;
										if (p1 && p2 && (p2 - p1 - 1) > 0 && (p2 - p1 - 1) < 1020)
										{
											char rawP[1024];
											int ri = 0;
											for (const char* s = p1 + 1; s < p2 && ri < 1020; ++s)
											{
												if (*s == '\\' && (s + 1) < p2 && *(s + 1) == '\\') ++s;
												rawP[ri++] = *s;
											}
											rawP[ri] = '\0';
											wchar_t wJsonPath[MAX_PATH] = L"";
											if (MultiByteToWideChar(CP_UTF8, 0, rawP, -1, wJsonPath, ARRAYSIZE(wJsonPath)) > 0)
												sameAsset = (_wcsicmp(wJsonPath, wvid) == 0);
										}
									}
									const char* vh = sameAsset ? strstr(jbuf, "\"videoHash\"") : nullptr;
									if (vh)
									{
										const char* q1 = strchr(vh + 11, '"');
										const char* q2 = q1 ? strchr(q1 + 1, '"') : nullptr;
										if (q1 && q2 && (q2 - q1 - 1) >= 16)
										{
											wchar_t tag[17] = L"";
											for (int i = 0; i < 16; ++i) tag[i] = (wchar_t)q1[1 + i];
											swprintf_s(proxy, L"F:\\WacOS-AuthUX\\cache\\%s.mp4", tag);
											if (GetFileAttributesW(proxy) == INVALID_FILE_ATTRIBUTES)
												proxy[0] = L'\0';
										}
									}
								}
								if (proxy[0])
								{
									wchar_t aerialDir[MAX_PATH];
									swprintf_s(aerialDir, L"%s\\AppData\\Roaming\\Shell\\Aerial", prof);
									MacCompSetAerialDir(aerialDir, wvid);
									wcscpy_s(mp4, proxy);
									dynamic = true;
								}
							}
						}
					}
					fclose(fp);
				}
			}
		}
		if (!dynamic)
			MacCompVideo(nullptr);
		MacLog(L"aerial lock: perAccount=%d dynamic=%d mp4='%s'", perAccount ? 1 : 0, dynamic ? 1 : 0, mp4);
	}

	if (!g_macWallpaper)
	{
		HBITMAP fetched = MacLoadUserWallpaper(g_macUserName);
		if (!fetched)
			return;
		g_macWallpaper = fetched;
	}

	RECT rc = {};
	GetClientRect(GetHWND(), &rc);
	int W = rc.right, H = rc.bottom;
	if (W <= 0 || H <= 0)
	{
		W = GetSystemMetrics(SM_CXSCREEN);
		H = GetSystemMetrics(SM_CYSCREEN);
	}

	RECT pills[ARRAYSIZE(g_macPills)];
	int pillCount = 0;
	for (int i = 0; i < g_macPillCount; ++i)
		if (MacPillVisible(g_macPills[i]))
			pills[pillCount++] = g_macPills[i].r;
	MacHideLinks();
	// o mesmo fundo (papel, tamanho, pílulas, minuto do relógio, teclado) já montado: usa a cópia. No PC a pílula
	// aparecer remontava o fundo igual ao de 1 s antes (125 ms em 3440x1440) bem na hora da animação.
	static HBITMAP s_fundo = nullptr;
	static wchar_t s_chave[600] = L"";
	wchar_t chave[600];
	{
		SYSTEMTIME st;
		GetLocalTime(&st);
		int n = swprintf_s(chave, L"%p %d %llx %dx%d %02d%02d %p %d", g_macWallpaper, g_macThemeLoaded, g_macPapelCarimbo, W, H,
			st.wHour, st.wMinute, GetKeyboardLayout(0), pillCount);
		for (int i = 0; i < pillCount && n > 0 && n < 540; ++i)
			n += swprintf_s(chave + n, ARRAYSIZE(chave) - n, L" %ld,%ld,%ld,%ld", pills[i].left, pills[i].top, pills[i].right, pills[i].bottom);
	}
	ULONGLONG t0 = GetTickCount64();
	HBITMAP bitmap = nullptr;
	if (s_fundo && wcscmp(chave, s_chave) == 0)
		bitmap = (HBITMAP)CopyImage(s_fundo, IMAGE_BITMAP, 0, 0, LR_CREATEDIBSECTION);
	if (bitmap)
		MacLog(L"fundo Mac %dx%d -> reaproveitado em %llu ms", W, H, GetTickCount64() - t0);
	else
	{
		bitmap = MacComposeBackground(g_macWallpaper, W, H, pills, pillCount, 2, [](const wchar_t* m) { MacLog(L"%s", m); });
		MacLog(L"fundo Mac %dx%d -> %s em %llu ms", W, H, bitmap ? L"ok" : L"falhou (usa o papel puro)", GetTickCount64() - t0);
		if (s_fundo)
			DeleteObject(s_fundo);
		s_fundo = bitmap ? (HBITMAP)CopyImage(bitmap, IMAGE_BITMAP, 0, 0, LR_CREATEDIBSECTION) : nullptr;
		wcscpy_s(s_chave, s_fundo ? chave : L"");
	}
	if (!bitmap)
		bitmap = (HBITMAP)CopyImage(g_macWallpaper, IMAGE_BITMAP, 0, 0, LR_CREATEDIBSECTION);
	if (!bitmap)
		return;

	// o EDIT do campo de senha pinta o fundo com este mesmo pedaço da imagem (com a pílula já desenhada)
	MacKeepBackground(bitmap);
	MacForgetBrushes();

	// papel dinâmico: vídeo no compositor e, por cima dele, a camada com relógio, data e ícones
	if (g_macCompOk && dynamic)
	{
		g_macFundoCamada = true;
		HBITMAP top = MacComposeBackground(g_macWallpaper, W, H, nullptr, 0, 2, nullptr);
		g_macFundoCamada = false;
		if (top)
		{
			DIBSECTION ds = {};
			GetObjectW(top, sizeof(ds), &ds);
			MacDrawTopIcons(top);
			MacCompTop((const BYTE*)ds.dsBm.bmBits, ds.dsBm.bmWidth, abs(ds.dsBmih.biHeight), true);
			DeleteObject(top);
		}
		MacCompVideo(mp4);
	}
	else if (g_macCompOk)
	{
		MacCompTop(nullptr, 0, 0, false);
		MacCompVideo(nullptr);
	}
	// a imagem da saída (só o papel, sem relógio e data): uma vez por tamanho de tela
	if (g_macCompOk && !dynamic)
	{
		static int s_limpoW = 0, s_limpoH = 0;
		static HBITMAP s_limpoPapel = nullptr;
		static ULONGLONG s_limpoCarimbo = 0;
		if (W != s_limpoW || H != s_limpoH || g_macWallpaper != s_limpoPapel || g_macPapelCarimbo != s_limpoCarimbo)
			if (HBITMAP limpo = MacComposeBackground(g_macWallpaper, W, H, nullptr, 0, 3, nullptr))
			{
				DIBSECTION ds = {};
				GetObjectW(limpo, sizeof(ds), &ds);
				MacCompLimpo((const BYTE*)ds.dsBm.bmBits, ds.dsBm.bmWidth, abs(ds.dsBmih.biHeight));
				DeleteObject(limpo);
				s_limpoW = W;
				s_limpoH = H;
				s_limpoPapel = g_macWallpaper;
				s_limpoCarimbo = g_macPapelCarimbo;
			}
	}

	auto graphic = DirectUI::Value::CreateGraphic(bitmap, 4, 0xFFFFFFFF, false, false, false);
	if (!graphic)
	{
		DeleteObject(bitmap);
		return;
	}

	InsideFrameElement->SetValue(DirectUI::Element::BackgroundProp, 1, graphic);
	graphic->Release();
}

void CLogonFrame::RemoveBackgroundGraphics()
{
	DWORD deferCookie;
	StartDefer(&deferCookie);

	auto InsideFrameElement = FindDescendent(DirectUI::StrToID(L"InsideFrame"));
	InsideFrameElement->RemoveLocalValue(DirectUI::Element::BackgroundProp);

	EndDefer(deferCookie);
}

struct SecurityOptionsFlags
{
	LC::LogonUISecurityOptions flag;
	const wchar_t* id;
};

SecurityOptionsFlags secOptsFlags[] = { {LC::LogonUISecurityOptions_Lock,L"SecurityLock"},{LC::LogonUISecurityOptions_LogOff,L"SecurityLogOff"},{LC::LogonUISecurityOptions_ChangePassword,L"SecurityChange"},{LC::LogonUISecurityOptions_TaskManager,L"SecurityTaskManager"},{LC::LogonUISecurityOptions_SwitchUser,L"SecuritySwitchUser"}};

void CLogonFrame::ShowSecurityOptions(LC::LogonUISecurityOptions SecurityOptsFlag, WI::AsyncDeferral<WI::CMarshaledInterfaceResult<LC::ILogonUISecurityOptionsResult>> completion)
{
	m_SecurityOptionsCompletion = wil::make_unique_nothrow<WI::AsyncDeferral<WI::CMarshaledInterfaceResult<LC::ILogonUISecurityOptionsResult>>>(completion);
	if (m_SecurityOptionsCompletion.get() == nullptr)
		return;

	DWORD cookie;
	StartDefer(&cookie);

	g_macSeguranca = true;
	DirectUI::Element* InsideWindow = m_Window->FindDescendent(DirectUI::StrToID(L"InsideWindow"));
	InsideWindow->Add(m_SecurityOptions);
	m_SecurityOptions->SetVisible(true);
	//if (IsHighContrastOn())
	//    _SetUIForHighContrast(1,InsideWindow);
	SetBackgroundGraphics(__LINE__);
	_SelectMode(m_SecurityOptions,true);

	//DWORD optsFlag = 32;
	//if ((SecurityOptsFlag & 0x1F0) != 0)
	//{
	//	//SecurityOptsFlag &= 0xFFFFFE0F;
	//	optsFlag = 96;
	//}
	SetOptions(MessageOptionFlag::Cancel | MessageOptionFlag::ShutDownFrame | MessageOptionFlag::Accessibility);
	//if (!_IsSwitchUserAllowed())
	//    SecurityOptsFlag &= ~0x200u;
	bool bPastFirst = false;
	for (int i = 0; i < ARRAYSIZE(secOptsFlags); ++i)
	{
		SecurityOptionsFlags& opt = secOptsFlags[i];
		DirectUI::Element* button = FindDescendent(DirectUI::StrToID(opt.id));
		if ((SecurityOptsFlag & opt.flag) != 0)
		{
			button->SetVisible(true);
			button->SetLayoutPos(-1);
			if (!bPastFirst)
			{
				bPastFirst = true;
				button->SetKeyFocus();
			}
		}
		else
		{
			button->SetVisible(false);
			button->SetLayoutPos(-3);
		}
	}
	if (!bPastFirst)
		m_Cancel->SetKeyFocus();

	// estilo Mac: os nomes do menu da maçã, no idioma de exibição do Windows (macidioma.h)
	{
		struct { const wchar_t* id; MacTexto t; } nomes[] = {
			{ L"SecurityLock", MT_BloquearTela },
			{ L"SecuritySwitchUser", MT_TrocarUsuario },
			{ L"SecurityLogOff", MT_EncerrarSessao },
			{ L"SecurityChange", MT_AlterarSenha },
			{ L"SecurityTaskManager", MT_ForcarEncerrarApps },
		};
		for (auto& n : nomes)
		{
			DirectUI::Element* button = FindDescendent(DirectUI::StrToID(n.id));
			if (!button)
				continue;
			DirectUI::Value* v = nullptr;
			auto filhos = button->GetChildren(&v);
			if (filhos && filhos->GetSize() > 0)
				SetContentAndAcc(filhos->GetItem(0), MacTxt(n.t));
			if (v)
				v->Release();
		}
	}

	// estilo Mac: no lugar dos botões grandes do Windows, uma tela própria: foto e nome de quem está na sessão, uma
	// fileira de botões redondos de vidro (SF Symbols) com o nome embaixo e o Cancelar em cápsula (maccomp.cpp)
	if (g_macCompOk)
	{
		// glifos: lock.fill, person.2.fill, rectangle.portrait.and.arrow.right, key.fill, xmark.octagon.fill
		struct { LC::LogonUISecurityOptions opt; MacTexto t; const wchar_t* glifo; } itens[] = {
			{ LC::LogonUISecurityOptions_Lock, MT_BloquearTela, L"\xDBC0\xDFA1" },
			{ LC::LogonUISecurityOptions_SwitchUser, MT_TrocarUsuario, L"\xDBC0\xDE6C" },
			{ LC::LogonUISecurityOptions_LogOff, MT_EncerrarSessao, L"\xDBC3\xDEF5" },
			{ LC::LogonUISecurityOptions_ChangePassword, MT_AlterarSenha, L"\xDBC1\xDFD6" },
			{ LC::LogonUISecurityOptions_TaskManager, MT_ForcarEncerrar, L"\xDBC1\xDC8A" },
		};
		g_macSegOpts.clear();
		const wchar_t* nomes[8];
		const wchar_t* glifos[8] = {};
		for (auto& it : itens)
			if ((SecurityOptsFlag & it.opt) != 0 && g_macSegOpts.size() < 7)
			{
				glifos[g_macSegOpts.size()] = it.glifo;
				nomes[g_macSegOpts.size()] = MacTxt(it.t);
				g_macSegOpts.push_back(it.opt);
			}
		nomes[g_macSegOpts.size()] = MacTxt(MT_Cancelar);
		g_macSegOpts.push_back(LC::LogonUISecurityOptions_Cancel);
		// os botões do Windows somem (continuam no layout para o teclado não cair em outro lugar)
		for (auto& o : secOptsFlags)
			if (DirectUI::Element* b = FindDescendent(DirectUI::StrToID(o.id)))
				b->SetVisible(false);
		if (m_Cancel)
			m_Cancel->SetVisible(false);
		std::wstring quem;
		HBITMAP foto = nullptr;
		MacSessaoUsuario(quem, foto);
		g_macSegMenu = true;
		MacCompSecurity(nomes, glifos, (int)g_macSegOpts.size(), quem.c_str(), foto);
		if (foto)
			DeleteObject(foto);
	}

	if (cookie)
		EndDefer(cookie);

	// estilo Mac: a camada preta da Composition começa opaca e só sai no fade de entrada. Esta tela (Ctrl+Alt+Del)
	// não passava por ShowLockedScreen/SwitchToUserList, então ficava tudo preto. Aqui a tela também entra com fade.
	g_macStatus = false;
	MacUnreveal();
	MacOverlayDraw();  // garante o compositor
	if (g_macCompOk)
	{
		MacCompFadeBlack(false);
		void MacCompListaPronta();
		MacCompListaPronta();  // esta tela não tem lista de usuários para esperar
	}
	// Esc = Cancelar (como no Windows): gancho de teclado só desta thread
	if (!g_macKeyHook)
		g_macKeyHook = SetWindowsHookExW(WH_KEYBOARD, MacKeyHook, nullptr, GetCurrentThreadId());
	MacLog(L"Ctrl+Alt+Del: opções de segurança à mostra (opções 0x%x)", (unsigned)SecurityOptsFlag);
}

HRESULT CLogonFrame::OnSecurityOptionSelected(LC::LogonUISecurityOptions SecurityOpt)
{
	if (g_macSegMenu || MacCompMenuOpen())  // saiu da tela por outro caminho: o menu Mac some junto
	{
		g_macSegMenu = false;
		MacCompMenuClose();
	}
	ComPtr<LC::ILogonUISecurityOptionsResultFactory> factory;
	RETURN_IF_FAILED(WF::GetActivationFactory(
		Wrappers::HStringReference(RuntimeClass_Windows_Internal_UI_Logon_Controller_LogonUISecurityOptionsResult).Get(), &factory)); // 101

	ComPtr<LC::ILogonUISecurityOptionsResult> optionResult;
	RETURN_IF_FAILED(factory->CreateSecurityOptionsResult(SecurityOpt, LC::LogonUIShutdownChoice_None, &optionResult)); // 104

	RETURN_IF_FAILED(m_SecurityOptionsCompletion->GetResult().Set(optionResult.Get())); // 106

	m_SecurityOptionsCompletion->Complete(S_OK);
	m_SecurityOptionsCompletion.reset();

	return S_OK;
}

HRESULT CLogonFrame::ConfirmEmergencyShutdown()
{
	ComPtr<LC::ILogonUISecurityOptionsResultFactory> factory;
	RETURN_IF_FAILED(WF::GetActivationFactory(
		Wrappers::HStringReference(RuntimeClass_Windows_Internal_UI_Logon_Controller_LogonUISecurityOptionsResult).Get(), &factory)); // 101

	ComPtr<LC::ILogonUISecurityOptionsResult> optionResult;
	RETURN_IF_FAILED(factory->CreateSecurityOptionsResult(LC::LogonUISecurityOptions_Cancel, LC::LogonUIShutdownChoice_EmergencyRestart, &optionResult)); // 104

	RETURN_IF_FAILED(m_SecurityOptionsCompletion->GetResult().Set(optionResult.Get())); // 106

	m_SecurityOptionsCompletion->Complete(S_OK);
	m_SecurityOptionsCompletion.reset();

	return S_OK;
}

void CLogonFrame::ShowStatusMessage(const wchar_t* message)
{
	// "Bem-vindo"/verificando: o bloco estilo Mac some suave
	if (g_macCompOk)
		MacCompLeave();
	return _DisplayStatusMessage(message, true);
}

HRESULT CLogonFrame::_Initialize(CLogonNativeHWNDHost* Host, DirectUI::Element* pParent, DWORD* DeferCookie)
{
	RETURN_IF_FAILED(CoCreateInstance(CLSID_AuthUIShutdownChoices, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&m_shutdownChoices)));

	DWORD dwChoiceMask = 0x400781 | 0x20006 | 0x200050;
	//dwChoiceMask &= ~0x200000;
	m_shutdownChoices->SetChoiceMask(dwChoiceMask);
	m_shutdownChoices->SetShowBadChoices(TRUE);

    m_nativeHost = Host;
    RETURN_IF_FAILED(DirectUI::HWNDElement::Initialize(m_nativeHost->GetHWND(),1,4,nullptr, DeferCookie));

    MAC_TRY(CreateStyleParser(&m_xmlParser));

    DWORD defer;
    StartDefer(&defer);

    auto deferCleaner = wil::scope_exit([&] { EndDefer(defer); });

    DirectUI::Layout* fillLayout;
    RETURN_IF_FAILED(DirectUI::FillLayout::Create(&fillLayout));
    auto layoutCleaner = wil::scope_exit([&] { fillLayout->Destroy(); });

    RETURN_IF_FAILED(SetLayout(fillLayout));

    DirectUI::Element* out;
    MAC_TRY(m_xmlParser->CreateElement(L"MainFrame",this,0,0,&out));

    m_Status = FindDescendent(DirectUI::StrToID(L"Status"));
    m_StatusText = FindDescendent(DirectUI::StrToID(L"StatusText"));
    m_WaitAnimation = FindDescendent(DirectUI::StrToID(L"WaitAnimation"));
    m_Locked = FindDescendent(DirectUI::StrToID(L"Locked"));
    m_Window = FindDescendent(DirectUI::StrToID(L"Window"));
    m_MessageFrame = m_Window->FindDescendent(DirectUI::StrToID(L"MessageFrame"));
    m_FullMessageFrame = m_Window->FindDescendent(DirectUI::StrToID(L"FullMessageFrame"));
    m_ShortMessageFrame = m_Window->FindDescendent(DirectUI::StrToID(L"ShortMessageFrame"));
    m_ConnectMessageFrame = m_Window->FindDescendent(DirectUI::StrToID(L"ConnectMessageFrame"));
    m_SecurityOptions = m_Window->FindDescendent(DirectUI::StrToID(L"SecurityOptions"));
    m_SwitchUser = m_Window->FindDescendent(DirectUI::StrToID(L"SwitchUser"));
    m_OtherTiles = m_Window->FindDescendent(DirectUI::StrToID(L"OtherTiles"));
    m_Ok = m_Window->FindDescendent(DirectUI::StrToID(L"Ok"));
    m_Yes = m_Window->FindDescendent(DirectUI::StrToID(L"Yes"));
    m_No = m_Window->FindDescendent(DirectUI::StrToID(L"No"));
    m_Cancel = m_Window->FindDescendent(DirectUI::StrToID(L"Cancel"));
    m_Options = FindDescendent(DirectUI::StrToID(L"Options"));
    m_ShutDownFrame = m_Options->FindDescendent(DirectUI::StrToID(L"ShutDownFrame"));
    m_ShowPLAP = m_Options->FindDescendent(DirectUI::StrToID(L"ShowPLAP"));
    m_DisconnectPLAP = m_Options->FindDescendent(DirectUI::StrToID(L"DisconnectPLAP"));
    m_Accessibility = m_Options->FindDescendent(DirectUI::StrToID(L"Accessibility"));

    DirectUI::Element* InsideWindow = m_Window->FindDescendent(DirectUI::StrToID(L"InsideWindow"));
    InsideWindow->Remove(m_SecurityOptions);
    SetBackgroundColor(_ShowBackgroundBitmap() != false ? 0xFF000000 : 0xFF7A5F1D);

    SetBackgroundGraphics(__LINE__);
    _SetBrandingGraphic();
    MacUpdateClock();
    SetTimer(nullptr, 0, 1000, MacClockTimer);
    g_macBloco = FindDescendent(DirectUI::StrToID(L"MacBloco"));
    if (g_macBloco)
    {
        DirectUI::Value* pv = nullptr;
        if (const RECT* pr = g_macBloco->GetPadding(&pv))
            g_macBaseTop = pr->top;
        if (pv)
            pv->Release();
    }
    MacUnreveal();
    MacOverlayStart();
    MacOverlayDraw();  // compositor já no início: a tela começa preta (o fade in vem com a tela de bloqueio)
    g_macContrasteInicial = MacAltoContraste();
    SetWindowSubclass(GetHWND(), MacCoresProc, 0x4D4143 + 1, 0);
    if (!g_macMouseHook)
        g_macMouseHook = SetWindowsHookExW(WH_MOUSE, MacMouseHook, nullptr, GetCurrentThreadId());
    if (!g_macKeyHook)  // teclado: Esc do Ctrl+Alt+Del e setas/Enter/Esc do menu de energia
        g_macKeyHook = SetWindowsHookExW(WH_KEYBOARD, MacKeyHook, nullptr, GetCurrentThreadId());
    SetVisible(true);
    SetActive(7);

    SetOptions(MessageOptionFlag::None);
    m_nativeHost->Host(this);

    MAC_TRY(_InitializeUserLists());
    MacLog(L"_Initialize ok");

    //todo: handle the other extra stuff like high contrast
    layoutCleaner.release();
    return S_OK;
}

HRESULT CLogonFrame::_InitializeUserLists()
{
	m_LogonUserList = (UserList*)FindDescendent(DirectUI::StrToID(L"LogonUserList"));
	m_PLAPUserList = (UserList*)FindDescendent(DirectUI::StrToID(L"PLAPUserList"));

	RETURN_IF_FAILED(m_LogonUserList->Configure(m_xmlParser));
	RETURN_IF_FAILED(m_PLAPUserList->Configure(m_xmlParser));

	m_PLAPUserList->m_scenario = m_nativeHost->m_scenario; // no plap scenario here, oh well;
	m_LogonUserList->m_scenario = m_nativeHost->m_scenario;

	m_activeUserList = m_LogonUserList;

	return S_OK;
}

bool CLogonFrame::_IsInstallUpdatesAndShutdownAllowed()
{
	static bool isInstallUpdatesAndShutdownAllowed = false;

	if (!isInstallUpdatesAndShutdownAllowed)
	{
		ComPtr<IEnumShutdownChoices> iterator;
		if (FAILED(m_shutdownChoices->GetChoiceEnumerator(&iterator)))
			return false;

		DWORD sc;
		while (iterator->Next(1, &sc, nullptr) == S_OK)
		{
			if ( (WORD)sc == 2 && (sc & 0x20000) != 0 )
			{
				isInstallUpdatesAndShutdownAllowed = true;
				break;
			}
		}
	}

	return isInstallUpdatesAndShutdownAllowed;
}

//TODO:
void CLogonFrame::_SetSoftKeyboardAllowed(bool allowed)
{
}

static HBITMAP BrandingLoadImage(const wchar_t* a1, __int64 a2, UINT a3, int a4, int a5, UINT a6)
{
	static auto fBrandingLoadImage = reinterpret_cast<HBITMAP(__fastcall*)(const wchar_t* a1, __int64 a2, UINT a3, int a4, int a5, UINT a6)>(GetProcAddress(LoadLibrary(L"winbrand.dll"), "BrandingLoadImage"));
	if (fBrandingLoadImage)
		return fBrandingLoadImage(a1, a2, a3, a4, a5, a6);

	return 0;
}

void CLogonFrame::_SetBrandingGraphic()
{
	auto brandingElement = FindDescendent(DirectUI::StrToID(L"Branding"));
	if (!brandingElement) return;

	// estilo Mac: sem a marca do Windows embaixo
	brandingElement->SetVisible(false);
	return;

	const int brandingSizes[3][2] = { {122,350}, {1122,438} ,{2122,525} };

	int residToUse = 122;
	int lastdist = 9999999;
	int DPI = GetDpiForSystem();

	int scalecompare = MulDiv(350, DPI, 96);/* 350 * (DPI / 96);*/
	for (int i = 0; i < 3; ++i)
	{
		auto pair = brandingSizes[i];
		int resid = pair[0];
		int reso = pair[1];

		int dist = abs(reso - scalecompare);
		if (dist < lastdist)
		{
			lastdist = dist;
			residToUse = resid;
		}
	}

	HBITMAP bitmap = BrandingLoadImage(L"Basebrd", 122, 0, 0, 0, 0); //hardcode to 122, seems like brandingloadimage has stuff to handle dpi on its own
	if (!bitmap)
	{
		bitmap = LoadBitmapW(HINST_THISCOMPONENT, MAKEINTRESOURCEW(residToUse));
	}

	auto graphic = DirectUI::Value::CreateGraphic(bitmap, (unsigned char)2, (unsigned int)0xFFFFFFFF, false, false, false);
	if (!graphic)
	{
		bitmap = LoadBitmapW(HINST_THISCOMPONENT, MAKEINTRESOURCEW(residToUse));
		graphic = DirectUI::Value::CreateGraphic(bitmap, (unsigned char)2, (unsigned int)0xFFFFFFFF, false, false, false);
	}
	if (!graphic)
	{
		DeleteObject(bitmap);
		return;
	}

	brandingElement->SetValue(DirectUI::Element::ContentProp, 1, graphic);
	graphic->Release();
}

void CLogonFrame::SetOptions(MessageOptionFlag optionsFlag)
{
	struct OptionFlags
	{
		MessageOptionFlag flag;
		DirectUI::Element* Option;
	};

	DWORD cookie;
	StartDefer(&cookie);

	bool bAllowSwitchUser = _IsSwitchUserAllowed();

	//OptionFlags opts[] = { {1,m_SwitchUser},{2,m_OtherTiles},{4,m_Ok},{8,m_Yes},{16,m_No},{32,m_Cancel},{64,m_ShutDownFrame},{128,m_ShowPLAP},{256,m_Accessibility},{512,m_DisconnectPLAP}};
	OptionFlags opts[] =
		{
			{MessageOptionFlag::SwitchUser,m_SwitchUser},
			{MessageOptionFlag::OtherTiles,m_OtherTiles},
			{MessageOptionFlag::Ok,m_Ok},
			{MessageOptionFlag::Yes,m_Yes},
			{MessageOptionFlag::No,m_No},
			{MessageOptionFlag::Cancel,m_Cancel},
			{MessageOptionFlag::ShutDownFrame,m_ShutDownFrame},
			{MessageOptionFlag::ShowPLAP,m_ShowPLAP},
			{MessageOptionFlag::Accessibility,m_Accessibility},
			{MessageOptionFlag::DisconnectPLAP,m_DisconnectPLAP}
		};
	for (int i = 0; i < 10; ++i)
	{
		OptionFlags& opt = opts[i];

		if (opt.Option == m_SwitchUser && bAllowSwitchUser == false)
			continue;
		bool Enable = (optionsFlag & opt.flag) != MessageOptionFlag::None;
		opt.Option->SetVisible(Enable);
		opt.Option->SetEnabled(Enable);
		if (g_macCompOk && opt.Option)
		{
			opt.Option->SetLayoutPos(-3);
			opt.Option->SetVisible(false);
		}
	}
	if ((optionsFlag & MessageOptionFlag::ShutDownFrame) != MessageOptionFlag::None && m_ShutDownFrame)
	{
		m_ShutDownFrame->FindDescendent(DirectUI::StrToID(L"ShutDown"))->SetSelected(_IsInstallUpdatesAndShutdownAllowed());

	}
	if (cookie)
		EndDefer(cookie);
}

void CLogonFrame::_SelectMode(DirectUI::Element* elementToHost, bool isVisible)
{
	DWORD cookie = 0;
	StartDefer(&cookie);

	DirectUI::Element* currentWindow = m_CurrentWindow;
	if (currentWindow)
	{
		currentWindow->SetVisible(false);
		m_CurrentWindow->SetEnabled(false);
	}

	m_CurrentWindow = elementToHost;
	elementToHost->SetVisible(true);
	m_CurrentWindow->SetEnabled(true);

	HWND hwnd = GetHWND();
	bool shouldEnable = false;
	if (isVisible)
	{
		EnableWindow(hwnd, true);
		SetActive(7);

		m_Window->SetVisible(true);
		shouldEnable = true;
	}
	else
	{
		EnableWindow(hwnd, false);
		EndMenu();
		SetActive(0);

		m_Window->SetVisible(false);
		shouldEnable = false;
	}

	m_Window->SetEnabled(shouldEnable);
	_SetSoftKeyboardAllowed(false);

	if (cookie)
		EndDefer(cookie);
}

static bool g_ShowCursor = true;

void CLogonFrame::_ShowCursor(bool bShow)
{
	if ( bShow != g_ShowCursor )
	{
		g_ShowCursor = bShow;
		if ( GetSystemMetrics(SM_MOUSEPRESENT) )
		{
			if ( !GetSystemMetrics(SM_REMOTESESSION) )
				ShowCursor(bShow);
		}
	}
}

void CLogonFrame::_DisplayStatusMessage(const wchar_t* message, bool showSpinner)
{
	DWORD cookie;
	StartDefer(&cookie);

	_SelectMode(m_Status, false);
	//_ShowCursor(!showSpinner);
	// estilo Mac: sem "Welcome" nem giro; o bloco do Mac continua na tela
	g_macStatus = true;
	m_WaitAnimation->SetVisible(false);
	// sem PIN enviado = desligando/reiniciando/saindo: a tela escurece (o Mac não mostra texto nem giro)
	MacOverlayDraw();  // garante o compositor (na tela de desligar ele ainda não existia)
	if (g_macCompOk && !g_macRevealed)
	{
		MacCompFadeBlack(true);  // desligando/reiniciando/saindo: escurece (entrar com PIN: o preto vem na sessão)
		g_macStatusPreto = true;
	}
	MacLog(L"status do Windows escondido: %s", message ? message : L"");
	// muitas senhas/PINs errados: o Windows segura a próxima tentativa (na VM, 2 min depois de 5 erros) com o
	// status "Invalid credentials, delaying next attempt...". Escondido, a pessoa só via o girador parado; o Mac
	// avisa embaixo da pílula. (Os outros status seguem escondidos.)
	if (g_macCompOk && message && MacMsgAtrasando(message))
		MacCompAviso(MacTxt(MT_MuitasTentativas));
	SetContentAndAcc(m_StatusText, L"");
	SetOptions(MessageOptionFlag::None);

	if (cookie)
		EndDefer(cookie);
}

void CLogonFrame::SwitchToUserList(class UserList* userList)
{
	MacMontando montando;
	ULONGLONG tPasso = GetTickCount64();
	auto passo = [&](const wchar_t* n) { ULONGLONG a = GetTickCount64(); if (a - tPasso > 30) MacLog(L"lista: %s levou %llu ms", n, a - tPasso); tPasso = a; };
	if (g_macSeguranca)
	{
		g_macSeguranca = false;
		SetBackgroundGraphics(__LINE__);  // o vídeo e o relógio voltam
	}
	if (g_macCompOk)
		MacCompAviso(nullptr);  // a espera de "muitas tentativas" acabou: o campo volta
	// o status escureceu a tela sem PIN enviado (ex.: "Locking" do Bloquear Tela) e o Windows voltou direto para a
	// lista: é uma volta de verdade, a tela precisa clarear (visto na VM: ficava preta até reiniciar o LogonUI)
	if (g_macStatus && g_macStatusPreto)
		g_macStatus = false;
	g_macStatusPreto = false;
	if (g_macCompOk && !g_macStatus)
		MacCompFadeBlack(false);
	// logo depois de enviar o PIN o Windows volta para a lista antes de avisar o erro: aí o campo continua
	// aberto e parado (o aviso de erro faz a pílula balançar); só fecha numa volta "de verdade"
	// aberto e parado (o aviso de erro faz a pílula balançar); só fecha numa volta "de verdade"
	if (!g_macStatus)
	{
		bool keepRevealed = g_macRevealed && !g_macPedidoLista && !g_macStatusPreto;
		MacUnreveal();
		if (!MacNoBloqueio() && !keepRevealed && (!m_LogonUserList || !m_LogonUserList->GetZoomedTile()))
			MacRestoreThemeWallpaperIfNeeded();
	}
	else
		MacLog(L"lista de novo depois de enviar: campo continua aberto");
	DWORD cookie;
	StartDefer(&cookie);

	m_activeUserList->HideAllTiles();
	passo(L"esconde");

	m_activeUserList = userList;

	_SelectMode(userList, true);
	passo(L"modo");
	userList->m_bIsActive = true;

	//userList->AddTestTiles();
	userList->_ShowEnumeratedTilesWorker(-1);
	passo(L"fotos");

	userList->FindAndSetKeyFocus();
	userList->EnableList();

	userList->SetActive(7);
	passo(L"ativa");

	SetOptions(MessageOptionFlag::Accessibility | MessageOptionFlag::ShutDownFrame);
	passo(L"opcoes");

	//ShowPLAP->SetVisible(userList == LogonUserList);

	userList->SetVisible(true);
	userList->_SetUnzoomedWidth();

	if (cookie)
		EndDefer(cookie);
	passo(L"layout");

}

void CLogonFrame::DisplayLogonDialog(const wchar_t* messageCaptionContent, const wchar_t* messageContent, WORD flags,
	WI::AsyncDeferral<WI::CMarshaledInterfaceResult<LC::IMessageDisplayResult>> completion)
{
	m_MessageDisplayResultCompletion = wil::make_unique_nothrow<WI::AsyncDeferral<WI::CMarshaledInterfaceResult<LC::IMessageDisplayResult>>>(completion);
	if (m_MessageDisplayResultCompletion.get() == nullptr)
		return;

	_DisplayLogonDialog(messageCaptionContent, messageContent, flags);
}

void CLogonFrame::DisplayLogonDialog(const wchar_t* messageCaptionContent, const wchar_t* messageContent, WORD flags)
{
	_DisplayLogonDialog(messageCaptionContent, messageContent, flags);

}

HRESULT CLogonFrame::OnMessageOptionPressed(MessageOptionFlag flag)
{
	UINT messageCode;
	switch (flag)
	{
	case MessageOptionFlag::Ok:
		messageCode = 1;
		break;
	case MessageOptionFlag::Cancel:
		messageCode = 2;
		break;
	case MessageOptionFlag::Yes:
		messageCode = 6;
		break;
	case MessageOptionFlag::No:
		messageCode = 7;
		break;

	default:
		RETURN_HR(E_INVALIDARG); // 111
	}

	ComPtr<LC::IMessageDisplayResultFactory> factory;
	RETURN_IF_FAILED(WF::GetActivationFactory(
		Wrappers::HStringReference(RuntimeClass_Windows_Internal_UI_Logon_Controller_MessageDisplayResult).Get(), &factory));

	ComPtr<LC::IMessageDisplayResult> messageResult;
	RETURN_IF_FAILED(factory->CreateMessageDisplayResult(messageCode, &messageResult));

	RETURN_IF_FAILED(m_MessageDisplayResultCompletion->GetResult().Set(messageResult.Get()));

	m_MessageDisplayResultCompletion->Complete(S_OK);
	m_MessageDisplayResultCompletion.reset();

	return S_OK;
}

void CLogonFrame::ShowLockedScreen()
{
	g_macSeguranca = false;
	g_macStatusPreto = false;
	if (g_macCompOk)
		MacCompFadeBlack(false);
	if (!g_macLastFail || GetTickCount() - g_macLastFail > 6000)
	{
		g_macFails = 0;
		g_macLastFail = 0;
		if (g_macCompOk)
			MacCompShowLink(false);
	}
	MacUnreveal();
	DWORD cookie;
	StartDefer(&cookie);

	SetBackgroundGraphics(__LINE__);
	_SelectMode(m_Locked, true);
	SetOptions(MessageOptionFlag::Accessibility);

	HWND hwnd = GetHWND();
	EnableWindow(hwnd, true);

	auto LockedMessage = m_Locked->FindDescendent(DirectUI::StrToID(L"LockedMessage"));
	auto LockedSubMessage = m_Locked->FindDescendent(DirectUI::StrToID(L"LockedSubMessage"));

	DWORD resId = m_currentReason == LC::LogonUIRequestReason_LogonUIUnlock ? 12002 : 12007;

	SetContentAndAccFromResources(LockedMessage,resId,resId);
	SetContentAndAcc(LockedSubMessage, L"");
	SetActive(3);

	if (cookie)
		EndDefer(cookie);
}

static bool LoadIconAsContent(DirectUI::Element* elm, const wchar_t* lpIconName)
{
	HICON IconW = LoadIconW(nullptr, lpIconName);
	if (IconW)
	{
		DirectUI::Value* Graphic = DirectUI::Value::CreateGraphic(IconW, 0, 0, 0);
		if (Graphic)
		{
			elm->SetValue(DirectUI::Element::ContentProp, 1, Graphic);
			elm->SetVisible(true);

			Graphic->Release();
			return true;
		}
	}
	return false;
}

void CLogonFrame::_DisplayLogonDialog(const wchar_t* messageCaptionContent, const wchar_t* messageContent, UINT flags)
{
	LPWSTR iconId;
    int iconFlags = flags & 0xF0;
	if (iconFlags == 16)
	{
		iconId = IDI_ERROR;
	}
	else if (iconFlags == 48)
	{
		iconId = IDI_WARNING;
	}
	else
	{
		iconId = IDI_INFORMATION;
		if (iconFlags != 64)
			iconId = 0;
	}

    DirectUI::Element* ButtonToFocus;

    MessageOptionFlag optsFlags;
	switch (flags & 0xF)
	{
	case 1:
		optsFlags = MessageOptionFlag::Ok | MessageOptionFlag::Cancel;
		if ((flags & 0x100) == 0)
		{
			ButtonToFocus = m_Ok;
			break;
		}
		ButtonToFocus = m_Cancel;
		break;
	case 3:
		optsFlags = MessageOptionFlag::Cancel | MessageOptionFlag::Yes | MessageOptionFlag::No;
		if ((flags & 0x100) != 0)
		{
			ButtonToFocus = m_No;
			break;
		}
		if ((flags & 0x200) == 0)
		{
			ButtonToFocus = m_Yes;
			break;
		}
		ButtonToFocus = m_Cancel;
		break;
	case 4:
		optsFlags = MessageOptionFlag::Yes | MessageOptionFlag::No;
		if ((flags & 0x100) != 0)
		{
			ButtonToFocus = m_No;
			break;
		}
		ButtonToFocus = m_Yes;
		break;
	case 6:
		optsFlags = MessageOptionFlag::Cancel;
		ButtonToFocus = m_Cancel;
		break;
	default:
		optsFlags = MessageOptionFlag::Ok;
		ButtonToFocus = m_Ok;
		break;
	}

    DWORD cookie;
    StartDefer(&cookie);
    _SelectMode(m_MessageFrame,true);

	SetForegroundWindow(m_nativeHost->GetHWND());
    m_ConnectMessageFrame->SetLayoutPos(-3);

    DirectUI::Element* element;

	if (!messageCaptionContent || !*messageCaptionContent)
	{
        m_FullMessageFrame->SetLayoutPos (-3);
        m_ShortMessageFrame->SetLayoutPos( -1);
        m_ShortMessageFrame->SetVisible  ( 1);
		element = m_ShortMessageFrame->FindDescendent(DirectUI::StrToID(L"ShortMessage"));
		if (!messageContent)
		{
			SetOptions(optsFlags);
			ButtonToFocus->SetKeyFocus();
			if (cookie)
				EndDefer(cookie);
			return;
		}

        SetContentAndAcc(element, messageContent);
		DirectUI::Element* ShortIcon = m_ShortMessageFrame->FindDescendent(DirectUI::StrToID(L"ShortIcon"));
		if (iconId == 0)
			iconId = IDI_INFORMATION;
		bool IconAsContent = LoadIconAsContent(ShortIcon, iconId);
		ShortIcon->SetLayoutPos(IconAsContent != 0 ? -1 : -3);

		SetOptions(optsFlags);
		ButtonToFocus->SetKeyFocus();
		if (cookie)
			EndDefer(cookie);

		return;
	}
	if (!messageContent || !*messageContent)
	{
		m_FullMessageFrame->SetLayoutPos(-3);
		m_ShortMessageFrame->SetLayoutPos( -1);
		m_ShortMessageFrame->SetVisible( 1);
		element = m_ShortMessageFrame->FindDescendent(DirectUI::StrToID(L"ShortMessage"));

		SetContentAndAcc(element, messageCaptionContent);
		DirectUI::Element* ShortIcon = m_ShortMessageFrame->FindDescendent(DirectUI::StrToID(L"ShortIcon"));
		if (iconId == 0)
			iconId = IDI_INFORMATION;
		bool IconAsContent = LoadIconAsContent(ShortIcon, iconId);
        ShortIcon->SetLayoutPos(IconAsContent != 0 ? -1 : -3);

		SetOptions(optsFlags);
		ButtonToFocus->SetKeyFocus();
		if (cookie)
			EndDefer(cookie);

		return;
	}
    m_FullMessageFrame->SetLayoutPos(-1);
    m_ShortMessageFrame->SetLayoutPos(-3);
    m_FullMessageFrame->SetVisible(true);

	DirectUI::Element* FullIcon = m_FullMessageFrame->FindDescendent(DirectUI::StrToID(L"FullIcon"));
    int layoutPos;
	if (LoadIconAsContent(FullIcon, iconId))
		layoutPos = -1;
	else
		layoutPos = -3;

    FullIcon->SetLayoutPos(layoutPos);

	DirectUI::Element* MessageCaption = m_FullMessageFrame->FindDescendent(DirectUI::StrToID(L"MessageCaption"));
	SetContentAndAcc(MessageCaption, messageCaptionContent);

	DirectUI::Element* Message = m_FullMessageFrame->FindDescendent(DirectUI::StrToID(L"Message"));
	SetContentAndAcc(Message, messageContent);

	SetOptions(optsFlags);
    ButtonToFocus->SetKeyFocus();
	if (cookie)
		EndDefer(cookie);
}

void CLogonFrame::_OnEmergencyRestart()
{
	WCHAR caption[64] = {};
	WCHAR content[256] = {};

	if ( LoadStringW(HINST_THISCOMPONENT, 12010, caption, 64) )// Emergency restart
	{
		if ( LoadStringW(HINST_THISCOMPONENT, 12011, content, 256) )// Click OK to immediately restart your computer.  Any un-saved data will be lost.  Use this only as a last resort.
		{
			m_bIsInEmergencyRestartDialog = true;
			_DisplayLogonDialog(caption, content, 257);
		}
	}
}

__int64 __fastcall SHOpenEffectiveToken(DWORD DesiredAccess, int a2, void **a3)
{
	HANDLE CurrentThread; // rax
	__int64 result; // rax
	HANDLE v8; // rax
	HANDLE CurrentProcess; // rax

	*a3 = 0;
	CurrentThread = GetCurrentThread();
	if ( OpenThreadToken(CurrentThread, DesiredAccess, 0, a3) )
		return 0;
	result = ResultFromKnownLastError();
	if ( (int)result >= 0 )
		return result;
	if ( a2 && (DWORD)result == -2147024891 )
	{
		v8 = GetCurrentThread();
		if ( !OpenThreadToken(v8, DesiredAccess, 1, a3) )
		{
			result = ResultFromKnownLastError();
			goto LABEL_7;
		}
		return 0;
	}
	LABEL_7:
	  if ( (DWORD)result != -2147023888 )
	  	return result;
	CurrentProcess = GetCurrentProcess();
	if ( OpenProcessToken(CurrentProcess, DesiredAccess, a3) )
		return 0;
	return ResultFromKnownLastError();
}

DWORD __fastcall SetPrivilegeAttribute(const unsigned __int16 *a1, DWORD a2, _TOKEN_ELEVATION_TYPE*a3)
{
	DWORD LastError; // ebx
	DWORD ReturnLength; // [rsp+30h] [rbp-40h] BYREF
	HANDLE TokenHandle; // [rsp+38h] [rbp-38h] BYREF
	_LUID Luid; // [rsp+40h] [rbp-30h] BYREF
	struct _TOKEN_PRIVILEGES NewState; // [rsp+48h] [rbp-28h] BYREF
	struct _TOKEN_PRIVILEGES PreviousState; // [rsp+58h] [rbp-18h] BYREF

	if ( LookupPrivilegeValueW(0, L"SeShutdownPrivilege", &Luid) && (int)SHOpenEffectiveToken(0x28u, 1, &TokenHandle) >= 0 )
	{
		NewState.Privileges[0].Luid = Luid;
		NewState.PrivilegeCount = 1;
		NewState.Privileges[0].Attributes = a2;
		ReturnLength = 16;
		if ( AdjustTokenPrivileges(TokenHandle, 0, &NewState, 0x10u, &PreviousState, &ReturnLength) && a3 )
			*a3 = (_TOKEN_ELEVATION_TYPE)PreviousState.Privileges[0].Attributes;
		LastError = GetLastError();
		CloseHandle(TokenHandle);
	}
	else
	{
		return GetLastError();
	}
	return LastError;
}

void CLogonFrame::_HandleShutdownChoices()
{
	HMENU popupMenu = CreatePopupMenu();
	if (!popupMenu) return; //gg

	auto ShutdownOptionsElement = FindDescendent(DirectUI::StrToID(L"ShutDownOptions"));
	if (!ShutdownOptionsElement) return;



	ComPtr<IEnumShutdownChoices> iterator;
	if (FAILED(m_shutdownChoices->GetChoiceEnumerator(&iterator)))
		return;

	CCoSimpleArray<DWORD> choices;

	DWORD sc;
	while (iterator->Next(1, &sc, nullptr) == S_OK)
	{
		choices.InsertAt((DWORD)sc,(size_t)0);
	}

	int offset = 0;
	for (int i = 0; i < choices.GetSize(); ++i)
	{
		DWORD choice = choices[i];

		MENUITEMINFOW mi = { sizeof(mi) };
		{
			WCHAR szChoiceName[200];
			if (SUCCEEDED(m_shutdownChoices->GetChoiceName(choice, TRUE, szChoiceName, ARRAYSIZE(szChoiceName))))
			{
				mi.fMask = MIIM_STATE | MIIM_ID | MIIM_TYPE;
				mi.fType = MFT_STRING;
				mi.fState = MFS_ENABLED;
				mi.wID = choice + 1;
				mi.dwTypeData = szChoiceName;
				mi.cch = static_cast<UINT>(wcslen(szChoiceName));
				InsertMenuItemW(popupMenu, i+offset, TRUE, &mi);

				if (i == 0)
				{
					MENUITEMINFOW mi = { sizeof(mi) };
					mi.fMask = 0x103;
					mi.fType = MFT_SEPARATOR;
					InsertMenuItemW(popupMenu, i+1, TRUE, &mi);
					offset++;
				}
			}
		}

	}

	// estilo Mac: menu próprio (vidro escuro, SF Pro, destaque azul) no lugar do menu do Windows, na ordem do Mac:
	// Repouso, Reiniciar, Desligar
	if (g_macCompOk)
	{
		DestroyMenu(popupMenu);
		struct Item { int ordem; DWORD choice; std::wstring nome; };
		std::vector<Item> itens;
		for (int i = 0; i < choices.GetSize(); ++i)
		{
			DWORD c = choices[i];
			Item it{ 9, c, L"" };
			bool upd = (c & 0x20000) != 0;
			if (c & 0x10) { it.ordem = 0; it.nome = MacTxt(MT_Repouso); }
			else if (c & 0x40) { it.ordem = 1; it.nome = MacTxt(MT_Hibernar); }
			else if (c & 0x4) { it.ordem = 2; it.nome = MacTxt(upd ? MT_AtualizarReiniciar : MT_Reiniciar); }
			else if (c & 0x2) { it.ordem = 3; it.nome = MacTxt(upd ? MT_AtualizarDesligar : MT_Desligar); }
			else
			{
				WCHAR n[200];
				if (FAILED(m_shutdownChoices->GetChoiceName(c, TRUE, n, ARRAYSIZE(n))))
					continue;
				it.nome = n;
			}
			itens.push_back(it);
		}
		std::stable_sort(itens.begin(), itens.end(), [](const Item& a, const Item& b) { return a.ordem < b.ordem; });
		g_macMenuChoices.clear();
		const wchar_t* nomes[8];
		int sep = -1;
		for (size_t i = 0; i < itens.size() && i < 8; ++i)
		{
			g_macMenuChoices.push_back(itens[i].choice);
			nomes[i] = itens[i].nome.c_str();
			if (itens[i].ordem <= 1 && (i + 1 == itens.size() || itens[i + 1].ordem > 1))
				sep = (int)i;  // linha entre dormir e reiniciar/desligar, como no Mac
		}
		// a setinha ao lado não aparece mais (largura 0): o menu sai embaixo do próprio botão de energia
		DirectUI::Element* ancora = FindDescendent(DirectUI::StrToID(L"ShutDown"));
		RECT r = MacElementRect(ancora ? ancora : ShutdownOptionsElement);
		RECT frc = {};
		GetClientRect(GetHWND(), &frc);
		float u = min(2.f, max(0.65f, frc.bottom / 889.f));
		MacCompMenu(nomes, (int)g_macMenuChoices.size(), sep, POINT{ frc.right - (LONG)(12.f * u), (LONG)(26.f * u) });
		return;
	}

	int x = 0;
	int y = 0;

	DirectUI::Value* val;
	for (auto elm = ShutdownOptionsElement; elm; elm = elm->GetParent())
	{
		const POINT* location = elm->GetLocation(&val);
		if (location)
		{
			x += location->x;
			y += location->y;
		}
		val->Release();
	}

	HWND hwnd = m_nativeHost->GetHWND();

	if ( (GetWindowLongW(hwnd, -20) & 0x400000) == 0 )
		x += ShutdownOptionsElement->GetWidth();

	BOOL returnVal = TrackPopupMenuEx(popupMenu, 394, x, y, hwnd, nullptr);
	DWORD choice = -1;
	if (returnVal)
		choice = returnVal - 1;

	DestroyMenu(popupMenu);

	_ShutdownCommon(choice);
}

void CLogonFrame::_ShutdownCommon(DWORD choice)
{
	if ((choice & 6) != 0)
	{
		_TOKEN_ELEVATION_TYPE v12;
		if (!SetPrivilegeAttribute(0,2,&v12))
		{
			DWORD r = InitiateShutdownW(0,0,0,choice,0);
			MacLog(L"desligar/reiniciar 0x%X -> %u", (unsigned)choice, (unsigned)r);
			// outros usuários conectados: o Windows recusa sem confirmação (o menu dele avisava). Pergunta e,
			// se o usuário quiser, força o fim das outras sessões, como o "Reiniciar mesmo assim" do Windows.
			if (r == ERROR_SHUTDOWN_USERS_LOGGED_ON)
			{
				bool restart = (choice & 4) != 0;
				const wchar_t* titulo = MacTxt(MT_OutrasPessoas);
				const wchar_t* msg = MacTxt(restart ? MT_PerderReiniciar : MT_PerderDesligar);
				const wchar_t* ok = MacTxt(restart ? MT_Reiniciar : MT_Desligar);
				if (MacPerguntar(titulo, msg, MacTxt(MT_Cancelar), ok))
				{
					r = InitiateShutdownW(0, 0, 0, choice | SHUTDOWN_FORCE_OTHERS, 0);
					MacLog(L"  forçando as outras sessões -> %u", (unsigned)r);
				}
			}
		}
	}
	else if ((choice & 0x50) != 0)
	{
		SetSuspendState((choice & 0x40) != 0, 0, 0);
	}
	else
	{
		MessageBoxW(0,L"I did not implement this edge case because i did not think its needed! MAKE AN ISSUE",L"Oops!",0);
		//WinStationDisconnect();
	}
}
