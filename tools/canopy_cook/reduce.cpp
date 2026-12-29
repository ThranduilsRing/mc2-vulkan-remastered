#include "cook.h"
#include <glm/gtc/packing.hpp>
#include <meshoptimizer.h>

namespace mc2::canopy::tool {
static Mesh simplify(const Mesh& source,unsigned level,size_t cap) {
    Mesh out;
    out.indices.resize(source.indices.size());
    constexpr float fractions[]={.15f,.06f,.018f,.006f};
    auto target=3*std::min<size_t>(size_t(fractions[level]*(source.indices.size()/3)),120000);
    if (cap) {
        // The poplar's original trunk is already light. A fixed fraction
        // would take the smallest one down to two triangles.
        target=3*cap;
        if (source.indices.size()<=target) return source;
    }
    // Thin twigs have seams on almost every edge. Allow collapses there,
    // charging for changes to the UV and normal instead of freezing them.
    const float weights[]={.1f,.1f,.1f,.5f,.5f};
    auto n=meshopt_simplifyWithAttributes(out.indices.data(),source.indices.data(),source.indices.size(),
        &source.vertices.front().p.x,source.vertices.size(),sizeof(Vertex),
        &source.vertices.front().n.x,sizeof(Vertex),weights,5,nullptr,std::max<size_t>(3,target),
        .1f,meshopt_SimplifyPrune|meshopt_SimplifyPermissive,nullptr);
    require(n>0 && n<=3*(1u<<18),"wood reduction outside packet limits");
    out.indices.resize(n);
    out.vertices.resize(source.vertices.size());
    auto used=meshopt_optimizeVertexFetch(out.vertices.data(),out.indices.data(),n,
                                         source.vertices.data(),source.vertices.size(),sizeof(Vertex));
    out.vertices.resize(used);
    return out;
}

static Leaf pack(const Blade& b) {
    Leaf leaf{};
    auto c=b.centre,w=b.width,h=b.halfLength;
    vec2 pairs[]={{c.x,c.y},{c.z,w.x},{w.y,w.z},{h.x,h.y},{h.z,0}};
    for (unsigned i=0;i<5;++i) leaf.axes[i]=glm::packHalf2x16(pairs[i]);
    bool flip=glm::dot(glm::cross(w,h),b.normal)<0;
    leaf.axes[4]|=(unsigned(flip)<<16)|(b.cell<<17);
    // A kite has half the card area. Scale its width to the occupied
    // area of this chart, preserving the root and tip at either LOD.
    unsigned width=unsigned(std::clamp(std::round(b.coverage*200),1.f,255.f));
    auto tint=[](uint32_t v){return ((v*2654435761u)>>24);};
    leaf.tag=b.scan|(tint(leaf.axes[0])<<8)|(tint(b.cell)<<16)|(width<<24);
    return leaf;
}

Level reduce(const Model& model,const Crown& crown,const Species& tree,unsigned level) {
    Level out;
    const bool solid=tree.solidBudget!=0;
    constexpr size_t trunkCap[]={12500,3600,980,290};
    out.meshes[0]=simplify(model.wood[0],level,solid ? trunkCap[level] : 0);
    out.meshes[2]=simplify(model.wood[1],level,solid ? crown.limbCap[level] : 0);
    auto& cards=out.meshes[1];
    const auto n=crown.blades.size();
    const size_t mid=solid ? tree.solidBudget : tree.fits[1].count;
    const size_t budgets[]={crown.nearCount,mid,mid/4,mid/16};
    size_t count=std::min(n,budgets[level]);
    // A stratified sample of the cage-sorted sequence preserves density
    // across branches. Increase linear size by sqrt(inverse probability).
    // The restored island sample retains about 95% of its L0 kite area
    // at L1. Keep that small overlap allowance on the coarser levels.
    float scale=std::sqrt((count<n ? .95f : 1.f)*float(n)/count);
    scale*=crown.radius[level];
    double length=0,height=0;
    for (unsigned i=0;i<count;++i) {
        auto b=crown.blades[(2*i+1)*n/(2*count)];
        b.width*=scale;
        b.halfLength*=scale;
        if (solid && level) {
            // Trade length for width without growing long outer spikes.
            float aspect=2*glm::length(b.halfLength)/glm::length(b.width);
            float stretch=std::sqrt(std::max(1.f,aspect/crown.aspectLimit[level]));
            b.width*=stretch;
            b.halfLength/=stretch;
        }
        auto leaf=pack(b);
        if (solid) leaf.tag=(leaf.tag&0xff00ffffu)|(crown.exposure[level]<<16);
        require(valid(leaf,tree),"blade collapsed after half packing");
        out.leaves.push_back(leaf);
        length+=2*glm::length(b.halfLength);
        height+=b.centre.y;
        unsigned tile=b.scan-tree.firstScan;
        if (solid) {
            const vec3 fold=.15f*glm::length(b.width)*b.normal;
            const vec3 w=.5f*b.width;
            const vec3 points[]={-b.halfLength,w-fold,b.halfLength,-w-fold};
            const vec2 uv[]={{.5f,.02f},{.98f,.5f},{.5f,.98f},{.02f,.5f}};
            for (unsigned k=0;k<4;++k)
                cards.vertices.push_back({b.centre+points[k],b.normal,
                    {(2*(level%2)+tile+uv[k].x)*.25f,(level/2+uv[k].y)*.5f}});
            continue;
        }
        for (unsigned k=0;k<4;++k) {
            vec2 uv(k==1 || k==2 ? 1 : 0,k>=2 ? 1 : 0);
            vec3 p=b.centre+(uv.x-.5f)*b.width+(2*uv.y-1)*b.halfLength;
            cards.vertices.push_back({p,b.normal,(vec2(tile%4,tile/4)+uv)*.25f});
        }
    }
    cards.indices=kiteIndices(unsigned(count));
    require(!cards.indices.empty(),"too many card triangles");
    out.fit={unsigned(count),0,float(length/count),float(height/count)};
    light(out,solid);
    return out;
}
}
