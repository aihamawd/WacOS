#pragma once
#include <algorithm>
namespace splitpicker {
constexpr int PageSize=6;
constexpr int NoAction=-1;
struct Click {
    int pressed=NoAction;
    void Begin(int action){pressed=action;}
    void Cancel(){pressed=NoAction;}
    int End(int action){int result=action==pressed?action:NoAction;Cancel();return result;}
};
inline int Pages(int count){return count>0?1+(count-1)/PageSize:0;}
inline int Count(int count,int page){return page>=0&&page<Pages(count)?std::min(PageSize,count-page*PageSize):0;}
inline int Index(int count,int page,int cell){return cell>=0&&cell<Count(count,page)?page*PageSize+cell:-1;}
template<class R> R Cell(const R& area,int cell){
    if(cell<0||cell>=PageSize||area.right<=area.left||area.bottom<=area.top)return R{};
    auto w=area.right-area.left,h=area.bottom-area.top;
    auto x=cell%3,y=cell/3;
    return R{area.left+w*x/3,area.top+h*y/2,area.left+w*(x+1)/3,area.top+h*(y+1)/2};
}
template<class R> bool Contains(const R& r,long x,long y){return x>=r.left&&x<r.right&&y>=r.top&&y<r.bottom;}
template<class R> int Hit(const R& area,int count,int page,long x,long y){
    for(int i=0;i<Count(count,page);++i)if(Contains(Cell(area,i),x,y))return Index(count,page,i);
    return -1;
}
}
