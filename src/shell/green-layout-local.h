#pragma once
#include <array>
#include <algorithm>
namespace greenlayout {
template<class R> struct Plan{std::array<R,4> rects{};unsigned count=0;};
template<class R> Plan<R> Layout(R a,int id){
    Plan<R> p; if(a.right<=a.left||a.bottom<=a.top)return p;
    auto cx=a.left+(a.right-a.left)/2,cy=a.top+(a.bottom-a.top)/2;
    R l{a.left,a.top,cx,a.bottom},r{cx,a.top,a.right,a.bottom};
    R tl{a.left,a.top,cx,cy},tr{cx,a.top,a.right,cy},bl{a.left,cy,cx,a.bottom},br{cx,cy,a.right,a.bottom};
    switch(id){
    case 1:p.rects[0]=a;p.count=1;break;
    case 10:p.rects[0]=l;p.count=1;break;
    case 11:p.rects[0]=r;p.count=1;break;
    case 12:p.rects[0]={a.left,a.top,a.right,cy};p.count=1;break;
    case 13:p.rects[0]={a.left,cy,a.right,a.bottom};p.count=1;break;
    case 20:p.rects[0]=tl;p.count=1;break;
    case 21:p.rects[0]=tr;p.count=1;break;
    case 22:p.rects[0]=bl;p.count=1;break;
    case 23:p.rects[0]=br;p.count=1;break;
    case 30:p.rects={l,r};p.count=2;break;
    case 33:p.rects={r,l};p.count=2;break;
    case 31:p.rects={l,tr,br};p.count=3;break;
    case 34:p.rects={r,tl,bl};p.count=3;break;
    case 32:p.rects={tl,tr,bl,br};p.count=4;break;
    }
    return p;
}
template<class R> bool Encodable(const R& r){return r.left>=-32768&&r.top>=-32768&&r.right<=32767&&r.bottom<=32767&&r.right>r.left&&r.bottom>r.top;}
}
