// TechScript bridge (order 1986): see techscript_bridge.h.
#include "techscript_bridge.h"
#include "abl.h"
#include "ablmc2_internal.h"
#include "brain_symbol_resolve.h"
#include "mech_brain_runtime.h"
#include "warrior.h"
#include <algorithm>
#include <cctype>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>
#include <vector>

namespace techscript {

namespace {

using C = BridgeClass;

// One row per script command of ablmc2.cpp, in the registry's names and parameter letters. The class is who may call;
// outMask marks the buffers the bridge owns; len is the length of each array parameter in order.
constexpr BridgeRow kRows[] = {
	{"setunitgunnery", "ii", 'i', C::World, 0, 0x00, {0, 0, 0}},
	{"getunitdamage", "i", 'i', C::Read, 0, 0x00, {0, 0, 0}},
	{"getunitdmgpts", "i", 'i', C::Read, 0, 0x00, {0, 0, 0}},
	{"setunitattackrate", "ii", 'i', C::World, 0, 0x00, {0, 0, 0}},
	{"setunitautotarget", "ib", 'i', C::World, 0, 0x00, {0, 0, 0}},
	{"setunitattackradius", "ir", 'i', C::World, 0, 0x00, {0, 0, 0}},
	{"setunittargetpriority", "iiiiii", 'i', C::World, 0, 0x00, {0, 0, 0}},
	{"setunitsensorvisible", "ib", 'i', C::World, 0, 0x00, {0, 0, 0}},
	{"orderunitturnto", "ir", 'i', C::World, 0, 0x00, {0, 0, 0}},
	{"orderunitshootpoint", "iR", 'i', C::World, 0, 0x00, {3, 0, 0}},
	{"getid", "", 'i', C::ReadSelf, 0, 0x00, {0, 0, 0}},
	{"gettime", "", 'r', C::Read, 0, 0x00, {0, 0, 0}},
	{"gettimeleft", "", 'r', C::Read, 0, 0x00, {0, 0, 0}},
	{"selectobject", "i", 'i', C::Self, 0, 0x00, {0, 0, 0}},
	{"selectwarrior", "i", 'i', C::Self, 0, 0x00, {0, 0, 0}},
	{"getwarriorstatus", "i", 'i', C::Read, 0, 0x00, {0, 0, 0}},
	{"getcontacts", "Iii", 'i', C::ReadSelf, 0, 0x01, {1024, 0, 0}},
	{"getenemycount", "i", 'i', C::ReadSelf, 0, 0x00, {0, 0, 0}},
	{"selectcontact", "ii", 'i', C::Self, 0, 0x00, {0, 0, 0}},
	{"getcontactid", "", 'i', C::ReadSelf, 0, 0x00, {0, 0, 0}},
	{"iscontact", "iii", 'i', C::Self, 0, 0x00, {0, 0, 0}},
	{"getcontactstatus", "I", 'i', C::ReadSelf, 0, 0x01, {1, 0, 0}},
	{"getcontactrelativeposition", "rr", 'i', C::ReadSelf, 0, 0x00, {0, 0, 0}},
	{"settarget", "ii", 0, C::World, 0, 0x00, {0, 0, 0}},
	{"gettarget", "i", 'i', C::ReadSelf, 0, 0x00, {0, 0, 0}},
	{"getweaponsready", "Ii", 'i', C::ReadSelf, 0, 0x01, {32, 0, 0}},
	{"getweaponslocked", "Ii", 'i', C::ReadSelf, 0, 0x01, {32, 0, 0}},
	{"getweaponsinrange", "Ii", 'i', C::ReadSelf, 0, 0x01, {32, 0, 0}},
	{"getweaponshots", "i", 'i', C::ReadSelf, 0, 0x00, {0, 0, 0}},
	{"getweaponranges", "iR", 0, C::Read, 0, 0x02, {3, 0, 0}},
	{"getobjectposition", "iR", 0, C::Read, 0, 0x02, {3, 0, 0}},
	{"getintegermemory", "i", 'i', C::ReadSelf, 0, 0x00, {0, 0, 0}},
	{"getrealmemory", "i", 'r', C::ReadSelf, 0, 0x00, {0, 0, 0}},
	{"getalarmtriggers", "I", 'i', C::ReadSelf, 0, 0x01, {15, 0, 0}},
	{"getchallenger", "i", 'i', C::ReadSelf, 0, 0x00, {0, 0, 0}},
	{"gettimewithoutorders", "", 'r', C::ReadSelf, 0, 0x00, {0, 0, 0}},
	{"getfireranges", "R", 0, C::Read, 0, 0x01, {4, 0, 0}},
	{"getattackers", "Ir", 'i', C::ReadSelf, 0, 0x01, {50, 0, 0}},
	{"getattackerinfo", "i", 'r', C::ReadSelf, 0, 0x00, {0, 0, 0}},
	{"setchallenger", "ii", 'i', C::World, 0, 0x00, {0, 0, 0}},
	{"setintegermemory", "ii", 0, C::Self, 0, 0x00, {0, 0, 0}},
	{"setrealmemory", "ir", 0, C::Self, 0, 0x00, {0, 0, 0}},
	{"hasmovegoal", "", 'b', C::ReadSelf, 0, 0x00, {0, 0, 0}},
	{"hasmovepath", "", 'b', C::ReadSelf, 0, 0x00, {0, 0, 0}},
	{"sortweapons", "Iii", 'i', C::Self, 0, 0x01, {32, 0, 0}},
	{"getvisualrange", "i", 'r', C::ReadSelf, 0, 0x00, {0, 0, 0}},
	{"getunitmates", "iI", 'i', C::ReadSelf, 0, 0x02, {1024, 0, 0}},
	{"gettacorder", "irI", 'i', C::ReadSelf, 0, 0x04, {19, 0, 0}},
	{"getlasttacorder", "irI", 'i', C::ReadSelf, 0, 0x04, {14, 0, 0}},
	{"getobjects", "iI", 'i', C::Read, 0, 0x02, {1024, 0, 0}},
	{"orderwait", "rb", 'i', C::Self, 0, 0x00, {0, 0, 0}},
	{"ordermoveto", "Rb", 'i', C::Self, 0, 0x00, {3, 0, 0}},
	{"ordermovetoobject", "ib", 'i', C::Self, 0, 0x00, {0, 0, 0}},
	{"ordermovetocontact", "b", 'i', C::Self, 0, 0x00, {0, 0, 0}},
	{"orderpowerdown", "", 'i', C::Self, 0, 0x00, {0, 0, 0}},
	{"orderpowerup", "", 'i', C::Self, 0, 0x00, {0, 0, 0}},
	{"orderattackobject", "iiiib", 'i', C::Self, 0, 0x00, {0, 0, 0}},
	{"orderattackcontact", "iiib", 'i', C::Self, 0, 0x00, {0, 0, 0}},
	{"orderwithdraw", "", 'i', C::Self, 0, 0x00, {0, 0, 0}},
	{"objectinwithdrawal", "i", 'i', C::Read, 0, 0x00, {0, 0, 0}},
	{"damageobject", "iiirirr", 'i', C::World, 0, 0x00, {0, 0, 0}},
	{"setattackradius", "r", 'r', C::Self, 0, 0x00, {0, 0, 0}},
	{"objectchangesides", "ii", 0, C::World, kStops, 0x00, {0, 0, 0}},
	{"distancetoobject", "ii", 'r', C::Read, 0, 0x00, {0, 0, 0}},
	{"distancetoposition", "iR", 'r', C::Read, 0, 0x00, {3, 0, 0}},
	{"objectsuicide", "i", 0, C::World, 0, 0x00, {0, 0, 0}},
	{"objectcreate", "i", 'i', C::World, 0, 0x00, {0, 0, 0}},
	{"objectexists", "i", 'i', C::Read, 0, 0x00, {0, 0, 0}},
	{"objectstatus", "i", 'i', C::Read, 0, 0x00, {0, 0, 0}},
	{"objectstatuscount", "iI", 0, C::Read, 0, 0x02, {9, 0, 0}},
	{"objectvisible", "ii", 'i', C::Read, 0, 0x00, {0, 0, 0}},
	{"objectside", "i", 'i', C::Read, 0, 0x00, {0, 0, 0}},
	{"objectcommander", "i", 'i', C::Read, 0, 0x00, {0, 0, 0}},
	{"objectclass", "i", 'i', C::Read, 0, 0x00, {0, 0, 0}},
	{"settimer", "i*", 'i', C::World, kStops, 0x00, {0, 0, 0}},
	{"checktimer", "i", 'r', C::Read, kStops, 0x00, {0, 0, 0}},
	{"endtimer", "i", 0, C::World, 0, 0x00, {0, 0, 0}},
	{"setobjectivestatus", "ii", 'i', C::World, 0, 0x00, {0, 0, 0}},
	{"checkobjectivestatus", "i", 'i', C::Read, 0, 0x00, {0, 0, 0}},
	{"setobjectivetype", "ii", 'i', C::World, 0, 0x00, {0, 0, 0}},
	{"checkobjectivetype", "i", 'i', C::Read, 0, 0x00, {0, 0, 0}},
	{"playdigitalmusic", "i", 'i', C::Show, 0, 0x00, {0, 0, 0}},
	{"stopmusic", "", 'i', C::Show, 0, 0x00, {0, 0, 0}},
	{"playsoundeffect", "i", 'i', C::Show, 0, 0x00, {0, 0, 0}},
	{"playvideo", "C", 'i', C::Show, 0, 0x00, {128, 0, 0}},
	{"setradio", "ib", 'i', C::Show, 0, 0x00, {0, 0, 0}},
	{"playspeech", "ii", 'i', C::Show, 0, 0x00, {0, 0, 0}},
	{"playbetty", "i", 'i', C::Show, 0, 0x00, {0, 0, 0}},
	{"setobjectactive", "ib", 'i', C::World, 0, 0x00, {0, 0, 0}},
	{"objecttypeid", "i", 'i', C::Read, 0, 0x00, {0, 0, 0}},
	{"getterrainobjectpartid", "ii", 'i', C::Read, 0, 0x00, {0, 0, 0}},
	{"objectremove", "i", 'i', C::World, 0, 0x00, {0, 0, 0}},
	{"inarea", "iRri", 'b', C::Read, 0, 0x00, {3, 0, 0}},
	{"createinfantry", "iiRi", 'i', C::World, 0, 0x00, {3, 0, 0}},
	{"getsensorsworking", "i", 'i', C::Read, 0, 0x00, {0, 0, 0}},
	{"getcurrentbrvalue", "i", 'i', C::Read, 0, 0x00, {0, 0, 0}},
	{"setcurrentbrvalue", "ii", 0, C::World, 0, 0x00, {0, 0, 0}},
	{"getarmorpts", "i", 'i', C::Read, 0, 0x00, {0, 0, 0}},
	{"getmaxarmor", "i", 'i', C::Read, 0, 0x00, {0, 0, 0}},
	{"getpilotid", "i", 'i', C::Read, 0, 0x00, {0, 0, 0}},
	{"getpilotwounds", "i", 'r', C::Read, 0, 0x00, {0, 0, 0}},
	{"setpilotwounds", "ii", 0, C::World, 0, 0x00, {0, 0, 0}},
	{"getobjectactive", "i", 'i', C::Read, 0, 0x00, {0, 0, 0}},
	{"getobjectdamage", "i", 'i', C::Read, 0, 0x00, {0, 0, 0}},
	{"getobjectdmgpts", "i", 'i', C::Read, 0, 0x00, {0, 0, 0}},
	{"getobjectmaxdmg", "i", 'i', C::Read, 0, 0x00, {0, 0, 0}},
	{"setobjectdamage", "ii", 'i', C::World, 0, 0x00, {0, 0, 0}},
	{"getglobalvalue", "i", 'r', C::Read, 0, 0x00, {0, 0, 0}},
	{"setglobalvalue", "i*", 0, C::World, 0, 0x00, {0, 0, 0}},
	{"setobjectivepos", "i***", 0, C::World, 0, 0x00, {0, 0, 0}},
	{"setsensorrange", "ir", 0, C::World, 0, 0x00, {0, 0, 0}},
	{"settonnage", "ir", 0, C::World, 0, 0x00, {0, 0, 0}},
	{"setexplosiondamage", "ir", 0, C::World, 0, 0x00, {0, 0, 0}},
	{"setexplosionradius", "ir", 0, C::World, 0, 0x00, {0, 0, 0}},
	{"setsalvage", "iii", 'b', C::Campaign, 0, 0x00, {0, 0, 0}},
	{"setsalvagestatus", "ib", 'b', C::Campaign, 0, 0x00, {0, 0, 0}},
	{"setanimation", "iii", 0, C::World, 0, 0x00, {0, 0, 0}},
	{"setrevealed", "i*R", 0, C::World, 0, 0x00, {3, 0, 0}},
	{"getsalvage", "iiII", 0, C::Read, 0, 0x0c, {64, 64, 0}},
	{"orderrefit", "ii", 0, C::Self, 0, 0x00, {0, 0, 0}},
	{"setcaptured", "i", 0, C::World, 0, 0x00, {0, 0, 0}},
	{"ordercapture", "ii", 0, C::Self, 0, 0x00, {0, 0, 0}},
	{"setcapturable", "ib", 0, C::World, 0, 0x00, {0, 0, 0}},
	{"iscaptured", "i", 'i', C::Read, 0, 0x00, {0, 0, 0}},
	{"iscapturable", "ii", 'b', C::Read, 0, 0x00, {0, 0, 0}},
	{"wasevercapturable", "i", 'b', C::Read, 0, 0x00, {0, 0, 0}},
	{"setbuildingname", "ii", 0, C::World, 0, 0x00, {0, 0, 0}},
	{"callstrike", "iirrrb", 0, C::World, kStops, 0x00, {0, 0, 0}},
	{"callstrikeex", "iirrrbr", 0, C::World, kStops, 0x00, {0, 0, 0}},
	{"orderloadelementals", "i", 0, C::Self, 0, 0x00, {0, 0, 0}},
	{"orderdeployelementals", "i", 0, C::Self, 0, 0x00, {0, 0, 0}},
	{"addprisoner", "ii", 'i', C::Campaign, 0, 0x00, {0, 0, 0}},
	{"lockgateopen", "i", 0, C::World, 0, 0x00, {0, 0, 0}},
	{"lockgateclosed", "i", 0, C::World, 0, 0x00, {0, 0, 0}},
	{"releasegatelock", "i", 0, C::World, 0, 0x00, {0, 0, 0}},
	{"isgateopen", "i", 'b', C::Read, 0, 0x00, {0, 0, 0}},
	{"getrelativepositiontopoint", "RrriR", 0, C::Read, 0, 0x10, {3, 3, 0}},
	{"getrelativepositiontoobject", "irriR", 0, C::Read, 0, 0x10, {3, 0, 0}},
	{"getunitstatus", "i", 'r', C::Read, 0, 0x00, {0, 0, 0}},
	{"repair", "ir", 0, C::World, 0, 0x00, {0, 0, 0}},
	{"getfixed", "iii", 'i', C::Read, 0, 0x00, {0, 0, 0}},
	{"getrepairstate", "i", 'i', C::Read, 0, 0x00, {0, 0, 0}},
	{"isteamtargeting", "iii", 'b', C::Read, 0, 0x00, {0, 0, 0}},
	{"isteamcapturing", "iii", 'b', C::Read, 0, 0x00, {0, 0, 0}},
	{"sendmessage", "ii", 0, C::Vm, 0, 0x00, {0, 0, 0}},
	{"getmessage", "i", 'i', C::Vm, 0, 0x00, {0, 0, 0}},
	{"gethometeam", "", 'i', C::Local, 0, 0x00, {0, 0, 0}},
	{"isserver", "", 'b', C::Local, 0, 0x00, {0, 0, 0}},
	{"calcpartid", "iiii", 'i', C::Read, 0, 0x00, {0, 0, 0}},
	{"setdebugstring", "iiC", 0, C::Debug, 0, 0x00, {128, 0, 0}},
	{"break", "", 0, C::Vm, 0, 0x00, {0, 0, 0}},
	{"pathexists", "iiiii", 'i', C::Read, 0, 0x00, {0, 0, 0}},
	{"convertcoords", "iRI", 'i', C::Read, 0, 0x04, {3, 2, 0}},
	{"newmoveto", "Ri", 'i', C::Vm, 0, 0x00, {3, 0, 0}},
	{"newmovetoobject", "ii", 'i', C::Vm, 0, 0x00, {0, 0, 0}},
	{"newpower", "b", 'i', C::Vm, 0, 0x00, {0, 0, 0}},
	{"newpower_part", "ib", 'i', C::Vm, 0, 0x00, {0, 0, 0}},
	{"newattack", "ii", 'i', C::Vm, 0, 0x00, {0, 0, 0}},
	{"newcapture", "ii", 'i', C::Vm, 0, 0x00, {0, 0, 0}},
	{"newscan", "ii", 'i', C::Vm, 0, 0x00, {0, 0, 0}},
	{"newcontrol", "ii", 'i', C::Vm, 0, 0x00, {0, 0, 0}},
	{"coremoveto", "Ri", 'i', C::Vm, 0, 0x00, {3, 0, 0}},
	{"coremovetoobject", "ii", 'i', C::Vm, 0, 0x00, {0, 0, 0}},
	{"corepower", "b", 'i', C::Vm, 0, 0x00, {0, 0, 0}},
	{"coreattack", "ii", 'i', C::Vm, 0, 0x00, {0, 0, 0}},
	{"corecapture", "ii", 'i', C::Vm, 0, 0x00, {0, 0, 0}},
	{"corescan", "ii", 'i', C::Vm, 0, 0x00, {0, 0, 0}},
	{"corecontrol", "ii", 'i', C::Vm, 0, 0x00, {0, 0, 0}},
	{"coreeject", "", 'i', C::Vm, 0, 0x00, {0, 0, 0}},
	{"setpilotstate", "i", 'i', C::Vm, 0, 0x00, {0, 0, 0}},
	{"getpilotstate", "", 'i', C::Vm, 0, 0x00, {0, 0, 0}},
	{"getnextpilotevent", "I", 'i', C::Self, 0, 0x01, {15, 0, 0}},
	{"settargetpriority", "iiiii", 'i', C::Self, 0, 0x00, {0, 0, 0}},
	{"setdebugwindow", "ii", 'i', C::Vm, 0, 0x00, {0, 0, 0}},
	{"setmoviemode", "", 0, C::Show, 0, 0x00, {0, 0, 0}},
	{"endmoviemode", "", 0, C::Show, 0, 0x00, {0, 0, 0}},
	{"fadetocolor", "ir", 0, C::Show, 0, 0x00, {0, 0, 0}},
	{"forcemovieend", "", 'i', C::Local, 0, 0x00, {0, 0, 0}},
	{"getcameraposition", "R", 0, C::Show, 0, 0x01, {3, 0, 0}},
	{"setcameraposition", "R", 0, C::Show, 0, 0x00, {3, 0, 0}},
	{"setcameragoalposition", "Rr", 0, C::Show, 0, 0x00, {3, 0, 0}},
	{"getcameragoalposition", "R", 0, C::Show, 0, 0x01, {3, 0, 0}},
	{"getcamerarotation", "R", 0, C::Show, 0, 0x01, {3, 0, 0}},
	{"setcamerarotation", "R", 0, C::Show, 0, 0x00, {3, 0, 0}},
	{"setcameragoalrotation", "Rr", 0, C::Show, 0, 0x00, {3, 0, 0}},
	{"getcameragoalrotation", "R", 0, C::Show, 0, 0x01, {3, 0, 0}},
	{"getcamerazoom", "", 'r', C::Show, 0, 0x00, {0, 0, 0}},
	{"setcamerazoom", "r", 0, C::Show, 0, 0x00, {0, 0, 0}},
	{"getcameragoalzoom", "", 'r', C::Show, 0, 0x00, {0, 0, 0}},
	{"setcameragoalzoom", "rr", 0, C::Show, 0, 0x00, {0, 0, 0}},
	{"setcameravelocity", "R", 0, C::Show, 0, 0x00, {3, 0, 0}},
	{"getcameravelocity", "R", 0, C::Show, 0, 0x01, {3, 0, 0}},
	{"setcameragoalvelocity", "Rr", 0, C::Show, 0, 0x00, {3, 0, 0}},
	{"getcameragoalvelocity", "R", 0, C::Show, 0, 0x01, {3, 0, 0}},
	{"setcameralookobject", "i", 0, C::Show, 0, 0x00, {0, 0, 0}},
	{"getcameralookobject", "", 'i', C::Show, 0, 0x00, {0, 0, 0}},
	{"getcameraframelength", "", 'r', C::Local, 0, 0x00, {0, 0, 0}},
	{"getmissionwon", "", 'b', C::Read, 0, 0x00, {0, 0, 0}},
	{"getmissionlost", "", 'b', C::Read, 0, 0x00, {0, 0, 0}},
	{"getobjectivesuccess", "", 'b', C::World, 0, 0x00, {0, 0, 0}},
	{"getobjectivefailed", "", 'b', C::World, 0, 0x00, {0, 0, 0}},
	{"getenemydestroyed", "", 'b', C::World, 0, 0x00, {0, 0, 0}},
	{"getfriendlydestroyed", "", 'b', C::World, 0, 0x00, {0, 0, 0}},
	{"getplayerincombat", "", 'b', C::Local, 0, 0x00, {0, 0, 0}},
	{"getsensorsactive", "", 'b', C::Local, 0, 0x00, {0, 0, 0}},
	{"getcurrentmusicid", "", 'i', C::Local, 0, 0x00, {0, 0, 0}},
	{"getmissiontune", "", 'i', C::Local, 0, 0x00, {0, 0, 0}},
	{"requesthelp", "iRrRri", 'r', C::Self, 0, 0x00, {3, 3, 0}},
	{"requesttarget", "Rr", 'i', C::Self, 0, 0x00, {3, 0, 0}},
	{"requestshelter", "*", 'i', C::Self, 0, 0x00, {0, 0, 0}},
	{"mcprint", "?", 0, C::Debug, 0, 0x00, {0, 0, 0}},
	{"getmissionstatus", "", 'i', C::Read, 0, 0x00, {0, 0, 0}},
	{"addtriggerarea", "iiiiii", 'i', C::World, kStops, 0x00, {0, 0, 0}},
	{"istriggerareahit", "i", 'b', C::Read, 0, 0x00, {0, 0, 0}},
	{"resettriggerarea", "i", 0, C::World, 0, 0x00, {0, 0, 0}},
	{"removetriggerarea", "i", 0, C::World, 0, 0x00, {0, 0, 0}},
	{"getweapons", "Ii", 'i', C::ReadSelf, 0, 0x01, {32, 0, 0}},
	{"setmovearea", "Rr", 0, C::Self, 0, 0x00, {3, 0, 0}},
	{"getweaponsstatus", "I", 'i', C::ReadSelf, 0, 0x01, {32, 0, 0}},
	{"cleartacorder", "", 0, C::Self, 0, 0x00, {0, 0, 0}},
	{"playwave", "Ci", 'i', C::Show, 0, 0x00, {128, 0, 0}},
	{"objectteam", "i", 'i', C::Read, 0, 0x00, {0, 0, 0}},
	{"setwillhelp", "b", 'b', C::Self, 0, 0x00, {0, 0, 0}},
	{"getlastscan", "", 'i', C::ReadSelf, 0, 0x00, {0, 0, 0}},
	{"getmapinfo", "I", 0, C::Read, 0, 0x01, {2, 0, 0}},
	{"getgeneralalarm", "", 'i', C::Read, 0, 0x00, {0, 0, 0}},
	{"setgeneralalarm", "i", 0, C::World, 0, 0x00, {0, 0, 0}},
	{"isoffmap", "R", 'b', C::ReadSelf, 0, 0x00, {3, 0, 0}},
	{"setgoalplanning", "b", 'b', C::Self, 0, 0x00, {0, 0, 0}},
	{"seteject", "b", 'b', C::Self, 0, 0x00, {0, 0, 0}},
	{"setkeepmoving", "b", 'b', C::Self, 0, 0x00, {0, 0, 0}},
	{"animationcallout", "ibbri", 'b', C::Show, 0, 0x00, {0, 0, 0}},
	{"tutorialtext", "i", 0, C::Show, 0, 0x00, {0, 0, 0}},
	{"guiisaoe", "", 'b', C::Local, 0, 0x00, {0, 0, 0}},
	{"logisticsscreenid", "", 'i', C::Local, 0, 0x00, {0, 0, 0}},
	{"logisticsanimationcallout", "ibri", 'b', C::Show, 0, 0x00, {0, 0, 0}},
	{"logisticsincallout", "", 'b', C::Local, 0, 0x00, {0, 0, 0}},
	{"isplayingvoiceover", "", 'b', C::Local, 0, 0x00, {0, 0, 0}},
	{"getlogisticstime", "", 'r', C::Local, 0, 0x00, {0, 0, 0}},
	{"stopvoiceover", "", 0, C::Show, 0, 0x00, {0, 0, 0}},
	{"incallout", "", 'b', C::Local, 0, 0x00, {0, 0, 0}},
	{"setinvulnerable", "b", 0, C::World, 0, 0x00, {0, 0, 0}},
	{"freezegui", "b", 0, C::Show, 0, 0x00, {0, 0, 0}},
	{"setwillrequesthelp", "b", 0, C::Self, 0, 0x00, {0, 0, 0}},
	{"tdebugstring", "C", 0, C::Debug, 0, 0x00, {128, 0, 0}},
	{"isdeadorfled", "i", 'b', C::Read, 0, 0x00, {0, 0, 0}},
	{"printteamstatus", "i", 0, C::Debug, 0, 0x00, {0, 0, 0}},
	{"settextmsg", "i?i", 0, C::Show, 0, 0x00, {0, 0, 0}},
	{"setlargemsg", "i?i", 0, C::Show, 0, 0x00, {0, 0, 0}},
	{"setmissiontune", "i", 0, C::Show, 0, 0x00, {0, 0, 0}},
	{"addresourcepoints", "i", 0, C::Campaign, 0, 0x00, {0, 0, 0}},
	{"addmoney", "i", 0, C::Campaign, 0, 0x00, {0, 0, 0}},
	{"settxtbuildingname", "iC", 0, C::World, 0, 0x00, {128, 0, 0}},
	{"ablprint", "C*", 0, C::Debug, 0, 0x00, {128, 0, 0}},
	{"teleporttopoint", "iR", 0, C::World, 0, 0x00, {3, 0, 0}},
	{"addmovertoplayer", "iii", 0, C::Campaign, 0, 0x00, {0, 0, 0}},
	{"removemoverfromplayer", "iii", 0, C::Campaign, 0, 0x00, {0, 0, 0}},
	{"setbrain", "iC", 0, C::Vm, 0, 0x00, {128, 0, 0}},
	{"setbrainnew", "iC", 0, C::Vm, 0, 0x00, {128, 0, 0}},
	{"setpartid", "ii", 0, C::World, 0, 0x00, {0, 0, 0}},
	{"destroymechbodylocation", "ii", 0, C::World, 0, 0x00, {0, 0, 0}},
	{"damagemecharmor", "i", 0, C::World, 0, 0x00, {0, 0, 0}},
	{"setmechgesture", "ii", 0, C::World, 0, 0x00, {0, 0, 0}},
	{"setunitforcegroup", "ii", 0, C::World, 0, 0x00, {0, 0, 0}},
	{"toggleairstrike", "", 0, C::World, 0, 0x00, {0, 0, 0}},
	{"togglesensorstrike", "", 0, C::World, 0, 0x00, {0, 0, 0}},
	{"toggleartillerypiece", "", 0, C::World, 0, 0x00, {0, 0, 0}},
	{"togglerepairtruck", "", 0, C::World, 0, 0x00, {0, 0, 0}},
	{"togglesalvagecraft", "", 0, C::World, 0, 0x00, {0, 0, 0}},
	{"setrepairtruckenabled", "b", 0, C::World, 0, 0x00, {0, 0, 0}},
	{"setsalvagecraftenabled", "b", 0, C::World, 0, 0x00, {0, 0, 0}},
	{"gettargetrelativeposition", "ivv", 0, C::ReadSelf, 0, 0x06, {1, 1, 0}},
	{"getrelativepositiontotarget", "i*iR", 0, C::ReadSelf, 0, 0x08, {3, 0, 0}},
	{"newdistancetoposition", "iR", 'r', C::ReadSelf, 0, 0x00, {3, 0, 0}},
	{"numfriendswithinradius", "i*", 'i', C::ReadSelf, 0, 0x00, {0, 0, 0}},
	{"numenemieswithinradius", "i*", 'i', C::ReadSelf, 0, 0x00, {0, 0, 0}},
	{"hasorderfromplayer", "", 'b', C::Local, 0, 0x00, {0, 0, 0}},
	{"isselected", "", 'b', C::Local, 0, 0x00, {0, 0, 0}},
	{"isrefit", "", 'b', C::ReadSelf, 0, 0x00, {0, 0, 0}},
	{"needsrefit", "", 'b', C::ReadSelf, 0, 0x00, {0, 0, 0}},
	{"hirepilot", "C", 0, C::Campaign, 0, 0x00, {128, 0, 0}},
	{"addnewpilot", "iCC", 0, C::Campaign, 0, 0x00, {128, 128, 0}},
	{"addnewpilottoplayer", "iCC", 0, C::Campaign, 0, 0x00, {128, 128, 0}},
	{"autorepairwithinradius", "i*", 0, C::Self, 0, 0x00, {0, 0, 0}},
	{"automedicalwithinradius", "i*", 0, C::Self, 0, 0x00, {0, 0, 0}},
	{"autoscan", "", 'b', C::Self, 0, 0x00, {0, 0, 0}},
	{"scanareacapture", "*", 'i', C::Self, 0, 0x00, {0, 0, 0}},
	{"scanarearepair", "*", 0, C::Self, 0, 0x00, {0, 0, 0}},
	{"setcampaignglobalvar", "ii", 0, C::Campaign, 0, 0x00, {0, 0, 0}},
	{"getcampaignglobalvar", "i", 'i', C::Read, 0, 0x00, {0, 0, 0}},
	{"setfixedbuildingrp", "ii", 0, C::Campaign, 0, 0x00, {0, 0, 0}},
	{"gettimeoflaststep", "", 'r', C::ReadSelf, 0, 0x00, {0, 0, 0}},
	{"iscurtacordermoveorder", "", 'b', C::Read, 0, 0x00, {0, 0, 0}},
	{"getcurtacordertime", "", 'r', C::Read, 0, 0x00, {0, 0, 0}},
	{"clearmoveorders", "", 0, C::Self, 0, 0x00, {0, 0, 0}},
	{"mw4face", "ii", 'b', C::World, 0, 0x00, {0, 0, 0}},
	{"mw4lastattacker", "ir", 'i', C::ReadSelf, 0, 0x00, {0, 0, 0}},
	{"mw4newstrikes", "R", 'i', C::Vm, 0, 0x00, {3, 0, 0}},
	{"mw4event", "C", 'b', C::Show, 0, 0x00, {128, 0, 0}},
	{"mw4showgoal", "i", 0, C::Show, 0, 0x00, {0, 0, 0}},
	{"mw4hidegoal", "i", 0, C::Show, 0, 0x00, {0, 0, 0}},
	{"mw4difficulty", "", 'i', C::Read, 0, 0x00, {0, 0, 0}},
	{"mw4strength", "", 'i', C::Read, 0, 0x00, {0, 0, 0}},
	{"mw4findtarget", "iri", 'i', C::ReadSelf, 0, 0x00, {0, 0, 0}},
	{"findgroupcontact", "iriIiib", 'i', C::Vm, 0, 0x08, {16, 0, 0}},
	{"setfieldpoint", "irribC", 0, C::World, 0, 0x00, {128, 0, 0}},
	{"setfieldfocus", "ii", 0, C::World, 0, 0x00, {0, 0, 0}},
	{"fieldpointvisible", "i", 'b', C::Read, 0, 0x00, {0, 0, 0}},
	{"setgroupmode", "ii", 0, C::World, 0, 0x00, {0, 0, 0}},
	{"getgroupmode", "i", 'i', C::Read, 0, 0x00, {0, 0, 0}},
	// Commands the registry gained after the draft (ablmc2.cpp, the block after getgroupmode).
	{"mapsize", "", 'i', C::Read, 0, 0x00, {0, 0, 0}},
	{"getpilotphoto", "i", 'i', C::Read, 0, 0x00, {0, 0, 0}},
	{"getcurrenttonnage", "i", 'r', C::Read, 0, 0x00, {0, 0, 0}},
	{"setunitwounds", "ii", 0, C::World, 0, 0x00, {0, 0, 0}},
	{"setnewpilot", "iCC", 0, C::World, 0, 0x00, {128, 128, 0}},
	{"setbismsg", "iCi", 0, C::Show, 0, 0x00, {128, 0, 0}},
	{"togglesalavagecraft", "", 0, C::World, 0, 0x00, {0, 0, 0}},
	{"setairstrikeenabled", "b", 0, C::World, 0, 0x00, {0, 0, 0}},
	{"setartillerypieceenabled", "b", 0, C::World, 0, 0x00, {0, 0, 0}},
	{"setsensorstrikeenabled", "b", 0, C::World, 0, 0x00, {0, 0, 0}},
	{"setscoutcopterenabled", "b", 0, C::World, 0, 0x00, {0, 0, 0}},
	{"setdroneenabled", "b", 0, C::World, 0, 0x00, {0, 0, 0}},
	{"sethumveeenabled", "b", 0, C::World, 0, 0x00, {0, 0, 0}},
	{"setrescueenabled", "b", 0, C::World, 0, 0x00, {0, 0, 0}},
	{"setstingerenabled", "b", 0, C::World, 0, 0x00, {0, 0, 0}},
	{"setsupplyenabled", "b", 0, C::World, 0, 0x00, {0, 0, 0}},
	{"settransportenabled", "b", 0, C::World, 0, 0x00, {0, 0, 0}},
	{"setdeployerenabled", "b", 0, C::World, 0, 0x00, {0, 0, 0}},
	{"setelementalenabled", "b", 0, C::World, 0, 0x00, {0, 0, 0}},
	{"sethoverenabled", "b", 0, C::World, 0, 0x00, {0, 0, 0}},
	{"setmarinesenabled", "b", 0, C::World, 0, 0x00, {0, 0, 0}},
	{"setspotterenabled", "b", 0, C::World, 0, 0x00, {0, 0, 0}},
	{"toggledeployer", "", 0, C::World, 0, 0x00, {0, 0, 0}},
	{"addmovertoinventory", "iii", 0, C::World, 0, 0x00, {0, 0, 0}},
	// The colon forms only the compiler selects: the plain names above are what a Special writes.
	{":removemoverfromplayer", "i", 0, C::Vm, 0, 0x00, {0, 0, 0}},
	{":autorepairwithinradius", "ir", 'i', C::Vm, 0, 0x00, {0, 0, 0}},
};
constexpr size_t kRowCount = sizeof(kRows) / sizeof(kRows[0]);

uint32_t g_entries = 0;
MechWarrior* g_batchUnit = nullptr;	// the unit whose BridgeBatch is open
bool g_batchOpen = false;
int g_tableState = 0;	// 0 unchecked, 1 equal to the registry, 2 differs: the bridge refuses everything

// The 23 words the engine dispatcher owns; only the unknown-word message uses them.
constexpr const char* kEngineWords[] = {
	"Brain.CorePower", "Brain.CoreAttack", "Brain.CoreEject", "OPORD.CoreAttack", "OPORD.CoreGuard", "OPORD.CorePatrol",
	"OPORD.CoreMoveTo", "Unit.Retreat", "Unit.Eject", "Unit.ClearMoveOrders", "UnitQuery.SetTargetpriority", "HOLD",
	"Unit.SetState", "Unit.SetStatePrev", "Unit.InState", "Unit.NotInState", "Unit.SetStateIf", "WAIT_UNTIL", "WAIT", "STOP",
	"TechSpecial.Call", "Var.Set", "Var.Get"};

// The name after the last dot, folded to lower case.
std::string bareName (const char* word) {
	std::string whole(word);
	whole.resize(std::min(whole.size(), whole.find_first_of(" \t")));	// a DO line: its first word only
	const size_t dot = whole.rfind('.');
	std::string name(dot == std::string::npos ? whole : whole.substr(dot + 1));
	for (char& c : name) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
	return name;
}

const BridgeRow* findRow (const std::string& name) {
	for (const BridgeRow& row : kRows)
		if (name == row.name) return &row;
	return nullptr;
}

int editDistance (const std::string& a, const std::string& b) {
	std::vector<int> prev(b.size() + 1), cur(b.size() + 1);
	for (size_t j = 0; j <= b.size(); ++j) prev[j] = static_cast<int>(j);
	for (size_t i = 1; i <= a.size(); ++i) {
		cur[0] = static_cast<int>(i);
		for (size_t j = 1; j <= b.size(); ++j)
			cur[j] = std::min({prev[j] + 1, cur[j - 1] + 1, prev[j - 1] + (a[i - 1] == b[j - 1] ? 0 : 1)});
		std::swap(prev, cur);
	}
	return prev[b.size()];
}

struct Token { std::string text; bool quoted = false; };

// Words split at blanks; "..." and [...] keep their blanks and count as quoted text.
std::vector<Token> tokenize (const char* p) {
	std::vector<Token> out;
	while (*p) {
		while (*p == ' ' || *p == '\t') ++p;
		if (!*p) break;
		Token t;
		if (*p == '"' || *p == '[') {
			const char close = (*p == '"') ? '"' : ']';
			const char* end = std::strchr(p + 1, close);
			if (end) {
				t.text.assign(p + 1, end);
				t.quoted = true;
				p = end + 1;
				out.push_back(std::move(t));
				continue;
			}
		}
		const char* start = p;
		while (*p && *p != ' ' && *p != '\t') ++p;
		t.text.assign(start, p);
		out.push_back(std::move(t));
	}
	return out;
}

// A finite number inside the int range; anything else (NaN, infinity, too large, trailing text) is refused.
bool parseNumber (const std::string& s, double& out, bool& whole) {
	if (s.empty() || s.find_first_not_of("0123456789+-.eE") != std::string::npos) return false;
	const char* first = s.c_str() + (s[0] == '+' ? 1 : 0);
	const char* last = s.c_str() + s.size();
	double v = 0;
	const auto r = std::from_chars(first, last, v);
	if (r.ec != std::errc() || r.ptr != last || !std::isfinite(v)) return false;
	if (std::fabs(v) > static_cast<double>(std::numeric_limits<int32_t>::max())) return false;
	out = v;
	whole = (s.find_first_of(".eE") == std::string::npos);
	return true;
}

bool parseBool (const std::string& s, bool& out) {
	if (_stricmp(s.c_str(), "TRUE") == 0) { out = true; return true; }
	if (_stricmp(s.c_str(), "FALSE") == 0) { out = false; return true; }
	return false;
}

// What a value slot of a BridgeCall holds (BridgeCall::kind).
enum : uint8_t { kInt = 0, kReal = 1, kBool = 2, kText = 3 };

// A whole number or a sum of them and named constants ("A+B"), in 64 bits; every term and the sum stay inside the
// int range, so the same line gives the same answer on every platform (the shared resolver adds in a `long`).
bool resolveIntChecked (const char* expr, int64_t& out) {
	int64_t sum = 0;
	const char* termStart = expr;
	for (const char* p = expr;; ++p) {
		if (*p != '+' && *p != '\0') continue;
		const std::string term(termStart, p);
		if (term.empty() || term.find_first_of(" \t") != std::string::npos) return false;
		const auto value = brainResolveSymbolToken(term.c_str());
		if (!value || *value > std::numeric_limits<int32_t>::max() || *value < std::numeric_limits<int32_t>::min()) return false;
		sum += *value;
		if (sum > std::numeric_limits<int32_t>::max() || sum < std::numeric_limits<int32_t>::min()) return false;
		if (*p == '\0') break;
		termStart = p + 1;
	}
	out = sum;
	return true;
}

void putReal (BridgeCall& call, int slot, float f) { std::memcpy(&call.value[slot], &f, sizeof(f)); }
float getReal (const BridgeCall& call, int slot) { float f; std::memcpy(&f, &call.value[slot], sizeof(f)); return f; }

}  // namespace

std::span<const BridgeRow> bridgeRows () { return {kRows, kRowCount}; }

const BridgeRow* bridgeFind (const char* word) {
	if (!word || !*word) return nullptr;
	return findRow(bareName(word));
}

std::string bridgeNearest (const char* word) {
	const std::string name = bareName(word ? word : "");
	std::string best;
	int bestDistance = 1 << 30;
	for (const BridgeRow& row : kRows) {
		const int d = editDistance(name, row.name);
		if (d < bestDistance) { bestDistance = d; best = row.name; }
	}
	for (const char* engine : kEngineWords) {
		const int d = editDistance(name, bareName(engine));
		if (d < bestDistance) { bestDistance = d; best = engine; }
	}
	return best;
}

std::string bridgeSelfCheck () { return bridgeSelfCheck({kRows, kRowCount}); }

std::string bridgeSelfCheck (std::span<const BridgeRow> rows) {
	std::string problems;
	auto add = [&](const std::string& line) { problems += line; problems += '\n'; };
	std::vector<std::string> seen;
	for (const BridgeRow& row : rows) {
		const long key = abl::builtinKey(row.name);
		if (key < 0) { add(std::string("row ") + row.name + " names no script command"); continue; }
		char params[MAX_FUNCTION_PARAMS + 1];
		char returns = 0;
		abl::builtinSignature(key, params, returns);
		if (std::strcmp(params, row.params) != 0)
			add(std::string(row.name) + ": the table says (" + row.params + "), the script command takes (" + params + ")");
		else if (returns != row.returns)
			add(std::string(row.name) + ": the table returns another kind than the script command");
		seen.push_back(row.name);
	}
	// A script command without a row: walk the registry's keys.
	for (long key = 0; key < NumStandardFunctions; ++key) {
		char params[MAX_FUNCTION_PARAMS + 1];
		char returns = 0;
		if (!abl::builtinSignature(key, params, returns)) continue;
		const std::string name = FunctionInfoTable[key].name;
		if (std::find(seen.begin(), seen.end(), name) == seen.end()) add("script command " + name + " has no row in the table");
	}
	return problems;
}

uint32_t bridgeEntries () { return g_entries; }

void bridgeReport (const char* where, const char* reason) {
	std::fprintf(stderr, "[TECHSCRIPT_BRIDGE] %s: %s\n", where ? where : "", reason);
	std::fflush(stderr);
}

Outcome bridgePrepare (const char* line, const BridgeCaller& who, BridgeCall& call, std::string& why) {
	++g_entries;
	call = {};
	if (g_tableState == 0) {
		const std::string problems = bridgeSelfCheck();
		g_tableState = problems.empty() ? 1 : 2;
		if (g_tableState == 2) bridgeReport("start-up", ("the bridge table differs from the script commands, the bridge is off:\n" + problems).c_str());
	}
	const char* rest = line;
	while (*rest && *rest != ' ' && *rest != '\t') ++rest;
	const std::string word(line, rest);
	if (g_tableState == 2) { why = "the bridge is off: its table differs from the script commands"; return Outcome::Refused; }
	const BridgeRow* row = bridgeFind(word.c_str());
	if (!row) {
		why = "unknown word " + word + "; nearest: " + bridgeNearest(word.c_str());
		return Outcome::Refused;
	}
	call.row = static_cast<uint16_t>(row - kRows);
	call.local = (row->cls == C::Local);
	if (row->cls == C::Vm) { why = word + " belongs to the old script system"; return Outcome::Refused; }
	if (row->flags & kStops) { why = word + " can stop the game on a bad value and is not callable from a Special"; return Outcome::Refused; }
	if ((row->cls == C::World || row->cls == C::Campaign) && !who.missionRunner) {
		why = word + ": only a mission Special may call this";
		return Outcome::Refused;
	}
	if ((row->cls == C::ReadSelf || row->cls == C::Self) && !who.unit) {
		why = word + ": only a unit Special may call this";
		return Outcome::Refused;
	}

	const std::vector<Token> tokens = tokenize(rest);
	size_t next = 0;
	int slot = 0, arrayIndex = 0, position = 0, texts = 0;
	auto refuse = [&](const char* needs) {
		char buf[240];
		std::snprintf(buf, sizeof(buf), "argument %d of %s needs %s", position, word.c_str(), needs);
		why = buf;
		return Outcome::Refused;
	};
	const char* letters = row->params;
	for (int i = 0; letters[i]; ++i) {
		const char letter = letters[i];
		const bool array = std::strchr("IRCBv", letter) != nullptr;
		const int arrayNo = array ? arrayIndex++ : 0;
		if (row->outMask & (1u << i)) continue;	// the bridge's own buffer
		++position;
		const Token* t = next < tokens.size() ? &tokens[next] : nullptr;
		double number = 0;
		bool whole = false;
		bool flag = false;
		switch (letter) {
			case 'i': case 'c': {
				if (!t || t->quoted) return refuse("a whole number or a named constant");
				int64_t v = 0;
				if (parseNumber(t->text, number, whole)) { if (!whole) return refuse("a whole number or a named constant"); v = static_cast<int64_t>(number); }
				else if (!resolveIntChecked(t->text.c_str(), v)) return refuse("a whole number or a named constant");
				if (slot >= BridgeCall::kValues) return refuse("fewer arguments than this command can hold");
				call.value[slot++] = static_cast<int32_t>(v);
				++next;
				break;
			}
			case 'r': {
				if (!t || t->quoted || !parseNumber(t->text, number, whole)) return refuse("a number");
				if (slot >= BridgeCall::kValues) return refuse("fewer arguments than this command can hold");
				call.kind[slot] = kReal;
				putReal(call, slot++, static_cast<float>(number));
				++next;
				break;
			}
			case 'b': {
				if (!t || t->quoted || !parseBool(t->text, flag)) return refuse("TRUE or FALSE");
				if (slot >= BridgeCall::kValues) return refuse("fewer arguments than this command can hold");
				call.kind[slot] = kBool;
				call.value[slot++] = flag ? 1 : 0;
				++next;
				break;
			}
			case '*': {
				if (!t || t->quoted || !parseNumber(t->text, number, whole)) return refuse("a number");
				if (slot >= BridgeCall::kValues) return refuse("fewer arguments than this command can hold");
				// the function takes either kind: the slot says which one it holds
				if (whole) { call.kind[slot] = kInt; call.value[slot++] = static_cast<int32_t>(number); }
				else { call.kind[slot] = kReal; putReal(call, slot++, static_cast<float>(number)); }
				++next;
				break;
			}
			case 'R': {
				float xyz[3] = {};
				int got = 0;
				bool fromVar = false;
				if (t && !t->quoted && !parseNumber(t->text, number, whole) && who.vars) {
					const VarEntry* e = who.vars->find(t->text.c_str(), VarScope::Unit);
					if (e) {
						for (const Token& part : tokenize(e->value)) {
							if (got >= 3 || !parseNumber(part.text, number, whole)) { got = -1; break; }
							xyz[got++] = static_cast<float>(number);
						}
						fromVar = (got == 3);
						if (fromVar) ++next;
					}
				}
				if (!fromVar) {
					for (got = 0; got < 3; ++got) {
						if (next >= tokens.size() || tokens[next].quoted || !parseNumber(tokens[next].text, number, whole))
							return refuse("three numbers (NaN, infinity and numbers outside the whole-number range are refused), or a var that holds them");
						xyz[got] = static_cast<float>(number);
						++next;
					}
				}
				if (slot + 3 > BridgeCall::kValues) return refuse("fewer arguments than this command can hold");
				for (float f : xyz) { call.kind[slot] = kReal; putReal(call, slot++, f); }
				break;
			}
			case 'C': case '?': {
				if (slot >= BridgeCall::kValues) return refuse("fewer arguments than this command can hold");
				if (letter == '?' && t && !t->quoted) {
					// any kind: the slot keeps what the line wrote (TRUE/FALSE, a whole number, a real)
					if (parseBool(t->text, flag)) { call.kind[slot] = kBool; call.value[slot++] = flag ? 1 : 0; ++next; break; }
					if (parseNumber(t->text, number, whole)) {
						if (whole) { call.kind[slot] = kInt; call.value[slot++] = static_cast<int32_t>(number); }
						else { call.kind[slot] = kReal; putReal(call, slot++, static_cast<float>(number)); }
						++next;
						break;
					}
					return refuse("a number, TRUE/FALSE or quoted text");
				}
				if (!t || !t->quoted) return refuse("quoted text");
				if (++texts > 1) return refuse("at most one quoted text");
				if (t->text.size() > BridgeCall::kText - 1) return refuse("quoted text of 63 characters or fewer");
				std::memcpy(call.text, t->text.c_str(), t->text.size());
				call.kind[slot++] = kText;	// the text, even an empty one, is this argument
				++next;
				(void)arrayNo;
				break;
			}
			default:
				return refuse("an argument the bridge does not support");
		}
	}
	if (next < tokens.size()) {
		why = word + ": more arguments than the command takes";
		return Outcome::Refused;
	}
	if (row->cls == C::Self) return Outcome::Queue;
	// A unit's call after a queued one keeps the line order whatever its class: a selection (selectwarrior, selectobject)
	// is made at commit, and a -1 argument (setradio, playspeech, setdebugstring) reads it.
	if (who.unit && who.afterQueued) return Outcome::Queue;
	return Outcome::RunNow;
}

BridgeBatch::BridgeBatch (MechWarrior* unit) : scope_(unit), prev_(g_batchUnit), prevOpen_(g_batchOpen) {
	g_batchUnit = unit;
	g_batchOpen = true;
}

BridgeBatch::~BridgeBatch () { g_batchUnit = prev_; g_batchOpen = prevOpen_; }

BridgeUnitScope::BridgeUnitScope (MechWarrior* unit) {
	if (g_batchOpen && unit == g_batchUnit) { passive_ = true; return; }
	saved_[0] = CurGroup; saved_[1] = CurObject; saved_[2] = CurWarrior; saved_[3] = CurContact; saved_[4] = nullptr;
	savedClass_ = CurObjectClass;
	CurContact = nullptr;
	if (unit && unit->getVehicle()) {
		CurGroup = unit->getGroup();
		CurObject = static_cast<GameObjectPtr>(unit->getVehicle());
		CurObjectClass = unit->getVehicle()->getObjectClass();
		CurWarrior = unit;
	} else {
		CurGroup = nullptr; CurObject = nullptr; CurObjectClass = 0; CurWarrior = nullptr;
	}
}

BridgeUnitScope::~BridgeUnitScope () {
	if (passive_) return;
	CurGroup = static_cast<MoverGroupPtr>(saved_[0]);
	CurObject = static_cast<GameObjectPtr>(saved_[1]);
	CurWarrior = static_cast<MechWarriorPtr>(saved_[2]);
	CurContact = static_cast<GameObjectPtr>(saved_[3]);
	CurObjectClass = savedClass_;
}

BridgeResult bridgeRun (const BridgeCall& call, MechWarrior* unit) {
	BridgeResult out;
	if (call.row >= kRowCount) return out;
	const BridgeRow& row = kRows[call.row];
	const long key = abl::builtinKey(row.name);
	if (key < 0) return out;

	std::vector<abl::DirectArg> args;
	std::vector<std::vector<int>> intBuffers;
	std::vector<std::vector<float>> realBuffers;
	std::vector<std::vector<char>> textBuffers;
	intBuffers.reserve(4); realBuffers.reserve(4); textBuffers.reserve(4);
	int slot = 0, arrayIndex = 0;
	for (int i = 0; row.params[i]; ++i) {
		const char letter = row.params[i];
		const bool array = std::strchr("IRCBv", letter) != nullptr;
		const size_t length = array ? std::max<size_t>(row.len[arrayIndex++], 1) : 0;
		abl::DirectArg a;
		const bool own = (row.outMask & (1u << i)) != 0;
		switch (letter) {
			case 'i': case 'c': a.kind = abl::DirectArg::Integer; a.integer = call.value[slot++]; break;
			case 'r': a.kind = abl::DirectArg::Real; a.real = getReal(call, slot++); break;
			case 'b': a.kind = abl::DirectArg::Boolean; a.integer = call.value[slot++]; break;
			case '*':
				if (call.kind[slot] == kReal) { a.kind = abl::DirectArg::Real; a.real = getReal(call, slot); }
				else { a.kind = abl::DirectArg::Integer; a.integer = call.value[slot]; }
				++slot;
				break;
			case 'I': intBuffers.emplace_back(length, 0); a.kind = abl::DirectArg::Integers; a.integers = intBuffers.back(); break;
			case 'R': case 'v':
				realBuffers.emplace_back(length, 0.0f);
				if (!own) {
					for (size_t k = 0; k < 3 && k < length; ++k) realBuffers.back()[k] = getReal(call, slot + static_cast<int>(k));
					slot += 3;
				}
				a.kind = abl::DirectArg::Reals; a.reals = realBuffers.back();
				break;
			case 'C': case 'B':
				textBuffers.emplace_back(std::max<size_t>(length, BridgeCall::kText));
				std::memcpy(textBuffers.back().data(), call.text, BridgeCall::kText);
				a.kind = abl::DirectArg::Chars; a.chars = textBuffers.back();
				if (!own) ++slot;	// the text's own slot
				break;
			case '?':
				// the slot says what the line wrote: a whole number, a real, TRUE/FALSE or the quoted text (maybe empty)
				switch (call.kind[slot]) {
					case kText:
						textBuffers.emplace_back(BridgeCall::kText);
						std::memcpy(textBuffers.back().data(), call.text, BridgeCall::kText);
						a.kind = abl::DirectArg::Chars; a.chars = textBuffers.back();
						break;
					case kReal: a.kind = abl::DirectArg::Real; a.real = getReal(call, slot); break;
					case kBool: a.kind = abl::DirectArg::Boolean; a.integer = call.value[slot]; break;
					default:    a.kind = abl::DirectArg::Integer; a.integer = call.value[slot]; break;
				}
				++slot;
				break;
			default: return out;
		}
		args.push_back(a);
	}
	BridgeUnitScope scope(unit);
	abl::DirectResult result;
	if (const char* reason = abl::callBuiltin(key, args, result)) {
		char buf[160];
		std::snprintf(buf, sizeof(buf), "%s: %s", row.name, reason);
		bridgeReport("call", buf);
		return out;
	}
	out.type = result.type; out.integer = result.integer; out.real = result.real;
	return out;
}

}  // namespace techscript
