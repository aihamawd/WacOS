#pragma once
#include <windows.h>
#include <shlwapi.h>
#include <string>
#include <vector>
namespace PickerParity {
inline bool Matches(const std::wstring& name,const std::wstring& spec){
    if(spec.empty())return true;
    size_t start=0;bool any=false;
    while(start<spec.size()){
        start=spec.find_first_not_of(L";, \t\r\n",start);
        if(start==std::wstring::npos)break;
        size_t end=spec.find_first_of(L";, \t\r\n",start);
        auto pattern=spec.substr(start,end==std::wstring::npos?end:end-start);
        any=true;
        if(pattern==L"*"||pattern==L"*.*"||PathMatchSpecW(name.c_str(),pattern.c_str()))return true;
        if(end==std::wstring::npos)break;
        start=end+1;
    }
    return !any;
}
template<class Entries> std::vector<std::wstring> Chosen(const Entries& entries,int clicked,bool multi,bool folders){
    std::vector<std::wstring> out;
    if(clicked>=0&&(size_t)clicked<entries.size()){
        const auto& e=entries[clicked];
        if(e.dir!=folders)return out;
        if(!multi||!e.sel){out.push_back(e.path);return out;}
    }
    for(const auto& e:entries)if(e.sel&&e.dir==folders){out.push_back(e.path);if(!multi)break;}
    return out;
}
inline bool BlockMinimize(bool picker,WPARAM w){return picker&&(w&0xFFF0)==SC_MINIMIZE;}
}
