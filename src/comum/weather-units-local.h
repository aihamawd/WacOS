#pragma once
#include <cmath>
#include <algorithm>
#include <string>
namespace wxunits {
enum class Temp { Celsius, Fahrenheit };
enum class Wind { Kmh, Mph, Metres, Knots, Beaufort };
inline Temp Temperature(const std::wstring& key,bool imperial){
 return key==L"F"||(key==L"system"&&imperial)?Temp::Fahrenheit:Temp::Celsius;
}
inline Wind Speed(const std::wstring& key,bool imperial){
 if(key==L"mph"||(key==L"system"&&imperial))return Wind::Mph;
 if(key==L"ms")return Wind::Metres;
 if(key==L"kn")return Wind::Knots;
 if(key==L"bft")return Wind::Beaufort;
 return Wind::Kmh;
}
inline double Value(double c,Temp u){return u==Temp::Fahrenheit?c*1.8+32:c;}
inline const wchar_t* Unit(Temp u){return u==Temp::Fahrenheit?L"\u00b0F":L"\u00b0C";}
inline double Value(double kmh,Wind u){
 if(!std::isfinite(kmh))return kmh;
 switch(u){case Wind::Mph:return kmh/1.609344;case Wind::Metres:return kmh/3.6;case Wind::Knots:return kmh/1.852;
 case Wind::Beaufort:{constexpr double cut[]={1,6,12,20,29,39,50,62,75,89,103,118};int b=0;while(b<12&&kmh>=cut[b])++b;return b;}
 default:return kmh;}
}
inline const wchar_t* Unit(Wind u){
 switch(u){case Wind::Mph:return L"mph";case Wind::Metres:return L"m/s";case Wind::Knots:return L"kn";case Wind::Beaufort:return L"Bft";default:return L"km/h";}
}
template<class Id> Id NextRequest(Id& next){
 do{++next;}while(!next||next==static_cast<Id>(-1));return next;
}
template<class Places,class Id> auto FindRequest(Places& places,Id id){
 return !id||id==static_cast<Id>(-1)?places.end():std::find_if(places.begin(),places.end(),[&](const auto& p){return p.loading&&p.request==id;});
}
inline std::wstring Text(double value,const wchar_t* unit){
 if(!std::isfinite(value))return std::wstring(L"\u2014")+unit;
 return std::to_wstring(std::lround(value))+unit;
}
}
