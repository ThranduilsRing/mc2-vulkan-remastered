// Set 4 of the leaf pass, only where leaves are drawn by compute. One word per look holds depth (high half) and canopyId.
#if defined(CANOPY_READS_WINNERS)
[[vk::binding(0,4)]] StructuredBuffer<uint64_t> winners;
#else
[[vk::binding(0,4)]] RWStructuredBuffer<uint64_t> winners;
#endif
#if defined(CANOPY_WRITES_LARGE)
[[vk::binding(1,4)]] RWStructuredBuffer<uint> large;       // an indirect draw command for the leaves compute hands back
[[vk::binding(2,4)]] RWStructuredBuffer<uint2> largeLeaf;  // {slot, leaf}
#else
[[vk::binding(2,4)]] StructuredBuffer<uint2> largeLeaf;
#endif
