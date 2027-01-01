#include "../include/canopy_math.hglsl"
[shader("fragment")]
uint main(nointerpolation uint slot:SLOT, nointerpolation uint leaf:LEAF, uint prim:SV_PrimitiveID):SV_Target0 {
    return canopyId(slot,2*leaf+(prim&1));
}
