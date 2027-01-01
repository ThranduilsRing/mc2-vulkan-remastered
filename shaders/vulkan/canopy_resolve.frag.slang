#define MC2_RT_SUN_SHADOWS 1
#define CANOPY_RESOLVE 1
#ifndef CANOPY_LOOKS
#define CANOPY_LOOKS 2   // 1: canopy_resolve_one.frag
#endif
#include "color_prop_tier1.frag.slang"
#include "include/canopy_geometry.slang"
#include "include/canopy_light.slang"
#include "include/canopy_material.slang"
[[vk::binding(5,3)]] Sampler2DArray<float4> pictures;
#if CANOPY_LOOKS>1
[[vk::binding(6,3)]] Texture2DMS<uint> numbers;
#else
[[vk::binding(6,3)]] Texture2D<uint> numbers;
#endif
[[vk::binding(8,3)]] Texture2D<float2> perTree;   // canopy_tree.frag
[[vk::binding(15,1)]] Sampler2D<float4> u_materialWeights;   // the ground's own, for its snow cover
#include "include/snow_cover.slang"
#include "include/canopy_snow.slang"

// One leaf or piece of wood as seen at one place of the picture.
bool shadeTree(uint raw, float2 at, out StageOutput output) {
    output=(StageOutput)0;
    uint slot=canopyNumber(raw)-1u;
    CanopySlot row=slots[slot];
    GpuStaticPropInstance inst=trees[slot];
    uint prim=canopyPrimitive(raw);
    if (prim>=row.triangles) return false;
    bool foliage=row.mode==1 || row.mode==2 || row.mode>=5;
    uint first=row.first+prim*3;
    uint3 idx=row.mode==0 ? uint3(original[first],original[first+1],original[first+2])
                          : uint3(stream[first],stream[first+1],stream[first+2]);
    if (!foliage) idx+=row.base;
    CanopyVertex a=projectTree(idx.x,row,inst), b=projectTree(idx.y,row,inst), c=projectTree(idx.z,row,inst);
    // Analytic perspective derivatives stay on the winning primitive even
    // when the three other pixels of a quad belong to a different tree.
    float3 rw=1.0/float3(a.clip.w,b.clip.w,c.clip.w);
    float2 halfSize=float2(uPacketBase.packetBase,uPacketBase.directIndex)*.5;
    float2 p=a.clip.xy*rw.x*halfSize;
    float2 e=b.clip.xy*rw.y*halfSize-p,h=c.clip.xy*rw.z*halfSize-p;
    float2 r=at-row.jitter-halfSize-p;
    float area=e.x*h.y-e.y*h.x, inv=1.0/area;
    frontFacing=area>0;   // clockwise on screen, the raster front face
    float3 dx=float3(e.y-h.y,h.y,-e.y)*inv*rw;
    float3 dy=float3(h.x-e.x,-h.x,e.x)*inv*rw;
    float3 weight=float3(rw.x,0,0)+r.x*dx+r.y*dy;
    float norm=1.0/dot(weight,float3(1));
    weight*=norm;
    dx=(dx-weight*dot(dx,float3(1)))*norm;
    dy=(dy-weight*dot(dy,float3(1)))*norm;
#define INTERP(f,w) (a.f*w.x+b.f*w.y+c.f*w.z)
    float2 scan=INTERP(uv,weight), gx=INTERP(uv,dx), gy=INTERP(uv,dy);
    float3 wx=INTERP(world,dx), wy=INTERP(world,dy);
    vWorldPos=INTERP(world,weight);
    vFrontNormalStuff=INTERP(normal,weight);
    vBackNormalStuff=-vFrontNormalStuff;
    float2 whole=perTree.Load(int3(slot&127u,slot>>7,0));   // {snow around the foot, sun around the trunk}
    float phase=whole.y;
    float4 light=canopyLight(a.light,phase)*weight.x+canopyLight(b.light,phase)*weight.y+canopyLight(c.light,phase)*weight.z;
    float3 V=normalize(uFrame.cameraWorldPos.xyz-vWorldPos);
    float3 L=normalize(mul(oneSunAuthFromLive(),uEnv.sunDirLive.xyz));
    float3 authored=mc2ToRender(vFrontNormalStuff);
    float3 N=normalize(authored);
    bool back=dot(N,V)<0;
    if(back) N=-N;
    uint tag=a.tag;
    float3 tex;
    float4 detail=float4(.5,.5,.65,1);
    float3 cardUp=N;   // the card's own normal, steadier than the mapped one
    if (foliage) {
        float det=abs(gx.x*gy.y-gy.x*gx.y);
        float lengthPx=length(float2(gx.x,gy.x))/max(det,1e-12);
        float lod=lerp(8.,propIsoLod(gx,gy,float2(128,256)),smoothstep(4.,18.,lengthPx));
        float layer=float(tag&95u);
        tex=pictures.SampleLevel(float3(scan,layer),lod).rgb;
        // Solid blades store the ordinary sheet's LOD gain in the branch byte.
        if (row.mode>=5) tex*=float((tag>>16)&255u)/128.;
        if (row.mode==6) {
            // The twig is brown, needles are darker at their foot, and no two in a row are quite alike.
            float x=abs(scan.x-.5)*2.;
            float twig=(1.-smoothstep(.10,.18,x*canopySprayWide(a.open)))*a.open;
            tex*=lerp(1.,lerp(.72,1.14,x),a.open);
            tex=lerp(tex,float3(.30,.23,.16),.65*twig);
        }
        detail=pictures.SampleLevel(float3(scan,layer+32.),lod);
        float3 Ng=normalize(cross(wx,wy)+float3(1e-12));
        if(dot(Ng,V)<0) Ng=-Ng;
        back=dot(authored,Ng)<0;
        float signUV=gx.x*gy.y-gy.x*gx.y<0?-1.:1.;
        cardUp=Ng;
        N=mappedLeaf(Ng,(wx*gy.y-wy*gx.y)*signUV,(wy*gx.x-wx*gy.x)*signUV,detail.xy);
    } else {
        bool on=row.material.y>=0;
        int layer=on?row.material.y:row.material.x;
        int bucket=clamp(propBucketOf(layer),0,3);
        float2 ts=on?uFrame.albedoExtent[bucket].zw:uFrame.albedoExtent[bucket].xy;
        float2 scale=asfloat(row.material.zw);
        gx*=scale; gy*=scale;
        propIsoGrad(gx,gy,ts);
        float3 at=float3(frac(scan)*scale,float(propBucketLayer(layer)));
        tex=float3(0);
        [unroll] for(int k=0;k<4;k++) if(bucket==k)
            tex=on?uAlbedoOn[k].SampleGrad(at,gx,gy).rgb:uAlbedo[k].SampleGrad(at,gx,gy).rgb;
    }
    float3 albedo=propDecodeColor(tex);
    if (foliage && row.mode<5) albedo*=tintLeaf(tag);
    float snow=0.;
    float3 root=mc2ToRender(mul(float4(0,0,0,1),transpose(inst.modelMatrix)).xyz);
    float ground=whole.x;
    if (ground>0.) {
        float up=N.z+leeSnow(vWorldPos.xy-root.xy,L.xy), open=1.;
        if (foliage) {
            up+=.6*(cardUp.z-N.z);
            uint split=stream[row.split+canopyLeaf(idx.x/4,row,inst)];
            float sky=float(back ? split>>28 : (split>>24)&15u)/15.;
            open=lerp(.12,1.,smoothstep(.04,.55,sky*sky));   // the crown's inside stays green
            // The top: high above the foot and close to the trunk. Its shoots stand steep but in the open.
            float3 rel=vWorldPos-root;
            float top=smoothstep(4.,9.,rel.z/max(length(rel.xy),1.));
            up+=.5*top; open=max(open,.85*top);
        }
        snow=snowCover(ground,up,INTERP(rest,weight))*open;
        albedo=lerp(albedo,kSnowAlbedo,snow);
    }
    float3 unused;
    float3 sun=propDecodeColor(propSunTerm(inst,unused))*propNightDirectShare()*treeVisibility(N,true);
    float3 ambient=max(uEnv.hemiSky.rgb*uEnv.ambRelight.rgb,float3(0));
    float bounce=max(light.y-1,0.0)*propNightDirectShare();
    float cosine=dot(N,L);
    float lit=back?light.z:light.x;
    float through=back?light.x:light.z;
    float t=foliage?.3*(1.-snow):0.;   // a snow cap passes no light
    uint leaf=foliage ? canopyLeaf(idx.x/4,row,inst) : 0;
    if (foliage) {
        uint split=stream[row.split+leaf];
        uint bin=uint(phase)&7u;
        float a0=float((split>>(3*bin))&7u);
        float a1=float((split>>(3*((bin+1)&7u)))&7u);
        float2 sky=float2((split>>24)&15u,split>>28)/15.;
        sky*=sky;
        float amount=smoothstep(245.,410.,norm);
        light.w=lerp(light.w,lerp(a0,a1,frac(phase))/7.,amount);
        lit=lerp(lit,back?sky.y:sky.x,amount);
        through=lerp(through,back?sky.x:sky.y,amount);
    }
    float3 incident=sun*light.w;
    float3 transmitted=foliage?transmitLeaf(albedo):albedo;
    float3 linearRGB=albedo*(bounce+(1.-t)*(ambient*lit+incident*max(cosine,0.)))+
        transmitted*t*(ambient*through+incident*max(-cosine,0.));
    if(foliage) {
        float rough=detail.z+.06*(float((tag>>8)&255u)/255.-.5);
        if(norm>245.) {
            // Invert the scan Jacobian to measure width along the blade's
            // own axis. Using altitude would blur wide, sheared blades.
            float det=abs(gx.x*gy.y-gy.x*gx.y);
            float width=length(float2(gx.y,gy.y))/max(det,1e-12);
            if(width<4. && det>1e-12) {
                float covered=coverageLeaf(scan,gx,gy,row.mode==1?1.:0.,detail.w);
                float blend=smoothstep(245.,410.,norm)*(1.-smoothstep(2.2,4.,width));
                blend*=(1.-saturate(uEnv.nightState.z))*(1.-.55*covered);
                float3 fill=fillLeaf(stream[row.base+10*leaf+9],phase,tag&95u,V,L,ambient,sun,bounce);
                linearRGB=lerp(linearRGB,lerp(albedo,transmitted,.25)*fill,
                               blend*smoothstep(-.05,.5,dot(V,L)));
                // Add unresolved slope variance before the normalized lobe.
                float roughness=clamp(rough,.38,.92);
                rough=sqrt(roughness*roughness+.04*blend);
            }
        }
        linearRGB+=incident*shineLeaf(N,L,V,rough);
    }
    float3 rgb=propEncodeColor(linearRGB);
    rgb+=propEncodeColor(albedo)*propPoolLight(float3(1))+inst.aRGBHighlight.rgb*inst.aRGBHighlight.a;
    if ((inst.flags&128u)!=0) rgb*=lerp(inst.fogRGB.xyz,float3(1),snow);
    float elevation=normalize(back?-authored:authored).z;
    rgb*=1.0-uEnv.lightingParams.w*(0.10+0.12*max(elevation,0.0));
    rgb=lerp(rgb,uEnv.hemiSky.rgb*float3(0.72,0.79,0.88),uEnv.nightState.w*smoothstep(0.5,0.95,elevation)*0.55);
    output.oColor=float4(rgb,1);
    output.oGBuffer1=float4(N*.5+.5,.96875);
    output.oObjectId=row.objectId;
    return true;
}

