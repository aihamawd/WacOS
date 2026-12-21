#pragma once
#include <string_view>
namespace iconappearance {
inline constexpr bool Glass(std::wstring_view style){return style==L"transparente"||style==L"tingido";}
inline constexpr const wchar_t* Key(std::wstring_view style){return style==L"tingido"?L"estilo_tingido_modo":L"estilo_transparente_modo";}
inline constexpr bool Dark(bool tahoe,std::wstring_view style,std::wstring_view mode,bool systemDark){
    if(!tahoe||!Glass(style))return systemDark;
    if(mode==L"light")return false;
    if(mode==L"dark")return true;
    return systemDark;
}
inline constexpr const wchar_t* Mode(int index){return index==0?L"light":index==1?L"dark":L"auto";}
inline constexpr int Index(std::wstring_view mode){return mode==L"light"?0:mode==L"dark"?1:2;}
}
