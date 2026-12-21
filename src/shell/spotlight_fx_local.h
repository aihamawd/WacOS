#pragma once
#include "spotlight_local.h"
#include <winhttp.h>
namespace spotfx {
struct Request{double amount;std::wstring from,to;};
inline bool Currency(std::wstring s){static const std::wstring list=L" USD EUR EGP GBP SAR AED JPY CNY CAD AUD CHF INR KWD QAR OMR BHD JOD TRY RUB SEK NOK DKK ZAR NZD SGD HKD KRW PLN CZK MAD TND DZD IQD ILS BRL MXN ";for(auto& c:s)c=towupper(c);return s.size()==3&&list.find(L" "+s+L" ")!=list.npos;}
inline std::wstring Code(std::wstring s){s=spottools::Lower(s);if(s==L"dollar"||s==L"dollars"||s==L"$")return L"USD";if(s==L"euro"||s==L"euros"||s==L"\u20ac")return L"EUR";if(s==L"\u00a3")return L"GBP";for(auto& c:s)c=towupper(c);return s;}
inline bool Parse(std::wstring q,Request& r){
 q=spottools::Trim(q);std::wstring prefix;
 if(!q.empty()&&(q[0]==L'$'||q[0]==L'\u20ac'||q[0]==L'\u00a3')){prefix=Code(q.substr(0,1));q.erase(0,1);}
 std::wistringstream in(q);in.imbue(std::locale::classic());std::wstring sep,extra;
 if(!(in>>r.amount)||!std::isfinite(r.amount))return false;
 if(prefix.empty()){if(!(in>>r.from))return false;r.from=Code(r.from);}else r.from=prefix;
 if(!Currency(r.from))return false;
 if(!(in>>sep)){if(r.from==L"EGP")return false;r.to=L"EGP";return true;}
 sep=spottools::Lower(sep);if(sep!=L"to"&&sep!=L"in"&&sep!=L"=")return false;
 if(!(in>>r.to)||(in>>extra))return false;r.to=Code(r.to);return Currency(r.to);
}
inline std::mutex mu;inline std::wstring data;inline ULONGLONG fetched=0;inline std::atomic<bool> busy{false};inline std::atomic<ULONGLONG> attempted{0};
inline double Number(const std::wstring& s,const std::wstring& key){
 auto token=L"\""+key+L"\"";size_t p=0;while((p=s.find(token,p))!=s.npos){p+=token.size();auto i=p;while(i<s.size()&&iswspace(s[i]))++i;if(i>=s.size()||s[i]!=L':')continue;
 std::wistringstream in(s.substr(i+1));in.imbue(std::locale::classic());double n=0;if(in>>n&&std::isfinite(n)&&n>0)return n;}return 0;
}
inline bool Fresh(const std::wstring& s){auto until=Number(s,L"time_next_update_unix");return until>double(std::time(nullptr))&&spottools::Field(s,L"result")==L"success";}
inline bool LoadCached(){
 try{auto saved=spotlocal::Read(spotlocal::Roaming()/L"Shell/spotlight-fx.json",65536);if(!Fresh(saved))return false;std::lock_guard<std::mutex> l(mu);data=std::move(saved);fetched=GetTickCount64();return true;}catch(...){return false;}
}
inline void Load(){
 attempted=GetTickCount64();
 try{
 auto path=spotlocal::Roaming()/L"Shell/spotlight-fx.json";auto saved=spotlocal::Read(path,65536);
 if(Fresh(saved)){std::lock_guard<std::mutex> l(mu);data=std::move(saved);fetched=GetTickCount64();busy=false;return;}
 HINTERNET ses=WinHttpOpen(L"WacOSSpotlight/1.0",WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,WINHTTP_NO_PROXY_NAME,WINHTTP_NO_PROXY_BYPASS,0);
 if(ses){WinHttpSetTimeouts(ses,2500,2500,3500,3500);auto con=WinHttpConnect(ses,L"open.er-api.com",443,0);auto req=con?WinHttpOpenRequest(con,L"GET",L"/v6/latest/USD",nullptr,WINHTTP_NO_REFERER,WINHTTP_DEFAULT_ACCEPT_TYPES,WINHTTP_FLAG_SECURE):nullptr;
 DWORD policy=WINHTTP_OPTION_REDIRECT_POLICY_NEVER;std::string body;
 if(req&&WinHttpSetOption(req,WINHTTP_OPTION_REDIRECT_POLICY,&policy,sizeof(policy))&&WinHttpSendRequest(req,WINHTTP_NO_ADDITIONAL_HEADERS,0,WINHTTP_NO_REQUEST_DATA,0,0,0)&&WinHttpReceiveResponse(req,nullptr)){
 DWORD status=0,n=sizeof(status);if(WinHttpQueryHeaders(req,WINHTTP_QUERY_STATUS_CODE|WINHTTP_QUERY_FLAG_NUMBER,WINHTTP_HEADER_NAME_BY_INDEX,&status,&n,WINHTTP_NO_HEADER_INDEX)&&status==200){char b[4096];DWORD got=0;bool complete=false;while(body.size()<65536&&WinHttpReadData(req,b,sizeof(b),&got)){if(!got){complete=true;break;}body.append(b,got);}if(!complete||body.size()>65536)body.clear();}
 }
 if(req)WinHttpCloseHandle(req);if(con)WinHttpCloseHandle(con);WinHttpCloseHandle(ses);
 auto w=spotlocal::Decode(body);if(Fresh(w)){std::lock_guard<std::mutex> l(mu);data=std::move(w);fetched=GetTickCount64();std::ofstream out(path,std::ios::binary|std::ios::trunc);out.write(body.data(),body.size());}
 }
 }catch(...){}busy=false;
}
inline bool Needs(){std::lock_guard<std::mutex> l(mu);return !Fresh(data)&&(!attempted||GetTickCount64()-attempted.load()>3600000);}
inline bool Result(const Request& r,std::wstring& n,std::wstring& detail){std::lock_guard<std::mutex> l(mu);if(!Fresh(data))return false;auto a=Number(data,r.from),b=Number(data,r.to);if(!a||!b)return false;auto value=r.amount*b/a;if(!std::isfinite(value))return false;n=spottools::Num(value)+L" "+r.to;detail=L"Daily rates by ExchangeRate-API | "+spottools::Field(data,L"time_last_update_utc");return true;}
}
