// Mesas (áreas de trabalho virtuais do Windows) sem passar por atalhos de teclado.
// O Windows não tem API pública para remover/criar/trocar mesas sem mudar de mesa; esta é a interface
// interna do Explorer (IVirtualDesktopManagerInternal, Windows 11 24H2/25H2), a mesma que ferramentas
// como o VirtualDesktop usam. Antes de usar, ela é conferida: tem de devolver o mesmo número de mesas
// e os mesmos IDs gravados no registro. Se o IID não existir nesta versão ou algo não bater, as funções
// devolvem false e quem chamou usa os atalhos (Win+Ctrl+setas/D/F4).
#include "shell.h"
#include "split-policy-local.h"
#include "space-vacancy-local.h"
#include "space-motion-local.h"
#include "space-slide-local.h"
#include <shobjidl.h>
#include <shlobj.h>
#include "../menu/context_menu.h"
#include <objectarray.h>
#include <servprov.h>
#include <dwmapi.h>
#include <dcomp.h>
#include <map>
#include <algorithm>
#include <winstring.h>
#include <uiautomation.h>
#include <atomic>
#include <thread>
#include <mutex>
#include <memory>
#ifndef WDA_EXCLUDEFROMCAPTURE
#define WDA_EXCLUDEFROMCAPTURE 0x00000011
#endif
#pragma comment(lib,"uiautomationcore.lib")
#pragma comment(lib,"runtimeobject.lib")

