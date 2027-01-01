#include "../../include/gpu_abi_static_prop_instance.gen.slang"
#include "../../include/canopy_math.hglsl"

// The shared prop set keeps its stage mask. Set 3 exposes the same instance
// and geometry allocations to the winner shader, with no duplicate VBO.
struct CanopySlot {
    uint first, base, mode, split;
    int4 material;
    uint objectId, triangles;
    float2 jitter;
};
[[vk::binding(0,3)]] StructuredBuffer<CanopySlot> slots;
[[vk::binding(1,3)]] StructuredBuffer<GpuStaticPropInstance> trees;
[[vk::binding(2,3)]] StructuredBuffer<uint> stream;
[[vk::binding(3,3)]] StructuredBuffer<uint> wood;
[[vk::binding(4,3)]] StructuredBuffer<uint> original;

float wave(float3 p, GpuStaticPropInstance inst) {
    float3 w = mc2ToRender(mul(float4(p,1),transpose(inst.modelMatrix)).xyz);
    return canopyAmplitude(p.y)*sin(uFrame.sway.x*1.3+dot(w.xy,float2(.017,.023)));
}
// Evaluate only the four corners of this tetrahedron. Keeping the affine
// calculation here avoids an all-trees scratch allocation and a compute pass.
float4 cage(float3 p, uint cell, bool leaf, GpuStaticPropInstance inst) {
    float3 spacing = float3(24,21,24), low = float3(-72,0,-72);
    uint box = cell/6;
    uint3 v = uint3(box/36,box/6%6,box%6);
    uint a = (cell%6)/2, b = canopySecond(cell,a);
    if (!leaf) {
        float3 q = (p-low)/spacing;
        v = uint3(clamp(floor(q),0.,5.));
        float3 r = q-float3(v);
        a = r.x >= r.y && r.x >= r.z ? 0 : r.y >= r.z ? 1 : 2;
        b = (a+1)%3;
        if (r[3-a-b] > r[b]) b=3-a-b;
    }
    uint c = 3-a-b;
    float3 origin = low+spacing*float3(v);
    float3 first=origin, second=origin+spacing;
    first[a]+=spacing[a]; second[c]-=spacing[c];
    float f=wave(origin,inst), g=wave(first,inst), h=wave(second,inst);
    float3 d;
    d[a]=g-f; d[b]=h-g; d[c]=wave(origin+spacing,inst)-h;
    d/=spacing;
    return float4(d,f-dot(d,origin));
}

