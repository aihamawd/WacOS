#include "pch.h"
#include "restrictededit.h"
#include <windowsx.h>

#include "usertileelement.h"
#include "logonframe.h"
#include "duiutil.h"  // traz o GDI+

// estilo Mac: o pai do EDIT responde WM_CTLCOLOREDIT com o fundo "de vidro" e texto branco
static LRESULT CALLBACK MacEditParentProc(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam, UINT_PTR uIdSubclass, DWORD_PTR)
{
	if (uMsg == WM_CTLCOLOREDIT || uMsg == WM_CTLCOLORSTATIC)
	{
		if (HBRUSH brush = MacGetGlassBrush((HWND)lParam))
		{
			HDC dc = (HDC)wParam;
			SetTextColor(dc, RGB(255, 255, 255));
			SetBkMode(dc, TRANSPARENT);
			SetBrushOrgEx(dc, 0, 0, nullptr);
			return (LRESULT)brush;
		}
	}
	else if (uMsg == WM_COMMAND && (HIWORD(wParam) == EN_CHANGE || HIWORD(wParam) == EN_SETFOCUS || HIWORD(wParam) == EN_KILLFOCUS))
	{
		// a dica aparece/some com o texto: repinta o campo inteiro
		InvalidateRect((HWND)lParam, nullptr, TRUE);
		MacOverlayDraw();
	}
	else if (uMsg == WM_NCDESTROY)
	{
		RemoveWindowSubclass(hWnd, MacEditParentProc, uIdSubclass);
	}
	return DefSubclassProc(hWnd, uMsg, wParam, lParam);
}

// pontos da senha como no Mac: bolinhas brancas de 6 px, uma em cima de cada caractere (invisível) do EDIT
static void MacPaintDots(HWND hWnd, int len)
{
	static ULONG_PTR gdiplus = 0;
	if (!gdiplus)
	{
		Gdiplus::GdiplusStartupInput in;
		if (Gdiplus::GdiplusStartup(&gdiplus, &in, nullptr) != Gdiplus::Ok)
			return;
	}
	HDC dc = GetDC(hWnd);
	if (!dc)
		return;
	RECT rc;
	GetClientRect(hWnd, &rc);
	HFONT f = (HFONT)SendMessageW(hWnd, WM_GETFONT, 0, 0);
	HGDIOBJ old = SelectObject(dc, f);
	SIZE ch = {};
	const wchar_t figureSpace[] = { 0x2007, 0 };
	GetTextExtentPoint32W(dc, figureSpace, 1, &ch);
	SelectObject(dc, old);
	UINT dpi = GetDpiForWindow(hWnd);
	float r = 3.f * (dpi ? dpi : 96) / 96.f;
	{
		Gdiplus::Graphics g(dc);
		g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
		g.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHighQuality);
		Gdiplus::SolidBrush white(Gdiplus::Color(245, 255, 255, 255));
		float cy = rc.bottom / 2.f;
		for (int i = 0; i < len; ++i)
		{
			LRESULT pos = SendMessageW(hWnd, EM_POSFROMCHAR, i, 0);
			if (pos == -1)
				break;
			float x = (float)(short)LOWORD(pos);
			if (x > rc.right)
				break;
			float cx = x + ch.cx / 2.f;
			g.FillEllipse(&white, cx - r, cy - r, 2 * r, 2 * r);
		}
	}
	ReleaseDC(hWnd, dc);
}

// dica do campo vazio: SF Pro Text Semibold 11, branco 55% sobre a pílula (aproximado por um cinza claro)
static void MacPaintHint(HWND hWnd, const wchar_t* text)
{
	static HFONT font = nullptr;
	if (!font)
	{
		UINT dpi = GetDpiForWindow(hWnd);
		font = CreateFontW(-MulDiv(11, dpi ? dpi : 96, 96), 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
			OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY, DEFAULT_PITCH, L"SF Pro Text");
	}
	HDC dc = GetDC(hWnd);
	if (!dc)
		return;
	RECT rc;
	GetClientRect(hWnd, &rc);
	rc.left += LOWORD(SendMessageW(hWnd, EM_GETMARGINS, 0, 0));
	HGDIOBJ old = SelectObject(dc, font);
	SetBkMode(dc, TRANSPARENT);
	SetTextColor(dc, RGB(236, 236, 236));
	DrawTextW(dc, text, -1, &rc, DT_SINGLELINE | DT_VCENTER | DT_LEFT | DT_NOPREFIX | DT_END_ELLIPSIS);
	SelectObject(dc, old);
	ReleaseDC(hWnd, dc);
}

