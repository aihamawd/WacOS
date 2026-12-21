#pragma once
// WEX1: declarative, same-user extensions. No DLLs, scripts, commands or URLs.
#include <filesystem>
#include <fstream>
#include <sstream>
#include <chrono>
#include <vector>
#include <string>
#include <algorithm>
#include <map>
namespace wex {
namespace fs=std::filesystem;
struct Def { std::wstring id,name,kind,sizes,title,value,detail,action; fs::path file; };
inline fs::path Root(){
    wchar_t p[32768]; DWORD n=GetEnvironmentVariableW(L"APPDATA",p,32768);
    return n&&n<32768?fs::path(p)/L"Shell"/L"extensions":fs::path();
}
inline bool Token(const std::wstring& s){
    if(s.empty()||s.size()>40)return false;
    for(auto c:s)if(!((c>=L'a'&&c<=L'z')||(c>=L'0'&&c<=L'9')||c==L'_'||c==L'-'))return false;
    return true;
}
inline bool PlainFile(const fs::path& p){
    DWORD a=GetFileAttributesW(p.c_str());
    return a!=INVALID_FILE_ATTRIBUTES&&!(a&(FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT));
}
inline std::wstring Decode(const std::string& s){
    if(s.empty())return {};
    int n=MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,s.data(),(int)s.size(),nullptr,0);
    if(n<=0)return {};
    std::wstring w(n,L'\0');MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,s.data(),(int)s.size(),w.data(),n);
    for(auto c:w)if(c<32||c==127)return {};
    return w;
}
inline std::vector<std::wstring> Fields(std::string line){
    if(!line.empty()&&line.back()=='\r')line.pop_back();
    std::vector<std::wstring> v;std::stringstream ss(line);std::string x;
    while(std::getline(ss,x,'\t'))v.push_back(Decode(x));
    return v;
}
inline std::vector<Def> Read(){
    std::vector<Def> out;
    try{
        auto root=Root();if(root.empty())return out;
        DWORD attr=GetFileAttributesW(root.c_str());
        if(attr==INVALID_FILE_ATTRIBUTES||!(attr&FILE_ATTRIBUTE_DIRECTORY)||(attr&FILE_ATTRIBUTE_REPARSE_POINT))return out;
        std::error_code ec;std::vector<fs::path> files;int scanned=0;
        for(auto& e:fs::directory_iterator(root,ec)){
            if(++scanned>256)break;
            if(e.path().extension()==L".wex"&&PlainFile(e.path()))files.push_back(e.path());
        }
        std::sort(files.begin(),files.end());
        for(auto& p:files){
            if(out.size()>=16)break;
            if(fs::file_size(p,ec)>8192||ec)continue;
            auto stem=p.stem().wstring();if(!Token(stem))continue;
            std::ifstream f(p,std::ios::binary);std::string line;
            if(!std::getline(f,line))continue;if(!line.empty()&&line.back()=='\r')line.pop_back();
            if(line!="WEX1"||!std::getline(f,line))continue;
            auto v=Fields(line);
            if(v.size()!=8||v[0]!=L"extension"||(v[1]!=L"widget"&&v[1]!=L"control"&&v[1]!=L"both")||v[2].empty()||v[2].size()>48||v[4].size()>48||v[5].size()>32||v[6].size()>96)continue;
            if(v[3].empty()||v[3].size()>3||v[3].find_first_not_of(L"pmg")!=std::wstring::npos)continue;
            if(v[7]!=L"none"&&!Token(v[7]))continue;
            if(v[1]!=L"widget"&&v[7]==L"none")continue;
            out.push_back({L"ext_"+stem,v[2],v[1],v[3],v[4],v[5],v[6],v[7],p});
        }
    }catch(...){}
    return out;
}
// Widget definitions are freshly read independently from the startup control catalogue.
inline bool SameDefinition(const Def& a,const Def& b){
    return a.id==b.id&&a.name==b.name&&a.kind==b.kind&&a.sizes==b.sizes&&
        a.title==b.title&&a.value==b.value&&a.detail==b.detail&&a.action==b.action&&a.file==b.file;
}
inline std::vector<Def> WidgetCatalog(){
    auto defs=Read();
    defs.erase(std::remove_if(defs.begin(),defs.end(),[](const Def& d){return d.kind!=L"widget"&&d.kind!=L"both";}),defs.end());
    return defs;
}
inline std::vector<Def>& MutableCatalog(){static auto defs=[](){auto v=Read();v.reserve(16);return v;}();return defs;}
inline const std::vector<Def>& Catalog(){return MutableCatalog();}
inline bool RefreshCatalog(){
    auto& defs=MutableCatalog();bool changed=false;
    for(auto& d:Read()){
        if(defs.size()>=16)break;
        if(std::none_of(defs.begin(),defs.end(),[&](const Def& old){return old.id==d.id;})){
            defs.push_back(std::move(d));changed=true;
        }
    }
    return changed;
}
inline const Def* Find(const std::wstring& id){for(auto& d:Catalog())if(d.id==id)return &d;return nullptr;}
struct State{std::wstring value,detail;bool active=false,live=false;int progress=-1;};
inline State ReadState(const Def& d){
    State s{d.value,d.detail,false,false};
    try{
        auto p=d.file;p.replace_extension(L".state");std::error_code ec;
        if(!PlainFile(p)||fs::file_size(p,ec)>4096||ec)return s;
        auto age=fs::file_time_type::clock::now()-fs::last_write_time(p,ec);
        if(ec||age>std::chrono::seconds(180)||age< -std::chrono::seconds(30))return {L"--",L"Provider offline",false,false};
        std::ifstream f(p,std::ios::binary);std::string line;
        if(!std::getline(f,line))return s;if(!line.empty()&&line.back()=='\r')line.pop_back();
        bool v2=line=="WEXSTATE2";if((!v2&&line!="WEXSTATE1")||!std::getline(f,line))return s;
        auto v=Fields(line);
        if(v.size()==(v2?4:3)&&v[0].size()<=32&&v[1].size()<=96&&(v[2]==L"0"||v[2]==L"1")){
            int progress=-1;
            if(v2){if(v[3].empty()||v[3].size()>3||v[3].find_first_not_of(L"0123456789")!=std::wstring::npos)return s;
                progress=std::stoi(v[3]);if(progress>100)return s;}
            return {v[0],v[1],v[2]==L"1",true,progress};
        }
    }catch(...){}
    return s;
}
inline State Current(const Def& d){
    // Rendering can run at compositor frame rate. Read at most once a second per extension.
    struct Entry{ULONGLONG at=0;State state;};
    static std::map<std::wstring,Entry> cache;
    auto& entry=cache[d.id];auto now=GetTickCount64();
    if(!entry.at||now-entry.at>=1000){entry.state=ReadState(d);entry.at=now;}
    return entry.state;
}
inline bool Invoke(const Def& d){
    if(!Token(d.action)||d.action==L"none"||!PlainFile(d.file))return false;
    auto p=d.file;p.replace_extension(L".action");
    HANDLE h=CreateFileW(p.c_str(),GENERIC_WRITE,0,nullptr,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,nullptr);
    if(h==INVALID_HANDLE_VALUE)return false;
    std::string a;for(auto c:d.action)a.push_back(static_cast<char>(c));a+="\n";DWORD n=0;
    bool ok=WriteFile(h,a.data(),(DWORD)a.size(),&n,nullptr)&&n==a.size();CloseHandle(h);
    if(!ok)DeleteFileW(p.c_str());return ok;
}
}
