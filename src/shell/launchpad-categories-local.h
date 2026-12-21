#pragma once
#include <string>
#include <cwctype>
#include <initializer_list>
namespace lpcat {
enum Category { All, Productivity, Creative, Games, Social, Entertainment, Engineering, Development, Other, Utilities, Helpers, Count };
inline std::wstring Lower(std::wstring s){for(auto& c:s)c=(wchar_t)towlower(c);return s;}
inline bool Has(const std::wstring& s,std::initializer_list<const wchar_t*> words){for(auto w:words)if(s.find(w)!=std::wstring::npos)return true;return false;}
inline bool Word(const std::wstring& s,std::initializer_list<const wchar_t*> words){
 for(auto w:words){std::wstring k(w);size_t at=0;while((at=s.find(k,at))!=std::wstring::npos){
  size_t end=at+k.size();if((at==0||!iswalnum(s[at-1]))&&(end==s.size()||!iswalnum(s[end])))return true;at=end;
 }}return false;
}
inline int Classify(const std::wstring& name,const std::wstring& parsing=L""){
 auto n=Lower(name),p=Lower(parsing);
 auto slash=p.find_last_of(L"\\/");auto exe=slash==std::wstring::npos?p:p.substr(slash+1);
 // Explicit auxiliary entries take precedence over product-family or game matches.
 if(Has(n,{L"license manager", L"licence manager", L"licensing", L"license administration", L"license management", L"license guide",
    L"check for updates", L"software updater", L"private browsing", L"safe mode", L"job monitoring", L"submit job", L"select scheduler",
    L"cluster monitoring", L"configuration manager", L"file association", L"reset utility", L"reset preferences", L"settings wizard",
    L"network monitor", L"performance test", L"file update tool", L"window spy", L"command prompt for vs", L"powershell for vs",
    L"native tools command prompt", L"cross tools command prompt", L"documentation", L"release notes", L"user guide",
    L"customer support", L"adventure guide", L"artbook", L"artbook & ost", L"support center", L"tray app", L"desktop overlay host",
    L"redistributable", L"application verifier", L"sample desktop apps", L"sample uwp apps", L"demonstration of", L"telemetry log",
    L"language preferences", L"language setup", L"file update", L"register with rsm", L"register online", L"debuggable package",
    L"installation", L"install additional", L"install drivers", L"install bonjour", L"uninstall", L"activate matlab",
    L"deactivate matlab", L"visual studio installer", L"migration guide", L"module docs", L"manual", L"support", L"help", L"readme",
    L"read me", L"website", L"web site", L"visit ", L"game disc emulator", L"game disc layout editor", L"xbox 360 accessories",
    L"xbox studio", L"xbox ui authoring", L"xbox watson", L"xbox and live authoring", L"xbscale", L"xinputsimulator",
    L"costing template editor", L"property tab builder", L"toolbox settings", L"queue manager", L"add-in manager", L"ans_admin",
    L"rsm configuration", L"arc configuration", L"dcg configuration", L"solver runner", L"rocky scheduler", L"motion solver",
    L"dynamic reporting - server", L"datasocket server", L"mathtype server", L"jellyfin (view console)", L"gamehouse.com",
    L"deep linking test", L"gpuview", L"cpu pipeline animator", L"cpu profile viewer", L"performance investigator", L"effect edit",
    L"audio console (xact", L"avatar previewer", L"adobe(r) illustrator(r) cs", L"microsoft cross-platform audio creation tool",
    L"tools for desktop apps", L"tools for uwp apps", L"windows app cert kit", L"deployment and imaging",
    L"windows imaging and configuration designer", L"windows system image manager", L"windows software development kit",
    L"windows media encoding script", L"windows media file editor", L"windows media profile editor", L"windows media stream editor",
    L"office language", L"configure java", L"about java", L"node.js command prompt", L"node.js documentation", L"git cmd", L"git bash",
    L"git gui", L"nsight monitor", L"product & cad configuration", L"modify integration", L"equation conversion manager",
    L"submission validator", L"studio sync", L"composer sync", L"read-only mode", L"system coupling", L"product launcher",
    L"visualize boost", L"style library manager", L"drawing resource transfer", L"property mapping",
    L"microsoft application virtualization", L"microsoft user experience virtualization", L"advanced scattering surface editor",
    L"coated surface editor", L"grating surface editor", L"fluorescent surface editor", L"polarizer surface editor",
    L"rough mirror surface editor", L"simple scattering surface editor", L"retro reflecting surface editor",
    L"thin lens surface editor", L"bsdf - brdf", L"iesna lm-63 viewer", L"eulumdat viewer", L"ray file editor", L"spectrum editor",
    L"virtual photometric lab", L"virtual 3d photometric lab", L"virtual human vision lab", L"virtual reality lab", L"speos libraries",
    L"speos materials", L"speos core", L"speos for nx", L"optics launcher", L"revision tool", L"sherlock part wizard",
    L"task scheduler 2025", L"microsoft xbox 360", L"autodesk access", L"autodesk app manager", L"moonlight internet streaming tester",
    L"autohotkey dash", L"gadgetpack tools", L"dock_64.exe", L"playnite.fullscreenapp.exe", L"vlc media player skinned",
    L"pulseview (debug)", L"zadig (pulseview", L"zadig", L"generate report", L"wsl settings", L"install newt", L"register with",
    L"unregister with", L"games for windows marketplace", L"optislang 3d", L"optislang postprocessing", L"visual gesture builder",
    L"visual profiler", L"microsoft mouse and keyboard center", L"changevideostandard.exe"}))return Helpers;
 if(Has(n,{L"xbox 360 command prompt", L"play hoyle games online", L"solidworks rx", L"solidworks task scheduler",
    L"routing library manager", L"composer player", L"design assistant 2025", L"ansys viewer", L"asset preparation",
    L"lighting and sensors listener", L"cml compiler", L"dynamic reporting - template editor", L"ensight launcher", L"forte monitor",
    L"forte simulate", L"ls-run", L"motion post", L"motion pre", L"remote visualization client", L"sherlock 3d viewer",
    L"sherlock laminate manager", L"sherlock life cycle manager", L"sherlock material manager", L"sherlock package manager",
    L"sherlock part library", L"sherlock result viewer", L"sherlock single project", L"sherlock solder manager", L"project editor 2025",
    L"user material editor", L"spreadsheet compare", L"supplier content center", L"diagnostic tools", L"download netmon",
    L"license (english)", L"get started", L"windows performance recorder", L"windows performance analyzer",
    L"windows memory diagnostic", L"windows media encoder", L"qt designer with qgis"}))return Helpers;
 if(n==L"setup"||n==L"protect"||n==L"speed up"||n==L"my products"||n==L"toolbox"||n==L"samples"||n==L"ni launcher"||n==L"launch app center"||n==L"fontmaker"||n==L"xbscale"||n==L"wacos")return Helpers;
 // Native WacOS binaries are language-independent; do not inspect parent path names.
 if(exe.rfind(L"wacos",0)==0){
  if(Has(exe,{L"finder", L"notes", L"calendar", L"reminders", L"textedit", L"contacts", L"preview", L"weather"}))return Productivity;
  if(Has(exe,{L"photos", L"screenshot"}))return Creative;
  if(Has(exe,{L"music", L"quicktime"}))return Entertainment;
  return Utilities;
 }
 if(Has(p,{L"\\games\\", L"\\steamapps\\common\\", L"steam://", L"playnite://", L"\\epic games\\"})||
    Has(n,{L"batman", L"call of duty", L"elden ring", L"feeding frenzy", L"forza horizon", L"hoyle board games", L"lego batman",
    L"marvel rivals", L"metro exodus", L"mortal kombat", L"alan wake", L"cyberpunk", L"dark souls", L"gears of war", L"resident evil",
    L"elder scrolls", L"red dead redemption", L"shadow fight", L"minecraft", L"roblox", L"valorant", L"league of legends", L"fortnite",
    L"epic games launcher", L"netmarble launcher", L"playnite", L"tlauncher", L"battle.net", L"riot client", L"ubisoft connect",
    L"ea app", L"xbox game", L"solitaire"})||Word(n,{L"steam", L"xbox", L"gog"}))return Games;
 if(Has(n,{L"photoshop", L"illustrator", L"premiere", L"after effects", L"lightroom", L"blender", L"gimp", L"krita", L"ableton",
    L"fl studio", L"audacity", L"davinci", L"figma", L"canva", L"capcut", L"reaper", L"clipchamp", L"cubase", L"studio one",
    L"inkscape", L"affinity", L"vegas", L"adobe audition", L"adobe media encoder", L"honestech", L"artcraft"})||Word(n,{L"paint",
    L"photos", L"camera", L"obs"}))return Creative;
 if(Has(n,{L"solidworks", L"ansys", L"autodesk inventor", L"altium designer", L"automation studio", L"matlab", L"ltspice", L"proteus",
    L"qgis", L"grass gis", L"saga gis", L"openscad", L"meshmixer", L"meshmixer", L"minitab", L"mission planner", L"optimum kinematics",
    L"dwg trueview", L"edrawings", L"ls-prepost", L"spaceclaim", L"workbench", L"mechanical", L"fluent 2025", L"discovery 2025",
    L"cfd-post", L"icem cfd", L"cfx 2025", L"turbogrid", L"aqwa", L"chemkin", L"fensap", L"polyflow", L"reaction workbench",
    L"optislang", L"additive 2025", L"acp 2025", L"speos", L"sherlock", L"rocky 2025", L"ensight", L"fdtd", L"feem 2025", L"dgtd 2025",
    L"charge 2025", L"heat 2025", L"mode 2025", L"interconnect 2025", L"mqw 2025", L"forte", L"pulseview", L"serial studio",
    L"foxglove", L"rstudio", L"acad.exe", L"microprocessor 8085 simulator"})||Has(p,{L"\\ansys inc\\", L"\\solidworks\\", L"\\altium\\",
    L"\\autodesk\\"}))return Engineering;
 if(Has(n,{L"discord", L"whatsapp", L"telegram", L"instagram", L"facebook", L"messenger", L"signal", L"skype", L"slack", L"reddit",
    L"microsoft teams", L"zoom workplace"})||n==L"element"||n==L"people")return Social;
 if(Has(n,{L"spotify", L"netflix", L"prime video", L"youtube", L"vlc", L"music", L"itunes", L"twitch", L"deezer", L"disney", L"plex",
    L"kindle", L"podcast", L"jellyfin", L"jellyflix", L"moonlight", L"komga",
    L"windows media player legacy"})||n==L"blink")return Entertainment;
 if(Has(n,{L"visual studio code", L"visual studio", L"vs code", L"python", L"node.js", L"android studio", L"intellij", L"pycharm",
    L"docker", L"ubuntu", L"wsl", L"cursor", L"postman", L"sql", L"unity", L"unreal", L"godot", L"java", L"stm32",
    L"arduino development", L"cmake", L"nsight", L"qt designer", L"antigravity", L"api monitor", L"autohotkey", L"wireshark",
    L"oracle virtualbox"})||Word(n,{L"git", L"sdk", L"r"})||n==L"fluid (ubuntu-24.04)")return Development;
 if(Has(n,{L"terminal", L"powershell", L"command prompt", L"calculator", L"activity monitor", L"task manager", L"settings",
    L"control panel", L"7-zip", L"winrar", L"notepad", L"snipping", L"clock", L"defender", L"nvidia", L"amd ", L"intel", L"realtek",
    L"logitech", L"bluetooth", L"backup", L"onedrive", L"dropbox", L"google drive", L"vpn", L"utility", L"utilities", L"character map",
    L"magnifier", L"registry editor", L"task scheduler", L"system information", L"system configuration", L"resource monitor",
    L"performance monitor", L"event viewer", L"computer management", L"disk cleanup", L"defragment", L"windows tools", L"hyper-v",
    L"iscsi", L"odbc", L"recovery drive", L"power toys", L"powertoys", L"wintoys", L"windhawk", L"rainmeter", L"lively wallpaper",
    L"windynamicdesktop", L"windynamicdesktop", L"advanced systemcare", L"cleanmy", L"cleanmyr", L"easeus", L"treesize",
    L"wise registry", L"msi afterburner", L"msi center", L"rivatuner", L"rivatuner", L"rectify11", L"remote desktop", L"filezilla",
    L"qbittorrent", L"tailscale", L"3utools", L"auto dark mode", L"windows security", L"print management", L"local security policy",
    L"services", L"steps recorder", L"speech recognition", L"on-screen keyboard", L"narrator", L"live captions", L"voice access",
    L"epass2003", L"xterm", L"osgeo4w shell", L"hp smart", L"pc manager",
    L"netgrove packet analysis tool"})||n==L"aerial"||n==L"gadgets"||n==L"run")return Utilities;
 if(Word(n,{L"word", L"excel", L"powerpoint", L"outlook", L"onenote", L"office", L"access", L"notes", L"calendar", L"mail", L"pdf",
    L"chrome", L"edge", L"firefox", L"opera", L"brave", L"vivaldi", L"zen", L"finder", L"files", L"contacts"})||
    Has(n,{L"chatgpt", L"claude", L"copilot", L"notion", L"anytype", L"todoist", L"fantastical", L"mendeley", L"zotero", L"mathtype",
    L"power bi", L"webcatalog", L"bitwarden", L"icloud", L"nextcloud", L"moodle", L"udemy", L"lm studio", L"wordpad", L"file explorer",
    L"sticky notes", L"quicklook", L"phone link", L"kde connect", L"fluentweather", L"awqat salaat", L"microsoft store",
    L"flow launcher", L"uwidgets", L"pdfcraft", L"blip", L"notas", L"calendário", L"lembretes"}))return Productivity;
 return Other;
}
inline bool Primary(int c){return c>All&&c<Utilities;}
}