namespace {

const CLSID CLSID_ImmersiveShell = { 0xC2F03A33, 0x21F5, 0x47FA, { 0xB4, 0xBB, 0x15, 0x63, 0x62, 0xA2, 0xF2, 0x39 } };
const CLSID CLSID_VDMInternal = { 0xC5E0CDCA, 0x7B6E, 0x41B2, { 0x9F, 0xC4, 0xD9, 0x39, 0x75, 0xCC, 0x46, 0x7B } };
// Windows 11 24H2 / 25H2
const IID IID_IVD = { 0x3F07F4BE, 0xB107, 0x441A, { 0xAF, 0x0F, 0x39, 0xD8, 0x25, 0x29, 0x07, 0x2C } };
const IID IID_IVDMI = { 0x53F5CA0B, 0x158F, 0x4124, { 0x90, 0x0C, 0x05, 0x71, 0x58, 0x06, 0x0B, 0x27 } };

struct IVD : IUnknown {
    virtual HRESULT STDMETHODCALLTYPE IsViewVisible(IUnknown* view, BOOL* visible) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetID(GUID* id) = 0;
};
struct IVDMI : IUnknown {
    virtual HRESULT STDMETHODCALLTYPE GetCount(UINT* count) = 0;
    virtual HRESULT STDMETHODCALLTYPE MoveViewToDesktop(IUnknown* view, IVD* d) = 0;
    virtual HRESULT STDMETHODCALLTYPE CanViewMoveDesktops(IUnknown* view, BOOL* can) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetCurrentDesktop(IVD** d) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetDesktops(IObjectArray** arr) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetAdjacentDesktop(IVD* from, int dir, IVD** d) = 0;
    virtual HRESULT STDMETHODCALLTYPE SwitchDesktop(IVD* d) = 0;
};
// Same IID, different ABI after SwitchDesktop on 23H2 versus 24H2.
struct IVDMI23 : IVDMI {
    virtual HRESULT STDMETHODCALLTYPE CreateDesktop(IVD** d) = 0;
    virtual HRESULT STDMETHODCALLTYPE MoveDesktop(IVD* d,int index) = 0;
    virtual HRESULT STDMETHODCALLTYPE RemoveDesktop(IVD* d,IVD* fallback) = 0;
    virtual HRESULT STDMETHODCALLTYPE FindDesktop(GUID* id,IVD** d)=0;
    virtual HRESULT STDMETHODCALLTYPE GetDesktopSwitchIncludeExcludeViews(IVD*,IObjectArray**,IObjectArray**)=0;
    virtual HRESULT STDMETHODCALLTYPE SetDesktopName(IVD*,void*)=0;
    virtual HRESULT STDMETHODCALLTYPE SetDesktopWallpaper(IVD*,void*)=0;
    virtual HRESULT STDMETHODCALLTYPE UpdateWallpaperPathForAllDesktops(void*)=0;
    virtual HRESULT STDMETHODCALLTYPE CopyDesktopState(IUnknown*,IUnknown*)=0;
    virtual HRESULT STDMETHODCALLTYPE CreateRemoteDesktop(void*,IVD**)=0;
    virtual HRESULT STDMETHODCALLTYPE SwitchRemoteDesktop(IVD*,void*)=0;
    virtual HRESULT STDMETHODCALLTYPE SwitchDesktopWithAnimation(IVD*)=0;
    virtual HRESULT STDMETHODCALLTYPE GetLastActiveDesktop(IVD**)=0;
    virtual HRESULT STDMETHODCALLTYPE WaitForAnimationToComplete()=0;
};
struct IVDMI24 : IVDMI {
    virtual HRESULT STDMETHODCALLTYPE SwitchDesktopAndMoveForegroundView(IVD* d) = 0;
    virtual HRESULT STDMETHODCALLTYPE CreateDesktop(IVD** d) = 0;
    virtual HRESULT STDMETHODCALLTYPE MoveDesktop(IVD* d,int index) = 0;
    virtual HRESULT STDMETHODCALLTYPE RemoveDesktop(IVD* d,IVD* fallback) = 0;
    virtual HRESULT STDMETHODCALLTYPE FindDesktop(GUID* id,IVD** d)=0;
    virtual HRESULT STDMETHODCALLTYPE GetDesktopSwitchIncludeExcludeViews(IVD*,IObjectArray**,IObjectArray**)=0;
    virtual HRESULT STDMETHODCALLTYPE SetDesktopName(IVD*,void*)=0;
    virtual HRESULT STDMETHODCALLTYPE SetDesktopWallpaper(IVD*,void*)=0;
    virtual HRESULT STDMETHODCALLTYPE UpdateWallpaperPathForAllDesktops(void*)=0;
    virtual HRESULT STDMETHODCALLTYPE CopyDesktopState(IUnknown*,IUnknown*)=0;
    virtual HRESULT STDMETHODCALLTYPE CreateRemoteDesktop(void*,IVD**)=0;
    virtual HRESULT STDMETHODCALLTYPE SwitchRemoteDesktop(IVD*,void*)=0;
    virtual HRESULT STDMETHODCALLTYPE SwitchDesktopWithAnimation(IVD*)=0;
    virtual HRESULT STDMETHODCALLTYPE GetLastActiveDesktop(IVD**)=0;
    virtual HRESULT STDMETHODCALLTYPE WaitForAnimationToComplete()=0;
};
int DesktopABI(){
    wchar_t build[32]{};DWORD cb=sizeof(build),ubr=0,ub=sizeof(ubr);
    const wchar_t* key=L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion";
    if(RegGetValueW(HKEY_LOCAL_MACHINE,key,L"CurrentBuildNumber",RRF_RT_REG_SZ,nullptr,build,&cb)!=ERROR_SUCCESS)return 0;
    RegGetValueW(HKEY_LOCAL_MACHINE,key,L"UBR",RRF_RT_REG_DWORD,nullptr,&ubr,&ub);
    int b=_wtoi(build);
    if((b==22631||b==22621)&&ubr>=3085)return 23;
    if(b==26100||b==26200)return 24;
    return 0;
}
HRESULT CreateGuarded(IVDMI* m,IVD** d){
    int abi=DesktopABI();
    __try {
        return abi==23?static_cast<IVDMI23*>(m)->CreateDesktop(d):abi==24?static_cast<IVDMI24*>(m)->CreateDesktop(d):E_NOTIMPL;
    } __except(EXCEPTION_EXECUTE_HANDLER){return E_UNEXPECTED;}
}
HRESULT RemoveGuarded(IVDMI* m,IVD* d,IVD* fallback){
    int abi=DesktopABI();
    __try {
        return abi==23?static_cast<IVDMI23*>(m)->RemoveDesktop(d,fallback):abi==24?static_cast<IVDMI24*>(m)->RemoveDesktop(d,fallback):E_NOTIMPL;
    } __except(EXCEPTION_EXECUTE_HANDLER){return E_UNEXPECTED;}
}

HRESULT MoveGuarded(IVDMI* m,IVD* d,int i){
 int abi=DesktopABI();__try{return abi==23?static_cast<IVDMI23*>(m)->MoveDesktop(d,i):abi==24?static_cast<IVDMI24*>(m)->MoveDesktop(d,i):E_NOTIMPL;}__except(EXCEPTION_EXECUTE_HANDLER){return E_UNEXPECTED;}
}
HRESULT AnimateGuarded(IVDMI* m,IVD* d){
 int abi=DesktopABI();__try{
 if(abi==23){auto* v=static_cast<IVDMI23*>(m);auto hr=v->WaitForAnimationToComplete();return FAILED(hr)?hr:v->SwitchDesktopWithAnimation(d);}
 if(abi==24){auto* v=static_cast<IVDMI24*>(m);auto hr=v->WaitForAnimationToComplete();return FAILED(hr)?hr:v->SwitchDesktopWithAnimation(d);}
 return E_NOTIMPL;
 }__except(EXCEPTION_EXECUTE_HANDLER){return E_UNEXPECTED;}
}
void NameGuarded(IVDMI* m,IVD* d,HSTRING name){
 int abi=DesktopABI();__try{if(abi==23)static_cast<IVDMI23*>(m)->SetDesktopName(d,name);else if(abi==24)static_cast<IVDMI24*>(m)->SetDesktopName(d,name);}__except(EXCEPTION_EXECUTE_HANDLER){}
}
void SetWallpaperGuarded(IVDMI* m,IVD* d,HSTRING path){
 int abi=DesktopABI();__try{if(abi==23)static_cast<IVDMI23*>(m)->SetDesktopWallpaper(d,path);else if(abi==24)static_cast<IVDMI24*>(m)->SetDesktopWallpaper(d,path);}__except(EXCEPTION_EXECUTE_HANDLER){}
}
void UpdateAllWallpapersGuarded(IVDMI* m,HSTRING path){
 int abi=DesktopABI();__try{if(abi==23)static_cast<IVDMI23*>(m)->UpdateWallpaperPathForAllDesktops(path);else if(abi==24)static_cast<IVDMI24*>(m)->UpdateWallpaperPathForAllDesktops(path);}__except(EXCEPTION_EXECUTE_HANDLER){}
}
std::wstring ReadDesktopWallpaperReg(const GUID& id){
 wchar_t gs[64]{};if(!StringFromGUID2(id,gs,64))return {};
 std::wstring key=std::wstring(L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\VirtualDesktops\\Desktops\\")+gs;
 wchar_t buf[1024]{};DWORD bytes=sizeof(buf);
 if(RegGetValueW(HKEY_CURRENT_USER,key.c_str(),L"Wallpaper",RRF_RT_REG_SZ,nullptr,buf,&bytes)==ERROR_SUCCESS&&buf[0])return buf;
 return {};
}
std::wstring GlobalWallpaperReg(){
 wchar_t buf[1024]{};DWORD bytes=sizeof(buf);
 if(RegGetValueW(HKEY_CURRENT_USER,L"Control Panel\\Desktop",L"WallPaper",RRF_RT_REG_SZ,nullptr,buf,&bytes)==ERROR_SUCCESS&&buf[0])return buf;
 return {};
}
void WriteDesktopWallpaperReg(const GUID& id,const std::wstring& path){
 wchar_t gs[64]{};if(!StringFromGUID2(id,gs,64))return;
 std::wstring key=std::wstring(L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\VirtualDesktops\\Desktops\\")+gs;
 HKEY hk=nullptr;
 if(RegCreateKeyExW(HKEY_CURRENT_USER,key.c_str(),0,nullptr,0,KEY_SET_VALUE,nullptr,&hk,nullptr)==ERROR_SUCCESS&&hk){
  RegSetValueExW(hk,L"Wallpaper",0,REG_SZ,(const BYTE*)path.c_str(),(DWORD)((path.size()+1)*sizeof(wchar_t)));
  RegCloseKey(hk);
 }
}
std::wstring DesktopLabel(IVD* d){
 GUID id{};if(!d||FAILED(d->GetID(&id)))return {};
 wchar_t gs[64]{};StringFromGUID2(id,gs,64);
 std::wstring key=std::wstring(L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\VirtualDesktops\\Desktops\\")+gs;
 wchar_t name[128]{};DWORD bytes=sizeof(name);
 if(RegGetValueW(HKEY_CURRENT_USER,key.c_str(),L"Name",RRF_RT_REG_SZ,nullptr,name,&bytes)==ERROR_SUCCESS&&name[0])return name;
 BYTE ids[16*64];bytes=sizeof(ids);
 if(RegGetValueW(HKEY_CURRENT_USER,L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\VirtualDesktops",L"VirtualDesktopIDs",RRF_RT_REG_BINARY,nullptr,ids,&bytes)==ERROR_SUCCESS)
  for(DWORD i=0;i+16<=bytes;i+=16)if(!memcmp(ids+i,&id,16))return L"Desktop "+std::to_wstring(i/16+1);
 return {};
}
void SuppressDesktopLabel(std::wstring expected){
 // Windows shares this XAML host with other flyouts. Never hide by class alone.
 // Only a matching UIA Text element inside an Explorer-owned, small bottom flyout is eligible.
 if(expected.empty()||shell::Setting(L"spaces_native_label_local",L"0")==L"1")return;
 static auto* active=new std::atomic<bool>(false);
 if(active->exchange(true))return;
 try{std::thread([expected]{
  HRESULT hr=CoInitializeEx(nullptr,COINIT_MULTITHREADED);
  IUIAutomation* ui=nullptr;
  if(SUCCEEDED(hr)&&SUCCEEDED(CoCreateInstance(CLSID_CUIAutomation,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&ui)))&&ui){
   VARIANT value{};VariantInit(&value);value.vt=VT_BSTR;value.bstrVal=SysAllocString(expected.c_str());
   IUIAutomationCondition *byName=nullptr,*byText=nullptr,*both=nullptr;
   if(value.bstrVal)ui->CreatePropertyCondition(UIA_NamePropertyId,value,&byName);VariantClear(&value);
   value.vt=VT_I4;value.lVal=UIA_TextControlTypeId;ui->CreatePropertyCondition(UIA_ControlTypePropertyId,value,&byText);
   if(byName&&byText)ui->CreateAndCondition(byName,byText,&both);
   DWORD shellPid=0;GetWindowThreadProcessId(GetShellWindow(),&shellPid);
   auto end=GetTickCount64()+1800;bool hidden=false;
   while(both&&shellPid&&!hidden&&GetTickCount64()<end){
    HWND h=nullptr;
    while((h=FindWindowExW(nullptr,h,L"XamlExplorerHostIslandWindow",nullptr))!=nullptr){
     DWORD pid=0;GetWindowThreadProcessId(h,&pid);if(pid!=shellPid||!IsWindowVisible(h)||GetWindowTextLengthW(h)!=0)continue;
     RECT r{};MONITORINFO mi{sizeof(mi)};
     if(!GetWindowRect(h,&r)||!GetMonitorInfoW(MonitorFromWindow(h,MONITOR_DEFAULTTONEAREST),&mi))continue;
     UINT dpi=GetDpiForWindow(h);if(!dpi)dpi=96;
     int ww=r.right-r.left,hh=r.bottom-r.top;
     if(ww<40||hh<12||ww>MulDiv(640,dpi,96)||hh>MulDiv(220,dpi,96)||r.top<mi.rcMonitor.top+(mi.rcMonitor.bottom-mi.rcMonitor.top)/2)continue;
     if(!FindWindowExW(h,nullptr,L"Windows.UI.Composition.DesktopWindowContentBridge",L"DesktopWindowXamlSource"))continue;
     IUIAutomationElement *root=nullptr,*match=nullptr;
     if(SUCCEEDED(ui->ElementFromHandle(h,&root))&&root){
      if(SUCCEEDED(root->FindFirst(TreeScope_Descendants,both,&match))&&match&&GetTickCount64()<end){
       // Hide only this matching popup for this occurrence; do not alter the bridge, OS preferences, or other windows.
       ShowWindowAsync(h,SW_HIDE);hidden=true;
      }
      if(match)match->Release();root->Release();
     }
     if(hidden)break;
    }
    if(!hidden)Sleep(50);
   }
   if(both)both->Release();if(byText)byText->Release();if(byName)byName->Release();ui->Release();
  }
  if(SUCCEEDED(hr))CoUninitialize();active->store(false);
 }).detach();}catch(...){active->store(false);}
}
// Remote sessions can accept SwitchDesktopWithAnimation without drawing it.
// Hold an ephemeral snapshot of the outgoing desktop, then slide it out over
// the live destination using DirectComposition. No simulated desktops,
// screenshot files, global animation settings, or app window modifications.
namespace remoteSlide {
 HWND wnd=nullptr;
 IDCompositionTarget* target=nullptr;
 IDCompositionVisual* rootVisual=nullptr;
 IDCompositionVisual* bgVisual=nullptr;
 IDCompositionVisual* stripVisual=nullptr;
 IDCompositionVisual* outVisual=nullptr;
 IDCompositionVisual* inVisual=nullptr;
 IDCompositionSurface* bgSurface=nullptr;
 IDCompositionSurface* outSurface=nullptr;
 IDCompositionSurface* inSurface=nullptr;
 int width=0,height=0,vx=0,vy=0,direction=0,gapPx=0;
 bool active=false,playingAnim=false;
 bool savedDockHwnd=false,savedDockFundo=false;
 DWORD prevAffHwnd=0,prevAffFundo=0;
 constexpr UINT_PTR Timer=1;
 HWND BelowDockAnchor(){
  HWND f=dock::Fundo();
  if(f&&IsWindow(f)&&IsWindowVisible(f))return f;
  HWND d=dock::Hwnd();
  if(d&&IsWindow(d)&&IsWindowVisible(d))return d;
  return HWND_TOPMOST;
 }
 void PlaceBelowDock(){
  if(!wnd)return;
  HWND anchor=BelowDockAnchor();
  if(anchor!=HWND_TOPMOST)SetWindowPos(wnd,anchor,vx,vy,width,height,SWP_NOACTIVATE|SWP_SHOWWINDOW);
  else SetWindowPos(wnd,HWND_TOPMOST,vx,vy,width,height,SWP_NOACTIVATE|SWP_SHOWWINDOW);
 }
 void ExcludeDockCapture(bool exclude){
  if(exclude){
   HWND d=dock::Hwnd(),f=dock::Fundo();
   if(d&&IsWindow(d)&&!savedDockHwnd&&GetWindowDisplayAffinity(d,&prevAffHwnd)){
    if(SetWindowDisplayAffinity(d,WDA_EXCLUDEFROMCAPTURE))savedDockHwnd=true;
   }
   if(f&&IsWindow(f)&&!savedDockFundo&&GetWindowDisplayAffinity(f,&prevAffFundo)){
    if(SetWindowDisplayAffinity(f,WDA_EXCLUDEFROMCAPTURE))savedDockFundo=true;
   }
   if(savedDockHwnd||savedDockFundo)DwmFlush();
  }else{
   if(savedDockHwnd){HWND d=dock::Hwnd();if(d&&IsWindow(d))SetWindowDisplayAffinity(d,prevAffHwnd);savedDockHwnd=false;}
   if(savedDockFundo){HWND f=dock::Fundo();if(f&&IsWindow(f))SetWindowDisplayAffinity(f,prevAffFundo);savedDockFundo=false;}
  }
 }
 IDCompositionSurface* CaptureScreenSurface(){
  if(width<=0||height<=0)return nullptr;
  BITMAPINFO bi{};bi.bmiHeader={sizeof(BITMAPINFOHEADER),width,-height,1,32,BI_RGB};
  HDC screen=GetDC(nullptr);if(!screen)return nullptr;
  HDC mem=CreateCompatibleDC(screen);
  void* bits=nullptr;HBITMAP bmp=mem?CreateDIBSection(screen,&bi,DIB_RGB_COLORS,&bits,nullptr,0):nullptr;
  bool captured=false,uploaded=false;
  IDCompositionSurface* surf=nullptr;
  if(bmp&&bits){
   HGDIOBJ old=SelectObject(mem,bmp);
   if(old&&old!=HGDI_ERROR){
    captured=BitBlt(mem,0,0,width,height,screen,vx,vy,SRCCOPY|CAPTUREBLT)!=FALSE;
    SelectObject(mem,old);
   }
   if(captured){
    auto* bytes=static_cast<BYTE*>(bits);
    for(size_t i=3,n=(size_t)width*height*4;i<n;i+=4)bytes[i]=255;
    surf=ui::CompSurface(width,height,[&](ID2D1DeviceContext* dc){
     ID2D1Bitmap* image=nullptr;
     auto props=D2D1::BitmapProperties(D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM,D2D1_ALPHA_MODE_PREMULTIPLIED),96,96);
     if(SUCCEEDED(dc->CreateBitmap(D2D1::SizeU(width,height),bits,width*4,props,&image))&&image){
      dc->DrawBitmap(image,D2D1::RectF(0,0,(float)width,(float)height));image->Release();uploaded=true;
     }
    });
    SecureZeroMemory(bits,(size_t)width*height*4);
   }
  }
  if(bmp)DeleteObject(bmp);if(mem)DeleteDC(mem);ReleaseDC(nullptr,screen);
  if(!captured||!uploaded||!surf){if(surf)surf->Release();return nullptr;}
  return surf;
 }
 void Stop(){
  ExcludeDockCapture(false);
  HWND h=wnd;wnd=nullptr;active=false;playingAnim=false;
  if(h){KillTimer(h,Timer);ShowWindow(h,SW_HIDE);}
  if(target)target->SetRoot(nullptr);
  if(target)if(auto* dev=ui::Comp())dev->Commit();
  if(inVisual){inVisual->Release();inVisual=nullptr;}
  if(outVisual){outVisual->Release();outVisual=nullptr;}
  if(stripVisual){stripVisual->Release();stripVisual=nullptr;}
  if(bgVisual){bgVisual->Release();bgVisual=nullptr;}
  if(rootVisual){rootVisual->Release();rootVisual=nullptr;}
  if(inSurface){inSurface->Release();inSurface=nullptr;}
  if(outSurface){outSurface->Release();outSurface=nullptr;}
  if(bgSurface){bgSurface->Release();bgSurface=nullptr;}
  if(target){target->Release();target=nullptr;}
  if(h){auto& own=apps::ours;own.erase(std::remove(own.begin(),own.end(),h),own.end());DestroyWindow(h);}
 }
 LRESULT CALLBACK Proc(HWND h,UINT m,WPARAM w,LPARAM l){
  if(m==WM_NCHITTEST)return HTTRANSPARENT;
  if(m==WM_MOUSEACTIVATE)return MA_NOACTIVATE;
  if(m==WM_TIMER&&w==Timer){Stop();return 0;}
  if(m==WM_DISPLAYCHANGE||m==WM_CANCELMODE){Stop();return 0;}
  return DefWindowProcW(h,m,w,l);
 }
 bool Prepare(int dir){
  Stop();
  if(!dir||bloqueio::Active()||jogo::Ativo()||missioncontrol::IsOpen())return false;
  RECT r{GetSystemMetrics(SM_XVIRTUALSCREEN),GetSystemMetrics(SM_YVIRTUALSCREEN),0,0};
  int w=GetSystemMetrics(SM_CXVIRTUALSCREEN),h=GetSystemMetrics(SM_CYVIRTUALSCREEN);
  if(!spaceslide::Dimensions(w,h))return false;
  r.right=r.left+w;r.bottom=r.top+h;
  vx=r.left;vy=r.top;width=w;height=h;direction=dir;
  UINT dpi=GetDpiForSystem();if(!dpi)dpi=96;
  gapPx=MulDiv(spaceslide::GapDip,(int)dpi,96);
  auto start=GetTickCount64();
  auto* dev=ui::Comp();if(!dev)return false;
  ExcludeDockCapture(true);
  outSurface=CaptureScreenSurface();
  if(!outSurface){Stop();Log(L"spaces: conveyor out snapshot unavailable");return false;}
  bgSurface=ui::CompSurface(1,1,[&](ID2D1DeviceContext* dc){
   ID2D1SolidColorBrush* br=nullptr;
   if(SUCCEEDED(dc->CreateSolidColorBrush(D2D1::ColorF(0,0,0,1),&br))&&br){
    dc->FillRectangle(D2D1::RectF(0,0,1,1),br);br->Release();
   }
  });
  if(!bgSurface){Stop();return false;}
  if(GetTickCount64()-start>450){Stop();Log(L"spaces: conveyor capture exceeded latency budget");return false;}
  HINSTANCE hi=GetModuleHandleW(nullptr);WNDCLASSW wc{};
  wc.lpfnWndProc=Proc;wc.hInstance=hi;wc.lpszClassName=L"ShellSpaceTransitionLocal";
  RegisterClassW(&wc);
  wnd=CreateWindowExW(WS_EX_TOPMOST|WS_EX_TOOLWINDOW|WS_EX_NOACTIVATE|WS_EX_TRANSPARENT|WS_EX_NOREDIRECTIONBITMAP,
      wc.lpszClassName,L"",WS_POPUP,r.left,r.top,w,h,nullptr,nullptr,hi,nullptr);
  if(!wnd){Stop();return false;}
  apps::ours.push_back(wnd);
  SetWindowDisplayAffinity(wnd,WDA_EXCLUDEFROMCAPTURE);
  HRESULT hr=dev->CreateTargetForHwnd(wnd,TRUE,&target);
  if(SUCCEEDED(hr))hr=dev->CreateVisual(&rootVisual);
  if(SUCCEEDED(hr))hr=dev->CreateVisual(&bgVisual);
  if(SUCCEEDED(hr))hr=dev->CreateVisual(&stripVisual);
  if(SUCCEEDED(hr))hr=dev->CreateVisual(&outVisual);
  if(SUCCEEDED(hr))hr=bgVisual->SetContent(bgSurface);
  if(SUCCEEDED(hr)){
   IDCompositionMatrixTransform* xform=nullptr;
   if(SUCCEEDED(dev->CreateMatrixTransform(&xform))&&xform){
    D2D1_MATRIX_3X2_F m=D2D1::Matrix3x2F::Scale((float)w,(float)h);
    xform->SetMatrix(m);
    bgVisual->SetTransform(xform);
    xform->Release();
   }
  }
  if(SUCCEEDED(hr))hr=outVisual->SetContent(outSurface);
  if(SUCCEEDED(hr))hr=stripVisual->AddVisual(outVisual,FALSE,nullptr);
  if(SUCCEEDED(hr))hr=rootVisual->AddVisual(bgVisual,FALSE,nullptr);
  if(SUCCEEDED(hr))hr=rootVisual->AddVisual(stripVisual,TRUE,bgVisual);
  if(SUCCEEDED(hr))hr=target->SetRoot(rootVisual);
  if(SUCCEEDED(hr))hr=dev->Commit();
  if(FAILED(hr)||!SetTimer(wnd,Timer,1200,nullptr)){
   Stop();Log(L"spaces: conveyor setup failed hr=0x%08X",(unsigned)hr);return false;
  }
  PlaceBelowDock();
  active=true;
  Log(L"spaces: conveyor prepared %dx%d dir=%d gap=%d elapsed=%llu ms",w,h,dir,gapPx,GetTickCount64()-start);
  return true;
 }
 bool Play(){
  if(!active||!wnd||!stripVisual||!IsWindowVisible(wnd)){Stop();return false;}
  DWORD cloak=0;
  if(FAILED(DwmGetWindowAttribute(wnd,DWMWA_CLOAKED,&cloak,sizeof(cloak)))||cloak){
   Log(L"spaces: conveyor unavailable on destination cloak=%u",cloak);Stop();return false;
  }
  IVirtualDesktopManager* pub=nullptr;BOOL here=FALSE;
  HRESULT hr=CoCreateInstance(CLSID_VirtualDesktopManager,nullptr,CLSCTX_ALL,IID_PPV_ARGS(&pub));
  if(SUCCEEDED(hr)&&pub){hr=pub->IsWindowOnCurrentVirtualDesktop(wnd,&here);pub->Release();}
  if(FAILED(hr)||!here){Log(L"spaces: conveyor overlay not on destination");Stop();return false;}
  DwmFlush();
  inSurface=CaptureScreenSurface();
  ExcludeDockCapture(false);
  auto* dev=ui::Comp();
  if(!inSurface||!dev){Stop();return false;}
  hr=dev->CreateVisual(&inVisual);
  int stride=width+gapPx;
  if(SUCCEEDED(hr))hr=inVisual->SetContent(inSurface);
  if(SUCCEEDED(hr))hr=inVisual->SetOffsetX((float)(-direction*stride));
  if(SUCCEEDED(hr))hr=stripVisual->AddVisual(inVisual,FALSE,nullptr);
  IDCompositionAnimation* anim=nullptr;
  if(SUCCEEDED(hr))hr=dev->CreateAnimation(&anim);
  auto curve=spaceslide::Ease(direction,stride);
  if(SUCCEEDED(hr))hr=anim->AddCubic(0,0,curve.linear,curve.quadratic,curve.cubic);
  if(SUCCEEDED(hr))hr=anim->End(spaceslide::Duration,curve.end);
  if(SUCCEEDED(hr))hr=stripVisual->SetOffsetX(anim);
  if(anim)anim->Release();
  PlaceBelowDock();
  if(SUCCEEDED(hr))hr=dev->Commit();
  if(FAILED(hr)||!SetTimer(wnd,Timer,(UINT)(spaceslide::Duration*1000)+60,nullptr)){
   Log(L"spaces: conveyor start failed hr=0x%08X",(unsigned)hr);Stop();return false;
  }
  playingAnim=true;
  Log(L"spaces: conveyor compositor committed dir=%d stride=%d duration=%d ms",direction,stride,(int)(spaceslide::Duration*1000));
  return true;
 }
}

ULONGLONG lastSwitch=0,visualSwitchUntil=0;
bool AnimatedSwitch(IVDMI* m,IVD* d){
 BOOL animations=TRUE;BOOL queried=SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION,0,&animations,0);
 ULONGLONG started=GetTickCount64();
 const bool remote=GetSystemMetrics(SM_REMOTESESSION)!=0;
 const bool conveyorRequested=shell::Setting(L"spaces_conveyor",L"1")==L"1";
 const bool remoteRequested=remote&&shell::Setting(L"spaces_animate_remote_local",L"1")==L"1";
 const bool motion=spacemotion::RequestNative(anim::reduceMotion,queried!=FALSE,animations!=FALSE,remote,remoteRequested);
 const bool local=spaceslide::UseLocal(anim::reduceMotion,queried!=FALSE,animations!=FALSE,remote,conveyorRequested);
 bool prepared=false;
 if(remoteSlide::active)remoteSlide::Stop();
 GUID to{};bool hasTo=SUCCEEDED(d->GetID(&to));
 if(local){
  GUID from{};IVD* current=nullptr;
  if(SUCCEEDED(m->GetCurrentDesktop(&current))&&current){
   auto currentHr=current->GetID(&from);current->Release();
   if(SUCCEEDED(currentHr)&&hasTo){
    IObjectArray* arr=nullptr;int a=-1,b=-1;
    if(SUCCEEDED(m->GetDesktops(&arr))&&arr){
     UINT n=0;if(SUCCEEDED(arr->GetCount(&n))&&n<=64)for(UINT i=0;i<n;i++){
      IVD* item=nullptr;
      if(SUCCEEDED(arr->GetAt(i,IID_IVD,(void**)&item))&&item){
       GUID id{};if(SUCCEEDED(item->GetID(&id))){if(IsEqualGUID(id,from))a=(int)i;if(IsEqualGUID(id,to))b=(int)i;}
       item->Release();
      }
     }
     arr->Release();
    }
    if(a>=0&&b>=0)prepared=remoteSlide::Prepare(spaceslide::Direction(a,b));
    else Log(L"spaces: conveyor direction unresolved");
   }
  }
 }
 if(hasTo){
  std::wstring nextWall=mesas::WallpaperForDesktop(to);
  mesa::WallpaperNow(nextWall);
 }
 if(motion)visualSwitchUntil=GetTickCount64()+450;
 HRESULT hr=prepared?m->SwitchDesktop(d):motion?AnimateGuarded(m,d):E_NOTIMPL;
 if(prepared){
  bool playing=SUCCEEDED(hr)&&remoteSlide::Play();
  if(!playing)remoteSlide::Stop();
  visualSwitchUntil=playing?GetTickCount64()+450:0;
 }else if(motion&&SUCCEEDED(hr))visualSwitchUntil=GetTickCount64()+450;
 else visualSwitchUntil=0;
 Log(L"spaces: animated switch query=%d enabled=%d remote=%d reduce=%d requested=%d local=%d abi=%d hr=0x%08X elapsed=%llu ms",queried,animations,remote,anim::reduceMotion,motion,prepared,DesktopABI(),(unsigned)hr,GetTickCount64()-started);
 if(FAILED(hr)){
    hr=m->SwitchDesktop(d);
    Log(L"spaces: nonanimated fallback hr=0x%08X",(unsigned)hr);
 }
 if(SUCCEEDED(hr)){lastSwitch=GetTickCount64();SuppressDesktopLabel(DesktopLabel(d));}
 return SUCCEEDED(hr);
}
std::vector<GUID> RegistryIds() {
    std::vector<GUID> out;
    BYTE ids[16 * 64]; DWORD cb = sizeof(ids);
    if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\VirtualDesktops", L"VirtualDesktopIDs",
                     RRF_RT_REG_BINARY, nullptr, ids, &cb) == ERROR_SUCCESS)
        for (DWORD i = 0; i + 16 <= cb; i += 16) { GUID g; memcpy(&g, ids + i, 16); out.push_back(g); }
    return out;
}

// a interface interna, conferida contra o registro; nullptr se não der para confiar nela
IVDMI* Open(std::vector<IVD*>& desks) {
    desks.clear();
    if(!DesktopABI())return nullptr;
    if (mesa::Standalone()) return nullptr;  // a interface é do Explorador: sem ele não há mesas virtuais
    IServiceProvider* sp = nullptr;
    if (FAILED(CoCreateInstance(CLSID_ImmersiveShell, nullptr, CLSCTX_LOCAL_SERVER, IID_PPV_ARGS(&sp))) || !sp) return nullptr;
    IVDMI* m = nullptr;
    HRESULT hr = sp->QueryService(CLSID_VDMInternal, IID_IVDMI, (void**)&m);
    sp->Release();
    if (FAILED(hr) || !m) { Log(L"mesas: interface interna indisponível (0x%08X); usando atalhos", (unsigned)hr); return nullptr; }
    auto reg = RegistryIds();
    UINT n = 0;
    IObjectArray* arr = nullptr;
    bool ok = SUCCEEDED(m->GetCount(&n)) && n == reg.size() && n > 0 && SUCCEEDED(m->GetDesktops(&arr)) && arr;
    if (ok) {
        UINT c = 0; arr->GetCount(&c);
        ok = c == n;
        for (UINT i = 0; ok && i < c; i++) {
            IVD* d = nullptr;
            if (FAILED(arr->GetAt(i, IID_IVD, (void**)&d)) || !d) { ok = false; break; }
            GUID g{};
            if (FAILED(d->GetID(&g)) || memcmp(&g, &reg[i], sizeof(GUID))) ok = false;
            desks.push_back(d);
        }
    }
    if (arr) arr->Release();
    if (!ok) {
        Log(L"mesas: interface interna não confere com o registro; usando atalhos");
        for (auto* d : desks) d->Release();
        desks.clear();
        m->Release();
        return nullptr;
    }
    return m;
}

// a "vista" de uma janela (o que a interface das mesas move); IID estável do Windows 10 ao 11 25H2
const IID IID_IAVC = { 0x1841C6D7, 0x4F9D, 0x42C0, { 0xAF, 0x41, 0x87, 0x47, 0x53, 0x8F, 0x10, 0xE5 } };
struct IAVC : IUnknown {
    virtual HRESULT STDMETHODCALLTYPE GetViews(IObjectArray** a) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetViewsByZOrder(IObjectArray** a) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetViewsByAppUserModelId(PCWSTR id, IObjectArray** a) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetViewForHwnd(HWND h, IUnknown** view) = 0;
};

const CLSID CLSID_Pins={0xB5A399E7,0x1C87,0x46B8,{0x88,0xE9,0xFC,0x57,0x47,0xB1,0x71,0xBD}};
const IID IID_Pins={0x4CE81583,0x1E4C,0x4632,{0xA6,0x21,0x07,0xA5,0x35,0x43,0x14,0x8F}};
struct IPins:IUnknown{
 virtual HRESULT STDMETHODCALLTYPE IsAppIdPinned(PCWSTR,BOOL*)=0;
 virtual HRESULT STDMETHODCALLTYPE PinAppID(PCWSTR)=0;
 virtual HRESULT STDMETHODCALLTYPE UnpinAppID(PCWSTR)=0;
 virtual HRESULT STDMETHODCALLTYPE IsViewPinned(IUnknown*,BOOL*)=0;
 virtual HRESULT STDMETHODCALLTYPE PinView(IUnknown*)=0;
 virtual HRESULT STDMETHODCALLTYPE UnpinView(IUnknown*)=0;
};
struct Access {
 IServiceProvider* sp=nullptr;IAVC* views=nullptr;IPins* pins=nullptr;IVirtualDesktopManager* pub=nullptr;
 Access(){if(SUCCEEDED(CoCreateInstance(CLSID_ImmersiveShell,nullptr,CLSCTX_LOCAL_SERVER,IID_PPV_ARGS(&sp)))&&sp){sp->QueryService(IID_IAVC,IID_IAVC,(void**)&views);sp->QueryService(CLSID_Pins,IID_Pins,(void**)&pins);}CoCreateInstance(CLSID_VirtualDesktopManager,nullptr,CLSCTX_ALL,IID_PPV_ARGS(&pub));}
 ~Access(){if(pub)pub->Release();if(pins)pins->Release();if(views)views->Release();if(sp)sp->Release();}
 IUnknown* View(HWND h){IUnknown* v=nullptr;if(views)views->GetViewForHwnd(h,&v);return v;}
};
int Index(const std::vector<IVD*>& d,const GUID& id){for(int i=0;i<(int)d.size();i++){GUID g{};if(SUCCEEDED(d[i]->GetID(&g))&&IsEqualGUID(g,id))return i;}return -1;}
int Current(IVDMI* m,const std::vector<IVD*>& d){IVD* c=nullptr;GUID id{};if(FAILED(m->GetCurrentDesktop(&c))||!c)return -1;auto hr=c->GetID(&id);c->Release();return SUCCEEDED(hr)?Index(d,id):-1;}
constexpr wchar_t SpaceNativeProp[]=L"WacOSSpaceNativeLocal";
bool MarkNative(HWND h){
    auto owner=FindWindowW(L"ShellMensagens",nullptr);
    return owner&&SetPropW(h,SpaceNativeProp,owner);
}
void ClearNative(HWND h){if(IsWindow(h))RemovePropW(h,SpaceNativeProp);}
constexpr wchar_t SpaceFrameProp[]=L"WacOS.SpaceFrame.v1";
bool Maxed(HWND h){return IsZoomed(h)||GetPropW(h,L"MacJanelaAmpliada")||GetPropW(h,SpaceFrameProp);}
void ClearSpaceFrameProp(HWND h){
    if(!h||!IsWindow(h))return;
    if(RemovePropW(h,SpaceFrameProp)){
        DWORD corner=DWMWCP_DEFAULT;
        DwmSetWindowAttribute(h,DWMWA_WINDOW_CORNER_PREFERENCE,&corner,sizeof(corner));
    }
}
bool ApplySpaceFrame(HWND h,RECT& savedOut,bool& hasSavedOut){
    if(!h||!IsWindow(h)||IsIconic(h)||IsHungAppWindow(h))return false;
    HMONITOR hm=MonitorFromWindow(h,MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{sizeof(mi)};
    if(!GetMonitorInfoW(hm,&mi))return false;
    if(!hasSavedOut){
        WINDOWPLACEMENT wp{sizeof(wp)};
        if(GetWindowPlacement(h,&wp)){
            RECT r=wp.rcNormalPosition;
            if(!(GetWindowLongPtrW(h,GWL_EXSTYLE)&WS_EX_TOOLWINDOW))
                OffsetRect(&r,mi.rcWork.left-mi.rcMonitor.left,mi.rcWork.top-mi.rcMonitor.top);
            if(r.right-r.left>=160&&r.bottom-r.top>=120){savedOut=r;hasSavedOut=true;}
        }
    }
    SetPropW(h,SpaceFrameProp,(HANDLE)1);
    if(IsZoomed(h))ShowWindow(h,SW_RESTORE);
    if(IsZoomed(h))return false;
    RECT wr{},vis{};
    if(!GetWindowRect(h,&wr))return false;
    if(FAILED(DwmGetWindowAttribute(h,DWMWA_EXTENDED_FRAME_BOUNDS,&vis,sizeof(vis))))vis=wr;
    RECT box{};
    if(GetPropW(h,L"MacJanela")&&GetWindowRgnBox(h,&box)!=ERROR&&box.right>box.left)
        vis={wr.left+box.left,wr.top+box.top,wr.left+box.right,wr.top+box.bottom};
    int inL=std::clamp<int>(vis.left-wr.left,0,24);
    int inT=std::clamp<int>(vis.top-wr.top,0,24);
    int inR=std::clamp<int>(wr.right-vis.right,0,24);
    int inB=std::clamp<int>(wr.bottom-vis.bottom,0,24);
    RECT mon=mi.rcMonitor;
    int x=mon.left-inL,y=mon.top-inT;
    int w=(mon.right-mon.left)+inL+inR,hh=(mon.bottom-mon.top)+inT+inB;
    DWORD corner=DWMWCP_DONOTROUND;
    DwmSetWindowAttribute(h,DWMWA_WINDOW_CORNER_PREFERENCE,&corner,sizeof(corner));
    SetWindowPos(h,nullptr,x,y,w,hh,SWP_NOZORDER|SWP_NOACTIVATE|SWP_NOOWNERZORDER|SWP_FRAMECHANGED);
    return true;
}
void RestoreSpaceFrame(HWND h,const RECT& saved,bool hasSaved){
    if(!h||!IsWindow(h))return;
    bool hadProp=RemovePropW(h,SpaceFrameProp)!=nullptr;
    if(hadProp){
        DWORD corner=DWMWCP_DEFAULT;
        DwmSetWindowAttribute(h,DWMWA_WINDOW_CORNER_PREFERENCE,&corner,sizeof(corner));
    }
    if(IsIconic(h))return;
    if(IsZoomed(h))ShowWindow(h,SW_RESTORE);
    HMONITOR hm=MonitorFromWindow(h,MONITOR_DEFAULTTONEAREST);
    RECT work=shell::WorkAreaFor(hm);
    RECT r=saved;
    bool useRect=hadProp&&hasSaved&&r.right-r.left>=160&&r.bottom-r.top>=120;
    if(!useRect&&GetWindowRect(h,&r)&&(r.top<work.top))useRect=true;
    if(useRect&&work.right>work.left&&work.bottom>work.top){
        LONG w=std::min<LONG>(r.right-r.left,work.right-work.left);
        LONG hh=std::min<LONG>(r.bottom-r.top,work.bottom-work.top);
        LONG x=std::clamp<LONG>(r.left,work.left,std::max<LONG>(work.left,work.right-w));
        LONG y=std::clamp<LONG>(r.top,work.top,std::max<LONG>(work.top,work.bottom-hh));
        SetWindowPos(h,nullptr,x,y,w,hh,SWP_NOZORDER|SWP_NOACTIVATE|SWP_NOOWNERZORDER|SWP_FRAMECHANGED|SWP_ASYNCWINDOWPOS);
    }else if(hadProp){
        ShowWindowAsync(h,SW_RESTORE);
    }
}
bool Candidate(HWND h){
 if(!h||!IsWindow(h)||!IsWindowVisible(h)||IsIconic(h)||GetAncestor(h,GA_ROOT)!=h||GetWindow(h,GW_OWNER)||shell::Nossa(h)||apps::IsShellWindow(h)||palco::Estacionada(h))return false;
 LONG_PTR style=GetWindowLongPtrW(h,GWL_STYLE),ex=GetWindowLongPtrW(h,GWL_EXSTYLE);
 if(style&WS_CHILD||ex&(WS_EX_TOOLWINDOW|WS_EX_NOACTIVATE|WS_EX_TOPMOST))return false;
 if(!(style&WS_MAXIMIZEBOX)&&!GetPropW(h,L"MacJanela"))return false;
 if(!apps::IsAppWindow(h))return false;
 wchar_t cls[100]{};GetClassNameW(h,cls,100);if(mesa::IsDeskClass(cls)||!wcscmp(cls,L"Shell_TrayWnd")||!wcscmp(cls,L"Shell_SecondaryTrayWnd"))return false;
 DWORD cloak=0;DwmGetWindowAttribute(h,DWMWA_CLOAKED,&cloak,sizeof(cloak));return !cloak;
}
struct Space {HWND window;DWORD pid;GUID origin,desk;unsigned cleanupSwitchAttempts=0,cleanupChecks=0;RECT savedRect{};bool hasSavedRect=false,framed=false;unsigned frameTries=0;};
std::vector<Space> spaces;
std::vector<Space> cleanup;
struct SplitMember {HWND h=nullptr;DWORD pid=0;RECT original{},goal{},outer{};bool moved=false,placed=false,done=false;ULONGLONG restoreAt=0;};
struct SplitState {SplitMember member[2];GUID origin{},desk{};HMONITOR monitor=nullptr;POINT mins[2]{};GUID token{};ULONGLONG deadline=0,retry=0;bool entering=false,leaving=false,active=false,resizing=false;};
SplitState pairSpace;
HWND splitDivider=nullptr;
bool dividerDrag=false;
LONG dividerX=0;
bool IsPairMember(HWND h){for(auto& x:pairSpace.member)if(h&&x.h==h&&!x.done){DWORD pid=0;if(IsWindow(h)&&GetWindowThreadProcessId(h,&pid)&&pid==x.pid)return true;}return false;}

struct Entry {Space s{};ULONGLONG deadline=0;};
Entry entering;
struct PreviewData{DWORD pid=0;ULONGLONG at=0;UINT w=0,h=0;std::vector<BYTE> pixels;};
struct PreviewJob{HWND h=nullptr;DWORD pid=0;RECT src{};PreviewData data;std::atomic<bool> done{false},cancelled{false};};
std::map<HWND,PreviewData> previews;
std::shared_ptr<PreviewJob> previewJob;
std::map<HWND,ULONGLONG> previewAt;

struct Seen {DWORD pid;bool max;};
std::map<HWND,Seen> seen;
std::map<HWND,ULONGLONG> pinned;
bool initialized=false,transition=false;
HWND pending=nullptr;
HWND requested=nullptr;
DWORD requestedPid=0;
ULONGLONG quietUntil=0;
struct RestoreAfterSwitch {HWND h=nullptr;DWORD pid=0;GUID target{};ULONGLONG expires=0;RECT savedRect{};bool hasSavedRect=false;};
RestoreAfterSwitch restoreAfter;
ULONGLONG pendingAt=0;
bool PreviewAllowed(HWND h){DWORD affinity=0;return IsWindow(h)&&(!GetWindowDisplayAffinity(h,&affinity)||!affinity);}
bool Same(HWND h,DWORD pid){DWORD now=0;return IsWindow(h)&&GetWindowThreadProcessId(h,&now)&&now==pid;}
bool MoveView(IVDMI* m,Access& a,HWND h,IVD* target){
 auto* v=a.View(h);if(!v)return false;BOOL can=FALSE;
 bool ok=SUCCEEDED(m->CanViewMoveDesktops(v,&can))&&can&&SUCCEEDED(m->MoveViewToDesktop(v,target));v->Release();return ok;
}
void Free(IVDMI* m, std::vector<IVD*>& desks) {
    for (auto* d : desks) d->Release();
    desks.clear();
    if (m) m->Release();
}

}  // namespace

bool mesas::Switch(int index) {
    std::vector<IVD*> d;
    IVDMI* m = Open(d);
    if (!m) return false;
    bool ok = index >= 0 && index < (int)d.size() && AnimatedSwitch(m,d[index]);
    Free(m, d);
    return ok;
}

bool mesas::SwitchForWindow(HWND h,bool& changed){
    changed=false;if(!IsWindow(h))return false;
    Access a;if(!a.pub)return false;
    BOOL on=FALSE;if(SUCCEEDED(a.pub->IsWindowOnCurrentVirtualDesktop(h,&on))&&on)return true;
    GUID id{};if(FAILED(a.pub->GetWindowDesktopId(h,&id)))return false;
    std::vector<IVD*> d;auto* m=Open(d);if(!m)return false;
    int cur=Current(m,d),to=Index(d,id);
    bool ok=cur>=0&&to>=0&&(cur==to||AnimatedSwitch(m,d[to]));
    changed=ok&&cur!=to;Free(m,d);return ok;
}
bool mesas::SwitchSilent(int index) {
    std::vector<IVD*> d;
    IVDMI* m = Open(d);
    if (!m) return false;
    bool ok = false;
    if (index >= 0 && index < (int)d.size()) {
        GUID to{};
        if (SUCCEEDED(d[index]->GetID(&to))) mesa::WallpaperNow(mesas::WallpaperForDesktop(to));
        ok = SUCCEEDED(m->SwitchDesktop(d[index]));
        if (ok) { lastSwitch = GetTickCount64(); SuppressDesktopLabel(DesktopLabel(d[index])); }
    }
    Free(m, d);
    return ok;
}

bool mesas::MoveDesktop(int fromIndex, int toIndex) {
    std::vector<IVD*> d;
    IVDMI* m = Open(d);
    if (!m) return false;
    bool ok = false;
    if (fromIndex >= 0 && fromIndex < (int)d.size() && toIndex >= 0 && toIndex < (int)d.size()) {
        ok = fromIndex == toIndex || SUCCEEDED(MoveGuarded(m, d[fromIndex], toIndex));
    }
    Free(m, d);
    return ok;
}

bool mesas::IsAppSpace(const GUID& id) {
    for (const auto& sp : spaces) if (IsEqualGUID(sp.desk, id)) return true;
    for (const auto& sp : cleanup) if (IsEqualGUID(sp.desk, id)) return true;
    if (entering.s.window && IsEqualGUID(entering.s.desk, id)) return true;
    if ((pairSpace.active || pairSpace.entering || pairSpace.leaving) && IsEqualGUID(pairSpace.desk, id)) return true;
    return false;
}

std::wstring mesas::WallpaperForDesktop(const GUID& id) {
    std::wstring w = ReadDesktopWallpaperReg(id);
    if (!w.empty()) return w;
    std::wstring def = shell::Setting(L"default_new_space_wallpaper", L"");
    if (!def.empty() && GetFileAttributesW(def.c_str()) != INVALID_FILE_ATTRIBUTES) return def;
    return GlobalWallpaperReg();
}

bool mesas::SetWallpaperForCurrent(const std::wstring& path) {
    std::wstring prevDef = GlobalWallpaperReg();
    if (prevDef.empty()) prevDef = shell::Setting(L"default_new_space_wallpaper", L"");
    bool allSpaces = shell::Setting(L"wallpaper_all_spaces", L"0") == L"1";
    shell::SetSetting(L"default_new_space_wallpaper", path);
    mesa::WallpaperNow(path);
    std::vector<IVD*> d;
    IVDMI* m = Open(d);
    if (!m) return false;
    int cur = Current(m, d);
    HSTRING hs = nullptr;
    bool ok = false;
    if (SUCCEEDED(WindowsCreateString(path.c_str(), (UINT32)path.size(), &hs)) && hs) {
        if (allSpaces) {
            UpdateAllWallpapersGuarded(m, hs);
            for (auto* desk : d) {
                GUID gid{};
                if (SUCCEEDED(desk->GetID(&gid))) WriteDesktopWallpaperReg(gid, path);
                SetWallpaperGuarded(m, desk, hs);
            }
            ok = true;
        } else if (cur >= 0) {
            HSTRING hPrev = nullptr;
            if (!prevDef.empty()) WindowsCreateString(prevDef.c_str(), (UINT32)prevDef.size(), &hPrev);
            for (int i = 0; i < (int)d.size(); i++) {
                if (i == cur) continue;
                GUID gid{};
                if (SUCCEEDED(d[i]->GetID(&gid)) && ReadDesktopWallpaperReg(gid).empty() && hPrev) {
                    WriteDesktopWallpaperReg(gid, prevDef);
                    SetWallpaperGuarded(m, d[i], hPrev);
                }
            }
            if (hPrev) WindowsDeleteString(hPrev);
            GUID cid{};
            if (SUCCEEDED(d[cur]->GetID(&cid))) WriteDesktopWallpaperReg(cid, path);
            SetWallpaperGuarded(m, d[cur], hs);
            ok = true;
        }
        WindowsDeleteString(hs);
    }
    Free(m, d);
    return ok;
}

bool mesas::Create() {
    std::vector<IVD*> d;
    IVDMI* m = Open(d);
    if (!m) return false;
    IVD* nd = nullptr;
    bool ok = SUCCEEDED(CreateGuarded(m,&nd)) && nd;
    if (ok) {
        std::wstring defWall = shell::Setting(L"default_new_space_wallpaper", L"");
        if (defWall.empty()) defWall = GlobalWallpaperReg();
        if (!defWall.empty()) {
            GUID ng{};
            if (SUCCEEDED(nd->GetID(&ng))) WriteDesktopWallpaperReg(ng, defWall);
            HSTRING hs = nullptr;
            if (SUCCEEDED(WindowsCreateString(defWall.c_str(), (UINT32)defWall.size(), &hs)) && hs) {
                SetWallpaperGuarded(m, nd, hs);
                WindowsDeleteString(hs);
            }
        }
    }
    if (nd) nd->Release();
    Free(m, d);
    return ok;
}

bool mesas::MoveWindow(HWND h, int index) {
    std::vector<IVD*> d;
    IVDMI* m = Open(d);
    bool ok = false;
    if (m && index >= 0 && index < (int)d.size()) {
        IServiceProvider* sp = nullptr;
        if (SUCCEEDED(CoCreateInstance(CLSID_ImmersiveShell, nullptr, CLSCTX_LOCAL_SERVER, IID_PPV_ARGS(&sp))) && sp) {
            IAVC* c = nullptr;
            if (SUCCEEDED(sp->QueryService(IID_IAVC, IID_IAVC, (void**)&c)) && c) {
                IUnknown* view = nullptr;
                HRESULT hr = c->GetViewForHwnd(h, &view);
                if (SUCCEEDED(hr) && view) {
                    hr = m->MoveViewToDesktop(view, d[index]);
                    ok = SUCCEEDED(hr);
                    view->Release();
                }
                if (!ok) Log(L"mesas: mover janela falhou (0x%08X)", (unsigned)hr);
                c->Release();
            }
            sp->Release();
        }
    }
    Free(m, d);
    if (!ok) {  // a API pública (só funciona com janelas do próprio Shell, mas não custa tentar)
        auto ids = RegistryIds();
        IVirtualDesktopManager* vdm = nullptr;
        if (index >= 0 && index < (int)ids.size() && SUCCEEDED(CoCreateInstance(CLSID_VirtualDesktopManager, nullptr, CLSCTX_ALL, IID_PPV_ARGS(&vdm))) && vdm) {
            ok = SUCCEEDED(vdm->MoveWindowToDesktop(h, ids[index]));
            vdm->Release();
        }
    }
    return ok;
}

bool mesas::Remove(int index) {
    std::vector<IVD*> d;
    IVDMI* m = Open(d);
    if (!m) return false;
    bool ok = false;
    if (index >= 0 && index < (int)d.size() && d.size() > 1) {
        IVD* fallback = d[index > 0 ? index - 1 : 1];  // as janelas vão para a mesa vizinha, como no Mac
        ok = SUCCEEDED(RemoveGuarded(m,d[index],fallback));
    }
    Free(m, d);
    return ok;
}

namespace {
bool KnownUnregisteredInputSurface(HWND h,HRESULT hr){
 if(hr!=TYPE_E_ELEMENTNOTFOUND)return false;
 DWORD cloak=0;
 if(FAILED(DwmGetWindowAttribute(h,DWMWA_CLOAKED,&cloak,sizeof(cloak)))||!(cloak&DWM_CLOAKED_SHELL))return false;
 wchar_t cls[64]{};GetClassNameW(h,cls,64);
 if(wcscmp(cls,L"Windows.UI.Core.CoreWindow"))return false;
 DWORD pid=0;if(!GetWindowThreadProcessId(h,&pid))return false;
 HANDLE process=OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION,FALSE,pid);
 if(!process)return false;
 wchar_t path[1024]{};DWORD length=_countof(path);
 bool ok=QueryFullProcessImageNameW(process,0,path,&length)!=FALSE;CloseHandle(process);
 wchar_t windows[MAX_PATH]{};UINT n=GetWindowsDirectoryW(windows,_countof(windows));
 if(!ok||!n||n>=_countof(windows))return false;
 return spacevacancy::KnownInputSurface(hr,cloak,cls,path,windows);
}
bool EmptyDesk(Access& a,const GUID& desk){
 // Only remove a desktop created by this session, never if another real visible app window is on it.
 // Ignore hidden/helper/IME/tool/owned windows and elevated windows (FAILED hr) — RemoveDesktop migrates any strays to fallback.
 if(!a.pub)return false;
 struct Check{IVirtualDesktopManager* pub;GUID id;bool occupied;};Check c{a.pub,desk,false};
 EnumWindows([](HWND h,LPARAM l)->BOOL{auto& c=*reinterpret_cast<Check*>(l);if(shell::Nossa(h)||apps::IsShellWindow(h))return TRUE;
  if(!IsWindowVisible(h)&&!IsIconic(h))return TRUE;
  if(GetWindow(h,GW_OWNER))return TRUE;
  LONG_PTR ex=GetWindowLongPtrW(h,GWL_EXSTYLE);
  if(ex&(WS_EX_TOOLWINDOW|WS_EX_NOACTIVATE))return TRUE;
  DWORD pid=0;GetWindowThreadProcessId(h,&pid);
  if(pid==GetCurrentProcessId())return TRUE;
  GUID id{};auto hr=c.pub->GetWindowDesktopId(h,&id);
  if(SUCCEEDED(hr)&&IsEqualGUID(id,c.id)){
   wchar_t cls[80]{};GetClassNameW(h,cls,80);
   Log(L"spaces: vacancy blocker class=%ls hr=0x%08X registered=1",cls,(unsigned)hr);
   c.occupied=true;return FALSE;
  }return TRUE;},(LPARAM)&c);
 return !c.occupied;
}
// Experimental fixed-ratio Split View. Only ordinary, resizable, non-maximized
// top-level windows qualify. All desktop mutations use the existing validated ABI.
bool RegistryCurrent(GUID& id);
// Recovery is same-session only, guarded by a unique property on each original HWND.
struct PairJournalMember {UINT_PTR hwnd;DWORD pid;RECT original;};
struct PairJournal {DWORD magic,version,session;GUID token,origin,desk;PairJournalMember member[2];};
constexpr DWORD PairMagic=0x53564357;
std::wstring PairJournalPath(){
 PWSTR base=nullptr;if(FAILED(SHGetKnownFolderPath(FOLDERID_LocalAppData,0,nullptr,&base)))return {};
 std::wstring dir=std::wstring(base)+L"\\WacOSMetrics";CoTaskMemFree(base);
 if(!CreateDirectoryW(dir.c_str(),nullptr)&&GetLastError()!=ERROR_ALREADY_EXISTS)return {};
 return dir+L"\\split-recovery-v1.bin";
}
std::wstring PairToken(const GUID& token){
 wchar_t g[40]{};if(!StringFromGUID2(token,g,40))return {};
 return std::wstring(L"WacOSSplitRecoveryLocal")+g;
}
bool PairIdentity(const SplitState& p,const SplitMember& x){
 auto prop=PairToken(p.token);
 return !prop.empty()&&Same(x.h,x.pid)&&GetPropW(x.h,prop.c_str())==(HANDLE)1;
}
void ForgetPair(SplitState& p){
 auto prop=PairToken(p.token);
 for(auto& x:p.member)if(PairIdentity(p,x))RemovePropW(x.h,prop.c_str());
 auto path=PairJournalPath();if(!path.empty())DeleteFileW(path.c_str());
}
bool SavePair(SplitState& p){
 auto path=PairJournalPath();if(path.empty()||GetFileAttributesW(path.c_str())!=INVALID_FILE_ATTRIBUTES)return false;
 if(FAILED(CoCreateGuid(&p.token)))return false;
 auto prop=PairToken(p.token);if(prop.empty())return false;
 PairJournal j{};j.magic=PairMagic;j.version=1;j.token=p.token;j.origin=p.origin;j.desk=p.desk;
 if(!ProcessIdToSessionId(GetCurrentProcessId(),&j.session))return false;
 for(int i=0;i<2;i++){
  auto& x=p.member[i];
  if(!Same(x.h,x.pid)||!SetPropW(x.h,prop.c_str(),(HANDLE)1)){
   for(auto& y:p.member)if(PairIdentity(p,y))RemovePropW(y.h,prop.c_str());return false;
  }
  j.member[i]={(UINT_PTR)x.h,x.pid,x.original};
 }
 auto temp=path+L".tmp";
 HANDLE f=CreateFileW(temp.c_str(),GENERIC_WRITE,0,nullptr,CREATE_ALWAYS,FILE_ATTRIBUTE_NORMAL,nullptr);
 DWORD n=0;bool ok=f!=INVALID_HANDLE_VALUE&&WriteFile(f,&j,sizeof(j),&n,nullptr)&&n==sizeof(j)&&FlushFileBuffers(f);
 if(f!=INVALID_HANDLE_VALUE)CloseHandle(f);
 if(ok)ok=MoveFileExW(temp.c_str(),path.c_str(),MOVEFILE_WRITE_THROUGH)!=FALSE;
 if(!ok){DeleteFileW(temp.c_str());for(auto& x:p.member)if(PairIdentity(p,x))RemovePropW(x.h,prop.c_str());}
 return ok;
}
void LoadPair(){
 auto path=PairJournalPath();if(path.empty())return;
 HANDLE f=CreateFileW(path.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr);
 if(f==INVALID_HANDLE_VALUE)return;
 PairJournal j{};DWORD n=0;LARGE_INTEGER size{};
 bool ok=GetFileSizeEx(f,&size)&&size.QuadPart==sizeof(j)&&ReadFile(f,&j,sizeof(j),&n,nullptr)&&n==sizeof(j);
 CloseHandle(f);DWORD session=0;ProcessIdToSessionId(GetCurrentProcessId(),&session);
 if(!ok||j.magic!=PairMagic||j.version!=1||j.session!=session||
    IsEqualGUID(j.token,GUID_NULL)||IsEqualGUID(j.origin,GUID_NULL)||IsEqualGUID(j.desk,GUID_NULL)||IsEqualGUID(j.origin,j.desk)){
  Log(L"split: journal not applicable; preserved for manual inspection");return;
 }
 SplitState p{};p.token=j.token;p.origin=j.origin;p.desk=j.desk;
 bool live=false;
 for(int i=0;i<2;i++){
  auto& x=p.member[i];auto& y=j.member[i];
  x.h=(HWND)y.hwnd;x.pid=y.pid;x.original=y.original;x.placed=true;
  x.done=!splitpolicy::Valid(x.original)||!PairIdentity(p,x);live|=!x.done;
 }
 if(!live){Log(L"split: no matching recovery windows; journal retained");return;}
 p.leaving=true;pairSpace=p;Log(L"split: same-session recovery journal loaded");
}
void HideDivider(){
 if(splitDivider){
  if(GetCapture()==splitDivider){dividerDrag=false;ReleaseCapture();}
  ShowWindow(splitDivider,SW_HIDE);
 }
 dividerDrag=false;
}
bool PairCandidate(HWND h){
 return Candidate(h)&&!IsHungAppWindow(h)&&!Maxed(h)&&!IsPairMember(h)&&
        (GetWindowLongPtrW(h,GWL_STYLE)&WS_THICKFRAME)&&
        !std::any_of(spaces.begin(),spaces.end(),[&](auto& x){return x.window==h;});
}
bool PairMemberInit(HWND h,SplitMember& x,POINT& minSize){
 if(!PairCandidate(h))return false;
 x.h=h;GetWindowThreadProcessId(h,&x.pid);
 if(!GetWindowRect(h,&x.original)||!splitpolicy::Valid(x.original))return false;
 MINMAXINFO mm{};mm.ptMinTrackSize={GetSystemMetrics(SM_CXMINTRACK),GetSystemMetrics(SM_CYMINTRACK)};
 DWORD_PTR result=0;
 // WM_GETMINMAXINFO contains a pointer: USER marshals this system message.
 if(!SendMessageTimeoutW(h,WM_GETMINMAXINFO,0,(LPARAM)&mm,SMTO_ABORTIFHUNG|SMTO_BLOCK,100,&result))return false;
 minSize={std::max<LONG>(1,mm.ptMinTrackSize.x),std::max<LONG>(1,mm.ptMinTrackSize.y)};
 return true;
}
RECT PairVisible(HWND h,RECT wr){
 RECT v=wr,box{};
 if(FAILED(DwmGetWindowAttribute(h,DWMWA_EXTENDED_FRAME_BOUNDS,&v,sizeof(v))))v=wr;
 if(GetPropW(h,L"MacJanela")&&GetWindowRgnBox(h,&box)!=ERROR&&splitpolicy::Valid(box))
  v={wr.left+box.left,wr.top+box.top,wr.left+box.right,wr.top+box.bottom};
 return v;
}
bool PairPlace(SplitMember& x){
 if(!Same(x.h,x.pid)||IsHungAppWindow(x.h))return false;
 return SetWindowPos(x.h,nullptr,x.outer.left,x.outer.top,x.outer.right-x.outer.left,x.outer.bottom-x.outer.top,
      SWP_NOACTIVATE|SWP_NOZORDER|SWP_ASYNCWINDOWPOS)!=FALSE;
}
bool PairRestoreRequest(SplitMember& x);
bool PairRestore(SplitMember& x){
 if(!Same(x.h,x.pid))return true;
 RECT actual{};auto& original=x.original;
 if(!IsZoomed(x.h)&&!IsIconic(x.h)&&GetWindowRect(x.h,&actual)&&
    abs(actual.left-original.left)<=3&&abs(actual.top-original.top)<=3&&
    abs(actual.right-original.right)<=3&&abs(actual.bottom-original.bottom)<=3)return true;
 if(x.restoreAt&&GetTickCount64()-x.restoreAt<1000)return false;
 x.restoreAt=GetTickCount64();
 PairRestoreRequest(x);return false;
}
bool PairRestoreRequest(SplitMember& x){
 if(!Same(x.h,x.pid))return true;
 if(IsHungAppWindow(x.h))return false;
 if(IsZoomed(x.h)||IsIconic(x.h))ShowWindowAsync(x.h,SW_RESTORE);
 auto& r=x.original;
 return SetWindowPos(x.h,nullptr,r.left,r.top,r.right-r.left,r.bottom-r.top,
       SWP_NOACTIVATE|SWP_NOZORDER|SWP_ASYNCWINDOWPOS)!=FALSE;
}
bool PairOwns(Access& a,HWND h,const GUID& id){
 GUID actual{};return a.pub&&SUCCEEDED(a.pub->GetWindowDesktopId(h,&actual))&&IsEqualGUID(actual,id);
}
void RecoverPair(){
 if(!pairSpace.active&&!pairSpace.entering&&!pairSpace.leaving)return;
 HideDivider();auto& p=pairSpace;p.leaving=true;p.entering=false;p.active=false;p.resizing=false;
 std::vector<IVD*> d;auto* m=Open(d);if(!m)return;
 Access a;int from=Index(d,p.desk),to=Index(d,p.origin),cur=Current(m,d);
 if(!a.pub||cur<0){Free(m,d);return;}
 if(to<0){Log(L"split: original desktop removed; leaving windows untouched");if(!IsEqualGUID(p.token,GUID_NULL))ForgetPair(p);p={};Free(m,d);return;}
 transition=true;
 for(auto& x:p.member){
  if(x.done)continue;
  splitpolicy::Location loc=splitpolicy::Location::Unknown;GUID actual{};
  if(!Same(x.h,x.pid)||(!IsEqualGUID(p.token,GUID_NULL)&&!PairIdentity(p,x)))loc=splitpolicy::Location::Closed;
  else if(SUCCEEDED(a.pub->GetWindowDesktopId(x.h,&actual))){
   loc=IsEqualGUID(actual,p.origin)?splitpolicy::Location::Original:
       IsEqualGUID(actual,p.desk)?splitpolicy::Location::Pair:splitpolicy::Location::Elsewhere;
  }
  switch(splitpolicy::Recover(loc)){
   case splitpolicy::Recovery::Retry:break;
   case splitpolicy::Recovery::LeaveAlone:x.done=true;break;
   case splitpolicy::Recovery::MoveOriginal:
    if(!MoveView(m,a,x.h,d[to])||!PairOwns(a,x.h,p.origin))break;
    [[fallthrough]];
   case splitpolicy::Recovery::RestoreOriginal:
    x.done=!x.placed||PairRestore(x);
    if(x.done)seen[x.h]={x.pid,false};
    break;
  }
 }
 if(p.member[0].done&&p.member[1].done){
  if(from>=0&&cur==from&&EmptyDesk(a,p.desk)){if(!AnimatedSwitch(m,d[to])){transition=false;Free(m,d);return;}cleanup.push_back({nullptr,0,p.origin,p.desk});}
  else if(from>=0&&cur!=from&&EmptyDesk(a,p.desk))RemoveGuarded(m,d[from],d[to]);
  Log(L"split: pair exited or rolled back");if(!IsEqualGUID(p.token,GUID_NULL))ForgetPair(p);p={};quietUntil=GetTickCount64()+1200;
 }
 transition=false;Free(m,d);
}
bool DividerLayout(LONG x,bool commit){
 auto& p=pairSpace;GUID cur{};MONITORINFO mi{sizeof(mi)};
 if(!p.active||!RegistryCurrent(cur)||!IsEqualGUID(cur,p.desk)||!GetMonitorInfoW(p.monitor,&mi))return false;
 RECT goals[2]{};
 if(!splitpolicy::PairAt(mi.rcMonitor,p.mins[0].x,p.mins[1].x,std::max(p.mins[0].y,p.mins[1].y),
    x-mi.rcMonitor.left,goals[0],goals[1]))return false;
 dividerX=goals[0].right;
 if(!commit)return true;
 Access a;
 for(int i=0;i<2;i++){
  auto& m=p.member[i];RECT wr{};
  if(!PairIdentity(p,m)||!PairOwns(a,m.h,p.desk)||!GetWindowRect(m.h,&wr))return false;
  auto v=PairVisible(m.h,wr),g=goals[i];
  m.goal=g;m.outer={g.left-(v.left-wr.left),g.top-(v.top-wr.top),
     g.right+(wr.right-v.right),g.bottom+(wr.bottom-v.bottom)};
  if(!splitpolicy::Valid(m.outer))return false;
 }
 p.active=false;p.entering=true;p.resizing=true;p.deadline=GetTickCount64()+2500;
 for(auto& m:p.member)if(!PairPlace(m)){p.leaving=true;return false;}
 return true;
}
void PositionDivider(){
 if(!splitDivider)return;
 auto& p=pairSpace;
 LONG center=dividerDrag?dividerX:p.member[0].goal.right;
 auto& r=p.member[0].goal;
 LONG w=8,hh=std::min<LONG>(80,r.bottom-r.top);
 RECT want{center-w/2,r.top+(r.bottom-r.top-hh)/2,center-w/2+w,r.top+(r.bottom-r.top-hh)/2+hh},actual{};
 if(!GetWindowRect(splitDivider,&actual)||!EqualRect(&want,&actual)||!IsWindowVisible(splitDivider))
  SetWindowPos(splitDivider,HWND_TOPMOST,want.left,want.top,w,hh,SWP_NOACTIVATE|SWP_SHOWWINDOW);
}
LRESULT CALLBACK DividerProc(HWND h,UINT msg,WPARAM w,LPARAM l){
 switch(msg){
 case WM_MOUSEACTIVATE:return MA_NOACTIVATE;
 case WM_SETCURSOR:SetCursor(LoadCursorW(nullptr,IDC_SIZEWE));return TRUE;
 case WM_LBUTTONDOWN:{
  if(!pairSpace.active)return 0;
  POINT pt{};GetCursorPos(&pt);dividerDrag=DividerLayout(pt.x,false);
  if(dividerDrag)SetCapture(h);return 0;}
 case WM_MOUSEMOVE:if(dividerDrag&&(w&MK_LBUTTON)){POINT pt{};GetCursorPos(&pt);if(DividerLayout(pt.x,false))PositionDivider();}return 0;
 case WM_LBUTTONUP:if(dividerDrag){
  POINT pt{};GetCursorPos(&pt);dividerDrag=false;if(GetCapture()==h)ReleaseCapture();
  if(!DividerLayout(pt.x,true))pairSpace.leaving=true;
  HideDivider();
 }return 0;
 case WM_CAPTURECHANGED:case WM_CANCELMODE:dividerDrag=false;return 0;
 case WM_PAINT:{PAINTSTRUCT ps{};HDC dc=BeginPaint(h,&ps);RECT r{};GetClientRect(h,&r);
  FillRect(dc,&r,(HBRUSH)GetStockObject(BLACK_BRUSH));
  RECT grip{2,r.bottom/2-9,r.right-2,r.bottom/2+9};FillRect(dc,&grip,(HBRUSH)GetStockObject(WHITE_BRUSH));
  EndPaint(h,&ps);return 0;}
 }
 return DefWindowProcW(h,msg,w,l);
}
void ShowDivider(){
 if(!splitDivider){
  WNDCLASSW wc{};wc.lpfnWndProc=DividerProc;wc.hInstance=shell::inst;wc.lpszClassName=L"WacOSSplitDividerLocal";
  RegisterClassW(&wc);
  splitDivider=CreateWindowExW(WS_EX_TOOLWINDOW|WS_EX_NOACTIVATE,wc.lpszClassName,L"",WS_POPUP,0,0,0,0,nullptr,nullptr,shell::inst,nullptr);
 }
 PositionDivider();
}
void PairPulse(){
 auto& p=pairSpace;if(!p.active&&!p.entering&&!p.leaving)return;
 auto now=GetTickCount64();
 if(p.leaving){if(now>=p.retry){p.retry=now+1000;RecoverPair();}return;}
 GUID current{};bool currentKnown=RegistryCurrent(current);
 if(!currentKnown){HideDivider();if(p.entering&&now>=p.deadline)RecoverPair();return;}
 bool here=IsEqualGUID(current,p.desk);
 if(p.entering){
  if(here){
   Access a;bool ready=a.pub!=nullptr;
   for(auto& x:p.member){
    RECT r{};if(!PairIdentity(p,x)||!PairOwns(a,x.h,p.desk)||!GetWindowRect(x.h,&r)){ready=false;break;}
    r=PairVisible(x.h,r);
    if(abs(r.left-x.goal.left)>12||abs(r.top-x.goal.top)>12||abs(r.right-x.goal.right)>12||abs(r.bottom-x.goal.bottom)>12)ready=false;
   }
   if(ready){p.entering=false;p.resizing=false;p.active=true;Log(L"split: pair geometry verified");return;}
  }
  if(now>=p.deadline){Log(L"split: entry verification failed");RecoverPair();}
  return;
 }
 for(auto& x:p.member){
  if(!PairIdentity(p,x)||IsIconic(x.h)||Maxed(x.h)){RecoverPair();return;}
 }
 // Check ownership periodically even on another desktop. Do not reclaim a manually moved window.
 if(now>=p.retry){
  p.retry=now+1000;Access a;
  if(a.pub)for(auto& x:p.member){GUID id{};if(SUCCEEDED(a.pub->GetWindowDesktopId(x.h,&id))&&!IsEqualGUID(id,p.desk)){RecoverPair();return;}}
 }
 if(!here||missioncontrol::IsOpen()){HideDivider();return;}
 auto fg=GetAncestor(GetForegroundWindow(),GA_ROOT);
 if(IsPairMember(fg)&&!ctxmenu::IsOpen())ShowDivider();else HideDivider();
 if(dividerDrag)return;
 // Only inspect geometry on the active desktop. If the user resizes or moves a
 // paired window manually, exit the pair rather than fighting their gesture.
 if(GetAsyncKeyState(VK_LBUTTON)<0)return;
 MONITORINFO mi{sizeof(mi)};if(!GetMonitorInfoW(p.monitor,&mi)){RecoverPair();return;}
 for(auto& x:p.member){
  RECT r{};if(!GetWindowRect(x.h,&r))continue;r=PairVisible(x.h,r);
  if(abs(r.left-x.goal.left)>24||abs(r.top-x.goal.top)>24||abs(r.right-x.goal.right)>24||abs(r.bottom-x.goal.bottom)>24){RecoverPair();return;}
 }
}
bool EnterSpace(HWND h,bool early=false){
 if(transition||GetTickCount64()-lastSwitch<550||!Candidate(h)||(!early&&!Maxed(h))||shell::Setting(L"spaces_maximize_local",L"1")!=L"1"||jogo::Ativo()||bloqueio::Active()||missioncontrol::IsOpen())return false;
 if(std::any_of(spaces.begin(),spaces.end(),[&](auto& s){return s.window==h;}))return false;
 std::vector<IVD*> d;auto* m=Open(d);if(!m)return false;Access a;int cur=Current(m,d);GUID origin{},actual{},newId{};
 bool ok=cur>=0&&d.size()<24&&a.pub&&SUCCEEDED(d[cur]->GetID(&origin))&&SUCCEEDED(a.pub->GetWindowDesktopId(h,&actual))&&IsEqualGUID(origin,actual);
 auto* view=ok?a.View(h):nullptr;BOOL can=FALSE,pin=FALSE;ok=view&&SUCCEEDED(m->CanViewMoveDesktops(view,&can))&&can;
 if(ok&&a.pins&&SUCCEEDED(a.pins->IsViewPinned(view,&pin))&&pin)ok=false;
 if(view)view->Release();
 IVD* nd=nullptr;bool moved=false;transition=true;
 if(ok){ok=SUCCEEDED(CreateGuarded(m,&nd))&&nd&&SUCCEEDED(nd->GetID(&newId));}
 if(ok&&cur+1<(int)d.size())ok=SUCCEEDED(MoveGuarded(m,nd,cur+1));
 if(ok&&early)ok=MarkNative(h);
 if(ok){std::wstring name=L"App Space";if(auto* app=apps::OfWindow(h);app&&!app->name.empty())name=app->name.substr(0,80);
  HSTRING label=nullptr;if(SUCCEEDED(WindowsCreateString(name.c_str(),(UINT32)name.size(),&label))){NameGuarded(m,nd,label);WindowsDeleteString(label);}
  moved=MoveView(m,a,h,nd);ok=moved;}
 if(ok&&early){
  DWORD pid=0;GetWindowThreadProcessId(h,&pid);
  entering={{h,pid,origin,newId},GetTickCount64()+750};
  quietUntil=GetTickCount64()+800;
  ShowWindowAsync(h,SW_MAXIMIZE);
  if(nd)nd->Release();Free(m,d);transition=false;return true;
 }
 if(ok){ok=AnimatedSwitch(m,nd);}
 if(ok){DWORD pid=0;GetWindowThreadProcessId(h,&pid);Space sp{h,pid,origin,newId};sp.framed=ApplySpaceFrame(h,sp.savedRect,sp.hasSavedRect);spaces.push_back(sp);quietUntil=GetTickCount64()+800;seen[h]={pid,true};Log(L"spaces: app Space created to the right early=%d framed=%d",early,sp.framed);}
 else if(nd){if(early)ClearNative(h);bool rolledBack=!moved||MoveView(m,a,h,d[cur]);
  if(rolledBack&&cur>=0&&EmptyDesk(a,newId))RemoveGuarded(m,nd,d[cur]);
  if(!rolledBack){DWORD pid=0;GetWindowThreadProcessId(h,&pid);Space sp{h,pid,origin,newId};sp.framed=ApplySpaceFrame(h,sp.savedRect,sp.hasSavedRect);spaces.push_back(sp);Log(L"spaces: switch failed; window still in managed Space");}
  else Log(L"spaces: creation failed; ordinary maximize retained");}
 if(nd)nd->Release();Free(m,d);transition=false;return ok;
}
bool FinishEntry(){
 if(!entering.s.window)return false;
 auto e=entering;bool expired=GetTickCount64()>=e.deadline;
 bool alive=Same(e.s.window,e.s.pid);
 if(alive&&genio::Busy(e.s.window))return true;
 if(alive&&!IsIconic(e.s.window)&&!Maxed(e.s.window)&&!expired)return true;
 std::vector<IVD*> d;auto* m=Open(d);
 if(!m){if(expired&&GetTickCount64()>e.deadline+2000){spaces.push_back(e.s);entering={};}return true;}
 Access a;int from=Index(d,e.s.origin),to=Index(d,e.s.desk),cur=Current(m,d);
 GUID actual{};bool known=!alive||(a.pub&&SUCCEEDED(a.pub->GetWindowDesktopId(e.s.window,&actual)));
 if(!known){Free(m,d);if(expired&&GetTickCount64()>e.deadline+2000){spaces.push_back(e.s);entering={};}return true;}
 bool owned=alive&&to>=0&&IsEqualGUID(actual,e.s.desk);
 bool valid=from>=0&&to>=0&&owned&&!IsIconic(e.s.window)&&Maxed(e.s.window)&&(cur==from||cur==to);
 transition=true;
 if(valid&&(cur==to||AnimatedSwitch(m,d[to]))){
  e.s.framed=ApplySpaceFrame(e.s.window,e.s.savedRect,e.s.hasSavedRect);spaces.push_back(e.s);seen[e.s.window]={e.s.pid,true};quietUntil=GetTickCount64()+800;
  Log(L"spaces: early app Space ready");
 }else{
  bool returned=!owned;
  if(owned&&from>=0)returned=MoveView(m,a,e.s.window,d[from]);
  if(returned&&from>=0&&to>=0){cleanup.push_back(e.s);lastSwitch=GetTickCount64();}
  else if(!returned)spaces.push_back(e.s);
  if(returned&&alive){ClearNative(e.s.window);ClearSpaceFrameProp(e.s.window);if(cur==from&&!IsIconic(e.s.window)&&!Maxed(e.s.window)&&!IsHungAppWindow(e.s.window))ShowWindowAsync(e.s.window,SW_MAXIMIZE);}
  Log(L"spaces: early transaction rolled back or retained safely");
 }
 entering={};transition=false;Free(m,d);return true;
}
void ReturnSpaces(){
 if(spaces.empty()||transition||genio::Busy(nullptr))return;
 bool anyClosed=false;
 for(const auto& item:spaces)if(!Same(item.window,item.pid)){anyClosed=true;break;}
 if(!anyClosed&&(GetTickCount64()<quietUntil||GetTickCount64()-lastSwitch<400))return;
 for(size_t i=0;i<spaces.size();){auto s=spaces[i];bool alive=Same(s.window,s.pid);
  // A minimized window no longer occupies fullscreen visually, even when its
  // native restore-to-maximized state or custom zoom marker remains set.
  bool minimized=alive&&IsIconic(s.window);
  if(alive&&(genio::Busy(s.window)||(!minimized&&Maxed(s.window)))){++i;continue;}
  std::vector<IVD*> d;auto* m=Open(d);if(!m)return;Access a;int from=Index(d,s.desk),to=Index(d,s.origin),cur=Current(m,d);
  if(from<0){if(alive){ClearNative(s.window);ClearSpaceFrameProp(s.window);}spaces.erase(spaces.begin()+i);Free(m,d);continue;}
  if(to<0){if(alive){ClearNative(s.window);ClearSpaceFrameProp(s.window);}spaces.erase(spaces.begin()+i);Free(m,d);continue;}
  // If the user manually moved this window, leave both desktops untouched.
  GUID id{};
  if(alive&&(!a.pub||FAILED(a.pub->GetWindowDesktopId(s.window,&id)))){Free(m,d);return;}
  if(alive&&!IsEqualGUID(id,s.desk)){ClearNative(s.window);ClearSpaceFrameProp(s.window);spaces.erase(spaces.begin()+i);Free(m,d);continue;}
  transition=true;bool ok=!alive||MoveView(m,a,s.window,d[to]);
  if(ok){
   if(alive){ClearNative(s.window);ClearSpaceFrameProp(s.window);seen[s.window]={s.pid,false};}
   // Verify vacancy after the move settles, including the case where the
   // original MoveView result arrived before the desktop membership update.
   // Never restore a minimized window merely to return its desktop.
   cleanup.push_back(s);
   GUID movedTo{};
   bool returned=!alive||(a.pub&&SUCCEEDED(a.pub->GetWindowDesktopId(s.window,&movedTo))&&IsEqualGUID(movedTo,s.origin));
   // Return the user independently of deletion: a system surface or other app
   // may prevent removing the Space, but must not trap the user on it.
   if(cur==from&&returned)AnimatedSwitch(m,d[to]);
   spaces.erase(spaces.begin()+i);
   lastSwitch=GetTickCount64();
   Log(L"spaces: app returned to original desktop (minimized=%d)",minimized);}
  else {++i;lastSwitch=GetTickCount64();}
  Free(m,d);transition=false;return;
 }
}
void CleanupSpaces(){
 if(cleanup.empty()||transition||genio::Busy(nullptr)||GetTickCount64()-lastSwitch<350)return;
 auto s=cleanup.front();std::vector<IVD*> d;auto* m=Open(d);if(!m)return;Access a;
 int from=Index(d,s.desk),to=Index(d,s.origin),cur=Current(m,d);
 if(from<0||to<0){cleanup.erase(cleanup.begin());Free(m,d);return;}
 auto defer=[&](){
  // Explorer may report old membership briefly after a successful move.
  // Retry at a bounded cadence, but never remove a non-vacant/unknown Space.
  if(++cleanup.front().cleanupChecks>=8){
   cleanup.erase(cleanup.begin());Log(L"spaces: managed Space retained; vacancy or removal could not be verified");
  }else Log(L"spaces: cleanup deferred; vacancy/removal not yet verified");
  lastSwitch=GetTickCount64();
 };
 if(cur<0){defer();Free(m,d);return;}
 if(cur==from){
  GUID movedTo{};
  if(Same(s.window,s.pid)&&(!a.pub||FAILED(a.pub->GetWindowDesktopId(s.window,&movedTo))||!IsEqualGUID(movedTo,s.origin))){
   defer();Free(m,d);return;
  }
  if(cleanup.front().cleanupSwitchAttempts++>=4||!AnimatedSwitch(m,d[to])){
   cleanup.erase(cleanup.begin());Log(L"spaces: vacant Space retained after switch failure");
  }
  lastSwitch=GetTickCount64();Free(m,d);return;
 }
 if(!EmptyDesk(a,s.desk)){defer();Free(m,d);return;}
 auto hr=RemoveGuarded(m,d[from],d[to]);
 if(SUCCEEDED(hr)){
  wchar_t id[64]{};StringFromGUID2(s.desk,id,_countof(id));
  UINT count=0;auto countHr=m->GetCount(&count);
  Log(L"spaces: removed empty managed Space id=%ls countBefore=%zu countAfter=%u countHr=0x%08X",id,d.size(),count,(unsigned)countHr);
  cleanup.erase(cleanup.begin());
 }
 else { Log(L"spaces: RemoveGuarded failed hr=0x%08X", (unsigned)hr); defer(); }
 Free(m,d);
}
bool ShellSurface(HWND h){
 DWORD pid=0;GetWindowThreadProcessId(h,&pid);
 if(pid!=GetCurrentProcessId()||GetAncestor(h,GA_ROOT)!=h)return false;
 wchar_t cls[100]{};GetClassNameW(h,cls,100);
 if(!wcscmp(cls,L"SequoiaMesa"))return true;
 if(wcsncmp(cls,L"Shell",5)||!apps::IsShellWindow(h))return false;
 if(!wcscmp(cls,L"ShellSpaceTransitionLocal"))return false;
 if(wcsstr(cls,L"Ampliar")||wcsstr(cls,L"Genio")||wcsstr(cls,L"Mission")||wcsstr(cls,L"Galeria")||wcsstr(cls,L"Gallery")||wcsstr(cls,L"Sombra")||wcsstr(cls,L"Bloqueio")||wcsstr(cls,L"Lock")||wcsstr(cls,L"Controle")||wcsstr(cls,L"Sentinela")||wcsstr(cls,L"Captura")||wcsstr(cls,L"Foto")||wcsstr(cls,L"Genio"))return false;
 return true;
}
bool RegistryCurrent(GUID& id){
 DWORD cb=sizeof(id);return RegGetValueW(HKEY_CURRENT_USER,L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\VirtualDesktops",L"CurrentVirtualDesktop",RRF_RT_REG_BINARY,nullptr,&id,&cb)==ERROR_SUCCESS&&cb==sizeof(id);
}
}
void mesas::PinShell(){
 if(!DesktopABI()||mesa::Standalone()||shell::nativo)return;
 Access a;if(!a.pub)return;
 struct State{Access* a;GUID current;bool hasCurrent;int pinned=0,moved=0,visible=0,other=0;};State st{&a,{},false};st.hasCurrent=RegistryCurrent(st.current);
 EnumWindows([](HWND h,LPARAM lp)->BOOL{
  auto& st=*reinterpret_cast<State*>(lp);auto& a=*st.a;if(!ShellSurface(h))return TRUE;
  bool pinnedOk=false;
  auto now=GetTickCount64();auto it=pinned.find(h);
  if(a.pins&&a.views&&(it==pinned.end()||now-it->second>=15000)){
   pinned[h]=now;if(auto* v=a.View(h)){BOOL yes=FALSE;if(SUCCEEDED(a.pins->IsViewPinned(v,&yes))){if(!yes)yes=SUCCEEDED(a.pins->PinView(v));pinnedOk=yes!=FALSE;}v->Release();}
  }
  if(pinnedOk)++st.pinned;
  BOOL on=FALSE;HRESULT hr=a.pub->IsWindowOnCurrentVirtualDesktop(h,&on);
  if(SUCCEEDED(hr)&&on){++st.visible;return TRUE;}
  GUID old{};if(st.hasCurrent&&SUCCEEDED(a.pub->GetWindowDesktopId(h,&old))&&!IsEqualGUID(old,st.current)&&!IsEqualGUID(old,GUID_NULL)){
   if(SUCCEEDED(a.pub->MoveWindowToDesktop(h,st.current)))++st.moved;else ++st.other;
  }
  return TRUE;
 },(LPARAM)&st);
 for(auto i=pinned.begin();i!=pinned.end();)if(!IsWindow(i->first))i=pinned.erase(i);else ++i;
 static bool first=true;if(first||st.moved){Log(L"spaces: shell surfaces on current=%d pinned=%d moved=%d unresolved=%d",st.visible,st.pinned,st.moved,st.other);first=false;}
}
bool mesas::Step(int dir){
 if(dir!=1&&dir!=-1)return false;if(GetTickCount64()-lastSwitch<500)return true;
 std::vector<IVD*> d;auto* m=Open(d);if(!m)return false;int cur=Current(m,d),to=cur+dir;
 bool ok=cur>=0&&(to<0||to>=(int)d.size()||AnimatedSwitch(m,d[to]));Free(m,d);return ok;
}
bool mesas::SwitchVisualPending(){return GetTickCount64()<visualSwitchUntil;}
bool mesas::Managed(HWND h){if(IsPairMember(h))return true;for(auto& s:spaces)if(s.window==h&&Same(h,s.pid))return true;return false;}
bool mesas::Busy(){return transition||entering.s.window||restoreAfter.h||pairSpace.entering||pairSpace.leaving||GetTickCount64()<quietUntil;}
HWND mesas::CurrentApp(){
 if(spaces.empty())return nullptr;
 GUID id{};if(!RegistryCurrent(id))return nullptr;
 for(auto& s:spaces)if(IsEqualGUID(s.desk,id)&&Same(s.window,s.pid)&&Maxed(s.window)&&!IsIconic(s.window))return s.window;
 return nullptr;
}
namespace {
void PreviewPulse(){
 const auto now=GetTickCount64();
 if(previewJob&&previewJob->done.load(std::memory_order_acquire)){
  auto job=previewJob;
  if(!job->cancelled.load()&&Same(job->h,job->pid)&&PreviewAllowed(job->h)&&!job->data.pixels.empty()&&(Maxed(job->h)||IsPairMember(job->h))){
   job->data.at=now;previews[job->h]=std::move(job->data);
  }
  previewJob.reset();
 }
 for(auto i=previews.begin();i!=previews.end();)if(!Same(i->first,i->second.pid)||!PreviewAllowed(i->first)||(!Maxed(i->first)&&!IsPairMember(i->first)))i=previews.erase(i);else ++i;
 while(previews.size()>16){
  auto oldest=std::min_element(previews.begin(),previews.end(),[](auto& a,auto& b){return a.second.at<b.second.at;});
  previews.erase(oldest);
 }
 for(auto i=previewAt.begin();i!=previewAt.end();)if(!IsWindow(i->first)||now-i->second>60000)i=previewAt.erase(i);else ++i;
 if(previewJob||transition||entering.s.window||restoreAfter.h||requested||pending||now-lastSwitch<1000||genio::Busy(nullptr)||missioncontrol::IsOpen()||bloqueio::Active()||jogo::Ativo())return;
 // Capture a visible foreground maximized app immediately, including an existing Space
 // that predates this shell session. Never capture a cloaked or background window.
 HWND h=GetAncestor(GetForegroundWindow(),GA_ROOT);
 if(!Candidate(h)||(!Maxed(h)&&!IsPairMember(h))||!PreviewAllowed(h)||IsHungAppWindow(h))return;
 auto old=previewAt.find(h);
 auto interval=previews.count(h)?30000ull:3000ull;
 if(old!=previewAt.end()&&now-old->second<interval)return;
 RECT wr{},r{};if(!GetWindowRect(h,&wr))return;
 if(FAILED(DwmGetWindowAttribute(h,DWMWA_EXTENDED_FRAME_BOUNDS,&r,sizeof(r))))r=wr;
 RECT src{r.left-wr.left,r.top-wr.top,r.right-wr.left,r.bottom-wr.top};
 if(src.right-src.left<60||src.bottom-src.top<40||src.right-src.left>4096||src.bottom-src.top>4096)return;
 auto job=std::make_shared<PreviewJob>();job->h=h;job->src=src;GetWindowThreadProcessId(h,&job->pid);previewAt[h]=now;previewJob=job;
 try{std::thread([job]{
  HRESULT hr=CoInitializeEx(nullptr,COINIT_MULTITHREADED);
  try{if(SUCCEEDED(hr)&&Same(job->h,job->pid)&&PreviewAllowed(job->h)&&GetAncestor(GetForegroundWindow(),GA_ROOT)==job->h){
   DWORD cloak=0;DwmGetWindowAttribute(job->h,DWMWA_CLOAKED,&cloak,sizeof(cloak));
   auto& d=job->data;d.pid=job->pid;
   if(cloak||!foto::StagePixels(job->h,job->src,d.pixels,d.w,d.h)||d.w>384||d.h>384||d.pixels.size()!=(size_t)d.w*d.h*4||!PreviewAllowed(job->h))d.pixels.clear();
  }}catch(...){job->data.pixels.clear();}
  if(SUCCEEDED(hr))CoUninitialize();job->done.store(true,std::memory_order_release);
 }).detach();}catch(...){previewJob.reset();}

}
}
bool mesas::Preview(HWND h,std::vector<BYTE>& pixels,UINT& w,UINT& height){
 auto it=previews.find(h);if(it==previews.end()||!Same(h,it->second.pid)||!PreviewAllowed(h)||bloqueio::Active())return false;
 pixels=it->second.pixels;w=it->second.w;height=it->second.h;return !pixels.empty();
}
bool mesas::SplitEnabled(){
 return initialized&&!shell::SoDock()&&!shell::nativo&&!mesa::Standalone()&&DesktopABI()&&
        shell::Setting(L"split_view_experimental_local",L"0")==L"1";
}
bool mesas::SplitMember(HWND h){return IsPairMember(h);}
HMONITOR mesas::SplitMonitor(){return (pairSpace.active||pairSpace.resizing)&&!pairSpace.leaving?pairSpace.monitor:nullptr;}
HWND mesas::SplitFullscreen(HMONITOR hm){
 GUID cur{};auto& p=pairSpace;
 if((!p.active&&!p.resizing)||p.leaving||p.monitor!=hm||!RegistryCurrent(cur)||!IsEqualGUID(cur,p.desk))return nullptr;
 for(auto& x:p.member)if(Same(x.h,x.pid)&&IsWindowVisible(x.h)&&!IsIconic(x.h))return x.h;
 return nullptr;
}
bool mesas::StartSplit(HWND left,HWND right){
 if(!SplitEnabled()||Busy()||pairSpace.active||requested||left==right||bloqueio::Active()||jogo::Ativo()||missioncontrol::IsOpen())return false;
 SplitState p;auto& mins=p.mins;
 if(!PairMemberInit(left,p.member[0],mins[0])||!PairMemberInit(right,p.member[1],mins[1]))return false;
 p.monitor=MonitorFromWindow(left,MONITOR_DEFAULTTONEAREST);
 if(p.monitor!=MonitorFromWindow(right,MONITOR_DEFAULTTONEAREST))return false;
 MONITORINFO mi{sizeof(mi)};if(!GetMonitorInfoW(p.monitor,&mi))return false;
 // Min sizes are outer-window sizes; using them as visible widths is conservative.
 if(!splitpolicy::Pair(mi.rcMonitor,mins[0].x,mins[1].x,std::max(mins[0].y,mins[1].y),p.member[0].goal,p.member[1].goal))return false;
 for(auto& x:p.member){
  auto v=PairVisible(x.h,x.original),g=x.goal;
  x.outer={g.left-(v.left-x.original.left),g.top-(v.top-x.original.top),
      g.right+(x.original.right-v.right),g.bottom+(x.original.bottom-v.bottom)};
  if(!splitpolicy::Valid(x.outer))return false;
 }
 std::vector<IVD*> d;auto* m=Open(d);if(!m)return false;
 Access a;int cur=Current(m,d);
 bool ok=cur>=0&&d.size()<24&&a.pub&&a.pins&&SUCCEEDED(d[cur]->GetID(&p.origin));
 for(auto& x:p.member){
  if(!ok)break;ok=PairOwns(a,x.h,p.origin);
  auto* v=ok?a.View(x.h):nullptr;BOOL can=FALSE,pin=TRUE;
  ok=v&&SUCCEEDED(m->CanViewMoveDesktops(v,&can))&&can&&SUCCEEDED(a.pins->IsViewPinned(v,&pin))&&!pin;
  if(v)v->Release();
 }
 IVD* nd=nullptr;transition=true;
 if(ok)ok=SUCCEEDED(CreateGuarded(m,&nd))&&nd&&SUCCEEDED(nd->GetID(&p.desk));
 if(ok&&cur+1<(int)d.size())ok=SUCCEEDED(MoveGuarded(m,nd,cur+1));
 if(ok){ok=SavePair(p);if(!ok)p.token=GUID_NULL;}
 if(ok){
  std::wstring label=L"Split View";
  auto* first=apps::OfWindow(left);std::wstring firstName=first?first->name.substr(0,36):L"";
  auto* second=apps::OfWindow(right);std::wstring secondName=second?second->name.substr(0,36):L"";
  if(!firstName.empty()&&!secondName.empty())label=firstName+L" & "+secondName;
  HSTRING str=nullptr;
  if(SUCCEEDED(WindowsCreateString(label.c_str(),(UINT32)label.size(),&str))){NameGuarded(m,nd,str);WindowsDeleteString(str);}
  for(auto& x:p.member){if(!Same(x.h,x.pid)||!MoveView(m,a,x.h,nd)){ok=false;break;}x.moved=true;}
  if(ok)for(auto& x:p.member){
   // A request may fail after producing a side effect. Mark the attempt before dispatch.
   x.placed=true;if(!PairPlace(x)){ok=false;break;}
  }
  if(ok)ok=AnimatedSwitch(m,nd);
 }
 if(nd&&cur>=0&&!IsEqualGUID(p.desk,GUID_NULL)){
  pairSpace=p;pairSpace.entering=ok;pairSpace.leaving=!ok;pairSpace.deadline=GetTickCount64()+2500;
  quietUntil=GetTickCount64()+1600;pending=requested=nullptr;
 }
 if(nd)nd->Release();Free(m,d);transition=false;
 if(pairSpace.leaving)RecoverPair();
 return ok;
}
void mesas::EndSplit(){if(pairSpace.active||pairSpace.entering||pairSpace.leaving)RecoverPair();}
bool mesas::SplitInProgress(){return pairSpace.active||pairSpace.entering||pairSpace.leaving;}
bool mesas::QueueZoom(HWND h){
 if(IsPairMember(h)){if(pairSpace.leaving)return true;pairSpace.leaving=true;return true;}
 if(!initialized||transition||entering.s.window||restoreAfter.h||requested||shell::SoDock()||shell::nativo||mesa::Standalone()||!DesktopABI()||
    shell::Setting(L"spaces_maximize_local",L"1")!=L"1"||jogo::Ativo()||bloqueio::Active()||missioncontrol::IsOpen()||
    GetPropW(h,L"MacJanelaAmpliada")||!Candidate(h)||IsHungAppWindow(h)||!(GetWindowLongPtrW(h,GWL_STYLE)&WS_MAXIMIZEBOX))return false;
 if(GetAncestor(GetForegroundWindow(),GA_ROOT)!=h)return false;
 if(Maxed(h)&&!Managed(h))return false;
 if(!Maxed(h)&&GetTickCount64()-lastSwitch<550)return false;
 DWORD pid=0;HWND msg=FindWindowW(L"ShellMensagens",nullptr);
 if(!msg||!GetWindowThreadProcessId(h,&pid))return false;
 requestedPid=pid;requested=h;
 if(!PostMessageW(msg,WM_TIMER,2,0)){requested=nullptr;return false;}
 Log(L"spaces: explicit fullscreen request queued maxed=%d",Maxed(h));
 return true;
}
void mesas::Observe(HWND h){
 if(!initialized||transition||IsPairMember(h)||GetTickCount64()<quietUntil||!Candidate(h))return;
 DWORD pid=0;GetWindowThreadProcessId(h,&pid);bool max=Maxed(h);
 auto it=seen.find(h);bool fresh=it==seen.end()||it->second.pid!=pid;bool before=!fresh&&it->second.max;
 seen[h]={pid,max};
 if(max&&(fresh||!before)){pending=h;pendingAt=GetTickCount64();}
 if(!max&&pending==h)pending=nullptr;
}
void mesas::Pulse(){
 if(remoteSlide::active&&(anim::reduceMotion||bloqueio::Active()||jogo::Ativo()))remoteSlide::Stop();
 if(shell::SoDock()||shell::nativo||mesa::Standalone())return;
 static ULONGLONG pinAt=0,settleAt=0;static GUID lastDesk{};auto now=GetTickCount64();GUID current{};bool changed=RegistryCurrent(current)&&!IsEqualGUID(lastDesk,current);if(changed){lastDesk=current;lastSwitch=now;settleAt=now+900;pinned.clear();mesa::WallpaperNow(mesas::WallpaperForDesktop(current));}
 if(!initialized){LoadPair();EnumWindows([](HWND h,LPARAM)->BOOL{DWORD p=0;GetWindowThreadProcessId(h,&p);seen[h]={p,Maxed(h)};return TRUE;},0);initialized=true;}
 if(!bloqueio::Active()&&!jogo::Ativo()&&(changed||(settleAt&&now>=settleAt)||now-pinAt>15000)){if(!changed)settleAt=0;PinShell();pinAt=now;for(auto i=seen.begin();i!=seen.end();)if(!Same(i->first,i->second.pid))i=seen.erase(i);else ++i;}
 if(bloqueio::Active()||jogo::Ativo()){HideDivider();requested=nullptr;previews.clear();previewAt.clear();if(previewJob){previewJob->cancelled=true;if(previewJob->done.load(std::memory_order_acquire))previewJob.reset();}return;}
 PairPulse();
 if(pairSpace.entering||pairSpace.leaving)return;
 if(FinishEntry())return;
 if(restoreAfter.h){
  GUID id{};bool atTarget=RegistryCurrent(id)&&IsEqualGUID(id,restoreAfter.target);
  if(!Same(restoreAfter.h,restoreAfter.pid))restoreAfter={};
  else if(IsIconic(restoreAfter.h)){ClearNative(restoreAfter.h);ClearSpaceFrameProp(restoreAfter.h);restoreAfter={};}
  else if(now>=restoreAfter.expires){
   // On timeout verify the window is still on our intended destination before restoring it.
   Access a;GUID actual{};
   if(a.pub&&SUCCEEDED(a.pub->GetWindowDesktopId(restoreAfter.h,&actual))&&IsEqualGUID(actual,restoreAfter.target))
    RestoreSpaceFrame(restoreAfter.h,restoreAfter.savedRect,restoreAfter.hasSavedRect);
   else ClearSpaceFrameProp(restoreAfter.h);
   ClearNative(restoreAfter.h);restoreAfter={};
  }
  else if(atTarget&&now-lastSwitch>=250){RestoreSpaceFrame(restoreAfter.h,restoreAfter.savedRect,restoreAfter.hasSavedRect);ClearNative(restoreAfter.h);restoreAfter={};}
 }
 if(requested){
  HWND h=requested;DWORD pid=requestedPid;requested=nullptr;pending=nullptr;
  if(Same(h,pid)&&Candidate(h)&&GetAncestor(GetForegroundWindow(),GA_ROOT)==h){
   if(Managed(h)&&Maxed(h)){
    // Return the still-maximized window first. Restore only after the desktop switch;
    // avoid shrinking it on the outgoing desktop.
    auto it=std::find_if(spaces.begin(),spaces.end(),[&](auto& s){return s.window==h;});
    auto s=*it;std::vector<IVD*> d;auto* m=Open(d);
    if(m){Access a;int from=Index(d,s.desk),to=Index(d,s.origin),cur=Current(m,d);
     GUID actual{};bool valid=from>=0&&to>=0&&cur==from&&a.pub&&SUCCEEDED(a.pub->GetWindowDesktopId(h,&actual))&&IsEqualGUID(actual,s.desk);
     if(valid){
      transition=true;
      if(MoveView(m,a,h,d[to])){
       if(AnimatedSwitch(m,d[to])){restoreAfter={h,pid,s.origin,GetTickCount64()+2500,s.savedRect,s.hasSavedRect};cleanup.push_back(s);spaces.erase(it);seen[h]={pid,false};quietUntil=GetTickCount64()+700;}
       else {MoveView(m,a,h,d[from]);RestoreSpaceFrame(h,s.savedRect,s.hasSavedRect);ClearNative(h);}
      }else {RestoreSpaceFrame(h,s.savedRect,s.hasSavedRect);ClearNative(h);}
      transition=false;
     }
     Free(m,d);
     if(!valid)RestoreSpaceFrame(h,s.savedRect,s.hasSavedRect);
    }else RestoreSpaceFrame(h,s.savedRect,s.hasSavedRect);
   }else if(!Maxed(h)&&!EnterSpace(h,true))ShowWindowAsync(h,SW_MAXIMIZE);
  }else Log(L"spaces: queued request cancelled (identity, eligibility or foreground changed)");
  return;
 }
 if(!transition&&!spaces.empty()){
  for(auto& s:spaces){
   if(!s.framed&&s.frameTries<6&&Same(s.window,s.pid)&&!IsIconic(s.window)&&!genio::Busy(s.window)){
    ++s.frameTries;
    s.framed=ApplySpaceFrame(s.window,s.savedRect,s.hasSavedRect);
   }
  }
 }
 auto fg=GetForegroundWindow();if(fg)Observe(GetAncestor(fg,GA_ROOT));
 if(pending&&now-pendingAt>=220&&now-lastSwitch>=550){auto h=pending;pending=nullptr;if(GetAncestor(GetForegroundWindow(),GA_ROOT)==h)EnterSpace(h);}
 ReturnSpaces();CleanupSpaces();PreviewPulse();
}

void mesas::Verify(){
 std::vector<IVD*> d;auto* m=Open(d);if(!m){Log(L"spaces selftest: validated desktop ABI unavailable");return;}
 Access a;int cur=Current(m,d);Log(L"spaces selftest: ABI=%d count=%zu current=%d public=%d pinService=%d viewService=%d",DesktopABI(),d.size(),cur,a.pub!=nullptr,a.pins!=nullptr,a.views!=nullptr);Free(m,d);
}
