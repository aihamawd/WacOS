#pragma once
#include <algorithm>
#include <cmath>
#include <vector>
namespace dockspec {
// Render-only directional edge mask. Original alpha, geometry and source artwork
// are preserved. Detect an authored highlight before adding a fallback rim.
inline bool Apply(unsigned w,unsigned h,std::vector<unsigned char>& p){
    size_t n=size_t(w)*h;if(w<16||h<16||n>1024*1024||p.size()!=n*4)return false;
    int l=w,t=h,r=-1,b=-1;
    for(unsigned y=0;y<h;y++)for(unsigned x=0;x<w;x++)if(p[(size_t(y)*w+x)*4+3]>=180){l=std::min(l,int(x));t=std::min(t,int(y));r=std::max(r,int(x));b=std::max(b,int(y));}
    if(r-l<10||b-t<10)return false;
    float s=std::max(.5f,std::min(r-l+1,b-t+1)/128.f);
    auto at=[&](int x,int y){return (size_t(y)*w+x)*4;};
    auto lum=[&](int x,int y){auto i=at(x,y);float a=p[i+3];return a>0?(.0722f*p[i]+.7152f*p[i+1]+.2126f*p[i+2])/a:0.f;};
    int samples=0,bright=0;
    int step=std::max(1,int(std::lround(s*4)));
    for(int x=l+(r-l)/3;x<=r-(r-l)/3;x++){
        int y=t;while(y<=b&&p[at(x,y)+3]<235)y++;
        if(y+step>b||p[at(x,y+step)+3]<235)continue;
        ++samples;if(lum(x,y)-lum(x,y+step)>.38f)++bright;
    }
    if(samples>=4&&bright>=samples*.72f)return false;
    std::vector<float> d(n,1e6f);
    for(unsigned y=0;y<h;y++)for(unsigned x=0;x<w;x++){size_t i=size_t(y)*w+x;if(p[i*4+3]<128)d[i]=0;else if(!x||!y||x==w-1||y==h-1)d[i]=1;
        if(x)d[i]=std::min(d[i],d[i-1]+1);if(y)d[i]=std::min(d[i],d[i-w]+1);
        if(x&&y)d[i]=std::min(d[i],d[i-w-1]+1.414f);if(y&&x+1<w)d[i]=std::min(d[i],d[i-w+1]+1.414f);}
    for(int y=int(h)-1;y>=0;y--)for(int x=int(w)-1;x>=0;x--){size_t i=size_t(y)*w+x;
        if(x+1<int(w))d[i]=std::min(d[i],d[i+1]+1);if(y+1<int(h))d[i]=std::min(d[i],d[i+w]+1);
        if(y+1<int(h)&&x+1<int(w))d[i]=std::min(d[i],d[i+w+1]+1.414f);if(y+1<int(h)&&x)d[i]=std::min(d[i],d[i+w-1]+1.414f);}
    for(int y=t;y<=b;y++)for(int x=l;x<=r;x++){
        size_t i=size_t(y)*w+x,j=i*4;float a=p[j+3];if(a<128||d[i]>6*s+1)continue;
        float gx=d[size_t(y)*w+std::min(x+1,int(w)-1)]-d[size_t(y)*w+std::max(x-1,0)];
        float gy=d[size_t(std::min(y+1,int(h)-1))*w+x]-d[size_t(std::max(y-1,0))*w+x];
        float len=std::hypot(gx,gy);if(len<.01f)continue;
        float key=std::max(0.f,(gx+gy)*.7071f/len),fill=std::max(0.f,-(gx+gy)*.7071f/len);
        float e=std::max(0.f,d[i]-1),m=std::clamp(std::exp(-e/(1.25f*s))*(.04f+.34f*std::pow(key,1.35f)+.14f*std::pow(fill,1.5f))+.04f*key*std::exp(-e/(2.8f*s)),0.f,.42f);
        for(int c=0;c<3;c++)p[j+c]=(unsigned char)std::lround(std::min(a,p[j+c]+(a-p[j+c])*m));
    }
    return true;
}
}
