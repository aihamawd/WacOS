#pragma once
// WSM owns this per-user policy. WacOS is a read-only consumer.
// Single DWORD gives both applications an atomic, versioned policy snapshot.
#include <windows.h>
#include <string_view>
namespace wsm_integration {
inline constexpr wchar_t key[]=L"Software\\WSM\\Integration";
inline constexpr wchar_t value[]=L"PolicyV1";
enum class Mode: DWORD { Automatic=0, Windows=1, WacOS=2 };
struct Policy {
    Mode mode=Mode::Automatic;
    bool menu=true, dock=true;
};
inline constexpr DWORD encode(Policy p) { return 0x100u | static_cast<DWORD>(p.mode) | (p.menu?4u:0u) | (p.dock?8u:0u); }
inline constexpr Policy decode(DWORD n) {
    if ((n & ~0xFu)!=0x100u || (n&3u)>2u) return {};
    return {static_cast<Mode>(n&3u),bool(n&4u),bool(n&8u)};
}
inline Policy read() {
    DWORD n=0,size=sizeof(n);
    if(RegGetValueW(HKEY_CURRENT_USER,key,value,RRF_RT_REG_DWORD,nullptr,&n,&size)!=ERROR_SUCCESS) return {};
    return decode(n);
}
inline bool write(Policy p) {
    DWORD n=encode(p);
    return RegSetKeyValueW(HKEY_CURRENT_USER,key,value,REG_DWORD,&n,sizeof(n))==ERROR_SUCCESS;
}
inline bool active(Policy p,bool shell) { return p.mode!=Mode::Windows && shell; }
inline bool shell_present() {
    HWND h=FindWindowW(L"ShellBarraDeMenus",nullptr);
    return h && IsWindow(h);
}
inline const char* mode_name(Mode m) { return m==Mode::Windows?"windows":m==Mode::WacOS?"wacos":"auto"; }
inline bool update(Policy& p,std::string_view cmd) {
    if(cmd=="mode:auto") p.mode=Mode::Automatic;
    else if(cmd=="mode:windows") p.mode=Mode::Windows;
    else if(cmd=="mode:wacos") p.mode=Mode::WacOS;
    else if(cmd=="menu:on") p.menu=true;
    else if(cmd=="menu:off") p.menu=false;
    else if(cmd=="dock:on") p.dock=true;
    else if(cmd=="dock:off") p.dock=false;
    else return false;
    return true;
}
}
