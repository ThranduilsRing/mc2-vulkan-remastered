// Shared 48-byte OvlPC in vulkan_terrain_island_internal.h.
struct OverlayPC {
    float4 fogColor;       // off 0
    float artFlatExempt;   // off 16: always 0 (stock flat-pad multiply); slot kept for the layout
    float mapHalfExtent;   // off 20
    int   biasLegacy;      // off 24: MC2_OVERLAY_BIAS_LEGACY
    int   cementAdopt;     // off 28: concrete adopt, 1 unless options.cfg StockOverlayConcrete
    int   seamFix;         // off 32: MC2_CEMENT_ATLAS_SEAM_FIX (default 1)
    int   _pad0;           // off 36: 2 selects mine sprites
    int   _pad1;           // off 40
    int   _pad2;           // off 44
};
[[vk::push_constant]] OverlayPC pc;
