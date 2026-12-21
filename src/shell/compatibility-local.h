#pragma once
#include <string_view>
namespace compatibility {
inline bool BrowserFlag(std::wstring_view name){
 for(auto n:{L"chrome.exe",L"msedge.exe",L"brave.exe",L"vivaldi.exe",L"opera.exe",L"arc.exe",L"thorium.exe"})if(name==n)return true;
 return false;
}
inline bool NativeChrome(std::wstring_view name){return name==L"adobe premiere pro.exe"||name==L"vlc.exe";}
}
