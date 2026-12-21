#include "pch.h"
#include "userlist.h"

#include "duiutil.h"
#include "logonframe.h"
#include "restrictededit.h"
#include "zoomableelement.h"
#include "maclayout-v14-dui.h"

DirectUI::IClassInfo* UserList::Class = nullptr;
static CSafeElementPtr<UserList> s_gridLayoutTarget;
static UINT_PTR s_gridLayoutTimer=0;
static int s_gridLayoutSteps=0;

void UserList::MacGridRestore(){
    if(!m_v14Grid)return;
    auto* lease=m_v14Grid;m_v14Grid=nullptr;
    lease->Restore();delete lease;
}
void UserList::OnDestroy(){
    // Do not access a possibly destroyed child tree during teardown.
    if(s_gridLayoutTarget==this){
        if(s_gridLayoutTimer)KillTimer(nullptr,s_gridLayoutTimer);
        s_gridLayoutTimer=0;s_gridLayoutTarget.Unassign();
    }
    delete m_v14Grid;m_v14Grid=nullptr;
    DirectUI::Element::OnDestroy();
}


// estilo Mac (macOS 27): na lista cada usuÃ¡rio Ã© uma linha, foto de 44 Ã  esquerda e nome Ã  direita; o usuÃ¡rio aberto
// volta Ã  coluna do Windows (foto em cima, campos embaixo) na largura da tela.
// O layout novo passa a ser do elemento (o Value dele o libera): NÃƒO chamar Destroy() nele, senÃ£o o DirectUI cai
// (sÃ³ o FillLayout, compartilhado, aguenta o Destroy que o resto do cÃ³digo faz)
static void MacTileLayout(DirectUI::Element* tile, bool list)
{
	DirectUI::Layout* layout = nullptr;
	HRESULT hr = list ? DirectUI::FlowLayout::Create(false, 2, 0, 2, &layout)
		: DirectUI::VerticalFlowLayout::Create(false, 2, 2, 0, &layout);
	if (SUCCEEDED(hr) && layout)
		tile->SetLayout(layout);
	if (list)
		tile->RemoveLocalValue(DirectUI::Element::WidthProp());  // a linha tem o tamanho de foto + nome
	else
		tile->SetWidth(GetSystemMetrics(SM_CXSCREEN));
}

DirectUI::IClassInfo* UserList::GetClassInfoW()
{
	return Class;
}

DirectUI::IClassInfo* UserList::GetClassInfoPtr()
{
	return Class;
}

HRESULT UserList::Create(DirectUI::Element* pParent, unsigned long* pdwDeferCookie, DirectUI::Element** ppElement)
{
	return DirectUI::CreateAndInit<UserList, int>(0, pParent, pdwDeferCookie, ppElement);
}

HRESULT UserList::Register()
{
	return DirectUI::ClassInfo<UserList, DirectUI::Element>::RegisterGlobal(HINST_THISCOMPONENT, L"UserList", nullptr, 0);
}

HRESULT UserList::Configure(DirectUI::DUIXmlParser* parser)
{
	m_xmlParser = parser;

	RETURN_IF_FAILED(m_xmlParser->CreateElement(L"UserListTemplate",nullptr,this,nullptr,&m_UserListContainer));

	RETURN_IF_FAILED(Add(m_UserListContainer));

	m_UserListSelector = (DirectUI::Selector*)m_UserListContainer->FindDescendent(DirectUI::StrToID(L"UserList"));

	return S_OK;
}