#if CANOPY_LOOKS>1
// Two looks per pixel (canopy_math.hglsl), after Crassin et al., Aggregate G-Buffer Anti-Aliasing, 2016. Two different leaves are both shaded and
// averaged; the first one gives normal and object. The offsets are Vulkan's standard sample locations.
[[vk::constant_id(30)]] const int rim=0;   // 0: pixels full of leaves; 1: the half covered ones, blended over what is behind
[shader("fragment")]
StageOutput main(float4 pixel:SV_Position) {
    int2 place=int2(pixel.xy);
    uint2 raw=uint2(numbers.Load(place,0),numbers.Load(place,1));
    float share=canopyShare(raw.x,raw.y);
    if (rim==0 ? share<1. : share!=.5) discard;
    bool same=raw.x==raw.y;
    StageOutput output=(StageOutput)0;
    float3 sum=float3(0);
    float total=0.;
    [loop] for (int k=0;k<(same?1:2);++k) {   // a loop, not two calls: a quarter faster
        StageOutput other;
        if (raw[k]!=0u && shadeTree(raw[k],pixel.xy+(same ? 0. : k==0 ? .25 : -.25),other)) {
            if (total==0.) output=other;
            sum+=other.oColor.rgb; total+=1.;
        }
    }
    if (total==0.) discard;
    output.oColor=float4(sum/total,share);
    return output;
}
#else
[shader("fragment")]
StageOutput main(float4 pixel:SV_Position) {
    uint raw=numbers.Load(int3(int2(pixel.xy),0));
    StageOutput output;
    if (canopyNumber(raw)==0 || !shadeTree(raw,pixel.xy,output)) discard;
    return output;
}
#endif
