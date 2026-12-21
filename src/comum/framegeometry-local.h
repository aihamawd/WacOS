#pragma once
// Shared DIP geometry; renderers and hit-testing must use the same metrics.
namespace ggframe {
enum class Theme { Sequoia, Tahoe, GoldenGate, Leopard };
struct Metrics { float first,pitch,radius,corner; };
constexpr Metrics Get(Theme t,bool tool=false,bool unified=false,bool tall=false,bool custom=false){
 if(t==Theme::Leopard)return {tool?14.f:14.5f,tool?20.f:21.f,tool?6.f:7.f,4.f};
 if(unified)return {tall?26.f:16.f,23.f,7.f,t==Theme::Tahoe?26.f:t==Theme::GoldenGate?16.f:12.f};
 if(t==Theme::Tahoe)
  return {tool?13.f:custom?20.f:19.f,tool?17.f:23.f,tool?5.f:7.f,26.f};
 if(t==Theme::GoldenGate)
  return {tool?13.f:custom?19.f:16.f,tool?17.f:23.f,tool?5.f:7.f,16.f};
 return {tool?14.f:19.f,tool?20.f:23.f,tool?6.f:7.f,12.f};
}
constexpr float Center(Metrics m,int i){return m.first+i*m.pitch;}
constexpr int Hit(Metrics m,float x,float y,float mid){
 for(int i=0;i<3;++i){float dx=x-Center(m,i),dy=y-mid,r=m.radius+2;if(dx*dx+dy*dy<=r*r)return i;}
 return -1;
}
// Top-only caption silhouette in DIPs. Keep the compositor-owned corner
// and the painted caption on the same circle; never round the seam below.
constexpr float CaptionCorner(Theme t,bool square,float width,float height,float owned=0){
 float r=square?0.f:owned>0?owned:Get(t).corner;
 return r<width*.5f?(r<height?r:height):(width*.5f<height?width*.5f:height);
}
// Translation is not a geometry change. Size, DPI and maximize transitions
// must invalidate a previously verified reserved-caption layout.
struct CaptionStamp {long width,height;unsigned dpi;bool maximized;};
constexpr bool SameCaptionGeometry(CaptionStamp a,CaptionStamp b){
 return a.width==b.width&&a.height==b.height&&a.dpi==b.dpi&&a.maximized==b.maximized;
}
constexpr unsigned DwmPreference(Theme t){return t==Theme::Leopard?3u:2u;}
}
