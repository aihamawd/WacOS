#pragma once
#include <windows.h>
#include <string>
#include <string_view>
#include <charconv>
namespace wsm_transport {
inline constexpr DWORD max_reply=96000;
inline bool token(std::string_view s) {
 if(s.size()!=36)return false;
 for(size_t i=0;i<s.size();++i){char c=s[i];if(i==8||i==13||i==18||i==23){if(c!='-')return false;}else if(!((c>='0'&&c<='9')||(c>='a'&&c<='f')||(c>='A'&&c<='F')))return false;}
 return true;
}
struct NativeOpen {std::string bundle;int x=0,y=0,side=0;};
inline bool parse_open(std::string_view s,NativeOpen& o) {
 if(!s.starts_with("OPEN "))return false;
 s.remove_prefix(5);auto k=s.find(' ');if(k==s.npos)return false;
 auto b=s.substr(0,k);
 if(b.empty()||b.size()>160||b.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789.-_")!=b.npos)return false;
 o.bundle=std::string(b);s.remove_prefix(k+1);
 for(int i=0;i<3;++i){auto e=s.find(' ');if((i<2)==(e==s.npos))return false;
  auto v=s.substr(0,e);int z=0;auto c=std::from_chars(v.data(),v.data()+v.size(),z);
  if(c.ec!=std::errc{}||c.ptr!=v.data()+v.size()||z<-32768||z>32767)return false;
  if(i==0)o.x=z;else if(i==1)o.y=z;else o.side=z;
  if(e!=s.npos)s.remove_prefix(e+1);
 }
 return o.side>=0&&o.side<=2;
}
inline bool valid(std::string_view s) {
 if(s.starts_with("OPEN ")){NativeOpen o;return parse_open(s,o);}
 if(s=="PING"||s=="STATUS")return true;
 if(s.starts_with("LIST ")){s.remove_prefix(5);return !s.empty()&&s.size()<=160&&s.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789.-_")==s.npos;}
 if(s.starts_with("CANCEL "))return token(s.substr(7));
 if(s.starts_with("ACT ")){s.remove_prefix(4);if(s.size()<38||s[36]!=' '||!token(s.substr(0,36)))return false;s.remove_prefix(37);int n=0;auto a=std::from_chars(s.data(),s.data()+s.size(),n);return a.ec==std::errc{}&&a.ptr==s.data()+s.size()&&n>=1&&n<=180;}
 return false;
}
inline std::wstring pipe_name(){DWORD session=0;ProcessIdToSessionId(GetCurrentProcessId(),&session);return L"\\\\.\\pipe\\WSM.DesktopIntegration.v1."+std::to_wstring(session);}
inline std::string request(std::string_view msg,DWORD timeout=3500) {
 if(!valid(msg))return {};
 auto name=pipe_name();
 if(!WaitNamedPipeW(name.c_str(),150))return {};
 HANDLE pipe=CreateFileW(name.c_str(),GENERIC_READ|GENERIC_WRITE,0,nullptr,OPEN_EXISTING,FILE_FLAG_OVERLAPPED,nullptr);
 if(pipe==INVALID_HANDLE_VALUE)return {};
 DWORD mode=PIPE_READMODE_MESSAGE;
 if(!SetNamedPipeHandleState(pipe,&mode,nullptr,nullptr)){CloseHandle(pipe);return {};}
 OVERLAPPED ov{};ov.hEvent=CreateEventW(nullptr,TRUE,FALSE,nullptr);
 if(!ov.hEvent){CloseHandle(pipe);return {};}
 std::string reply(max_reply,'\0');DWORD got=0;
 BOOL ok=TransactNamedPipe(pipe,const_cast<char*>(msg.data()),(DWORD)msg.size(),reply.data(),(DWORD)reply.size(),&got,&ov);
 if(!ok&&GetLastError()==ERROR_IO_PENDING){
  if(WaitForSingleObject(ov.hEvent,timeout)==WAIT_OBJECT_0)ok=GetOverlappedResult(pipe,&ov,&got,FALSE);
  else{CancelIoEx(pipe,&ov);GetOverlappedResult(pipe,&ov,&got,TRUE);}
 }
 CloseHandle(ov.hEvent);CloseHandle(pipe);
 if(!ok||!got||got>max_reply)return {};
 reply.resize(got);return reply;
}
}
