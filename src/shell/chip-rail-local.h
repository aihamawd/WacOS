#pragma once
#include <algorithm>
#include <vector>
#include <cmath>
namespace chiprail {
struct Span{float left=0,right=0;};
struct Layout{
 float left=0,right=0,maxOffset=0,offset=0;
 bool overflow=false;
 std::vector<Span> chips;
};
inline float Clamp(float value,float limit){return std::clamp(value,0.f,std::max(0.f,limit));}
inline Layout Build(const std::vector<float>& widths,float left,float right,float gap,float arrow,float offset){
 Layout r;float total=0;
 for(float w:widths)total+=std::max(0.f,w)+gap;
 if(!widths.empty())total-=gap;
 r.overflow=total>std::max(0.f,right-left);
 r.left=left;r.right=std::max(left,right);
 if(r.overflow&&right-left>2*arrow+8){r.left+=arrow;r.right-=arrow;}
 r.maxOffset=std::max(0.f,total-(r.right-r.left));
 r.offset=Clamp(offset,r.maxOffset);
 float x=r.left-r.offset;
 for(float w:widths){r.chips.push_back({x,x+std::max(0.f,w)});x+=std::max(0.f,w)+gap;}
 return r;
}
inline Span Visible(Span s,const Layout& r){return {std::max(s.left,r.left),std::min(s.right,r.right)};}
inline bool Dragged(float start,float now){return std::abs(now-start)>=5.f;}
inline float DragOffset(float startOffset,float startX,float x,float limit){return Clamp(startOffset+startX-x,limit);}
}
