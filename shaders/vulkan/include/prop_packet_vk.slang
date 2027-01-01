// Per-draw static prop data. The VS passes packetBase + DrawIndex to the FS
// at flat location 17. See PropPacketRow and PropPacketPush in vulkan_color_prop_island.cpp.
struct PropPacket {
    int   packetLayerOff;
    int   packetLayerOn;
    float packetUvScaleX;
    float packetUvScaleY;
    int   packetAlphaTest;      // GL's live per-packet ALPHA_TEST bit (the FS reads it)
    int   coverageFringePass;   // PROP-COVERAGE-1 (FS only): bit 0 = 0 core, 1 fringe; bits 1+ = night glass mask layer + 1 (prop_lit_core.h packFringeGlass)
    int   materialId;
    int   objectId;             // OBJECT-ID-1: RenderWorld handle bits for this packet type (0 = none); the FS writes it to MRT2
};
struct PacketBasePC {   // vertex and fragment stages (16 B)
    PropPacket* rows;   // device address of row 0 of the packet-row buffer
    uint packetBase;    // first row of the list this vkCmdDrawIndexedIndirectCount call draws
    uint directIndex;   // nonzero: the compaction pass was skipped (HZB off), the instance slot is gl_InstanceIndex itself
};
[[vk::push_constant]] PacketBasePC uPacketBase;

// The producer aligns each 32-byte row to 16 bytes. VS reads the first
// half and FS the second. The row is read through its own struct type (a
// pointer cast to int4* is an OpBitcast that crashes Mesa Dozen's translator).
// Bitcasts preserve the UV scales and packed object ID exactly.
int4 packetHalf(uint row, uint halfIndex) {
    PropPacket p = *(PropPacket*)((uint64_t)uPacketBase.rows + uint64_t(row) * sizeof(PropPacket));   // not rows[row]: see currentPatch() in terrain_patch.slang
    if (halfIndex == 0u)
        return int4(p.packetLayerOff, p.packetLayerOn, asint(p.packetUvScaleX), asint(p.packetUvScaleY));
    return int4(p.packetAlphaTest, p.coverageFringePass, p.materialId, p.objectId);
}
