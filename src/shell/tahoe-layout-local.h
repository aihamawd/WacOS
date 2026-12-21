#pragma once
#include <algorithm>
#include <cmath>
#include <limits>
#include <vector>
// Layout only: no HWNDs, desktop operations, or input side effects.
namespace tahoe_layout {
struct Size{float w,h;};
struct Rect{float l,t,r,b;};
inline std::vector<Rect> Pack(const std::vector<Size>& s,float aw,float ah,float gap,float cap=.86f){
    const int n=(int)s.size();
    if(!n||aw<=0||ah<=0)return {};
    // At extreme window counts reduce gutters rather than return negative cell dimensions.
    gap=std::max(0.f,std::min(gap,std::min(aw,ah)/(2.f*std::sqrt((float)n))));
    const float inf=std::numeric_limits<float>::infinity();
    std::vector<int> prev(n+1,-1);
    auto height=[&](float k){
        std::vector<float> dp(n+1,inf);dp[0]=0;std::fill(prev.begin(),prev.end(),-1);
        for(int i=1;i<=n;++i){
            float width=0,maxh=0;
            for(int j=i-1;j>=0;--j){
                width+=std::max(1.f,s[j].w)*k+(j==i-1?0.f:gap);
                if(width>aw+.001f)break;
                maxh=std::max(maxh,std::max(1.f,s[j].h)*k);
                float h=dp[j]+(j?gap:0.f)+maxh;
                if(h<dp[i]){dp[i]=h;prev[i]=j;}
            }
        }
        return dp[n];
    };
    float lo=0,hi=std::max(0.f,cap);
    for(int i=0;i<25;++i){float k=(lo+hi)*.5f;if(height(k)<=ah)lo=k;else hi=k;}
    float total=height(lo);
    if(!std::isfinite(total)||lo<=0)return {};
    std::vector<std::pair<int,int>> rows;
    for(int i=n;i>0;){int j=prev[i];if(j<0||j>=i)return {};rows.push_back({j,i});i=j;}
    std::reverse(rows.begin(),rows.end());
    std::vector<Rect> out(n);
    float y=(ah-total)*.5f;
    for(auto [a,b]:rows){
        float width=gap*(b-a-1),h=0;
        for(int i=a;i<b;++i){width+=std::max(1.f,s[i].w)*lo;h=std::max(h,std::max(1.f,s[i].h)*lo);}
        float x=(aw-width)*.5f;
        for(int i=a;i<b;++i){float w=std::max(1.f,s[i].w)*lo,hh=std::max(1.f,s[i].h)*lo;
            out[i]={x,y+(h-hh)*.5f,x+w,y+(h+hh)*.5f};x+=w+gap;}
        y+=h+gap;
    }
    return out;
}
}
