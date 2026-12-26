#pragma once
#include <string_view>
// Exact identity only: a similarly named Windows app must never select a guest asset.
namespace wsm_icon {
inline constexpr std::wstring_view Name(std::wstring_view id){
    constexpr std::wstring_view prefix=L"aumid:wsm.app.";
    if(!id.starts_with(prefix))return {};
    id.remove_prefix(prefix.size());
    constexpr std::pair<std::wstring_view,std::wstring_view> names[]={
        {L"com.apple.finder",L"Finder"},{L"com.apple.mobilephone",L"Phone"},
        {L"com.apple.helpviewer",L"Tips"},{L"com.apple.tips",L"Tips"},
        {L"com.apple.mobilesms",L"Messages"},{L"com.apple.dt.xcode",L"Xcode"},
        {L"com.apple.iphonesimulator",L"Simulator"},
        {L"com.apple.safari",L"Safari"},{L"com.apple.mail",L"Mail"},
        {L"com.apple.facetime",L"FaceTime"},{L"com.apple.appstore",L"App Store"},
        {L"com.apple.activitymonitor",L"Activity Monitor"},{L"com.apple.addressbook",L"Contacts"},
        {L"com.apple.calculator",L"Calculator"},{L"com.apple.clock",L"Clock"},
        {L"com.apple.dictionary",L"Dictionary"},{L"com.apple.findmy",L"Find My"},
        {L"com.apple.freeform",L"Freeform"},{L"com.apple.home",L"Home"},
        {L"com.apple.ibooksx",L"Books"},{L"com.apple.maps",L"Maps"},
        {L"com.apple.music",L"Music"},{L"com.apple.notes",L"Notes"},
        {L"com.apple.passwords",L"Passwords"},{L"com.apple.photos",L"Photos"},
        {L"com.apple.podcasts",L"Podcasts"},{L"com.apple.preview",L"Preview"},
        {L"com.apple.quicktimeplayerx",L"QuickTime Player"},{L"com.apple.reminders",L"Reminders"},
        {L"com.apple.screenshot.launcher",L"Screenshot"},{L"com.apple.shortcuts",L"Shortcuts"},
        {L"com.apple.systempreferences",L"Settings"},{L"com.apple.terminal",L"Terminal"},
        {L"com.apple.textedit",L"TextEdit"},{L"com.apple.tv",L"TV"},
        {L"com.apple.voicememos",L"Voice Memos"},{L"com.apple.backup.launcher",L"Time Machine"}
    };
    for(auto [key,name]:names)if(id==key)return name;
    return {};
}
inline constexpr bool Phone(std::wstring_view id){return id==L"aumid:wsm.app.com.apple.mobilephone";}
}
