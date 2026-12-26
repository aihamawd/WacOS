#pragma once
// WEX1 + WEXSTATE1/2/3: declarative, same-user extensions. No DLLs, scripts, commands or URLs.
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
struct Item { std::wstring status,time,title,meta; };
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
            if(out.size()>=32)break;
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
inline bool SameDefinition(const Def& a,const Def& b){
    return a.id==b.id&&a.name==b.name&&a.kind==b.kind&&a.sizes==b.sizes&&
        a.title==b.title&&a.value==b.value&&a.detail==b.detail&&a.action==b.action&&a.file==b.file;
}
inline std::vector<Def> WidgetCatalog(){
    auto defs=Read();
    defs.erase(std::remove_if(defs.begin(),defs.end(),[](const Def& d){return d.kind!=L"widget"&&d.kind!=L"both";}),defs.end());
    return defs;
}
inline std::vector<Def>& MutableCatalog(){static auto defs=[](){auto v=Read();v.reserve(32);return v;}();return defs;}
inline const std::vector<Def>& Catalog(){return MutableCatalog();}
inline bool RefreshCatalog(){
    auto& defs=MutableCatalog();bool changed=false;
    for(auto& d:Read()){
        if(defs.size()>=32)break;
        if(std::none_of(defs.begin(),defs.end(),[&](const Def& old){return old.id==d.id;})){
            defs.push_back(std::move(d));changed=true;
        }
    }
    return changed;
}
inline const Def* Find(const std::wstring& id){for(auto& d:Catalog())if(d.id==id)return &d;return nullptr;}
struct State{
    std::wstring value,detail;
    bool active=false,live=false;
    int progress=-1;
    // WEXSTATE3 rich declarative fields (optional)
    std::wstring tmpl,title,subtitle,badge,body,accent,art,variant;
    bool playing=false,offline=false;
    std::vector<Item> items;
    uint64_t rev=0;
};
inline State ReadState(const Def& d){
    State s{d.value,d.detail,false,false};
    try{
        auto p=d.file;p.replace_extension(L".state");std::error_code ec;
        if(!PlainFile(p)||fs::file_size(p,ec)>32768||ec)return s;
        auto mtime=fs::last_write_time(p,ec);
        auto fsz=fs::file_size(p,ec);
        uint64_t rev=(uint64_t)mtime.time_since_epoch().count() ^ ((uint64_t)fsz<<16);
        auto age=fs::file_time_type::clock::now()-mtime;
        std::ifstream f(p,std::ios::binary);std::string line;
        if(!std::getline(f,line))return s;if(!line.empty()&&line.back()=='\r')line.pop_back();
        if(line=="WEXSTATE3"){
            State r{}; r.live=true; r.rev=rev;
            // WEXSTATE3 allows cached snapshots even if provider hasn't refreshed in >180s (marked offline=true)
            if(ec||age>std::chrono::seconds(300)||age< -std::chrono::seconds(60)) r.offline=true;
            while(std::getline(f,line)){
                if(!line.empty()&&line.back()=='\r')line.pop_back();
                if(line.empty())continue;
                size_t eq=line.find('=');
                if(eq==std::string::npos||eq==0)continue;
                std::string k=line.substr(0,eq), val=line.substr(eq+1);
                if(k=="item"){
                    if(r.items.size()>=12)continue;
                    auto cols=Fields(val);
                    Item it{};
                    if(cols.size()>=1)it.status=cols[0].substr(0,24);
                    if(cols.size()>=2)it.time=cols[1].substr(0,32);
                    if(cols.size()>=3)it.title=cols[2].substr(0,96);
                    if(cols.size()>=4)it.meta=cols[3].substr(0,64);
                    r.items.push_back(std::move(it));
                    continue;
                }
                std::wstring wv=Decode(val);
                if(k=="template")r.tmpl=wv.substr(0,24);
                else if(k=="variant")r.variant=wv.substr(0,32);
                else if(k=="title")r.title=wv.substr(0,96);
                else if(k=="subtitle")r.subtitle=wv.substr(0,96);
                else if(k=="badge")r.badge=wv.substr(0,32);
                else if(k=="body")r.body=wv.substr(0,360);
                else if(k=="value")r.value=wv.substr(0,64);
                else if(k=="detail")r.detail=wv.substr(0,128);
                else if(k=="accent")r.accent=wv.substr(0,16);
                else if(k=="art")r.art=wv.substr(0,260);
                else if(k=="active")r.active=(wv==L"1"||wv==L"true");
                else if(k=="playing")r.playing=(wv==L"1"||wv==L"true");
                else if(k=="offline")r.offline=r.offline||(wv==L"1"||wv==L"true");
                else if(k=="progress"&&!wv.empty()&&wv.size()<=3&&wv.find_first_not_of(L"0123456789")==std::wstring::npos){
                    int pr=std::stoi(wv);if(pr>=0&&pr<=100)r.progress=pr;
                }
            }
            if(r.title.empty())r.title=d.title;
            return r;
        }
        if(ec||age>std::chrono::seconds(180)||age< -std::chrono::seconds(30))return {L"--",L"Provider offline",false,false};
        bool v2=line=="WEXSTATE2";if((!v2&&line!="WEXSTATE1")||!std::getline(f,line))return s;
        auto v=Fields(line);
        if(v.size()==(v2?4:3)&&v[0].size()<=32&&v[1].size()<=96&&(v[2]==L"0"||v[2]==L"1")){
            int progress=-1;
            if(v2){if(v[3].empty()||v[3].size()>3||v[3].find_first_not_of(L"0123456789")!=std::wstring::npos)return s;
                progress=std::stoi(v[3]);if(progress>100)return s;}
            State out{v[0],v[1],v[2]==L"1",true,progress};
            out.rev=rev;
            return out;
        }
    }catch(...){}
    return s;
}
inline State Current(const Def& d){
    struct Entry{ULONGLONG at=0;State state;};
    static std::map<std::wstring,Entry> cache;
    auto& entry=cache[d.id];auto now=GetTickCount64();
    if(!entry.at||now-entry.at>=1000){entry.state=ReadState(d);entry.at=now;}
    return entry.state;
}
inline bool InvokeToken(const Def& d,const std::wstring& tok){
    if(!Token(tok)||tok==L"none"||!PlainFile(d.file))return false;
    auto p=d.file;p.replace_extension(L".action");
    HANDLE h=CreateFileW(p.c_str(),GENERIC_WRITE,0,nullptr,CREATE_ALWAYS,FILE_ATTRIBUTE_NORMAL,nullptr);
    if(h==INVALID_HANDLE_VALUE)return false;
    std::string a;for(auto c:tok)a.push_back(static_cast<char>(c));a+="\n";DWORD n=0;
    bool ok=WriteFile(h,a.data(),(DWORD)a.size(),&n,nullptr)&&n==a.size();CloseHandle(h);
    if(!ok)DeleteFileW(p.c_str());return ok;
}
inline bool Invoke(const Def& d){ return InvokeToken(d,d.action); }
}
