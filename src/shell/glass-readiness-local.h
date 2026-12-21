#pragma once
#include <cstdint>
namespace glasshealth {
struct State {
 bool ever=false, fallback=false, pending=false;
 uint64_t since=0;
 void Observe(uint64_t now,bool complete,bool success,bool needsApp,bool appDrawn,bool desktopDrawn){
  // Partial damage redraws and empty viewports are not capture health samples.
  if(!complete)return;
  const bool healthy=success&&(appDrawn||(!needsApp&&desktopDrawn));
  if(healthy){ever=true;fallback=false;pending=false;since=0;return;}
  if(!pending){pending=true;since=now;}
  else if(now-since>=3000)fallback=true;
 }
 void NoSample(){pending=false;since=0;} // time with no glass is not a capture failure
 bool Ready()const{return ever&&!fallback;}
};
template<class R> bool Intersects(const R&a,const R&b){
 return a.left<b.right&&b.left<a.right&&a.top<b.bottom&&b.top<a.bottom;
}
template<class Regions> bool Relevant(const typename Regions::value_type& r,const Regions& areas){
 for(auto&a:areas)if(Intersects(r,a))return true;
 return false;
}
}
