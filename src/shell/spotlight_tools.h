#pragma once
// Native Spotlight provider routing. No process execution, network or persistent state here.
#include <string>
#include <vector>
#include <sstream>
#include <locale>
#include <cwctype>
#include <cmath>
#include <iomanip>
#include <algorithm>
#include <windows.h>

namespace spottools {
enum class Type { Link, Copy, Online, Info, Browser };
struct Action { Type type; std::wstring name, target, detail; };
inline std::wstring Trim(std::wstring s) {
    auto a=s.find_first_not_of(L" \t\r\n"); if(a==s.npos) return {};
    return s.substr(a,s.find_last_not_of(L" \t\r\n")-a+1);
}
inline std::wstring Lower(std::wstring s) { for(auto& c:s)c=towlower(c);return s; }
inline std::string Utf8(const std::wstring& s) {
    if(s.empty())return {};
    int n=WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,s.data(),(int)s.size(),nullptr,0,nullptr,nullptr);
    if(n<=0)return {};
    std::string b(n,0);WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,s.data(),(int)s.size(),b.data(),n,nullptr,nullptr);return b;
}
inline std::wstring Encode(const std::wstring& s) {
    const wchar_t* hex=L"0123456789ABCDEF";std::wstring out;
    for(unsigned char c:Utf8(s)){
        if((c>='a'&&c<='z')||(c>='A'&&c<='Z')||(c>='0'&&c<='9')||c=='-'||c=='_'||c=='.'||c=='~')out+=wchar_t(c);
        else {out+=L'%';out+=hex[c>>4];out+=hex[c&15];}
    }
    return out;
}
inline std::wstring Num(double v) { std::wostringstream o;o.imbue(std::locale::classic());o<<std::setprecision(10)<<v;return o.str(); }
struct Unit { const wchar_t* name; int dim; double factor,offset; };
inline const Unit* FindUnit(std::wstring s) {
    if(s==L"kN")s=L"kn-force";else if(s==L"Nm"||s==L"N*m")s=L"n*m";else if(s==L"nm")s=L"nanometer";else if(s==L"mW")s=L"milliwatt";else if(s==L"MW")s=L"megawatt";else s=Lower(s);
    if(s==L"\u00b0c"||s==L"celsius")s=L"c";if(s==L"\u00b0f"||s==L"fahrenheit")s=L"f";
    static const std::pair<const wchar_t*,const wchar_t*> aliases[]={
        {L"kilometer",L"km"},{L"kilometers",L"km"},{L"kilometre",L"km"},{L"kilometres",L"km"},{L"mile",L"mi"},{L"miles",L"mi"},{L"meter",L"m"},{L"meters",L"m"},{L"metre",L"m"},{L"metres",L"m"},
        {L"centimeter",L"cm"},{L"centimeters",L"cm"},{L"inch",L"in"},{L"inches",L"in"},{L"feet",L"ft"},{L"foot",L"ft"},{L"yards",L"yd"},
        {L"kilograms",L"kg"},{L"kilogram",L"kg"},{L"grams",L"g"},{L"gram",L"g"},{L"pounds",L"lb"},{L"pound",L"lb"},{L"ounces",L"oz"},
        {L"liters",L"l"},{L"litres",L"l"},{L"liter",L"l"},{L"litre",L"l"},{L"gallons",L"gal"},{L"cups",L"cup"},{L"seconds",L"s"},{L"minutes",L"min"},{L"hours",L"h"},{L"days",L"d"},
        {L"kelvin",L"k"},{L"degrees",L"deg"},{L"radians",L"rad"}
    };for(auto& alias:aliases)if(s==alias.first){s=alias.second;break;}
    static const Unit u[]={
        {L"nanometer",1,1e-9,0},{L"um",1,1e-6,0},{L"mm",1,.001,0},{L"cm",1,.01,0},{L"m",1,1,0},{L"km",1,1000,0},{L"in",1,.0254,0},{L"inch",1,.0254,0},{L"ft",1,.3048,0},{L"yd",1,.9144,0},{L"mi",1,1609.344,0},
        {L"mg",2,.000001,0},{L"g",2,.001,0},{L"kg",2,1,0},{L"lb",2,.45359237,0},{L"oz",2,.028349523125,0},
        {L"ml",3,.001,0},{L"l",3,1,0},{L"gal",3,3.785411784,0},{L"cup",3,.2365882365,0},{L"floz",3,.0295735295625,0},
        {L"c",4,1,273.15},{L"f",4,5.0/9,255.3722222222222},{L"k",4,1,0},
        {L"s",5,1,0},{L"min",5,60,0},{L"h",5,3600,0},{L"d",5,86400,0},
        {L"b",6,1,0},{L"kb",6,1000,0},{L"mb",6,1e6,0},{L"gb",6,1e9,0},{L"tb",6,1e12,0},{L"kib",6,1024,0},{L"mib",6,1048576,0},{L"gib",6,1073741824,0},{L"tib",6,1099511627776.0,0},
        {L"m/s",7,1,0},{L"km/h",7,1.0/3.6,0},{L"mph",7,.44704,0},{L"kn",7,1852.0/3600,0},
        {L"pa",8,1,0},{L"kpa",8,1000,0},{L"bar",8,100000,0},{L"psi",8,6894.757293168,0},{L"atm",8,101325,0},
        {L"w",9,1,0},{L"kw",9,1000,0},{L"milliwatt",9,.001,0},{L"megawatt",9,1e6,0},{L"hp",9,745.699871582,0},
        {L"j",10,1,0},{L"kj",10,1000,0},{L"wh",10,3600,0},{L"kwh",10,3600000,0},
        {L"deg",11,1,0},{L"rad",11,180.0/3.14159265358979323846,0},
        {L"n",12,1,0},{L"kn-force",12,1000,0},{L"lbf",12,4.4482216152605,0},
        {L"nm",13,1,0},{L"n*m",13,1,0},{L"lb-ft",13,1.3558179483314,0},
        {L"hz",14,1,0},{L"khz",14,1000,0},{L"mhz",14,1e6,0},{L"ghz",14,1e9,0},
        {L"m2",15,1,0},{L"cm2",15,.0001,0},{L"km2",15,1e6,0},{L"ft2",15,.09290304,0},{L"acre",15,4046.8564224,0},{L"ha",15,10000,0},
        {L"v",16,1,0},{L"mv",16,.001,0},{L"kv",16,1000,0},{L"a",17,1,0},{L"ma",17,.001,0},{L"ohm",18,1,0},{L"kohm",18,1000,0},{L"mohm",18,1e6,0},
        {L"rpm",14,1.0/60,0},{L"m/s2",19,1,0},{L"g0",19,9.80665,0}
    };
    for(const auto& x:u)if(s==x.name)return &x;return nullptr;
}
inline bool Convert(const std::wstring& q,Action& a) {
    std::wistringstream in(q);in.imbue(std::locale::classic());
    double v;std::wstring f,sep,t,extra;
    if(!(in>>v>>f)||!std::isfinite(v))return false;
    if(!(in>>sep)){
        // Only an unambiguous measured quantity may imply a target; do not treat arbitrary numeric filenames as units.
        auto u=Lower(f);
        if(u==L"km"||u==L"kilometers"||u==L"kilometres")t=L"mi";
        else if(u==L"mi"||u==L"miles")t=L"km";
        else if(u==L"kg"||u==L"kilograms")t=L"lb";
        else if(u==L"lb"||u==L"pounds")t=L"kg";
        else if(u==L"\u00b0c"||u==L"celsius"||f==L"C")t=L"F";
        else if(u==L"\u00b0f"||u==L"fahrenheit"||f==L"F")t=L"C";
        else if(u==L"gib")t=L"GB";else if(u==L"mib")t=L"MB";
        else return false;
    }else if(!(in>>t)||(in>>extra)||(Lower(sep)!=L"to"&&Lower(sep)!=L"in"&&sep!=L"="))return false;
    const auto* x=FindUnit(f);const auto* y=FindUnit(t);
    if(!x||!y||x->dim!=y->dim)return false;
    double base=v*x->factor+x->offset;
    if(x->dim==4&&base< -1e-8)return false;
    double z=(base-y->offset)/y->factor;if(!std::isfinite(z))return false;
    std::wstring number=Num(z);
    a={Type::Copy,number+L" "+t,number,L"Unit conversion - Enter to copy"};return true;
}
inline bool Lang(const std::wstring& s){return s.size()==2&&s[0]>=L'a'&&s[0]<=L'z'&&s[1]>=L'a'&&s[1]<=L'z';}
inline bool Parse(const std::wstring& input,std::vector<Action>& out) {
    out.clear();std::wstring q=Trim(input);if(q.empty())return false;
    size_t sp=q.find_first_of(L" \t");std::wstring cmd=Lower(q.substr(0,sp)),arg=sp==q.npos?L"":Trim(q.substr(sp+1));
    auto info=[&](const wchar_t* n){out.push_back({Type::Info,n,L"",L"Type a query to continue"});};
    auto link=[&](std::wstring n,std::wstring u,std::wstring d){out.push_back({Type::Link,n,u,d});};
    auto copy=[&](std::wstring s,std::wstring d){out.push_back({Type::Copy,s,s,d});};
    Action conv{};if(Convert(q,conv)){out.push_back(conv);return true;}
    if(cmd==L"convert"){if(Convert(arg,conv))out.push_back(conv);else info(L"convert 12 km to mi");return true;}
    if(cmd==L"help"||Lower(q)==L"spotlight help"||q==L"?"){
        info(L"web / wiki / youtube / store / maps + query");
        info(L"define word | tr en ar text | tr ar text");
        info(L"12 km to mi | 25 C to F | 1 GiB to MB");
        info(L"upper / lower / count + text");
        return true;
    }
    if(cmd==L"web"){if(arg.empty())info(L"web <query>");else out.push_back({Type::Browser,L"Search Web: "+arg,arg,L"Default browser search"});return true;}
    struct Site{const wchar_t* key,*title,*base,*detail;};
    static const Site sites[]={
        {L"web",L"Search Google",L"https://www.google.com/search?q=",L"Google - open browser"},
        {L"google",L"Search Google",L"https://www.google.com/search?q=",L"Google - open browser"},
        {L"bing",L"Search Bing",L"https://www.bing.com/search?q=",L"Bing - open browser"},
        {L"ddg",L"Search DuckDuckGo",L"https://duckduckgo.com/?q=",L"DuckDuckGo - open browser"},
        {L"wiki",L"Search Wikipedia",L"https://en.wikipedia.org/w/index.php?search=",L"Wikipedia - open browser"},
        {L"youtube",L"Search YouTube",L"https://www.youtube.com/results?search_query=",L"YouTube - open browser"},
        {L"store",L"Search Microsoft Store",L"ms-windows-store://search/?query=",L"Microsoft Store"},
        {L"appstore",L"Search Microsoft Store",L"ms-windows-store://search/?query=",L"Microsoft Store"},
        {L"maps",L"Search Maps",L"https://www.google.com/maps/search/?api=1&query=",L"Google Maps - open browser"}
    };
    for(const auto& x:sites)if(cmd==x.key){if(arg.empty())info((std::wstring(x.key)+L" <query>").c_str());else link(std::wstring(x.title)+L": "+arg,std::wstring(x.base)+Encode(arg),x.detail);return true;}
    if(cmd==L"define"||cmd==L"lookup"){
        if(arg.empty()){info(L"define <English word>");return true;}
        if(Utf8(arg).size()<=100&&arg.find_first_of(L" \t\r\n")==arg.npos)
            out.push_back({Type::Online,L"Look up "+arg,L"https://api.dictionaryapi.dev/api/v2/entries/en/"+Encode(arg),L"Free Dictionary API - Enter to request"});
        link(L"Search definition on web",L"https://www.google.com/search?q="+Encode(L"define "+arg),L"Google - open browser");return true;
    }
    if(cmd==L"tr"||cmd==L"translate"){
        size_t a=arg.find_first_of(L" \t");std::wstring first=Lower(arg.substr(0,a)),rest=a==arg.npos?L"":Trim(arg.substr(a+1));
        size_t b=rest.find_first_of(L" \t");std::wstring second=Lower(rest.substr(0,b)),text=b==rest.npos?L"":Trim(rest.substr(b+1));
        if(!Lang(first)||rest.empty()){info(L"tr en ar hello | tr ar hello");return true;}
        std::wstring from=L"auto",to=first,payload=rest;
        if(Lang(second)&&!text.empty()){from=first;to=second;payload=text;}
        if(from!=L"auto"&&from!=to&&Utf8(payload).size()<=500)
            out.push_back({Type::Online,L"Translate "+from+L" \u2192 "+to,L"https://api.mymemory.translated.net/get?q="+Encode(payload)+L"&langpair="+from+L"%7C"+to,L"MyMemory online - Enter to request"});
        link(L"Translate in browser",L"https://translate.google.com/?sl="+from+L"&tl="+to+L"&text="+Encode(payload)+L"&op=translate",L"Google Translate - open browser");return true;
    }
    if(cmd==L"upper"||cmd==L"lower"||cmd==L"count"){
        if(arg.empty()){info((cmd+L" <text>").c_str());return true;}
        if(cmd==L"count"){size_t chars=0;for(wchar_t c:arg)if(c<0xdc00||c>0xdfff)chars++;std::wistringstream in(arg);std::wstring w;size_t n=0;while(in>>w)++n;copy(std::to_wstring(n)+L" words, "+std::to_wstring(chars)+L" Unicode code points",L"Text count - Enter to copy");}
        else{for(auto& c:arg)c=cmd==L"upper"?towupper(c):towlower(c);copy(arg,L"Text tool - Enter to copy");}return true;
    }
    // Explicit URL only: never launch arbitrary schemes, shell commands, credentials or whitespace.
    auto l=Lower(q);if(l.rfind(L"https://",0)==0||l.rfind(L"http://",0)==0){
        size_t start=l.find(L"://")+3,end=l.find_first_of(L"/?#",start);
        auto host=q.substr(start,end==q.npos?q.npos:end-start);
        if(!host.empty()&&host.find(L'@')==host.npos&&q.find_first_of(L" \t\r\n\\\"")==q.npos)link(L"Open "+q,q,L"Default browser");
        else info(L"Invalid web address");return true;
    }
    return false;
}
// Read JSON string tokens without interpreting returned text as an action or code.
inline bool JsonString(const std::wstring& s,size_t& p,std::wstring& out){
    out.clear();if(p>=s.size()||s[p++]!=L'"')return false;
    while(p<s.size()){
        wchar_t c=s[p++];if(c==L'"')return true;
        if(c<32)return false;
        if(c==L'\\'){
            if(p>=s.size())return false;c=s[p++];
            if(c==L'u'){if(p+4>s.size())return false;unsigned v=0;for(int j=0;j<4;j++){wchar_t h=s[p++];int n=h>=L'0'&&h<=L'9'?h-L'0':h>=L'a'&&h<=L'f'?h-L'a'+10:h>=L'A'&&h<=L'F'?h-L'A'+10:-1;if(n<0)return false;v=v*16+n;}c=(wchar_t)v;}
            else if(c==L'n')c=L'\n';else if(c==L'r')c=L'\r';else if(c==L't')c=L'\t';else if(c==L'b')c=L'\b';else if(c==L'f')c=L'\f';else if(c!=L'"'&&c!=L'\\'&&c!=L'/')return false;
        }
        out+=c;
    }return false;
}
inline std::wstring Field(const std::wstring& s,const wchar_t* key){
    for(size_t p=0;p<s.size();){if(s[p]!=L'"'){p++;continue;}std::wstring token;if(!JsonString(s,p,token))return {};if(token!=key)continue;size_t i=p;while(i<s.size()&&iswspace(s[i]))i++;if(i==s.size()||s[i++]!=L':')continue;while(i<s.size()&&iswspace(s[i]))i++;std::wstring value;if(i<s.size()&&s[i]==L'"'&&JsonString(s,i,value))return value;}
    return {};
}
inline bool Status200(const std::wstring& s){
    const std::wstring key=L"\"responseStatus\"";auto p=s.find(key);if(p==s.npos)return false;p+=key.size();while(p<s.size()&&iswspace(s[p]))p++;if(p==s.size()||s[p++]!=L':')return false;while(p<s.size()&&iswspace(s[p]))p++;if(p<s.size()&&s[p]==L'"')p++;return s.compare(p,3,L"200")==0&&p+3<s.size()&&(s[p+3]==L'"'||s[p+3]==L','||s[p+3]==L'}'||iswspace(s[p+3]));
}
}
