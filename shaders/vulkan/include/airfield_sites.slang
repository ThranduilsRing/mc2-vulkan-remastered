// airfield_sites.slang -- the abandoned paving, one rectangle per mission: south-west corner (world units), then cells of 8 wu east and
// north. ONE list for the shader (terrain/concrete_detail.slang) and the CPU (RenderCore/AirfieldWear.h, which also names the missions
// in this order). Chosen by the missions' own "crumbled" cement (terrain types 18..20) on at least a quarter of a pad, or the mission text:
//   mc2_01 the abandoned airfield, mc2_16 the north and west bases, mc2_14 the works yard in the middle, mc2_11 the pad on the cape,
//   mc2_m04 the great ruined base, mc2_m05 the base on the mountain, and at half strength (AW_HALF_SITE) mc2_06 Base Delta 5 with its
//   posts, given up only lately (the owner's word, its cement is the clean kind). Not mc2_22: the palace grounds use that cement under lawns.
#define AW_SITES {1900, -2000, 325, 513}, {-5376, -1792, 512, 944}, {-1280, -896, 224, 224}, {1024, -4352, 96, 112}, {-2176, -2176, 688, 592}, {-768, -896, 208, 240}, {-6016, -5760, 800, 560}, {0, 0, 0, 0}
#define AW_HALF_SITE 6
// The last entry: every other mission. No table there; all concrete off a table, on any map, is drawn as whole slabs with a quarter of
// the wear (owner 12-31): joints, fine cracks, stains, a little flaking, no broken edges and no weeds.
#define AW_NO_SITE 7
#define AW_LIVED_IN 0.25
