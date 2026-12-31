// Leaves that canopy_leaf.comp hands back: six corners each, no index buffer.
#include "include/color_frame_ubo_vk.slang"
#include "../include/axis.slang"
#include "include/canopy_geometry.slang"
#include "include/canopy_leaf_set.slang"
[shader("vertex")]
float4 main(uint i:SV_VulkanVertexID, out nointerpolation uint slot:SLOT, out nointerpolation uint leaf:LEAF):SV_Position {
    uint2 at=largeLeaf[i/6];
    slot=at.x; leaf=at.y;
    return projectTree(4*at.y+((3700u>>(2*(i%6)))&3u),slots[at.x],trees[at.x]).clip;   // corners 0 1 3 1 2 3
}
