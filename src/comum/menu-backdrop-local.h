#pragma once
#include <string_view>
namespace menubackdrop {
inline bool Host(std::wstring_view c){return c==L"ShellMenuVidro"||c==L"ShellMenuMac";}
inline bool Exclude(std::wstring_view c){return Host(c)||c==L"MenuTahoePopup"||c==L"MenuTestePopup";}
inline bool Reconstruct(bool requested,std::wstring_view c){return requested&&!Host(c);}
}