HRESULT UserList::AddTileFromData(const Microsoft::WRL::ComPtr<LCPD::ICredential>& credential, const Microsoft::WRL::ComPtr<LCPD::IUser> user, HSTRING userName)
{
	MacGridRestore();
	CDUIUserTileElement* userTile;
	RETURN_IF_FAILED(m_xmlParser->CreateElement(L"UserTileTemplate", nullptr, this, nullptr, (DirectUI::Element**)&userTile));

	auto scopeExit = wil::scope_exit([&]() -> void {userTile->Destroy(true);});

	userTile->m_scenario = LCPD::CredProvScenario_Logon;
	userTile->m_owningUserList = this;
	userTile->m_dataSourceCredential = credential;
	userTile->m_dataSourceUser = user;

	//userTile->SetActive(7);
	//userTile->SetActive(bIsActive ? 3 : 0);

	Microsoft::WRL::ComPtr<WFC::IVectorView<LCPD::ICredentialField*>> fields;
	RETURN_IF_FAILED(credential->get_Fields(&fields));

	UINT numFields;
	RETURN_IF_FAILED(fields->get_Size(&numFields));

	for (int i = numFields - 1; i >= 0; --i)
	{
		Microsoft::WRL::ComPtr<LCPD::ICredentialField> dataSource;
		RETURN_IF_FAILED(fields->GetAt(i, &dataSource));

		CFieldWrapper* fieldWrapper = DirectUI::HNewAndZero<CFieldWrapper>();
		fieldWrapper->m_dataSourceCredentialField = dataSource;

		BOOLEAN isVisibleInSelectedTile = FALSE;
		RETURN_IF_FAILED(dataSource->get_IsVisibleInSelectedTile(&isVisibleInSelectedTile));

		fieldWrapper->m_isSelectorField = false;

		RETURN_IF_FAILED(userTile->fieldsArray.Add(fieldWrapper));
	}

	if (CLogonFrame::GetSingleton()->m_currentReason != LC::LogonUIRequestReason_LogonUIChange)
	{
		Microsoft::WRL::Wrappers::HString status;
		if (user.Get())
			RETURN_IF_FAILED(user->get_LogonStatus(status.ReleaseAndGetAddressOf()));

		// estilo Mac: sem o status ("Bloqueado") embaixo do nome na lista; quem tem sessÃ£o ganha o selo na foto

		CFieldWrapper* usernameField = DirectUI::HNewAndZero<CFieldWrapper>();
		usernameField->m_isSelectorField = true;
		usernameField->m_label.Initialize(WindowsGetStringRawBuffer(userName, nullptr));
		usernameField->m_size = LCPD::CredentialTextSize_Small;

		RETURN_IF_FAILED(userTile->fieldsArray.Add(usernameField));

		if (user.Get())
		{
			CFieldWrapper* zoomedStatusField = DirectUI::HNewAndZero<CFieldWrapper>();
			zoomedStatusField->m_isSelectorField = false;
			zoomedStatusField->m_label.Initialize(status.GetRawBuffer(nullptr));
			zoomedStatusField->m_size = LCPD::CredentialTextSize_Small;

			RETURN_IF_FAILED(userTile->fieldsArray.Add(zoomedStatusField));
		}

		CFieldWrapper* zoomedUsernameField = DirectUI::HNewAndZero<CFieldWrapper>();
		zoomedUsernameField->m_isSelectorField = false;
		zoomedUsernameField->m_label.Initialize(WindowsGetStringRawBuffer(userName, nullptr));
		zoomedUsernameField->m_size = LCPD::CredentialTextSize_Large;

		RETURN_IF_FAILED(userTile->fieldsArray.Add(zoomedUsernameField));
	}

	MacTileLayout(userTile, true);
	userTile->m_xmlParser = m_xmlParser;
	userTile->m_capsLockWarning = userTile->FindDescendent(DirectUI::StrToID(L"CapsLockWarning"));

	RETURN_IF_FAILED(userTile->_CreateFieldsForDeselected());
	RETURN_IF_FAILED(userTile->SetVisible(true));
	RETURN_IF_FAILED(m_UserListSelector->Add(userTile));
	//RETURN_IF_FAILED(UserListSelector->Insert(userTile,0));

	_SetUnzoomedWidth();

	scopeExit.release();

	return S_OK;
}

void UserList::DeselectAllTiles()
{
	m_UserListSelector->RemoveLocalValue(DirectUI::Selector::SelectionProp);
}

