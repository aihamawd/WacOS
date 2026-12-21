#pragma once
#include <string>
namespace mediaart {
struct Retry {
 std::wstring key;
 unsigned attempts=0;
 bool waiting=false;
 bool Observe(const std::wstring& next,bool hasOld,bool decoded,bool identical){
  if(next!=key){key=next;attempts=0;waiting=false;}
  // A new track can publish metadata ahead of its art. Bound retries, including same-album tracks.
  if((!decoded||(hasOld&&identical))&&attempts<8){++attempts;waiting=true;return false;}
  waiting=false;return true;
 }
 void Reset(){key.clear();attempts=0;waiting=false;}
};
}
