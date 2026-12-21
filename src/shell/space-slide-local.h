#pragma once
#include <cstdint>
namespace spaceslide {
constexpr float Duration=.28f;
constexpr int GapDip=28;
constexpr uint64_t MaxPixels=8ull*1024*1024;
inline bool Dimensions(int w,int h){return w>0&&h>0&&w<=8192&&h<=8192&&uint64_t(w)*h<=MaxPixels;}
inline int Direction(int from,int to){return to>from?-1:to<from?1:0;}
struct Curve{float linear,quadratic,cubic,end;};
inline Curve Ease(int direction,int stride){
 float d=float(direction)*stride,t=Duration;
 return {3*d/t,-3*d/(t*t),d/(t*t*t),d};
}
inline bool UseLocal(bool reduced,bool queryOK,bool windowsEnabled,bool remote,bool requested){
 (void)queryOK;(void)windowsEnabled;(void)remote;
 return !reduced&&requested;
}
}
