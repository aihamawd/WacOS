#pragma once
#include "spotlight_local.h"
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Storage.h>
#include <winrt/Windows.Storage.Streams.h>
#include <winrt/Windows.Graphics.Imaging.h>
#include <winrt/Windows.Media.Ocr.h>
#pragma comment(lib,"windowsapp.lib")
namespace spotocr {
using namespace winrt;
namespace fs=std::filesystem;
struct Entry {fs::file_time_type stamp;std::wstring text;};
inline std::mutex mu;
inline std::map<fs::path,Entry> cache;
inline std::atomic<bool> busy{false};
inline std::atomic<ULONGLONG> last{0};
inline bool Supported(fs::path p){auto e=spottools::Lower(p.extension().wstring());return e==L".png"||e==L".jpg"||e==L".jpeg"||e==L".bmp"||e==L".tif"||e==L".tiff";}
inline fs::path Known(REFKNOWNFOLDERID id){PWSTR p=nullptr;fs::path r;if(SUCCEEDED(SHGetKnownFolderPath(id,0,nullptr,&p)))r=p;CoTaskMemFree(p);return r;}
inline std::wstring Recognize(const Windows::Media::Ocr::OcrEngine& engine,const fs::path& path){std::wstring text;
 try{
 auto file=Windows::Storage::StorageFile::GetFileFromPathAsync(path.wstring()).get();
 auto stream=file.OpenAsync(Windows::Storage::FileAccessMode::Read).get();
 auto decoder=Windows::Graphics::Imaging::BitmapDecoder::CreateAsync(stream).get();
 auto w=decoder.PixelWidth(),h=decoder.PixelHeight();
 if(w&&h&&uint64_t(w)*h<=60000000){
 auto max=std::min<uint32_t>(Windows::Media::Ocr::OcrEngine::MaxImageDimension(),2000);
 Windows::Graphics::Imaging::BitmapTransform transform;
 double k=std::min(1.0,double(max)/std::max(w,h));
 transform.ScaledWidth(std::max(1u,(uint32_t)(w*k)));transform.ScaledHeight(std::max(1u,(uint32_t)(h*k)));
 auto bmp=decoder.GetSoftwareBitmapAsync(Windows::Graphics::Imaging::BitmapPixelFormat::Bgra8,Windows::Graphics::Imaging::BitmapAlphaMode::Ignore,transform,Windows::Graphics::Imaging::ExifOrientationMode::RespectExifOrientation,Windows::Graphics::Imaging::ColorManagementMode::DoNotColorManage).get();
 text=spottools::Lower(std::wstring(engine.RecognizeAsync(bmp).get().Text()));if(text.size()>16000)text.resize(16000);
 }
 }catch(...){}
 return text;}
inline void Build(){
 try{
 init_apartment(apartment_type::multi_threaded);
 auto engine=Windows::Media::Ocr::OcrEngine::TryCreateFromUserProfileLanguages();
 if(!engine){uninit_apartment();last=GetTickCount64();busy=false;return;}
 std::vector<std::pair<fs::file_time_type,fs::path>> files;
 for(auto dir:{Known(FOLDERID_Pictures),Known(FOLDERID_Desktop),Known(FOLDERID_Downloads)}){
 if(dir.empty())continue;
 std::error_code ec;size_t visited=0;
 for(fs::recursive_directory_iterator it(dir,fs::directory_options::skip_permission_denied,ec),end;!ec&&it!=end&&visited<16000;it.increment(ec),++visited){
 auto path=it->path();DWORD at=GetFileAttributesW(path.c_str());if(at==INVALID_FILE_ATTRIBUTES)continue;
 if(at&(FILE_ATTRIBUTE_REPARSE_POINT|FILE_ATTRIBUTE_OFFLINE)){if(at&FILE_ATTRIBUTE_DIRECTORY)it.disable_recursion_pending();continue;}
 if(at&FILE_ATTRIBUTE_DIRECTORY){if(it.depth()>=5)it.disable_recursion_pending();continue;}
 if(!Supported(path))continue;
 auto n=it->file_size(ec);if(ec){ec.clear();continue;}if(n>16*1024*1024||n<64)continue;
 auto stamp=it->last_write_time(ec);if(ec){ec.clear();continue;}files.emplace_back(stamp,path);
 }}
 std::sort(files.begin(),files.end(),[](auto& a,auto& b){return a.first>b.first;});
 if(files.size()>500)files.resize(500);
 int processed=0;auto start=GetTickCount64();
 for(auto& [stamp,path]:files){
 if(processed>=40||GetTickCount64()-start>12000)break;
 {std::lock_guard<std::mutex> l(mu);auto i=cache.find(path);if(i!=cache.end()&&i->second.stamp==stamp)continue;}
 std::wstring text;
 text=Recognize(engine,path);
 {std::lock_guard<std::mutex> l(mu);if(cache.size()>=500&&cache.find(path)==cache.end())cache.erase(cache.begin());cache[path]={stamp,std::move(text)};}
 ++processed;
 }
 uninit_apartment();
 }catch(...){}
 last=GetTickCount64();busy=false;
}
inline std::vector<fs::path> Search(std::wstring q){
 std::vector<fs::path> out;if(q.size()<3)return out;q=spottools::Lower(q);
 std::lock_guard<std::mutex> l(mu);for(auto& [p,e]:cache){if(e.text.find(q)!=e.text.npos){out.push_back(p);if(out.size()>=12)break;}}return out;
}
}
