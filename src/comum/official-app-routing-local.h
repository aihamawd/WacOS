#pragma once
#include <windows.h>
#include <shellapi.h>
#include <string>
#include <vector>
#include <cwctype>
namespace officialapps {
inline bool FileExists(const std::wstring& p){
 DWORD a=GetFileAttributesW(p.c_str());
 return a!=INVALID_FILE_ATTRIBUTES&&!(a&(FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT));
}
// CommandLineToArgvW-compatible quoting, including trailing backslashes.
inline std::wstring Quote(const std::wstring& p){
 std::wstring s=L"\"";size_t slash=0;
 for(wchar_t c:p){
  if(c==L'\\'){++slash;continue;}
  s.append(slash*(c==L'"'?2:1),L'\\');slash=0;
  if(c==L'"')s+=L'\\';s+=c;
 }
 s.append(slash*2,L'\\');return s+L"\"";
}
enum class ArchiveAction{Open,Compress,CompressAs,ExpandHere,ExpandTo};
inline const wchar_t* Mode(ArchiveAction a){
 switch(a){case ArchiveAction::Open:return L"--open";
 case ArchiveAction::Compress:return L"--compress-quick";
 case ArchiveAction::CompressAs:return L"--compress";
 case ArchiveAction::ExpandHere:return L"--expand-here";
 case ArchiveAction::ExpandTo:return L"--expand-to";}
 return L"";
}
inline bool IsArchive(const std::wstring& p){
 DWORD attr=GetFileAttributesW(p.c_str());
 if(attr==INVALID_FILE_ATTRIBUTES||(attr&FILE_ATTRIBUTE_DIRECTORY))return false;
 auto n=p.find_last_of(L'.');if(n==std::wstring::npos)return false;
 auto ext=p.substr(n);for(auto& c:ext)c=towlower(c);
 return ext==L".zip"||ext==L".7z"||ext==L".tar"||ext==L".gz"||ext==L".tgz"||ext==L".rar";
}
inline std::wstring Arguments(ArchiveAction a,const std::vector<std::wstring>& paths){
 if(paths.empty())return {};
 bool compress=a==ArchiveAction::Compress||a==ArchiveAction::CompressAs;
 if(!compress&&(paths.size()!=1||!IsArchive(paths[0])))return {};
 std::wstring args=Mode(a);
 for(auto& p:paths){if(p.empty()||GetFileAttributesW(p.c_str())==INVALID_FILE_ATTRIBUTES)return {};args+=L" "+Quote(p);}
 return args;
}
inline bool Launch(HWND owner,const std::wstring& exe,const std::wstring& args,const std::wstring& dir){
 if(!FileExists(exe))return false;
 return (INT_PTR)ShellExecuteW(owner,L"open",exe.c_str(),args.empty()?nullptr:args.c_str(),dir.empty()?nullptr:dir.c_str(),SW_SHOWNORMAL)>32;
}
}
