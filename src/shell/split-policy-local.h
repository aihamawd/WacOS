#pragma once
#include <algorithm>
namespace splitpolicy {
template<class R> bool Valid(const R& r){return r.right>r.left&&r.bottom>r.top;}
template<class R> bool Fits(const R& r,long minW,long minH){return Valid(r)&&r.right-r.left>=minW&&r.bottom-r.top>=minH;}
template<class R> bool PairAt(const R& screen,long leftW,long rightW,long minH,long offset,R& left,R& right){
    if(!Valid(screen)||leftW<1||rightW<1||minH<1||screen.bottom-screen.top<minH)return false;
    long width=screen.right-screen.left;
    if(leftW>width||rightW>width-leftW)return false;
    long split=screen.left+std::clamp(offset,leftW,width-rightW);
    left={screen.left,screen.top,split,screen.bottom};right={split,screen.top,screen.right,screen.bottom};return true;
}
template<class R> bool Pair(const R& screen,long leftW,long rightW,long minH,R& left,R& right){return PairAt(screen,leftW,rightW,minH,(screen.right-screen.left)/2,left,right);}
enum class Location { Unknown, Original, Pair, Elsewhere, Closed };
enum class Recovery { Retry, RestoreOriginal, LeaveAlone, MoveOriginal };
inline Recovery Recover(Location loc){
    switch(loc){case Location::Unknown:return Recovery::Retry;case Location::Original:return Recovery::RestoreOriginal;
    case Location::Pair:return Recovery::MoveOriginal;default:return Recovery::LeaveAlone;}
}
}
