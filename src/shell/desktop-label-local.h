#pragma once
#include <algorithm>
#include <cstddef>
namespace desktoplabel {
inline bool DarkText(const unsigned char* pixels,size_t size,int w,int h,int left,int top,int right,int bottom){
 if(!pixels||w<=0||h<=0||size/4/(size_t)w<(size_t)h)return false;
 left=std::clamp(left,0,w);right=std::clamp(right,0,w);
 top=std::clamp(top,0,h);bottom=std::clamp(bottom,0,h);
 if(right<=left||bottom<=top)return false;
 int bright=0,dark=0;
 for(int y=0;y<3;y++)for(int x=0;x<5;x++){
  auto xx=left+(long long)(right-left-1)*(2*x+1)/10;
  auto yy=top+(long long)(bottom-top-1)*(2*y+1)/6;
  auto* p=pixels+((size_t)yy*w+xx)*4;
  int luma=54*p[2]+183*p[1]+19*p[0];
  if(luma>=175*256)++bright;
  if(luma<110*256)++dark;
 }
 return bright>=12&&dark<=1;
}
}
