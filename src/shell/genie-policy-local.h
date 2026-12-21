#pragma once
namespace geniepolicy {
template<class R> bool Valid(const R& r){return r.right>r.left&&r.bottom>r.top;}
template<class R> bool Frame(const R& outer,const R& visible,R& crop){
 if(!Valid(outer)||!Valid(visible)||visible.left<outer.left||visible.top<outer.top||
    visible.right>outer.right||visible.bottom>outer.bottom)return false;
 crop={visible.left-outer.left,visible.top-outer.top,visible.right-outer.left,visible.bottom-outer.top};
 return Valid(crop);
}
inline bool Maximized(bool iconic,bool zoomed,bool restoreMax,bool customZoom){
 return iconic?restoreMax||customZoom:zoomed||customZoom;
}
template<class R> bool Crop(R& r,long w,long h,int inset,bool maxed){
 if(w<=0||h<=0)return false;
 if(Valid(r)&&r.left>=0&&r.top>=0&&r.right<=w&&r.bottom<=h)return true;
 if(inset<0||inset>=w/2||inset>=h/2)return false;
 r={inset,maxed?inset:0,w-inset,h-inset};return Valid(r);
}
}
