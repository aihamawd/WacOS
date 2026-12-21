#pragma once
namespace tahoeBannerMaterial {
inline D2D1_COLOR_F Tint(bool dark){return dark?D2D1::ColorF(.10f,.12f,.13f,.58f):D2D1::ColorF(.92f,.94f,.96f,.64f);}
inline float LineAlpha(bool dark){return dark?.12f:.28f;}
inline constexpr float Frost=8.5f;
inline void Border(ID2D1DeviceContext* dc,ID2D1SolidColorBrush* br,D2D1_RECT_F r,float rad,float alpha){
    D2D1_GRADIENT_STOP stops[]={{0,D2D1::ColorF(1,1,1,alpha*1.10f)},{.48f,D2D1::ColorF(1,1,1,alpha*.45f)},{1,D2D1::ColorF(1,1,1,alpha*.85f)}};
    ID2D1GradientStopCollection* gs=nullptr;ID2D1LinearGradientBrush* edge=nullptr;
    if(SUCCEEDED(dc->CreateGradientStopCollection(stops,3,&gs))&&SUCCEEDED(dc->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties({r.left,r.top},{r.left,r.bottom}),gs,&edge))){
        dc->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(r.left+.5f,r.top+.5f,r.right-.5f,r.bottom-.5f),std::max(0.f,rad-.5f),std::max(0.f,rad-.5f)),edge,1.f);
        edge->Release();gs->Release();return;
    }
    if(edge)edge->Release();if(gs)gs->Release();
    br->SetColor(D2D1::ColorF(1,1,1,alpha));
    dc->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(r.left+.5f,r.top+.5f,r.right-.5f,r.bottom-.5f),std::max(0.f,rad-.5f),std::max(0.f,rad-.5f)),br,1.f);
}
}
