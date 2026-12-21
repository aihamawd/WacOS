#pragma once
#include <string>
#include <sstream>
#include <cwctype>
namespace spotact {
inline int Duration(std::wstring s){
 for(auto& c:s)c=towlower(c);
 std::wistringstream in(s);long long total=0;int n=0;std::wstring unit;bool any=false;
 while(in>>n){if(n<=0||n>86400)return 0;if(!(in>>unit)){if(any)return 0;unit=L"m";in.clear();}
 int factor=unit==L"s"||unit==L"sec"||unit==L"second"||unit==L"seconds"?1:unit==L"m"||unit==L"min"||unit==L"minute"||unit==L"minutes"?60:unit==L"h"||unit==L"hr"||unit==L"hour"||unit==L"hours"?3600:0;
 if(!factor)return 0;total+=1LL*n*factor;if(total>86400)return 0;any=true;}
 if(!in.eof()||!any)return 0;return (int)total;
}
inline bool QuickKey(const std::wstring& s){if(s.empty()||s.size()>5)return false;for(auto c:s)if(!((c>=L'a'&&c<=L'z')||(c>=L'A'&&c<=L'Z')||(c>=L'0'&&c<=L'9')))return false;return true;}
inline std::wstring DurationText(int seconds){int h=seconds/3600,m=(seconds%3600)/60,s=seconds%60;std::wstring r;if(h)r+=std::to_wstring(h)+L"h ";if(m)r+=std::to_wstring(m)+L"m ";if(s||r.empty())r+=std::to_wstring(s)+L"s";while(!r.empty()&&r.back()==L' ')r.pop_back();return r;}
}