void UserList::HideAllTiles()
{
	MacGridRestore();
	DWORD cookie;
	StartDefer(&cookie);

	//todo: handle that active tile thing

	DeselectAllTiles();

	DirectUI::Value* childval;
	auto Children = m_UserListSelector->GetChildren(&childval);
	if (Children)
	{
		for (UINT i = 0; i < Children->GetSize(); ++i)
		{
			auto Child = Children->GetItem(i);
			if (Child)
				Child->SetVisible(false);
		}
	}
	childval->Release();

	if (cookie)
		EndDefer(cookie);
}

void UserList::FindAndSetKeyFocus()
{
	DirectUI::Value* childval;
	auto Children = m_UserListSelector->GetChildren(&childval);
	if (Children)
	{
		for (UINT i = 0; i < Children->GetSize(); ++i)
		{
			//bool SetVisible = visibleIndex == -1 || visibleIndex == i;

			auto Child = Children->GetItem(i);
			if (Child)
			{
				m_UserListSelector->SetSelection(Child);
				Child->SetKeyFocus();
				break;
			}
		}
	}

	childval->Release();
}

void UserList::EnableList()
{
	SetEnabled(true);
	m_UserListSelector->SetEnabled(true);
	m_UserListContainer->SetEnabled(true);
}

void UserList::DestroyAllTiles()
{
	MacGridRestore();
	DWORD cookie;
	StartDefer(&cookie);

	m_UserListSelector->DestroyAll(true);

	EndDefer(cookie);
}

CDUIUserTileElement* UserList::FindTileByCredential(const Microsoft::WRL::ComPtr<LCPD::ICredential>& credential)
{
	CDUIUserTileElement* ret = nullptr;

	DirectUI::Value* childVal;
	auto Children = m_UserListSelector->GetChildren(&childVal);
	if (Children)
	{
		for (UINT i = 0; i < Children->GetSize(); ++i)
		{
			auto Child = (CDUIUserTileElement*)Children->GetItem(i);
			if (Child->m_dataSourceCredential == credential)
			{
				ret = Child;
				break;
			}
		}
	}
	childVal->Release();

	return ret;
}

HRESULT STDMETHODCALLTYPE SetOneElementZoomed(DirectUI::Element* a1, LPVOID a2)
{
	if (IsElementOfClass(a1, L"ZoomableElement"))
	{
		DirectUI::Value* Bool = DirectUI::Value::CreateBool((unsigned long long)a2 == 1);
		if (Bool)
		{
			a1->SetValue(CDUIZoomableElement::ElementZoomedProp, 1, Bool);
			Bool->Release();
		}
	}
	return S_OK;
}


// quantas fotos da lista estÃ£o de fato na tela (visÃ­veis, no layout e com tamanho): mais de uma = lista aberta
int UserList::MacVisibleTiles()
{
	int n = 0;
	if (!m_UserListSelector || !GetVisible())
		return 0;
	DirectUI::Value* childVal = nullptr;
	auto Children = m_UserListSelector->GetChildren(&childVal);
	if (Children)
		for (UINT i = 0; i < Children->GetSize(); ++i)
		{
			DirectUI::Element* c = Children->GetItem(i);
			if (!c || !c->GetVisible() || c->GetLayoutPos() == -3)
				continue;
			DirectUI::Value* vs = nullptr;
			const SIZE* s = c->GetExtent(&vs);
			if (s && s->cx > 0 && s->cy > 0)
				++n;
			if (vs)
				vs->Release();
		}
	if (childVal)
		childVal->Release();
	return n;
}