static BYTE _uidCDUIRestrictedEditCapsLockWarning = 0;
UID CDUIRestrictedEdit::s_CapsLockWarning = UID(&_uidCDUIRestrictedEditCapsLockWarning);

DirectUI::IClassInfo* CDUIRestrictedEdit::Class = nullptr;

CDUIRestrictedEdit::CDUIRestrictedEdit()
{
}

CDUIRestrictedEdit::~CDUIRestrictedEdit()
{
}

DirectUI::IClassInfo* CDUIRestrictedEdit::GetClassInfoW()
{
	return Class;
}

DirectUI::IClassInfo* CDUIRestrictedEdit::GetClassInfoPtr()
{
	return Class;
}

HRESULT CDUIRestrictedEdit::Create(DirectUI::Element* pParent, unsigned long* pdwDeferCookie,
	DirectUI::Element** ppElement)
{
	return DirectUI::CreateAndInit<CDUIRestrictedEdit, int>(3, pParent, pdwDeferCookie, ppElement);
}

HRESULT CDUIRestrictedEdit::Register()
{
	return DirectUI::ClassInfo<CDUIRestrictedEdit, DirectUI::Edit>::RegisterGlobal(HINST_THISCOMPONENT, L"RestrictedEdit", 0, 0);
}

void CDUIRestrictedEdit::OnPropertyChanged(const DirectUI::PropertyInfo* ppi, int iIndex, DirectUI::Value* pvOld,
	DirectUI::Value* pvNew)
{
	if (!GetVisible())
		return DirectUI::Edit::OnPropertyChanged(ppi,iIndex,pvOld,pvNew);

	if (ppi == DirectUI::Element::KeyWithinProp() && (ppi->fFlags & 3) == iIndex)
	{
		_CheckCapsLock();
	}
	else if (ppi == DirectUI::Element::ContentProp() && (ppi->fFlags & 3) == iIndex)
	{
		DirectUI::Value* contentValue;
		const wchar_t* content = GetContentString(&contentValue);
		if (content && *content)
			SetAccValue(content);
		else
		{
			RemoveLocalValue(DirectUI::Element::AccValueProp);
		}

		//@Mod, dont need this, this is actually for credui, not logonui
		/*if (m_scenario == LCPD::CredProvScenario_CredUI)
		{
			DirectUI::Value* ClassValue;
			const wchar_t* Class = GetClass(&ClassValue);
			if (Class && _wcsicmp(Class, L"PasswordEdit") == 0)
			{
				WCHAR buf[256];
				HRESULT hr = GetEncodedContentString(buf,256);
				if (SUCCEEDED(hr))
					content = buf;
			}
			ClassValue->Release();

			//here i would set the datasource's value to content
		}*/
		contentValue->Release();
	}
	return DirectUI::Edit::OnPropertyChanged(ppi, iIndex, pvOld, pvNew);
}

