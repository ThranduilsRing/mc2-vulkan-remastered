float3 transmitLeaf(float3 a){
    // Source Translucent BSDF takes the diffuse colour with saturation 1.1.
    float v=max(a.r,max(a.g,a.b));
    return max(0,lerp(v.xxx,a,1.1));
}
float3 mappedLeaf(float3 n,float3 tangent,float3 down,float2 normalXY) {
    float3 right=normalize(tangent-n*dot(n,tangent)+1e-12);
    float3 up=normalize(cross(n,right));
    up*=dot(up,down)>0?-1.:1.;
    float2 xy=normalXY*2-1;
    return normalize(right*xy.x+up*xy.y+n*sqrt(saturate(1.-dot(xy,xy)))+1e-10);
}
float shineLeaf(float3 n,float3 l,float3 v,float roughness){
    float3 h=normalize(l+v+1e-8);
    float r=clamp(roughness,.38,.92);
    float exponent=2./(r*r)-2.;
    return .022*(exponent+2.)*.5*pow(saturate(dot(n,h)),exponent)*saturate(dot(n,l));
}
float3 tintLeaf(uint tag){
    float leaf=float((tag>>8)&255u)/255.-.5;
    float branch=float((tag>>16)&255u)/255.-.5;
    return 1.+float3(.19,.10,-.13)*leaf+float3(.14,.09,-.10)*branch;
}

// Integrate both parallel edges of |d| <= 1/2 against a one-pixel
// interval along their normal. A single edge ramp overfills thin strips.
float stripLeaf(float d, float2 gradient) {
    float px = rsqrt(max(dot(gradient,gradient),1e-12));
    return saturate(.5+(.5-d)*px) + saturate(.5+(.5+d)*px) - 1.;
}

float coverageLeaf(float2 scan, float2 gx, float2 gy, float card, float mask) {
    float2 p = scan-.5;
    float2 u = float2(gx.x,gy.x), v = float2(gx.y,gy.y);
    // The detail mip carries unscaled occupancy, unlike the alpha-test mip.
    if(card > 0.)
        return min(mask,stripLeaf(p.x,u)*stripLeaf(p.y,v));
    // A kite is the intersection of two strips. Approximate their joint
    // area as separable, with no edge on the internal triangle diagonal.
    return stripLeaf(p.x+p.y,u+v)*stripLeaf(p.x-p.y,u-v);
}

// Word 9 integrates 48 placements, including the cosine in the sun bins.
// Only borrow illumination. Palette, branch tint and gloss stay per blade.
float3 fillLeaf(uint mean, float phase, uint scanId, float3 V, float3 L,
              float3 ambient, float3 sun, float bounce) {
    float sky = float(mean>>24)/255.;
    sky *= sky;
    uint bin = uint(phase)&7u;
    float a = float((mean>>(3*bin))&7u)/7.;
    float b = float((mean>>(3*((bin+1)&7u)))&7u)/7.;
    float flux = .5*lerp(a*a,b*b,frac(phase));
    // Shrink coarse sunlight toward E[.5*abs(N.L)] for isotropic normals.
    // Visible tips bias that estimate upward. Slopes fitted to the island,
    // jacaranda and small-tree projections, bounded outside the sampled arc.
    // White poplar 4 lives above the two legacy scan ranges.
    float tips = (scanId < 72 || scanId >= 92) ? .14 : saturate(L.z)*(scanId < 76 ? .94 : .5);
    float direct = lerp(.25*sky,flux,.25) + sky*tips*clamp(V.z,0.,.65);
    return bounce + ambient*sky + sun*min(.7,direct);
}
