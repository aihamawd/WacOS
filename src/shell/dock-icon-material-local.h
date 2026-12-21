#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>
namespace dockmaterial {
struct RGB {float r,g,b;};
inline float clamp(float x){return std::clamp(x,0.f,1.f);}
inline float lum(RGB c){return .2126f*c.r+.7152f*c.g+.0722f*c.b;}
inline float dist(RGB a,RGB b){return std::sqrt((a.r-b.r)*(a.r-b.r)+(a.g-b.g)*(a.g-b.g)+(a.b-b.b)*(a.b-b.b));}
inline RGB mix(RGB a,RGB b,float t){return {a.r+(b.r-a.r)*t,a.g+(b.g-a.g)*t,a.b+(b.b-a.b)*t};}
inline void Apply(unsigned w,unsigned h,std::vector<unsigned char>& px,bool tinted,bool dark,RGB tint,bool allowGradient=true){
 const size_t n=size_t(w)*h;
 if(w<8||h<8||n>1024*1024||px.size()<n*4)return;
 std::vector<RGB> src(n);std::vector<float> edge(n,1e6f);std::vector<unsigned char> bg(n,0);
 std::vector<size_t> seeds,queue;RGB mean{};size_t count=0,opaqueCount=0;
 auto alpha=[&](size_t i){return px[i*4+3]/255.f;};
 auto ix=[&](unsigned x,unsigned y){return size_t(y)*w+x;};
 for(size_t i=0;i<n;i++){float a=alpha(i);if(a>0)src[i]={clamp(px[i*4+2]/(255*a)),clamp(px[i*4+1]/(255*a)),clamp(px[i*4]/(255*a))};if(a>.50f)++opaqueCount;else edge[i]=0;}
 // Distance to the actual alpha silhouette, rather than a radial approximation.
 for(unsigned y=0;y<h;y++)for(unsigned x=0;x<w;x++){size_t i=ix(x,y);float& d=edge[i];if(!x||!y||x==w-1||y==h-1)d=std::min(d,1.f);if(x)d=std::min(d,edge[i-1]+1);if(y)d=std::min(d,edge[i-w]+1);if(x&&y)d=std::min(d,edge[i-w-1]+1.414f);if(x+1<w&&y)d=std::min(d,edge[i-w+1]+1.414f);}
 for(int y=int(h)-1;y>=0;y--)for(int x=int(w)-1;x>=0;x--){size_t i=ix(x,y);float& d=edge[i];if(x+1<int(w))d=std::min(d,edge[i+1]+1);if(y+1<int(h))d=std::min(d,edge[i+w]+1);if(x+1<int(w)&&y+1<int(h))d=std::min(d,edge[i+w+1]+1.414f);if(x&&y+1<int(h))d=std::min(d,edge[i+w-1]+1.414f);}
 float scale=std::max(.3f,std::min(w,h)/128.f);
 for(size_t i=0;i<n;i++)if(alpha(i)>.95f&&edge[i]>=2*scale&&edge[i]<=4*scale+1){seeds.push_back(i);mean.r+=src[i].r;mean.g+=src[i].g;mean.b+=src[i].b;count++;}
 if(count){mean.r/=count;mean.g/=count;mean.b/=count;}
 auto chroma=[](RGB v){return std::max({v.r,v.g,v.b})-std::min({v.r,v.g,v.b});};
 auto hue=[&](RGB v){float lo=std::min({v.r,v.g,v.b}),ch=chroma(v);return ch>.001f?RGB{(v.r-lo)/ch,(v.g-lo)/ch,(v.b-lo)/ch}:RGB{};};
 // Treat a consistent saturated hue as one plate even across a brightness
 // gradient. Do not classify multi-hue artwork as a removable background.
 bool colorful=chroma(mean)>.22f;
 auto plateNear=[&](RGB v,bool seed){
    if(dist(v,mean)<(seed?.18f:.24f))return true;
    return allowGradient&&colorful&&chroma(v)>.18f&&dist(hue(v),hue(mean))<(seed?.28f:.34f)&&std::abs(lum(v)-lum(mean))<(seed?.42f:.48f);
 };
 size_t match=0;for(auto i:seeds)if(plateNear(src[i],true))match++;
 bool plate=count>8&&match>.66f*count;
 if(plate){for(auto i:seeds)if(plateNear(src[i],true)){bg[i]=1;queue.push_back(i);}
 for(size_t k=0;k<queue.size();k++){size_t i=queue[k];unsigned x=unsigned(i%w),y=unsigned(i/w);
  auto visit=[&](size_t j){if(!bg[j]&&alpha(j)>.75f&&plateNear(src[j],false)){bg[j]=1;queue.push_back(j);}};
  if(x)visit(i-1);if(x+1<w)visit(i+1);if(y)visit(i-w);if(y+1<h)visit(i+w);
 }
 // Compare against opaque icon area so transparent squircle padding doesn't reject valid plates.
 if(queue.size()<std::max<size_t>(1,opaqueCount)*.30f){plate=false;std::fill(bg.begin(),bg.end(),0);}
 }
 bool lightPlate=plate&&lum(mean)>.60f&&std::max({mean.r,mean.g,mean.b})-std::min({mean.r,mean.g,mean.b})<.23f;
 for(size_t i=0;i<n;i++){float a=alpha(i);if(a<=0)continue;RGB c=src[i],out=c;float l=lum(c),y=float(i/w)/h;
  if(tinted){
   // Tahoe's dark tint uses a charcoal plate and accent-colored relief.
   // The light variant uses a richer accent plate and pale foreground.
   RGB graphite={.06f,.065f,.075f};
   RGB low=dark?mix(graphite,tint,.10f):mix(graphite,tint,.52f);
   RGB high=dark?mix(tint,{1,1,1},.25f):mix(tint,{1,1,1},.88f);
   out=mix(low,high,std::pow(clamp(l),.88f));
   if(plate){
    RGB base=dark?mix(graphite,tint,.15f):mix(tint,{.22f,.23f,.26f},.26f);
    if(bg[i])out=mix(base,out,.10f);
    else{
     // Estimate foreground coverage from distance to the actual background.
     // The mask is a colour-distance segmentation, never a negative image.
     float contrast=clamp((dist(c,mean)-.08f)/.33f);
     RGB glyph=dark?mix(tint,{1,1,1},.08f+.30f*l):mix(tint,{1,1,1},.60f+.35f*l);
     out=mix(base,glyph,contrast);
    }
   }
  }else if(plate&&bg[i]&&lum(mean)>.28f){
   float v=.085f+.095f*(1-y);out={v,v,v+.018f};
  }else if(plate&&!bg[i]&&lum(mean)>.28f){
   float chroma=std::max({c.r,c.g,c.b})-std::min({c.r,c.g,c.b});
   float baseChroma=std::max({mean.r,mean.g,mean.b})-std::min({mean.r,mean.g,mean.b});
   // Bright neutral artwork on a saturated plate becomes the original brand hue,
   // as with Messages/FaceTime; preserve genuinely multicolour foreground.
   if(baseChroma>.30f&&chroma<.15f&&l>.65f){
    float mx=std::max({mean.r,mean.g,mean.b});RGB brand={mean.r/mx,mean.g/mx,mean.b/mx};
    out=mix(c,brand,.88f);
   }else if(l<.30f&&chroma<.12f)out=mix(c,{.76f,.78f,.81f},.77f);
  }
  // Thin directional Fresnel-like rim; fades rapidly into the icon.
  unsigned x=unsigned(i%w),yy=unsigned(i/w);
  float gx=edge[ix(std::min(x+1,w-1),yy)]-edge[ix(x?x-1:x,yy)];
  float gy=edge[ix(x,std::min(yy+1,h-1))]-edge[ix(x,yy?yy-1:yy)];
  float len=std::sqrt(gx*gx+gy*gy),key=len>0?std::max(0.f,(gx+gy)*.7071f/len):0;
  float fill=len>0?std::max(0.f,-(gx+gy)*.7071f/len):0;
  float e=std::max(0.f,edge[i]-1.f);
  float rim=std::clamp(std::exp(-e/(.95f*scale))*(.04f+.28f*std::pow(key,1.3f)+.10f*std::pow(fill,1.4f))+.04f*key*std::exp(-e/(2.4f*scale)),0.f,.42f);
  out=mix(out,{1,1,1},rim);
  px[i*4+2]=(unsigned char)std::lround(clamp(out.r)*a*255);
  px[i*4+1]=(unsigned char)std::lround(clamp(out.g)*a*255);
  px[i*4]=(unsigned char)std::lround(clamp(out.b)*a*255);
 }
}
}