// Small plants (tree_undergrowth.h) are tree models at a fraction of their size. Each gets its own leaf size and its own gaps, whole
// cubes of leaves at a time, so its outline is not the tree's. The id pass and the winner shader must agree on every leaf: integers only,
// no sine, whose last bits may differ between two shader stages.
struct PlantForm { float leaf; uint keep, seed; };   // leaf size; how many of 1024 leaf cubes stay
uint plantHash(uint v) { v=v*747796405u+2891336453u; v=((v>>((v>>28)+4))^v)*277803737u; return (v>>22)^v; }
PlantForm plantForm(GpuStaticPropInstance inst) {
    float3 up=mul(float4(0,1,0,0),transpose(inst.modelMatrix)).xyz;
    if (dot(up,up)>=.16) return PlantForm(1,1024,0);
    float3 at=mul(float4(0,0,0,1),transpose(inst.modelMatrix)).xyz;
    uint seed=plantHash(asuint(at.x)^plantHash(asuint(at.z)));
    float b=float(seed&1023u)/1024.;
    return PlantForm(1+1.3*b*b,737u+((seed>>10)&1023u)*287u/1023u,seed);
}
// The leaf's place in the list; for leaves material.zw = growth and how often their number is halved.
uint canopyLeaf(uint drawn, CanopySlot row, GpuStaticPropInstance inst) {
    float3 at=mul(float4(0,0,0,1),transpose(inst.modelMatrix)).xyz;
    return canopyRecord(drawn,asfloat(row.material.w),plantHash(asuint(at.x)^plantHash(asuint(at.z))));
}
struct CanopyVertex {
    float4 clip;
    float3 world, normal, rest;   // rest: tree-local position without wind, for marks fixed to the tree
    float2 uv;
    uint light, tag;
    float open;
};
CanopyVertex projectTree(uint index, CanopySlot row, GpuStaticPropInstance inst) {
    CanopyVertex o = {};
    bool leaf = row.mode==1 || row.mode==2 || row.mode>=5;
    float3 p, local;
    uint cell=0;
    if (leaf) {
        uint at=row.base+10*canopyLeaf(index/4,row,inst);
        float a[10];
        [unroll] for (uint i=0;i<5;++i) {
            uint bits=stream[at+i];
            a[2*i]=f16tof32(bits); a[2*i+1]=f16tof32(bits>>16);
        }
        float3 b=float3(a[3],a[4],a[5]), c=float3(a[6],a[7],a[8]);
        uint k=index&3;
        float2 q=(row.mode==1 || row.mode==6) ? float2(k==0||k==3?-.5:.5,k<2?-1:1)
                             : float2(k==1?.5:k==3?-.5:0,k==0?-1:k==2?1:0);
        o.tag=stream[at+8];
        cell=stream[at+4]>>17;
        PlantForm form=plantForm(inst);
        float size=form.leaf*canopyRecordSize(index/4,asfloat(row.material.w),asfloat(row.material.z));
        b*=size; c*=size;
        if (form.keep<1024u && (plantHash(form.seed+cell/6)&1023u)>=form.keep) { b=float3(0); c=float3(0); }
        float width=row.mode==1 ? 1. : float(o.tag>>24)*.01;
#if defined(MC2_CANOPY_PRUNE)
        // Only the second index range drops one blade in four. Preserve
        // expected area without changing the root, tip or scan coordinates.
        if (row.mode==2 && row.first!=0) width*=4./3.;
#endif
        if (row.mode==6) {
            // Width of the blade in pixels at its root decides how far it has opened; material.z holds pixels per unit at depth one.
            float3 at0=mc2ToRender(mul(float4(a[0],a[1],a[2],1),transpose(inst.modelMatrix)).xyz);
            float depth=mul(transpose(uFrame.worldToClipGL),float4(at0,1)).w;
            float3 up=mul(float4(0,1,0,0),transpose(inst.modelMatrix)).xyz;
            o.open=smoothstep(1.,2.,length(b)*length(up)*asfloat(row.material.z)/max(depth,1.));
            width*=canopySprayWide(o.open);
        }
        p=float3(a[0],a[1],a[2])+q.x*width*b+q.y*c;
        local=normalize(cross(b,c)+float3(0,1e-9,0))*((stream[at+4]&65536u)!=0?-1:1);
        // Reconstruct the same crease as the fallback GLB from its two axes.
        if (row.mode==5 && (k&1u)!=0) p-=local*(.15*length(b));
        o.uv=float2(.5+((o.tag&32u)!=0?-q.x:q.x),.5+.5*q.y);
        o.light=stream[at+(k==3?6:5+k)];
    } else {
        uint at=index*10;
        p=asfloat(uint3(wood[at],wood[at+1],wood[at+2]));
        local=asfloat(uint3(wood[at+3],wood[at+4],wood[at+5]));
        o.uv=asfloat(uint2(wood[at+6],wood[at+7]));
        o.light=wood[at+9];
    }
    o.rest=p;
    float4 affine=cage(p,cell,leaf,inst);
    float3 axis=float3(1,.6,0);
    o.world=mc2ToRender(mul(float4(p,1),transpose(inst.modelMatrix)).xyz)+axis*dot(float4(p,1),affine);
    o.clip=mul(transpose(uFrame.worldToClipGL),float4(o.world,1));
    o.clip.z+=uFrame.objectDepthBias*o.clip.z;
    // Inverse transpose of the rank-one wind displacement.
    float3 n=mul(local,(float3x3)transpose(inst.modelMatrix));
    float3 grad=mul(affine.xyz,(float3x3)transpose(inst.modelMatrix));
    float scale2=dot(n,n)/max(dot(local,local),1e-12);
    o.normal=n-grad*(dot(n,renderToMc2(axis))/max(scale2+dot(grad,renderToMc2(axis)),1e-8));
    return o;
}
