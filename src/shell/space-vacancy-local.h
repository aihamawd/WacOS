#pragma once
#include <windows.h>
#include <dwmapi.h>
#include <string>
namespace spacevacancy {
inline bool KnownInputSurface(HRESULT hr,DWORD cloak,const wchar_t* cls,const wchar_t* path,const wchar_t* windows){
 if(hr!=TYPE_E_ELEMENTNOTFOUND||!(cloak&DWM_CLOAKED_SHELL)||wcscmp(cls,L"Windows.UI.Core.CoreWindow"))return false;
 const std::wstring expected=std::wstring(windows)+L"\\SystemApps\\MicrosoftWindows.Client.CBS_cw5n1h2txyewy\\TextInputHost.exe";
 return _wcsicmp(path,expected.c_str())==0;
}
}
