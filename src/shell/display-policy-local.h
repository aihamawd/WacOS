#pragma once
#include <algorithm>
#include <cstdint>
namespace displaypolicy {
template<class R> bool Valid(const R& r){return r.right>r.left&&r.bottom>r.top;}
template<class R> R Work(const R& screen,const R& requested){
    R r{std::max(screen.left,requested.left),std::max(screen.top,requested.top),
        std::min(screen.right,requested.right),std::min(screen.bottom,requested.bottom)};
    return Valid(r)?r:screen;
}
template<class R> bool Covers(const R& r,const R& m){
    return Valid(r)&&Valid(m)&&r.left<=m.left&&r.top<=m.top&&r.right>=m.right&&r.bottom>=m.bottom;
}
template<class R> bool Substantial(const R& r,const R& m){
    auto x=Work(m,r);
    if(!Valid(r)||!Valid(m)||r.right<=m.left||r.left>=m.right||r.bottom<=m.top||r.top>=m.bottom)return false;
    return (std::int64_t)(x.right-x.left)*(x.bottom-x.top)*4 >= (std::int64_t)(m.right-m.left)*(m.bottom-m.top);
}
enum class State { Skip, Normal, Full };
template<class R> State Classify(const R& r,const R& m,bool desk,bool maximized,bool foregroundHere){
    if(!Valid(r)||!Valid(m)||r.right<=m.left||r.left>=m.right||r.bottom<=m.top||r.top>=m.bottom)return State::Skip;
    if(desk)return Covers(r,m)?State::Normal:State::Skip;
    if(!maximized&&Covers(r,m))return State::Full;
    return foregroundHere||Substantial(r,m)?State::Normal:State::Skip;
}
template<class R> R Tile(R w,bool right,int vertical){
    auto midx=w.left+(w.right-w.left)/2,midy=w.top+(w.bottom-w.top)/2;
    if(right)w.left=midx;else w.right=midx;
    if(vertical<0)w.bottom=midy;
    else if(vertical>0)w.top=midy;
    return w;
}
}
