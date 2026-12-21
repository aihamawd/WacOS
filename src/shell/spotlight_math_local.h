#pragma once
#include "spotlight_tools.h"
namespace spotmath{
struct Parser{
 std::wstring s;size_t i=0;bool ok=true,used=false;int depth=0;
 void ws(){while(i<s.size()&&iswspace(s[i]))++i;}
 bool eat(wchar_t c){ws();if(i<s.size()&&s[i]==c){++i;return true;}return false;}
 double expr(){double a=term();for(;;){if(eat(L'+')){used=true;a+=term();}else if(eat(L'-')){used=true;a-=term();}else return a;}}
 double term(){double a=unary();for(;;){if(eat(L'*')||eat(0xd7)||eat(L'x')){used=true;a*=unary();}else if(eat(L'/')||eat(0xf7)){used=true;double b=unary();if(!b)ok=false;else a/=b;}else return a;}}
 double unary(){if(++depth>80){ok=false;--depth;return 0;}double a=0;if(eat(L'+'))a=unary();else if(eat(L'-'))a=-unary();else a=power();--depth;return a;}
 double power(){double a=primary();if(eat(L'%')){used=true;a/=100;}if(eat(L'^')){used=true;a=std::pow(a,unary());}return a;}
 double primary(){ws();if(eat(L'(')){double a=expr();if(!eat(L')'))ok=false;return a;}
 if(i>=s.size()){ok=false;return 0;}
 if((s[i]>=L'a'&&s[i]<=L'z')||s[i]==0x3c0){
 size_t start=i;while(i<s.size()&&((s[i]>=L'a'&&s[i]<=L'z')||s[i]==0x3c0))++i;auto f=s.substr(start,i-start);
 if(f==L"pi"||f==L"\u03c0"){used=true;return 3.14159265358979323846;}if(f==L"e"){used=true;return std::exp(1.0);}
 if(!eat(L'(')){ok=false;return 0;}double a=expr();if(!eat(L')'))ok=false;used=true;
 if(f==L"sqrt")return std::sqrt(a);if(f==L"abs")return std::abs(a);if(f==L"sin")return std::sin(a);if(f==L"cos")return std::cos(a);if(f==L"tan")return std::tan(a);if(f==L"log")return std::log10(a);if(f==L"ln")return std::log(a);if(f==L"exp")return std::exp(a);ok=false;return 0;
 }
 size_t start=i;bool digit=false,dot=false;while(i<s.size()){wchar_t c=s[i];if(c>=L'0'&&c<=L'9'){digit=true;++i;}else if((c==L'.'||c==L',')&&!dot){dot=true;++i;}else break;}if(!digit){ok=false;return 0;}
 if(i<s.size()&&s[i]==L'e'){size_t j=i+1;if(j<s.size()&&(s[j]==L'+'||s[j]==L'-'))++j;size_t d=j;while(j<s.size()&&s[j]>=L'0'&&s[j]<=L'9')++j;if(j>d)i=j;}
 auto n=s.substr(start,i-start);std::replace(n.begin(),n.end(),L',',L'.');std::wistringstream stream(n);stream.imbue(std::locale::classic());double v; if(!(stream>>v))ok=false;return ok?v:0;
 }
};
inline bool Calculate(const std::wstring& input,std::wstring& result){
 if(input.empty()||input.size()>200)return false;Parser p{spottools::Lower(input)};double v=p.expr();p.ws();if(!p.ok||!p.used||p.i!=p.s.size()||!std::isfinite(v))return false;result=spottools::Num(v);return true;
}
}