void UserList::MacListMode(bool list)
{
	MacGridRestore();
	MacSetListaAberta(list);
	int dpi = GetScreenDPI();
	// a lista (uma linha por usuÃ¡rio) fica um pouco acima do meio do bloco de baixo, como no macOS 27 (~78% da tela)
	// medido na VM: sem folga, a 1Âª foto fica em 426*dpi/96 + 0,314*altura; a folga a pÃµe em 78% em qualquer altura
	// (1080p: ~77 px; ultrawide 3440x1440: ~245 px)
	int H = GetSystemMetrics(SM_CYSCREEN);
	int folga = (int)(0.466f * H) - MulDiv(426, dpi, 96);
	m_UserListSelector->SetPadding(0, list ? (folga > 0 ? folga : 0) : 0, 0, 0);
	// a margem de cima pode ter ficado negativa no acerto abaixo: volta Ã  original a cada troca de modo
	MacMargemOriginal(true);
	// macOS 27: na lista, foto de 44 pt em linhas de 60 pt, em qualquer tela. O XML usa "rp", que muda com a
	// resoluÃ§Ã£o (em 1440x900 a foto saÃ­a com 39). Valor local sÃ³ com a lista aberta; ao escolher alguÃ©m, sai e
	// vale de novo o do XML (foto grande do usuÃ¡rio escolhido)
	{
		int foto = MulDiv(44, dpi, 96), linha = MulDiv(60, dpi, 96);
		DirectUI::Value* childVal = nullptr;
		auto Children = m_UserListSelector->GetChildren(&childVal);
		if (Children)
			for (UINT i = 0; i < Children->GetSize(); ++i)
			{
				DirectUI::Element* tile = Children->GetItem(i);
				if (!tile)
					continue;
				if (list)
					tile->SetHeight(linha);
				else
					tile->RemoveLocalValue(DirectUI::Element::HeightProp());
				static const wchar_t* const ids[] = { L"PictureContainer", L"Overlay", L"Picture" };
				for (const wchar_t* id : ids)
					if (DirectUI::Element* e = tile->FindDescendent(DirectUI::StrToID(id)))
					{
						if (list)
						{
							e->SetWidth(foto);
							e->SetHeight(foto);
						}
						else
						{
							e->RemoveLocalValue(DirectUI::Element::WidthProp());
							e->RemoveLocalValue(DirectUI::Element::HeightProp());
						}
					}
			}
		if (childVal)
			childVal->Release();
	}
	// a conta acima sÃ³ vale para 2 contas em 1080p: em 1440x900 e com 3 contas a 1Âª linha caÃ­a em 85% (no macOS 27
	// ela fica em 78%, medido na captura do 512 Pixels). Depois do layout, mede onde a 1Âª linha ficou e acerta.
    if(s_gridLayoutTimer)KillTimer(nullptr,s_gridLayoutTimer);
    s_gridLayoutTimer=0;s_gridLayoutTarget.Unassign();
    if(!list)return;
    if(FAILED(s_gridLayoutTarget.Assign(this)))return;
    s_gridLayoutSteps=0;
    s_gridLayoutTimer=SetTimer(nullptr,0,60,[](HWND,UINT,UINT_PTR id,DWORD){
        if(id!=s_gridLayoutTimer){KillTimer(nullptr,id);return;}
        if(!s_gridLayoutTarget||++s_gridLayoutSteps>5||s_gridLayoutTarget->MacAjustarAltura()){
            KillTimer(nullptr,id);s_gridLayoutTimer=0;s_gridLayoutTarget.Unassign();
        }
    });
    if(!s_gridLayoutTimer)s_gridLayoutTarget.Unassign();
}

