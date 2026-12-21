#pragma once
#include "spotlight_tools.h"
#include <filesystem>
#include <fstream>
#include <unordered_map>
#include <mutex>
#include <map>
#include <atomic>
#include <chrono>
#include <shellapi.h>
#include <shlwapi.h>
#include <shlobj.h>
namespace spotlocal {
namespace fs=std::filesystem;
inline std::wstring Decode(const std::string& b){
 if(b.empty()||b.size()>32*1024*1024)return {};
 int n=MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,b.data(),(int)b.size(),nullptr,0);
 if(n<=0)return {};std::wstring w(n,0);MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,b.data(),(int)b.size(),w.data(),n);
 if(!w.empty()&&w.front()==0xfeff)w.erase(0,1);return w;
}
inline fs::path Roaming(){wchar_t b[32768];DWORD n=GetEnvironmentVariableW(L"APPDATA",b,32768);return n&&n<32768?fs::path(b):fs::path();}
inline std::wstring Read(const fs::path& p,size_t limit){std::error_code ec;auto n=fs::file_size(p,ec);if(ec||n>limit)return {};std::ifstream f(p,std::ios::binary);std::string b((size_t)n,0);if(!f.read(b.data(),(std::streamsize)n))return {};return Decode(b);}
inline bool Guid(const std::wstring& s){if(s.size()!=36)return false;for(size_t i=0;i<s.size();i++)if(i==8||i==13||i==18||i==23){if(s[i]!=L'-')return false;}else if(!iswxdigit(s[i]))return false;return true;}
inline bool Boolean(const std::wstring& s,const wchar_t* key,bool def){auto p=s.find(L"\""+std::wstring(key)+L"\"");if(p==s.npos)return def;p=s.find(L':',p);if(p==s.npos)return def;do{++p;}while(p<s.size()&&iswspace(s[p]));return s.compare(p,4,L"true")==0;}
struct Game{std::wstring name,id;};
inline std::vector<Game> ParseGames(const std::wstring& json){
 std::vector<Game> out;size_t start=0;int depth=0;
 for(size_t i=0;i<json.size();){wchar_t c=json[i];if(c==L'"'){std::wstring skip;if(!spottools::JsonString(json,i,skip))break;continue;}
 if(c==L'{'){if(depth++==0)start=i;}
 if(c==L'}'&&depth>0&&--depth==0){auto item=json.substr(start,i-start+1);auto id=spottools::Field(item,L"Id"),name=spottools::Field(item,L"Name");
 if(Guid(id)&&!name.empty()&&name.size()<300&&Boolean(item,L"IsInstalled",false)&&!Boolean(item,L"Hidden",true))out.push_back({name,id});}
 ++i;if(out.size()>=10000)break;}
 return out;
}
inline std::mutex mu;
inline std::vector<Game> games;
inline std::unordered_map<std::wstring,std::wstring> definitions;
inline std::atomic<bool> catalogBusy{false};
inline ULONGLONG lastLoad=0;
inline std::map<fs::path,fs::file_time_type> stamps;
inline void LoadCatalog(){
 auto root=Roaming();if(root.empty())return;
 auto catalog=root/L"Playnite/ExtensionsData/FlowLauncherExporter/library.json";
 std::map<fs::path,fs::file_time_type> current;std::error_code se;
 auto add=[&](const fs::path& p){auto t=fs::last_write_time(p,se);if(!se)current[p]=t;se.clear();};add(catalog);
 for(fs::directory_iterator it(root/L"Shell/spotlight-dictionaries",fs::directory_options::skip_permission_denied,se),end;!se&&it!=end;it.increment(se))if(it->path().extension()==L".tsv")add(it->path());
 {std::lock_guard<std::mutex> l(mu);if(current==stamps&&lastLoad){lastLoad=GetTickCount64();return;}}
 auto g=ParseGames(Read(catalog,8*1024*1024));
 std::unordered_map<std::wstring,std::wstring> d;
 std::error_code ec;auto dir=root/L"Shell/spotlight-dictionaries";
 for(fs::directory_iterator it(dir,fs::directory_options::skip_permission_denied,ec),end;!ec&&it!=end;it.increment(ec)){
 if(it->path().extension()!=L".tsv")continue;auto s=Read(it->path(),24*1024*1024);
 size_t p=0;while(p<s.size()){size_t e=s.find(L'\n',p);if(e==s.npos)e=s.size();size_t t=s.find(L'\t',p);if(t<e&&t>p){auto k=spottools::Lower(s.substr(p,t-p));auto v=spottools::Trim(s.substr(t+1,e-t-1));if(k.size()<100&&!v.empty()&&v.size()<4000&&d.size()<300000){auto f=d.find(k);if(f==d.end())d.emplace(k,std::move(v));else if(f->second.size()+v.size()<4000)f->second+=L" | "+v;}}p=e+1;}
 }
 std::lock_guard<std::mutex> l(mu);games.swap(g);definitions.swap(d);stamps.swap(current);lastLoad=GetTickCount64();
}
inline std::wstring Definition(const std::wstring& q){std::lock_guard<std::mutex> l(mu);auto i=definitions.find(spottools::Lower(spottools::Trim(q)));return i==definitions.end()?L"":i->second;}
inline std::vector<Game> Games(){std::lock_guard<std::mutex> l(mu);return games;}
inline bool Due(){std::lock_guard<std::mutex> l(mu);return !lastLoad||GetTickCount64()-lastLoad>60000;}
inline std::wstring Acronym(const std::wstring& n){std::wistringstream in(n);std::wstring w,r;while(in>>w)if(!w.empty())r+=towlower(w[0]);return r;}
inline bool SingleWord(const std::wstring& q){if(q.size()<3||q.size()>40)return false;for(auto c:q)if(!((c>=L'a'&&c<=L'z')||(c>=L'A'&&c<=L'Z')))return false;return true;}
inline std::wstring Quote(const std::wstring& s){std::wstring out=L"\"";size_t slash=0;for(auto c:s){if(c==L'\\'){slash++;continue;}if(c==L'"')out.append(slash*2+1,L'\\');else out.append(slash,L'\\');slash=0;out+=c;}out.append(slash*2,L'\\');return out+L"\"";}
inline bool BrowserSearch(const std::wstring& q){
 wchar_t exe[32768];DWORD n=32768;
 if(FAILED(AssocQueryStringW(ASSOCF_IS_PROTOCOL,ASSOCSTR_EXECUTABLE,L"https",nullptr,exe,&n)))return false;
 auto name=spottools::Lower(fs::path(exe).filename().wstring());
 if(name==L"zen.exe"||name==L"firefox.exe"||name==L"waterfox.exe"||name==L"librewolf.exe"){
 auto args=L"-search "+Quote(q);return (INT_PTR)ShellExecuteW(nullptr,L"open",exe,args.c_str(),nullptr,SW_SHOWNORMAL)>32;
 }
 return false;
}
inline std::wstring Language(std::wstring s){s=spottools::Lower(spottools::Trim(s));if(s==L"arabic")return L"ar";if(s==L"english")return L"en";if(s==L"french")return L"fr";if(s==L"german")return L"de";if(s==L"spanish")return L"es";if(s==L"italian")return L"it";if(s==L"japanese")return L"ja";return {};}
inline std::wstring LocalTranslation(const std::wstring& q){
 auto lower=spottools::Lower(q);auto at=lower.rfind(L" in ");if(at==lower.npos)return {};
 auto lang=Language(lower.substr(at+4));auto source=spottools::Trim(q.substr(0,at));auto def=Definition(source);
 std::wstring marker=lang==L"ar"?L"Arabic: ":lang==L"en"?L"English: ":L"";
 if(marker.empty())return {};auto pos=def.find(marker);if(pos==def.npos)return {};pos+=marker.size();auto end=def.find(L" | ",pos);return def.substr(pos,end==def.npos?def.npos:end-pos);
}
inline std::wstring NaturalTranslation(const std::wstring& q){auto low=spottools::Lower(q);auto p=low.rfind(L" in ");if(p==low.npos)return {};auto to=Language(low.substr(p+4));auto text=spottools::Trim(q.substr(0,p));if(to.empty()||text.empty())return {};std::wstring from=L"auto";for(auto c:text)if(c>=0x600&&c<=0x6ff){from=L"ar";break;}if(from==L"auto"){
 std::wistringstream words(spottools::Lower(text));std::wstring word;int all=0,known=0;
 while(words>>word){while(!word.empty()&&!iswalnum(word.back()))word.pop_back();if(word.empty())continue;++all;
 if(!Definition(word).empty()||word==L"i"||word==L"am"||word==L"the"||word==L"is"||word==L"a"||word==L"my"||word==L"you"||word==L"to"||word==L"of")++known;}
 if(all&&known*4>=all*3)from=L"en";
 }if(from==to||from==L"auto")return L"tr "+to+L" "+text;return L"tr "+from+L" "+to+L" "+text;}
}
