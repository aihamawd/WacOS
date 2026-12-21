#pragma once
namespace dockspace {
// DWM_CLOAKED_SHELL == 2. APP/INHERITED cloaks are not evidence of
// membership in another virtual desktop. Never keep a ghost on that basis.
inline bool Include(bool visible,bool eligible,bool cloakQueryOK,unsigned cloak,bool otherVerified){
 return visible&&eligible&&cloakQueryOK&&(cloak==0||(cloak==2&&otherVerified));
}
inline bool NeedsDesktopSwitch(unsigned cloak){return cloak==2;}
}