// posiÃ§Ã£o absoluta (pixels da tela) do centro vertical da 1Âª linha visÃ­vel da lista
static bool MacCentroPrimeiraLinha(DirectUI::Selector* sel, LONG* centro)
{
	bool achou = false;
	DirectUI::Value* childVal = nullptr;
	auto Children = sel->GetChildren(&childVal);
	if (Children)
		for (UINT i = 0; i < Children->GetSize() && !achou; ++i)
		{
			DirectUI::Element* c = Children->GetItem(i);
			if (!c || !c->GetVisible() || c->GetLayoutPos() == -3)
				continue;
			DirectUI::Value* vs = nullptr;
			const SIZE* s = c->GetExtent(&vs);
			LONG h = s ? s->cy : 0;
			if (vs)
				vs->Release();
			if (h <= 0)
				continue;
			LONG y = 0;
			for (DirectUI::Element* e = c; e; e = e->GetParent())
			{
				DirectUI::Value* vp = nullptr;
				if (const POINT* p = e->GetLocation(&vp))
					y += p->y;
				if (vp)
					vp->Release();
			}
			*centro = y + h / 2;
			achou = true;
		}
	if (childVal)
		childVal->Release();
	return achou;
}

// leva a 1Âª linha da lista a 78% da altura da tela (mais acima se as linhas nÃ£o couberem); true = pronto
bool UserList::MacAjustarAltura()
{
	if (!m_UserListSelector || !MacListaAberta())
		return true;
    if(m_v14Grid)return true;
    // Only rearrange the existing visible native tiles if their entire
    // v14 target rectangles fit the measured native viewport. Otherwise
    // retain the upstream vertical list and its existing scroll behavior.
    if(auto* frame=CLogonFrame::GetSingleton()){
        RECT rc{};
        if(GetClientRect(frame->GetHWND(),&rc)&&rc.right>0&&rc.bottom>0){
            m_v14Grid=v14dui::TryGrid(m_UserListSelector,rc.right,rc.bottom);
            if(m_v14Grid)return true;
        }
    }

	LONG centro = 0;
	if (!MacCentroPrimeiraLinha(m_UserListSelector, &centro))
		return false;  // ainda sem layout
	int H = GetSystemMetrics(SM_CYSCREEN);
	// com muitas contas a lista passava do fim da tela (4 contas em 1440x900: a Ãºltima cortada e uma barra de
	// rolagem do Windows na direita). Sobe a lista o necessÃ¡rio para a Ãºltima linha caber, com 8% de folga embaixo
	int alvo = (int)(0.78f * H);
	{
		int n = MacVisibleTiles(), linha = MulDiv(60, GetScreenDPI(), 96);
		int maximo = H - (int)(0.08f * H) - (n > 1 ? n - 1 : 0) * linha - linha / 2;
		int minimo = (int)(0.45f * H);  // nÃ£o sobe para cima do relÃ³gio: daÃ­ em diante a lista rola
		if (alvo > maximo)
			alvo = maximo > minimo ? maximo : minimo;
	}
	int delta = alvo - centro;
	{
		void MacCompLog(const wchar_t* msg);  // logonframe.cpp (macoverlay.inl)
		wchar_t m[128];
		swprintf_s(m, L"lista: 1Âª linha em %ld (alvo %d, %d%%)", centro, alvo, (int)(centro * 100 / (H ? H : 1)));
		MacCompLog(m);
	}
	if (abs(delta) <= 2)
		return true;
	DirectUI::Value* vp = nullptr;
	const RECT* pad = m_UserListSelector->GetPadding(&vp);
	RECT p = pad ? *pad : RECT{};
	if (vp)
		vp->Release();
	// descer: mais folga em cima da lista. Subir: menos folga em cima e, sem folga, menos folga no bloco de baixo
	// inteiro ("MacBloco", que no XML tem uma folga fixa em cima: 700 em 1440x900). Na VM, folga embaixo e margem
	// negativa nÃ£o mexiam na lista.
	if (delta > 0)
		p.top += delta;
	else
	{
		LONG sobe = -delta;
		if (p.top > 0) { LONG t = p.top < sobe ? p.top : sobe; p.top -= t; sobe -= t; }
		if (sobe > 0)
			if (DirectUI::Element* bloco = MacBlocoDeBaixo(true))
			{
				DirectUI::Value* vb = nullptr;
				const RECT* pb = bloco->GetPadding(&vb);
				RECT b = pb ? *pb : RECT{};
				if (vb)
					vb->Release();
				bloco->SetPadding(b.left, b.top > sobe ? b.top - sobe : 0, b.right, b.bottom);
			}
	}
	m_UserListSelector->SetPadding(p.left, p.top, p.right, p.bottom);
	return false;
}

