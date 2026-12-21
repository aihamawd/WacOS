#pragma once
#include <string>
#include <cwctype>
namespace dockmenu {
inline bool SameWindow(unsigned long long selectedHandle,unsigned long selectedPid,unsigned long long currentHandle,unsigned long currentPid){
 return selectedHandle&&selectedPid&&selectedHandle==currentHandle&&selectedPid==currentPid;
}
inline std::wstring NewWindowArgs(std::wstring exe){
 auto slash=exe.find_last_of(L"\\/");if(slash!=std::wstring::npos)exe.erase(0,slash+1);
 for(auto& c:exe)c=(wchar_t)towlower(c);
 if(exe==L"chrome.exe"||exe==L"msedge.exe"||exe==L"brave.exe"||exe==L"vivaldi.exe"||exe==L"thorium.exe")return L"--new-window";
 if(exe==L"firefox.exe"||exe==L"zen.exe")return L"-new-window about:blank";
 if(exe==L"code.exe"||exe==L"code - insiders.exe")return L"--new-window";
 return {};
}
inline std::wstring PrivateWindowArgs(std::wstring exe){
 auto slash=exe.find_last_of(L"\\/");if(slash!=std::wstring::npos)exe.erase(0,slash+1);
 for(auto& c:exe)c=(wchar_t)towlower(c);
 if(exe==L"firefox.exe"||exe==L"zen.exe")return L"-private-window";
 if(exe==L"msedge.exe")return L"--inprivate";
 if(exe==L"chrome.exe"||exe==L"brave.exe"||exe==L"vivaldi.exe"||exe==L"thorium.exe")return L"--incognito";
 return {};
}
}
