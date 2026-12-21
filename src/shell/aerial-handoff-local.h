#pragma once
// Aerial saver frame handoff. No lock-screen replacement or authentication logic.
#include "extensions.h"
#include <cwchar>
namespace aerial_handoff {
inline bool FrozenName(const std::wstring& name){
    if(name.size()!=43||name.compare(0,7,L"Frozen-")||name.compare(39,4,L".jpg"))return false;
    return name.substr(7,32).find_first_not_of(L"0123456789abcdef")==std::wstring::npos;
}
inline bool Same(const std::wstring& a,const std::wstring& b){return _wcsicmp(a.c_str(),b.c_str())==0;}
inline bool MayApply(const std::wstring& selected,const std::wstring& queuedVideo,const std::wstring& current,const std::wstring& before,const std::wstring& target){
    return !selected.empty()&&Same(selected,queuedVideo)&&(Same(current,before)||Same(current,target));
}
inline bool DefaultInputDesktop(){
    HDESK desk=OpenInputDesktop(0,FALSE,DESKTOP_READOBJECTS);if(!desk)return false;
    wchar_t name[128]{};DWORD needed=0;
    bool ok=GetUserObjectInformationW(desk,UOI_NAME,name,sizeof(name),&needed)&&Same(name,L"Default");
    CloseDesktop(desk);return ok;
}
inline std::wstring RegistryDesktop(const wchar_t* key){
    wchar_t b[32768]{};DWORD size=sizeof(b);
    if(RegGetValueW(HKEY_CURRENT_USER,L"Control Panel\\Desktop",key,RRF_RT_REG_SZ,nullptr,b,&size)!=ERROR_SUCCESS)return {};
    return b;
}
inline bool Line(std::ifstream& f,std::wstring& out){
    std::string v;if(!std::getline(f,v))return false;
    if(!v.empty()&&v.back()=='\r')v.pop_back();
    out=wex::Decode(v);return v.empty()||!out.empty();
}
inline void Service(const std::wstring& saver){
    try{
        auto root=wex::Root();if(root.empty())return;
        root=root.parent_path()/L"Aerial";
        DWORD attrs=GetFileAttributesW(root.c_str());
        if(attrs==INVALID_FILE_ATTRIBUTES||(attrs&FILE_ATTRIBUTE_REPARSE_POINT)||!(attrs&FILE_ATTRIBUTE_DIRECTORY))return;
        auto pending=root/L"pending-frame.txt";std::error_code ec;
        if(!wex::PlainFile(pending)||std::filesystem::file_size(pending,ec)>65536||ec)return;
        // Never attempt a desktop transition while Windows is locked.
        if(!DefaultInputDesktop())return;
        auto selection=root/L"selection.txt";
        if(!wex::PlainFile(selection)||std::filesystem::file_size(selection,ec)>65536||ec)return;
        std::wstring name,video,before,selected;
        {std::ifstream f(pending,std::ios::binary);if(!Line(f,name)||!Line(f,video)||!Line(f,before)||!FrozenName(name))return;}
        {std::ifstream f(selection,std::ios::binary);if(!Line(f,selected))return;}
        auto target=root/name;
        if(!wex::PlainFile(target)||std::filesystem::file_size(target,ec)>20*1024*1024||ec)return;
        wchar_t wallpaper[32768]{};
        if(!SystemParametersInfoW(SPI_GETDESKWALLPAPER,32768,wallpaper,0))return;
        if(!Same(RegistryDesktop(L"SCRNSAVE.EXE"),saver)||RegistryDesktop(L"ScreenSaveActive")!=L"1"||
           !MayApply(selected,video,wallpaper,before,target.wstring())){
            // A newer selection or manually chosen wallpaper wins over stale frames.
            DeleteFileW(pending.c_str());return;
        }
        if(SystemParametersInfoW(SPI_SETDESKWALLPAPER,0,const_cast<wchar_t*>(target.c_str()),SPIF_UPDATEINIFILE|SPIF_SENDCHANGE)){
            DeleteFileW(pending.c_str());
            Log(L"aerial: applied queued frame on normal desktop");
        }
    }catch(...){}
}
}