// o ancestral da lista com folga em cima (o "MacBloco"); na 1Âª vez guarda a folga original. restaurar = volta a ela
DirectUI::Element* UserList::MacBlocoDeBaixo(bool guardar)
{
	static DirectUI::Element* s_bloco = nullptr;
	static RECT s_pad = {};
	if (!s_bloco && guardar && m_UserListSelector)
		for (DirectUI::Element* e = m_UserListSelector->GetParent(); e; e = e->GetParent())
		{
			DirectUI::Value* v = nullptr;
			const RECT* pd = e->GetPadding(&v);
			bool tem = pd && pd->top > 0;
			if (tem)
				s_pad = *pd;
			if (v)
				v->Release();
			if (tem)
			{
				s_bloco = e;
				break;
			}
		}
	if (!guardar && s_bloco)
		s_bloco->SetPadding(s_pad.left, s_pad.top, s_pad.right, s_pad.bottom);
	return s_bloco;
}

void UserList::MacMargemOriginal(bool restaurar)
{
	if (restaurar)
		MacBlocoDeBaixo(false);
}
HRESULT UserList::ZoomTile(CDUIUserTileElement* userTile)
{
	if (userTile->m_bTileZoomed)
		return S_OK;
	MacListMode(false);

    DWORD cookie;
    StartDefer(&cookie);

    int index = -2;

	DirectUI::Value* childVal;
	auto Children = m_UserListSelector->GetChildren(&childVal);
	if (Children)
	{
		for (UINT i = 0; i < Children->GetSize(); ++i)
		{
			auto Child = (CDUIUserTileElement*)Children->GetItem(i);
            if (Child == userTile)
            {
                index = i;
                break;
            }
		}
	}
    childVal->Release();

    _ShowEnumeratedTilesWorker(index);
    {
        void MacRefreshUserWallpaper();
        MacRefreshUserWallpaper();
    }

    RETURN_IF_FAILED(userTile->_CreateFieldsForSelected());

	CDUIRestrictedEdit* EditFieldToFocus = nullptr;

    for (int i = 0; i < userTile->fieldsArray.GetSize(); ++i)
    {
    	CFieldWrapper* fieldData;
    	RETURN_IF_FAILED(userTile->fieldsArray.GetAt(i,fieldData));

    	LCPD::CredentialFieldKind kind = LCPD::CredentialFieldKind_StaticText;
    	BOOLEAN bHidden = FALSE;
    	BOOLEAN isVisibleInSelectedTile = TRUE;
    	if (fieldData->m_dataSourceCredentialField)
    	{
    		RETURN_IF_FAILED(fieldData->m_dataSourceCredentialField->get_Kind(&kind));
    		RETURN_IF_FAILED(fieldData->m_dataSourceCredentialField->get_IsHidden(&bHidden));
    		RETURN_IF_FAILED(fieldData->m_dataSourceCredentialField->get_IsVisibleInSelectedTile(&isVisibleInSelectedTile));
    	}

        //bool bShouldHide = fieldData->m_isSelectorField && kind != LCPD::CredentialFieldKind_TileImage || (!(!bHidden && isVisibleInSelectedTile != 0) && kind != LCPD::CredentialFieldKind_TileImage);
        bool bShouldHide = kind != LCPD::CredentialFieldKind_TileImage && (fieldData->m_isSelectorField || (!(!bHidden && isVisibleInSelectedTile != 0)));

        DirectUI::Element* element = userTile->m_elementsArray[i];
        if (userTile->m_containersArray[i])
        {
			SetLayoutPosDownTree(!bShouldHide ? -1 : -3, userTile->m_containersArray[i], userTile->m_elementsArray[i]);
			SetVisibleDownTree(!bShouldHide, userTile->m_containersArray[i], userTile->m_elementsArray[i]);
			SetEnabledDownTree(!bShouldHide, userTile->m_containersArray[i], userTile->m_elementsArray[i]);
        }
        else if (element)
        {
            element->SetLayoutPos(!bShouldHide ? -1 : -3);
            element->SetVisible(!bShouldHide);
            element->SetEnabled(!bShouldHide);
            //todo: high contrast stuff
        }

    	if (element && !bHidden && kind == LCPD::CredentialFieldKind_EditText)
    	{
    		EditFieldToFocus = (CDUIRestrictedEdit*)element;
    	}
    }

    userTile->SetTileZoomed(true);
    userTile->m_bTileZoomed = true;

    MacTileLayout(userTile, false);
	userTile->m_capsLockWarning->SetLayoutPos(-3);
	m_UserListSelector->SetWidth(GetSystemMetrics(SM_CXSCREEN));

    DWORD cookie2;
    userTile->StartDefer(&cookie2);

    unsigned long long val = 1;

    TraverseTree(userTile, DirectUI::Element::GetClassInfoPtr(), SetOneElementZoomed, (LPVOID)val);

    if (cookie2)
        userTile->EndDefer(cookie2);

    SetVisibleDownTree(true,userTile,userTile->FindDescendent(DirectUI::StrToID(L"NonSelectorFieldsFrame")));
    SetEnabledDownTree(true,userTile,userTile->FindDescendent(DirectUI::StrToID(L"NonSelectorFieldsFrame")));

    //todo: password field text setkeyfocus

	if (EditFieldToFocus)
	{
		//userTile->SetKeyFocus();
		EditFieldToFocus->SetKeyFocus();
		//EditFieldToFocus->SetActive(7);
		SendMessageW(EditFieldToFocus->GetHWND(), 0xB1u, 0, -1);
	}

    //CLogonFrame::GetSingleton()->SetOptions(257 & ~0x20u);
	if (CLogonFrame::GetSingleton()->m_currentReason == LC::LogonUIRequestReason_LogonUIChange)
		CLogonFrame::GetSingleton()->SetOptions(MessageOptionFlag::Cancel | MessageOptionFlag::Accessibility | MessageOptionFlag::ShutDownFrame);
	else
		CLogonFrame::GetSingleton()->SetOptions(MessageOptionFlag::SwitchUser | MessageOptionFlag::Accessibility | MessageOptionFlag::ShutDownFrame);

	//CLogonFrame::GetSingleton()->m_nativeHost->Host(m_UserListSelector);
	//CLogonFrame::GetSingleton()->m_nativeHost->Host(CLogonFrame::GetSingleton());

    if (cookie)
        EndDefer(cookie);

	return S_OK;
}

