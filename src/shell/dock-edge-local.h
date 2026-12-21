#pragma once
#include <cstdint>
namespace dockedge {
template<class R> bool AtEdge(const R& r,long x,long y,int pos,int tolerance=1){
    if(x<r.left||x>=r.right||y<r.top||y>=r.bottom)return false;
    return pos==1?x-r.left<=tolerance:pos==2?r.right-1-x<=tolerance:r.bottom-1-y<=tolerance;
}
template<class Id> struct Dwell{
    Id target{};std::uint64_t since=0;
    void Reset(){target=Id{};since=0;}
    bool Update(Id id,std::uint64_t now,unsigned delay=350){
        if(id==Id{}){Reset();return false;}
        if(id!=target){target=id;since=now;return false;}
        return now-since>=delay;
    }
};
}
