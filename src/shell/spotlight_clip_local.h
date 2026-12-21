#pragma once
#include <winrt/Windows.ApplicationModel.DataTransfer.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <vector>
#include <string>
#include <algorithm>
namespace spotclip {
using namespace winrt::Windows::ApplicationModel::DataTransfer;
struct Item {ClipboardHistoryItem item{nullptr};std::wstring id,preview,search,kind;};
struct Snapshot {std::vector<Item> items;std::wstring status;};
inline std::wstring Lower(std::wstring s){for(auto& c:s)c=towlower(c);return s;}
inline std::wstring Preview(std::wstring s){for(auto& c:s)if(c==L'\n'||c==L'\r'||c==L'\t')c=L' ';if(s.size()>180)s=s.substr(0,177)+L"...";return s;}
inline bool Matches(const Item& i,const std::wstring& q){return q.empty()||Lower(i.search+L" "+i.kind).find(Lower(q))!=std::wstring::npos;}
inline Snapshot Read(){
 Snapshot s;
 try{
  auto result=Clipboard::GetHistoryItemsAsync().get();
  if(result.Status()!=ClipboardHistoryItemsResultStatus::Success){s.status=result.Status()==ClipboardHistoryItemsResultStatus::ClipboardHistoryDisabled?L"Windows clipboard history is disabled. Enable it in Settings > System > Clipboard.":L"Clipboard history access unavailable.";return s;}
  for(auto const& item:result.Items()){
   if(s.items.size()>=25)break;
   try{auto content=item.Content();Item row;row.item=item;row.id=std::wstring(item.Id());
    if(content.Contains(StandardDataFormats::Text())){row.search=std::wstring(content.GetTextAsync().get());if(row.search.size()>65536)row.search.resize(65536);row.preview=Preview(row.search);row.kind=L"Text";}
    else if(content.Contains(StandardDataFormats::Bitmap())){row.kind=L"Image";row.preview=L"Copied image";}
    else if(content.Contains(StandardDataFormats::StorageItems())){row.kind=L"Files";row.preview=L"Copied files";}
    else {row.kind=L"Clipboard item";row.preview=L"Copied content";}
    if(!row.preview.empty())s.items.push_back(std::move(row));
   }catch(...){}
  }
  if(s.items.empty())s.status=L"No clipboard history items yet.";
 }catch(...){s.status=L"Clipboard history unavailable. Check Windows clipboard settings.";}
 return s;
}
inline bool Restore(const Item& item){try{return item.item&&Clipboard::SetHistoryItemAsContent(item.item)==SetHistoryItemAsContentStatus::Success;}catch(...){return false;}}
}