HRESULT UserList::UnzoomList(CDUIUserTileElement* userTile)
{
	if (!userTile)
		return E_INVALIDARG;

	_ShowEnumeratedTilesWorker(-1);
	MacListMode(true);

	m_UserListSelector->SetSelection(userTile);
	userTile->SetKeyFocus();

	userTile->SetTileZoomed(false);
	userTile->m_bTileZoomed = false;

	MacTileLayout(userTile, true);

	for (int i = 0; i < userTile->fieldsArray.GetSize(); ++i)
	{
		CFieldWrapper* fieldData;
		RETURN_IF_FAILED(userTile->fieldsArray.GetAt(i,fieldData));

		LCPD::CredentialFieldKind kind = LCPD::CredentialFieldKind_StaticText;
		BOOLEAN bHidden = FALSE;
		BOOLEAN isVisibleInDeselectedTile = TRUE;
		if (fieldData->m_dataSourceCredentialField)
		{
			RETURN_IF_FAILED(fieldData->m_dataSourceCredentialField->get_Kind(&kind));
			RETURN_IF_FAILED(fieldData->m_dataSourceCredentialField->get_IsHidden(&bHidden));
			RETURN_IF_FAILED(fieldData->m_dataSourceCredentialField->get_IsVisibleInDeselectedTile(&isVisibleInDeselectedTile));
		}

		//bool bShouldHide = !fieldData->m_isSelectorField && kind != LCPD::CredentialFieldKind_TileImage || (!(!bHidden && isVisibleInDeselectedTile != 0) && kind != LCPD::CredentialFieldKind_TileImage);
		bool bShouldHide = kind != LCPD::CredentialFieldKind_TileImage && (!fieldData->m_isSelectorField || (!(!bHidden && isVisibleInDeselectedTile != 0)));

		DirectUI::Element* element = userTile->m_elementsArray[i];
		if (userTile->m_containersArray[i])
		{
			SetLayoutPosDownTree(!bShouldHide ? -1 : -3, userTile->m_containersArray[i], userTile->m_elementsArray[i]);
			SetVisibleDownTree(!bShouldHide, userTile->m_containersArray[i], userTile->m_elementsArray[i]);
			SetEnabledDownTree(!bShouldHide, userTile->m_containersArray[i], userTile->m_elementsArray[i]);
		}
		else if (element)
		{
			element->SetLayoutPos(!bShouldHide ? -1 : -3);
			element->SetVisible(!bShouldHide ? -1 : -3);
			element->SetEnabled(!bShouldHide ? -1 : -3);
			//todo: high contrast stuff
		}
	}

	unsigned long long val = 0;

	TraverseTree(userTile, DirectUI::Element::GetClassInfoPtr(), SetOneElementZoomed, (LPVOID)val);

	SetVisibleDownTree(false, userTile, userTile->FindDescendent(DirectUI::StrToID(L"NonSelectorFieldsFrame")));
	SetEnabledDownTree(false, userTile, userTile->FindDescendent(DirectUI::StrToID(L"NonSelectorFieldsFrame")));

	SetVisibleDownTree(true, userTile, userTile->FindDescendent(DirectUI::StrToID(L"SelectorFieldFrame")));
	SetEnabledDownTree(true, userTile, userTile->FindDescendent(DirectUI::StrToID(L"SelectorFieldFrame")));

	//todo: low res mode

	_SetUnzoomedWidth();

	CLogonFrame::GetSingleton()->SetOptions(MessageOptionFlag::Accessibility | MessageOptionFlag::ShutDownFrame);

	return S_OK;
}

