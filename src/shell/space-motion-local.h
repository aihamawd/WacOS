#pragma once
namespace spacemotion {
// Explicit WacOS animation requests may be offered to Explorer in a remote
// session where transport policy disables client-area effects. Never change
// system preferences; Explorer retains final authority over visual output.
inline bool RequestNative(bool reduced,bool queryOK,bool windowsEnabled,bool remote,bool remoteRequested){
 return !reduced&&queryOK&&(windowsEnabled||(remote&&remoteRequested));
}
}
