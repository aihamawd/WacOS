#pragma once
#include <string_view>
namespace startupolicy {
inline bool Owns(bool registered,std::wstring_view mode,bool dockOnlyOrNative,bool explorerPresent){
    return registered&&mode==L"0"&&!dockOnlyOrNative&&!explorerPresent;
}
}
