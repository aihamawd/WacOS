#pragma once
#include <windows.h>
#include <dwrite.h>
#include <d2d1.h>
#include <string_view>
namespace bidi {
enum class Direction { Neutral, Left, Right };
// Windows Unicode direction classes: numbers and punctuation are not strong.
inline Direction FirstStrong(std::wstring_view s){
 for(wchar_t c:s){
  if(c==0x200e)return Direction::Left;
  if(c==0x200f||c==0x061c)return Direction::Right;
  if(c==0x202a||c==0x202b||c==0x202c||c==0x202d||c==0x202e||(c>=0x2066&&c<=0x2069))continue;
  WORD type=0;if(!GetStringTypeW(CT_CTYPE2,&c,1,&type))continue;
  if(type==C2_LEFTTORIGHT)return Direction::Left;
  if(type==C2_RIGHTTOLEFT)return Direction::Right;
 }
 return Direction::Neutral;
}
inline bool Rtl(std::wstring_view s,bool fallback=false){
 auto d=FirstStrong(s);return d==Direction::Right||(d==Direction::Neutral&&fallback);
}
inline void Apply(IDWriteTextLayout* l,std::wstring_view s,bool fallback=false,bool physicalLeft=false){
 if(!l)return;
 bool rtl=Rtl(s,fallback);
 l->SetReadingDirection(rtl?DWRITE_READING_DIRECTION_RIGHT_TO_LEFT:DWRITE_READING_DIRECTION_LEFT_TO_RIGHT);
 if(physicalLeft)l->SetTextAlignment(rtl?DWRITE_TEXT_ALIGNMENT_TRAILING:DWRITE_TEXT_ALIGNMENT_LEADING);
}
inline void Draw(IDWriteFactory* f,ID2D1RenderTarget* rt,std::wstring_view s,IDWriteTextFormat* tf,D2D1_RECT_F r,ID2D1Brush* brush,D2D1_DRAW_TEXT_OPTIONS opts=D2D1_DRAW_TEXT_OPTIONS_CLIP,bool physicalLeft=false){
 if(!f||!rt||!tf||!brush||s.empty()||r.right<=r.left||r.bottom<=r.top)return;
 if(!Rtl(s)){rt->DrawTextW(s.data(),(UINT32)s.size(),tf,r,brush,opts);return;}
 IDWriteTextLayout* l=nullptr;
 if(SUCCEEDED(f->CreateTextLayout(s.data(),(UINT32)s.size(),tf,r.right-r.left,r.bottom-r.top,&l))&&l){
  Apply(l,s,false,physicalLeft);rt->DrawTextLayout({r.left,r.top},l,brush,opts);l->Release();
 }
}
}
