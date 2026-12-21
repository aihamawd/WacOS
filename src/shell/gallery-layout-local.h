#pragma once
#include <algorithm>
#include <vector>
namespace gallerylayout {
struct Grid {
 float left,cell,gap;
 int cols;
 float X(int col)const{return left+col*(cell+gap);}
 float Width(int span)const{return span*cell+(span-1)*gap;}
};
inline Grid Make(float left,float available){
 constexpr int cols=6;
 float cell=std::max(1.f,available/(cols+(cols-1)*(16.f/170.f)));
 return {left,cell,cell*16.f/170.f,cols};
}
struct Slot{int x,y,w,h;};
struct Mosaic{
 int cols,rows=0;std::vector<unsigned> used;
 explicit Mosaic(int c):cols(std::clamp(c,2,6)){}
 Slot Add(int w,int h){
  w=std::clamp(w,1,cols);h=std::clamp(h,1,2);
  for(int y=0;;y++)for(int x=0;x<=cols-w;x++){
   unsigned mask=((1u<<w)-1)<<x;bool free=true;
   for(int j=0;j<h;j++)if(y+j<(int)used.size()&&(used[y+j]&mask)){free=false;break;}
   if(!free)continue;
   if(y+h>(int)used.size())used.resize(y+h,0);
   for(int j=0;j<h;j++)used[y+j]|=mask;
   rows=std::max(rows,y+h);return{x,y,w,h};
  }
 }
};
inline bool Visible(float top,float bottom,float viewportTop,float viewportBottom){return bottom>viewportTop&&top<viewportBottom;}
}