CDUIUserTileElement* UserList::GetZoomedTile()
{
	CDUIUserTileElement* ret = nullptr;

	DirectUI::Value* childVal;
	auto Children = m_UserListSelector->GetChildren(&childVal);
	if (Children)
	{
		for (UINT i = 0; i < Children->GetSize(); ++i)
		{
			auto Child = (CDUIUserTileElement*)Children->GetItem(i);
			if (Child->m_bTileZoomed == true)
			{
				ret = Child;
				break;
			}
		}
	}
	childVal->Release();

	return ret;
}
void UserList::_SetUnzoomedWidth()
{
	// estilo Mac: a lista Ã© uma coluna (uma linha por usuÃ¡rio) centralizada na largura da tela; antes eram blocos de
	// 180 lado a lado e a largura vinha do nÃºmero de blocos
	m_UserListSelector->SetWidth(GetSystemMetrics(SM_CXSCREEN));
}

void UserList::_ShowEnumeratedTilesWorker(int visibleIndex)
{
	DWORD cookie;
	StartDefer(&cookie);

	DirectUI::Value* childval;
	auto Children = m_UserListSelector->GetChildren(&childval);
	if (Children)
	{
		for (UINT i = 0; i < Children->GetSize(); ++i)
		{
			bool SetVisible = visibleIndex == -1 || visibleIndex == i;

			auto Child = Children->GetItem(i);
			if (Child)
				Child->SetVisible(SetVisible);
		}
	}

	childval->Release();

	if (cookie)
		EndDefer(cookie);
}
