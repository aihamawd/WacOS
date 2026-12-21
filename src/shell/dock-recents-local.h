#pragma once
#include <algorithm>
#include <string>
#include <vector>
namespace dockrecent {
struct Entry{std::wstring id;bool pinned,active,closed;};
inline std::vector<std::wstring> Reconcile(const std::vector<Entry>& entries,std::vector<std::wstring> history){
    auto get=[&](const std::wstring& id)->const Entry*{for(auto& e:entries)if(e.id==id)return &e;return nullptr;};
    size_t active=0;for(auto& e:entries)if(!e.pinned&&e.active)++active;
    history.erase(std::remove_if(history.begin(),history.end(),[&](auto& id){auto e=get(id);return !e||e->pinned||e->active;}),history.end());
    for(auto& e:entries)if(!e.pinned&&!e.active&&e.closed){
        history.erase(std::remove(history.begin(),history.end(),e.id),history.end());
        history.insert(history.begin(),e.id);
    }
    history.resize(std::min(history.size(),active>=3?size_t(0):3-active));
    return history;
}
}