LRESULT CDUIRestrictedEdit::_sSubclassProc(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam, UINT_PTR uIdSubclass,
	DWORD_PTR dwRefData)
{
	CDUIRestrictedEdit* edit = reinterpret_cast<CDUIRestrictedEdit*>(uIdSubclass);

	// estilo Mac: a dica ("PIN", "Password") em branco 55% por cima do campo vazio, no lugar do cue banner cinza
	if (uMsg == WM_PAINT)
	{
		LRESULT r = DefSubclassProc(hWnd, uMsg, wParam, lParam);
		int len = GetWindowTextLengthW(hWnd);
		return r;  // a camada estilo Mac desenha dica e pontos
		if (len == 0 && edit->m_hintText && *edit->m_hintText)
			MacPaintHint(hWnd, edit->m_hintText);
		else if (len > 0 && (GetWindowLongW(hWnd, GWL_STYLE) & ES_PASSWORD))
			MacPaintDots(hWnd, len);
		return r;
	}
	if (uMsg == WM_WINDOWPOSCHANGED || uMsg == WM_SHOWWINDOW)
		MacEditChanged();
	if (uMsg == WM_CHAR || uMsg == WM_LBUTTONDOWN ||
		(uMsg == WM_KEYDOWN && wParam != VK_LWIN && wParam != VK_RWIN && wParam != VK_SHIFT && wParam != VK_CONTROL && wParam != VK_MENU))
	{
		// a primeira tecla só revela o campo (como no Mac); Enter/Esc não são digitados nele
		bool first = !MacRevealed();
		MacReveal(uMsg == WM_LBUTTONDOWN ? L"clique no campo" : L"tecla");
		if (first && MacRevealed() && uMsg == WM_KEYDOWN && (wParam == VK_RETURN || wParam == VK_ESCAPE))
			return 0;
	}
	if (uMsg == WM_CHAR)
		MacLogChar(hWnd, (wchar_t)wParam);
	// estilo Mac: o campo do Windows é invisível, mas a seleção dele aparecia como um quadrado azul (clicar,
	// arrastar, Ctrl+A, Shift+setas). Nada seleciona: o cursor fica sempre no fim.
	if (uMsg == EM_SETSEL)
	{
		int len = GetWindowTextLengthW(hWnd);
		return DefSubclassProc(hWnd, EM_SETSEL, len, len);
	}
	if (uMsg == WM_LBUTTONDOWN || uMsg == WM_LBUTTONDBLCLK || uMsg == WM_LBUTTONUP || uMsg == WM_MOUSEMOVE ||
		uMsg == WM_RBUTTONDOWN || uMsg == WM_RBUTTONUP || uMsg == WM_MBUTTONDOWN)
	{
		if (uMsg == WM_LBUTTONDOWN && GetFocus() != hWnd)
			SetFocus(hWnd);
		return 0;
	}
	if (uMsg == WM_KEYDOWN || uMsg == WM_KEYUP || uMsg == WM_CHAR)
	{
		if (uMsg == WM_CHAR && wParam == 1)  // Ctrl+A
			return 0;
		LRESULT r = DefSubclassProc(hWnd, uMsg, wParam, lParam);
		DWORD s = 0, e = 0;
		SendMessageW(hWnd, EM_GETSEL, (WPARAM)&s, (LPARAM)&e);
		int len = GetWindowTextLengthW(hWnd);
		if (s != e || (int)e != len)
			DefSubclassProc(hWnd, EM_SETSEL, len, len);
		return r;
	}
	if (uMsg == WM_SETFOCUS)
	{
		MacSetFieldHint(edit->m_hintText);  // a pílula diz "Digite o PIN" ou "Digite a Senha" conforme o campo

		// estilo Mac pedido: sem o cursor de texto piscando no campo
		LRESULT r = DefSubclassProc(hWnd, uMsg, wParam, lParam);
		HideCaret(hWnd);
		return r;
	}

	if (uMsg > WM_COPY)
	{
		if (uMsg == WM_PASTE)
		{
			if (edit->m_scenario == LCPD::CredProvScenario_CredUI)
				return DefSubclassProc(hWnd,uMsg,wParam,lParam);

			return 0;
		}

		if (uMsg > WM_UNDO && (uMsg <= EM_GETCUEBANNER || uMsg > EM_HIDEBALLOONTIP))
			return DefSubclassProc(hWnd, uMsg, wParam, lParam);

		return 0;
	}
	switch (uMsg)
	{
	case WM_DESTROY:
		MacUnregisterEdit(hWnd);
		RemoveWindowSubclass(hWnd, (SUBCLASSPROC)CDUIRestrictedEdit::_sSubclassProc, dwRefData);
		edit->m_hwnd = 0;
		return DefSubclassProc(hWnd, uMsg, wParam, lParam);
	case WM_SETTEXT:
		//do set text in datasource here

			return DefSubclassProc(hWnd, uMsg, wParam, lParam);

	case WM_CONTEXTMENU:
		if (edit->m_scenario == LCPD::CredProvScenario_CredUI)
			return DefSubclassProc(hWnd, uMsg, wParam, lParam);

		return 0;
	}
	if (uMsg != WM_GETDLGCODE)
		return DefSubclassProc(hWnd, uMsg, wParam, lParam);

	return DefSubclassProc(hWnd, WM_GETDLGCODE, wParam, lParam) | 2;
}

void CDUIRestrictedEdit::SetKeyFocus()
{
	DirectUI::Edit::SetKeyFocus();
	//TODO:
	if (false ) // CKeyboardNavigationTracker::s_bInKeyboardNavigation
		SendMessageW(m_hwnd, EM_SETSEL, 0, -1);
}

