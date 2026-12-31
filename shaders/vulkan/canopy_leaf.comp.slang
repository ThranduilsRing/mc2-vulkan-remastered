// One lane draws one leaf: the wind and the transform run once instead of once per corner, and the few pixels a far leaf covers are
// written with a 64-bit atomic maximum. Larger leaves and leaves at the near plane go to the ordinary pipeline (canopy_large).
#include "include/color_frame_ubo_vk.slang"
#include "../include/axis.slang"
#include "include/canopy_geometry.slang"
#define CANOPY_WRITES_LARGE 1
#include "include/canopy_leaf_set.slang"
[[vk::binding(17,0)]] StructuredBuffer<uint> compact;
struct LeafPush { uint first, direct, extent, flags; };   // flags: 1 two-sided
[[vk::push_constant]] LeafPush P;
[[vk::constant_id(0)]] const int looks=2;
static const uint kLargeCap = 1u<<18;    // CanopyPass::largeCap
static const float kLargest = 16.;       // pixels; the row bits in lean() end at 32

// The top-left rule of the rasterizer, for edges with the inside on the positive side.
bool owns(int2 e) { return e.y<0 || (e.y==0 && e.x>0); }
void triangle(int2 a, int2 b, int2 c, float3 z, uint slot, uint prim, int2 size, uint look) {
    int area=(b.x-a.x)*(c.y-a.y)-(b.y-a.y)*(c.x-a.x);
    if (area==0) return;
    bool front=area>0;
    if (!front) {
        if ((P.flags&1u)==0) return;
        int2 s=b; b=c; c=s;
        z=z.xzy; area=-area;
    }
    int2 lo=max((min(min(a,b),c)+127)>>8,0), hi=min((max(max(a,b),c)-128)>>8,size-1);
    if (any(lo>hi)) return;
    uint id=canopyId(slot,prim);
    int2 ab=b-a, bc=c-b, ca=a-c;
    // The walk is in floats: this hardware adds 32-bit floats at double rate, integers not. The values are whole numbers; the rule for shared edges sits in
    // the start value, and the address is worked out only for a covered pixel. 7 instructions per tested pixel in place of 11.
    int3 bias=int3(owns(bc)?0:-1,owns(ca)?0:-1,owns(ab)?0:-1);
    int2 o=lo*256+128;
    float3 w=float3(bias+int3(bc.x*(o.y-b.y)-bc.y*(o.x-b.x),ca.x*(o.y-c.y)-ca.y*(o.x-c.x),ab.x*(o.y-a.y)-ab.y*(o.x-a.x)));
    float3 across=float3(int3(bc.y,ca.y,ab.y)*-256), down=float3(int3(bc.x,ca.x,ab.x)*256);
    float inv=1./float(area), dy=(z.y-z.x)*inv, dz=(z.z-z.x)*inv, z0=z.x-dy*float(bias.y)-dz*float(bias.z);
    uint row=uint(lo.y)*uint(size.x);
    float first=float(lo.x), last=float(hi.x);
    for (int y=lo.y;y<=hi.y;++y,w+=down,row+=uint(size.x)) {
        float3 e=w;
        for (float x=first;x<=last;x+=float(1),e+=across) if ((asint(e.x)|asint(e.y)|asint(e.z))>=0) {
            float d=z0+dy*float(e.y)+dz*float(e.z);
            uint64_t old;
            InterlockedMax(winners[(row+uint(x))*uint(looks)+look],(uint64_t(asuint(d))<<32)|id,old);
        }
    }
}
// Both halves of a leaf in one go: per row the four outer edges give the first and the last pixel, then only covered pixels are
// visited. Each half keeps its own depth plane, because the leaf may be folded. False: the outline is not convex, use the triangles.
bool lean(int2 s[4], float z[4], uint slot, uint leaf, int2 size, uint look) {
    int4 turn;   // at corner 1 and 3 (the two halves), then at corner 0 and 2
    turn.x=(s[1].x-s[0].x)*(s[3].y-s[0].y)-(s[1].y-s[0].y)*(s[3].x-s[0].x);
    turn.y=(s[2].x-s[1].x)*(s[3].y-s[1].y)-(s[2].y-s[1].y)*(s[3].x-s[1].x);
    turn.z=(s[1].x-s[0].x)*(s[2].y-s[1].y)-(s[1].y-s[0].y)*(s[2].x-s[1].x);
    turn.w=(s[3].x-s[2].x)*(s[0].y-s[3].y)-(s[3].y-s[2].y)*(s[0].x-s[3].x);
    bool front=all(turn>0);
    if (!front && !all(turn<0)) return false;
    if (!front && (P.flags&1u)==0) return true;
    int2 a=s[0], b=front?s[1]:s[3], c=s[2], e=front?s[3]:s[1];
    int2 lo=max((min(min(a,b),min(c,e))+127)>>8,0), hi=min((max(max(a,b),max(c,e))-128)>>8,size-1);
    if (any(lo>hi)) return true;
    int2 o=lo*256+128;
    a-=o; b-=o; c-=o; e-=o;
    int4 dx=int4(b.x-a.x,c.x-b.x,e.x-c.x,a.x-e.x), dy=int4(b.y-a.y,c.y-b.y,e.y-c.y,a.y-e.y);
    int4 at=dy*int4(a.x,b.x,c.x,e.x)-dx*int4(a.y,b.y,c.y,e.y);
    at+=int4(owns(int2(dx.x,dy.x))?0:-1,owns(int2(dx.y,dy.y))?0:-1,owns(int2(dx.z,dy.z))?0:-1,owns(int2(dx.w,dy.w))?0:-1);
    // Inside means at+256*(dx*y-dy*x)>=0: an edge going down limits x from above, one going up from below, a level one whole rows.
    float4 inv=1./(256.*select(dy==0,float4(1e-4),float4(dy))), k=float4(at)*inv, step=256.*float4(dx)*inv;
    bool4 above=dy>=0;
    float4 last=select(above,k,float4(1e6)), lastStep=select(above,step,float4(0));
    float4 first=select(above,float4(-1e6),k), firstStep=select(above,float4(0),step);
    float zb=front?z[1]:z[3], ze=front?z[3]:z[1], i1=1./float(abs(turn.x)), i2=1./float(abs(turn.y));
    float2 p=float2(b-a), q=float2(e-a), r=float2(c-b), t=float2(e-b);
    float2 d1=float2((zb-z[0])*q.y-(ze-z[0])*p.y,(ze-z[0])*p.x-(zb-z[0])*q.x)*i1;
    float2 d2=float2((z[2]-zb)*t.y-(ze-zb)*r.y,(ze-zb)*r.x-(z[2]-zb)*t.x)*i2;
    float z1=z[0]-dot(d1,float2(a)), z2=zb-dot(d2,float2(b));
    d1*=256.; d2*=256.;
    float side=t.y*float(b.x)-t.x*float(b.y)+(owns(e-b)?0.:-1.);
    float2 across=256.*t;
    uint id1=canopyId(slot,2*leaf), id2=canopyId(slot,2*leaf+1), row=uint(lo.y)*uint(size.x)+uint(lo.x);
    float right=float(hi.x-lo.x);
    for (int y=lo.y;y<=hi.y;++y) {
        int from=int(ceil(max(max(max(first.x,first.y),max(first.z,first.w)),0.)));
        int to=int(floor(min(min(min(last.x,last.y),min(last.z,last.w)),right)));
        uint bits=((1u<<(uint(max(to-from+1,0))&31u))-1u)<<(uint(from)&31u);
        while (bits!=0) {
            uint x=firstbitlow(bits);
            bits&=bits-1;
            float fx=float(x);
            bool one=side-across.y*fx>=0;
            uint64_t old;
            InterlockedMax(winners[(row+x)*uint(looks)+look],(uint64_t(asuint(one?z1+d1.x*fx:z2+d2.x*fx))<<32)|(one?id1:id2),old);
        }
        first+=firstStep; last+=lastStep;
        row+=uint(size.x); z1+=d1.y; z2+=d2.y; side+=across.x;
    }
    return true;
}
float4 clipPart(float3 v, float w, float4 affine, GpuStaticPropInstance inst) {
    float3 world=mc2ToRender(mul(float4(v,w),transpose(inst.modelMatrix)).xyz)+float3(1,.6,0)*dot(float4(v,w),affine);
    float4 c=mul(transpose(uFrame.worldToClipGL),float4(world,w));
    c.z+=uFrame.objectDepthBias*c.z;
    return c;
}
// The same leaf as projectTree (canopy_geometry.slang) for modes 2 and 5, all four corners at once.
[shader("compute")]
[numthreads(64,1,1)]
void main(uint3 group:SV_GroupID, uint lane:SV_GroupIndex) {
    uint i=P.first+group.y;
    uint slot=P.direct!=0 ? i : compact[i];
    CanopySlot row=slots[slot];
    uint leaf=group.x*64+lane;
    if (leaf>=row.triangles/2) return;
    GpuStaticPropInstance inst=trees[slot];
    uint at=row.base+10*canopyLeaf(leaf,row,inst);
    float a[10];
    [unroll] for (uint k=0;k<5;++k) {
        uint bits=stream[at+k];
        a[2*k]=f16tof32(bits); a[2*k+1]=f16tof32(bits>>16);
    }
    uint last=stream[at+4], cell=last>>17, tag=stream[at+8];
    PlantForm form=plantForm(inst);
    if (form.keep<1024u && (plantHash(form.seed+cell/6)&1023u)>=form.keep) return;
    float size=form.leaf*canopyRecordSize(leaf,asfloat(row.material.w),asfloat(row.material.z));
    float3 p=float3(a[0],a[1],a[2]), b=size*float3(a[3],a[4],a[5]), c=size*float3(a[6],a[7],a[8]);
    float4 affine=cage(p,cell,true,inst);
    float4 root=clipPart(p,1,affine,inst), side=clipPart(b*(float(tag>>24)*.005),0,affine,inst), along=clipPart(c,0,affine,inst), fold=0;
    if (row.mode==5) fold=clipPart(normalize(cross(b,c)+float3(0,1e-9,0))*(((last&65536u)!=0?-.15:.15)*length(b)),0,affine,inst);
    float4 v[4]={root-along,root+side-fold,root+along,root-side-fold};
    float2 extent=float2(P.extent&65535u,P.extent>>16), lo=1e9, hi=-1e9;
    int2 s[4];
    float z[4];
    bool nearPlane=false, ahead=false;
    [unroll] for (uint k=0;k<4;++k) {
        bool behind=v[k].w<=0 || v[k].z>v[k].w || v[k].z<0;   // z<0: past the far plane, where the raster path clips
        nearPlane=nearPlane || behind; ahead=ahead || !behind;
        float r=1./v[k].w;
        float2 f=(v[k].xy*r*.5+.5)*extent+row.jitter;
        lo=min(lo,f); hi=max(hi,f);
        s[k]=int2(round(f*256.)); z[k]=v[k].z*r;
    }
    if (!ahead) return;
    if (!nearPlane && (any(hi<0) || any(lo>extent))) return;
    if (nearPlane || any(hi-lo>kLargest)) {
        uint o;
        InterlockedAdd(large[0],6u,o);
        if (o<6*kLargeCap) { largeLeaf[o/6]=uint2(slot,leaf); return; }
        InterlockedAdd(large[0],0u-6u);   // full: only failed lanes take their own addition back, so no entry stays empty
        if (nearPlane || any(hi-lo>128.)) return;   // wider ones would overflow the whole numbers in triangle()
    }
    bool wide=any(hi-lo>kLargest);        // only when the list is full: too wide for the row bits in lean()
    // Vulkan's standard places of two samples: a quarter pixel below right of the centre, then above left.
    [loop] for (uint look=0;look<uint(looks);++look) {
        int shift=looks==1 ? 0 : look==0 ? -64 : 64;
        int2 q[4]={s[0]+shift,s[1]+shift,s[2]+shift,s[3]+shift};
        if (wide || !lean(q,z,slot,leaf,int2(extent),look)) {
            triangle(q[0],q[1],q[3],float3(z[0],z[1],z[3]),slot,2*leaf,int2(extent),look);
            triangle(q[1],q[2],q[3],float3(z[1],z[2],z[3]),slot,2*leaf+1,int2(extent),look);
        }
    }
}
