#pragma once
#include "dock-icon-material-local.h"
namespace dockmaterial {
// Dedicated two-tone artwork remapping: classify by original colour, not
// connectivity. Enclosed counters in letters/numerals remain background.
inline bool CalendarPaper(unsigned w,unsigned h,std::vector<unsigned char>& p,bool tinted,bool dark,RGB accent){
 size_t n=size_t(w)*h;if(w<8||h<8||p.size()!=n*4)return false;
 size_t opaque=0,paperCount=0,inkCount=0,redCount=0;
 for(size_t i=0;i<n;++i){float a=p[i*4+3]/255.f;if(a<.95f)continue;++opaque;
  RGB c{clamp(p[i*4+2]/(255*a)),clamp(p[i*4+1]/(255*a)),clamp(p[i*4]/(255*a))};
  float hi=std::max({c.r,c.g,c.b}),lo=std::min({c.r,c.g,c.b});
  paperCount+=(lo>.82f&&hi-lo<.09f);inkCount+=(hi<.32f);redCount+=(c.r>.7f&&c.r-std::max(c.g,c.b)>.35f);
 }
 if(!opaque||paperCount<opaque*.35||inkCount<opaque*.012||redCount<opaque*.006)return false;
 for(size_t i=0;i<n;++i){float a=p[i*4+3]/255.f;if(a<=0)continue;
  RGB c{clamp(p[i*4+2]/(255*a)),clamp(p[i*4+1]/(255*a)),clamp(p[i*4]/(255*a))};
  float y=float(i/w)/h;
  float v=.095f+.055f*(1-y);
  RGB paper=dark?RGB{v,v,v+.015f}:mix(accent,{1,1,1},.14f);
  RGB number=dark?(tinted?mix(accent,{1,1,1},.30f):RGB{.96f,.96f,.97f}):mix(accent,{1,1,1},.91f);
  RGB weekday=tinted?number:RGB{1.f,.30f,.30f};
  float ink=clamp((.91f-std::max({c.r,c.g,c.b}))/.83f);
  float red=clamp((c.r-std::max(c.g,c.b))/.70f);
  RGB col=mix(mix(paper,number,ink),weekday,red);
  p[i*4+2]=(unsigned char)std::lround(clamp(col.r)*a*255);p[i*4+1]=(unsigned char)std::lround(clamp(col.g)*a*255);p[i*4]=(unsigned char)std::lround(clamp(col.b)*a*255);
 }return true;
}
inline bool Stm32Cyan(unsigned w,unsigned h,std::vector<unsigned char>& p){
 size_t n=size_t(w)*h;if(w<8||h<8||p.size()!=n*4)return false;
 size_t opaque=0,cyan=0,white=0;RGB base{};
 for(size_t i=0;i<n;++i){float a=p[i*4+3]/255.f;if(a<.95f)continue;++opaque;
  RGB c{clamp(p[i*4+2]/(255*a)),clamp(p[i*4+1]/(255*a)),clamp(p[i*4]/(255*a))};
  if(c.r<.42f&&c.g>.48f&&c.b>.58f&&c.b-c.r>.35f&&c.g-c.r>.25f){++cyan;base.r+=c.r;base.g+=c.g;base.b+=c.b;}
  white+=std::min({c.r,c.g,c.b})>.88f;
 }
 if(!opaque||cyan<opaque*.35||white<opaque*.025)return false;
 base.r/=cyan;base.g/=cyan;base.b/=cyan;
 for(size_t i=0;i<n;++i){float a=p[i*4+3]/255.f;if(a<=0)continue;
  RGB c{clamp(p[i*4+2]/(255*a)),clamp(p[i*4+1]/(255*a)),clamp(p[i*4]/(255*a))};
  float y=float(i/w)/h,v=.095f+.060f*(1-y);
  float ink=clamp((c.r-base.r)/std::max(.1f,1.f-base.r));
  RGB plate{v,v+.008f,v+.022f},glyph{.30f,.80f,1.f};
  RGB col=mix(plate,glyph,ink);
  p[i*4+2]=(unsigned char)std::lround(clamp(col.r)*a*255);p[i*4+1]=(unsigned char)std::lround(clamp(col.g)*a*255);p[i*4]=(unsigned char)std::lround(clamp(col.b)*a*255);
 }return true;
}
}