HWND CDUIRestrictedEdit::CreateHWND(HWND parentHwnd)
{
	HWND newHwnd = DirectUI::Edit::CreateHWND(parentHwnd, false);
	if (newHwnd)
	{
		// estilo Mac: sem cue banner; a dica é desenhada no WM_PAINT (MacPaintHint)

		Edit_LimitText(newHwnd, m_maxTextLength);

		if (SetWindowSubclass(newHwnd, CDUIRestrictedEdit::_sSubclassProc, (UINT_PTR)this, 0))
			m_hwnd = newHwnd;
		MacRegisterEdit(newHwnd, this);

		{
			// texto e pontos começam depois da folga da pílula; à direita fica a seta
			UINT dpi = GetDpiForWindow(newHwnd);
			int d = dpi ? dpi : 96;
			SendMessageW(newHwnd, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, MAKELPARAM(MulDiv(14, d, 96), MulDiv(34, d, 96)));
		}
		if (HWND parent = ::GetParent(newHwnd))
		{
			SetWindowSubclass(parent, MacEditParentProc, 0x4D4143, 0);
			wchar_t pcls[64] = {};
			if (GetClassNameW(parent, pcls, 64) > 0 && _wcsicmp(pcls, L"CtrlNotifySink") == 0)
				SetWindowRgn(parent, CreateRectRgn(0, 0, 0, 0), FALSE);
		}
		// Clip the native Edit HWND to an empty region so it never paints a black 176x30 box
		// while preserving IsWindowVisible(), 176x30 layout metrics, and native keyboard focus.
		SetWindowRgn(newHwnd, CreateRectRgn(0, 0, 0, 0), FALSE);

		bool bIsPasswordEdit = false;

		DirectUI::Value* classValue;
		const wchar_t* Class = GetClass(&classValue);
		if (Class && _wcsicmp(Class, L"PasswordEdit") == 0)
			bIsPasswordEdit = true;

		if (bIsPasswordEdit)
			SetPasswordCharacter(0x2007);  // estilo Mac: caractere invisível; os pontos são desenhados no WM_PAINT

		classValue->Release();
	}
	return newHwnd;
}

void CDUIRestrictedEdit::OnInput(DirectUI::InputEvent* inputEvent)
{
	DirectUI::Edit::OnInput(inputEvent);

	if (inputEvent->nDevice == DirectUI::GINPUT_KEYBOARD)
	{
		auto keyboardEvent = reinterpret_cast<DirectUI::KeyboardEvent*>(inputEvent);

		if (keyboardEvent->nStage == DirectUI::GMF_BUBBLED && inputEvent->nCode == DirectUI::GMOUSE_UP && keyboardEvent->ch != VK_RETURN// VK_RETURN
		|| inputEvent->nCode == DirectUI::GMOUSE_MOVE && keyboardEvent->ch == VK_DELETE// VK_DELETE
		|| inputEvent->nCode == DirectUI::GMOUSE_UP && keyboardEvent->ch != VK_TAB )
		{
			WCHAR inputText[256];
			inputText[0] = '\0';

			DirectUI::Value* classVal;
			auto editclass = GetClass(&classVal);
			if (editclass && wcscmp(editclass,L"PasswordEdit") == 0)
			{
				GetEncodedContentString(inputText,256);
			}
			else
			{
				DirectUI::Value* contVal;
				auto ContentString = GetContentString(&contVal);

				if (ContentString && *ContentString)
					wcscpy_s(inputText,ContentString);

				contVal->Release();
			}
			classVal->Release();

			if (m_fieldData.Get())
			{
				Microsoft::WRL::ComPtr<LCPD::ICredentialEditField> editField;
				if (SUCCEEDED(m_fieldData->QueryInterface(IID_PPV_ARGS(&editField))))
				{
					Microsoft::WRL::Wrappers::HString content;
					content.Set(inputText);

					LOG_IF_FAILED(editField->put_Content(content));

					LOG_HR_MSG(E_FAIL, "Put content %s",inputText);
				}
				else
				{
					LOG_HR(E_FAIL, "Failed to get editField");
				}
			}
		}

		if (keyboardEvent->nStage)
			return;

		if (keyboardEvent->nCode == DirectUI::GMOUSE_UP)
		{
			keyboardEvent->fHandled = keyboardEvent->ch == VK_RETURN;
			if (keyboardEvent->ch == VK_RETURN && m_owningElement->m_dataSourceCredential.Get())
			{
				if (m_owningElement->m_containersArray[m_index]->m_SubmitButton)
					LOG_IF_FAILED(m_owningElement->m_dataSourceCredential->Submit());
				else
				{
					//find the next edit field (previous in array)

					if ((m_index - 1) < 0 || (m_index - 1) >= m_owningElement->fieldsArray.GetSize())
						return;

					CFieldWrapper* nextField;
					if (SUCCEEDED(m_owningElement->fieldsArray.GetAt(m_index - 1,nextField)))
					{
						LCPD::CredentialFieldKind kind = LCPD::CredentialFieldKind_StaticText;
						if (nextField->m_dataSourceCredentialField)
						{
							LOG_IF_FAILED(nextField->m_dataSourceCredentialField->get_Kind(&kind));
						}

						//if (kind != LCPD::CredentialFieldKind_EditText)
						//	return;

						auto nextEdit = m_owningElement->m_elementsArray[m_index - 1];
						if (nextEdit)
							nextEdit->SetKeyFocus();
					}
				}
			}

			return;
		}

		WCHAR chr;

		if (keyboardEvent->nCode)
		{
			if (keyboardEvent->nCode != DirectUI::GMOUSE_DOWN)
				return;
			chr = VK_MENU;
		}
		else
		{
			chr = VK_CAPITAL;
		}
		if (chr == keyboardEvent->ch)
			_CheckCapsLock();
	}
	else if (inputEvent->nDevice == DirectUI::GINPUT_MOUSE)
	{
		auto mouseEvent = reinterpret_cast<DirectUI::MouseEvent*>(inputEvent);
		if (mouseEvent->bButton == 1 || mouseEvent->bButton == 2)
			SetKeyFocus();
	}
}

