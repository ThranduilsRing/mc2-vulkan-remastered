#pragma once
// A mission Part's ObjectNumber is an Object2.pak packet number. The game resolves it through that
// packet; mod catalogs (MCO buildings.csv) list one FitID per chassis while their pak also carries
// alias packets for the same chassis (Desert Fox numbers its Atlas 1203, the catalog row says 51).
// Shared by the game and the editor so both read a packet's chassis identity the same way.
#include "inifile.h"
#include "packet.h"
#include <cstring>

namespace mc2::objects {

struct PacketIdentity
{
	long objectTypeNum = -1;    // ObjectClass/ObjectTypeNum (2 mech, 3 vehicle, ...)
	char appearance[64] = {};   // ObjectType/AppearanceName
};

inline bool readPacketIdentity(PacketFile& pak, long packet, PacketIdentity& out)
{
	out = PacketIdentity{};
	if (packet < 0 || packet >= pak.getNumPackets() || pak.seekPacket(packet) != NO_ERR)
		return false;
	const long size = pak.getPacketSize();
	FitIniFile fit;
	if (size <= 0 || fit.open(&pak, size) != NO_ERR)
		return false;
	if (fit.seekBlock("ObjectClass") == NO_ERR)
		fit.readIdLong("ObjectTypeNum", out.objectTypeNum);
	if (fit.seekBlock("ObjectType") == NO_ERR)
		fit.readIdString("AppearanceName", out.appearance, sizeof(out.appearance) - 1);
	fit.close();
	return out.objectTypeNum >= 0 && out.appearance[0];
}

} // namespace mc2::objects
