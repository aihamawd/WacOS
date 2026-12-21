#pragma once
#include "../comum/wsm-icon-identity.h"
#include "dock-icon-material-local.h"
// Shared by Dock and Launchpad; all variants are render-only copies.
namespace wsm_icon {
inline bool PhoneArt(const std::wstring& id,UINT& w,UINT& h,std::vector<BYTE>& px){
    if(!Phone(id))return false;
    wchar_t local[32768]{};DWORD n=GetEnvironmentVariableW(L"LOCALAPPDATA",local,32768);
    return n&&n<32768&&ui::LoadPng(std::wstring(local)+L"\\Programs\\WSM\\runtime\\apps\\icons\\system\\com.apple.mobilephone.png",w,h,px);
}
inline bool NamedVariant(std::wstring_view name,const std::wstring& st,UINT& w,UINT& h,std::vector<BYTE>& px){
    if(name.find_first_of(L"\\/:*?\"<>|")!=std::wstring_view::npos)return false;
    if(name.empty()||!liquid::On()||liquid::Golden()||(st!=L"escuro"&&st!=L"tingido"))return false;
    const auto root=shell::dir.substr(0,shell::dir.find_last_of(L'\\'))+L"\\icones\\tahoe-variants\\";
    const auto file=std::wstring(name)+L".png";
    bool dark=ui::IconVariantDark(st);
    if(st==L"tingido"){
        auto accent=shell::Setting(L"destaque",L"azul");
        if(accent.find_first_not_of(L"abcdefghijklmnopqrstuvwxyz")==std::wstring::npos&&
            ui::LoadPng(root+(dark?L"tinted-dark\\":L"tinted-light\\")+accent+L"\\"+file,w,h,px))return true;
    }
    if(!ui::LoadPng(root+L"dark\\"+file,w,h,px))return false;
    if(st==L"escuro")return true;
    auto ac=ui::Accent();dockmaterial::RGB accent{ac.r,ac.g,ac.b};
    auto plate=dark?dockmaterial::mix({.035f,.04f,.05f},accent,.11f):dockmaterial::mix(accent,{.18f,.19f,.21f},.24f);
    auto top=dark?dockmaterial::mix(accent,{1,1,1},.27f):dockmaterial::mix(accent,{1,1,1},.94f);
    for(size_t i=0;i+3<px.size();i+=4){
        float a=px[i+3]/255.f;if(a<=0)continue;
        dockmaterial::RGB c{px[i+2]/(255*a),px[i+1]/(255*a),px[i]/(255*a)};
        float l=dockmaterial::lum(c),ch=std::max({c.r,c.g,c.b})-std::min({c.r,c.g,c.b});
        auto col=dockmaterial::mix(plate,top,std::pow(dockmaterial::clamp((l-.10f)*1.20f+ch*.31f),.84f));
        px[i+2]=(BYTE)std::lround(dockmaterial::clamp(col.r)*a*255);
        px[i+1]=(BYTE)std::lround(dockmaterial::clamp(col.g)*a*255);
        px[i]=(BYTE)std::lround(dockmaterial::clamp(col.b)*a*255);
    }
    return true;
}
inline bool Variant(const std::wstring& id,const std::wstring& st,UINT& w,UINT& h,std::vector<BYTE>& px){
    return NamedVariant(Name(id),st,w,h,px);
}
inline void Style(UINT w,UINT h,std::vector<BYTE>& px,const std::wstring& st){
    if(st==L"padrao")return;
    if(liquid::On()&&!liquid::Golden()&&(st==L"escuro"||st==L"tingido")){
        auto ac=ui::Accent();dockmaterial::Apply(w,h,px,st==L"tingido",st==L"escuro"||ui::IconVariantDark(st),{ac.r,ac.g,ac.b});
    }else ui::StyleIcon(w,h,px,st);
}

inline std::wstring Identity(std::wstring target){
    auto p=target;for(auto& c:p)c=towlower(c);
    if(p.starts_with(L"aumid:"))return p;
    if(p.starts_with(L"wsm.app.")||p.find(L'!')!=std::wstring::npos)return L"aumid:"+p;
    return target;
}
inline std::wstring AppName(const std::wstring& name,const std::wstring& id){
    if(apps::IsWsmApp(id))return std::wstring(Name(id));
    if(id.starts_with(L"aumid:5319275a.51895fa4ea97f_")||name==L"WhatsApp Beta"||name==L"WhatsApp")return L"WhatsApp";
    if(id==L"aumid:microsoft.windowsstore_8wekyb3d8bbwe!app")return L"App Store";
    auto pack=apps::PackIconByName(name,id);
    if(pack.empty())return {};
    auto f=pack.substr(pack.find_last_of(L'\\')+1);
    if(f.ends_with(L".png"))f.resize(f.size()-4);
    return f;
}
inline bool LegacyMatch(const std::wstring& path,ULONGLONG expected,DWORD size){
    HANDLE h=CreateFileW(path.c_str(),GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr);
    if(h==INVALID_HANDLE_VALUE)return false;
    LARGE_INTEGER n{};bool ok=GetFileSizeEx(h,&n)&&n.QuadPart==size;
    ULONGLONG hash=14695981039346656037ULL;BYTE buf[4096];DWORD read=0;
    if(ok)while(ReadFile(h,buf,sizeof(buf),&read,nullptr)&&read)for(DWORD i=0;i<read;i++){hash^=buf[i];hash*=1099511628211ULL;}
    CloseHandle(h);return ok&&hash==expected;
}
inline bool AppVariant(const std::wstring& name,const std::wstring& target,const std::wstring& st,UINT& w,UINT& h,std::vector<BYTE>& px){
    if(st!=L"escuro"&&st!=L"tingido")return false;
    auto id=Identity(target);
    const auto own=apps::CustomIcon(name,id);
    auto variant=AppName(name,id);
    if(!own.empty()){
        if(st==L"escuro"||ui::IconVariantDark(st)){
            auto dark=apps::CustomDarkIcon(name,id);
            if(!dark.empty()&&ui::LoadPng(dark,w,h,px)){
                if(st!=L"escuro")Style(w,h,px,st);
                return true;
            }
        }
        // Same explicit exceptions as Dock, only for the known legacy artwork.
        if(variant==L"WhatsApp"&&LegacyMatch(own,0x74f5efce30e5ccddULL,47936)){}
        else if(variant==L"App Store"&&LegacyMatch(own,0xf97435c69ee0cee5ULL,111191)){}
        else return false;
    }
    return NamedVariant(variant,st,w,h,px);
}
}