HRESULT CDUIRestrictedEdit::Advise(LCPD::ICredentialField* dataSource)
{
	m_fieldData = dataSource;

	RETURN_IF_FAILED(m_fieldData->add_FieldChanged(this, &m_token)); // 19
	return S_OK;
}

HRESULT CDUIRestrictedEdit::UnAdvise()
{
	if (m_fieldData)
	{
		RETURN_IF_FAILED(m_fieldData->remove_FieldChanged(m_token)); // 25

		m_fieldData.Reset();
	}

	return S_OK;
}

void CDUIRestrictedEdit::OnDestroy()
{
	Edit::OnDestroy();
	UnAdvise();
}

HRESULT CDUIRestrictedEdit::Invoke(LCPD::ICredentialField* sender, LCPD::CredentialFieldChangeKind args)
{
	LOG_HR_MSG(E_FAIL,"CDUIRestrictedEdit::Invoke\n");
	if (m_owningElement && m_owningElement->m_containersArray[m_index] && args == LCPD::CredentialFieldChangeKind_State)
	{
		CFieldWrapper* fieldData;
		m_owningElement->fieldsArray.GetAt(m_index,fieldData);
		m_owningElement->SetFieldVisibility(m_index,m_fieldData);
		//m_owningElement->SetFieldInitialVisibility(m_owningElement->m_containersArray[m_index],fieldData);
		LOG_HR_MSG(E_FAIL,"CDUIRestrictedEdit::Invoke SetFieldVisibility\n");
	}

	return S_OK;
}

void CDUIRestrictedEdit::_CheckCapsLock()
{
	bool bIsPasswordEdit = false;

	DirectUI::Value* classValue;
	const wchar_t* Class = GetClass(&classValue);
	if (Class && wcscmp(Class, L"PasswordEdit") == 0)
		bIsPasswordEdit = true;

	CapsLockToggleEvent event;
	event.uidType = CDUIRestrictedEdit::s_CapsLockWarning;
	event.peTarget = this;
	event.nStage = DirectUI::GMF_EVENT;
	event.bFieldFocused = GetKeyFocused() && bIsPasswordEdit;

	FireEvent(&event,true,false);

	classValue->Release();
}

bool CDUIRestrictedEdit::_IsPasswordField()
{
	bool bIsPasswordEdit = false;
	DirectUI::Value* classValue;
	const wchar_t* Class = GetClass(&classValue);
	if (Class && wcscmp(Class, L"PasswordEdit") == 0)
		bIsPasswordEdit = true;
	classValue->Release();

	return bIsPasswordEdit;
}
