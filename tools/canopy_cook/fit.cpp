#include "cook.h"
#include <numeric>

namespace mc2::canopy::tool {
namespace {
// Slot names stay stable for existing v2 packs. Pine3 now uses fir A, and
// Pine1 uses juvenile proportions. Reassign some of the smallest trees'
// near samples to the tallest crown within the same stand budget.
struct Conifer {
    float height, spread, drop;
    unsigned nearCount;
    vec3 tint;
};
Conifer conifer(std::string_view slot) {
    if (slot=="pine1")  return { 57,1.45f,.76f,54000,{.75f,.93f,1.23f}}; // fir B
    if (slot=="pine_c") return { 59,1.27f,.66f,47000,{.84f,1.12f,1.16f}}; // pine A
    if (slot=="pine2")  return { 91,1.12f,.65f,77000,{.77f,.94f,1.19f}}; // fir A
    if (slot=="fir_b")  return { 88,1.10f,.73f,56000,{.72f,.88f,1.21f}}; // fir B
    if (slot=="pine3")  return {112,1.18f,.76f,77000,{.74f,.92f,1.20f}}; // fir A
    return {};
}
}

void fitStand(Model& model,const Species& tree) {
    const auto fit=conifer(tree.appearance);
    if (!fit.height) return;
    float top=0;
    for (const auto& v:model.crown.vertices) top=std::max(top,v.p.y);
    require(top>0,"expected conifer above its foot");
    // Lower the whorls, leave the foot and leader fixed, and taper toward
    // the tip. Apply the same map to all three meshes before reduction so
    // lower dead twigs stay attached even where the trunk thickens.
    const float scale=fit.height/top;
    for (Mesh* mesh:{&model.crown,&model.wood[0],&model.wood[1]}) {
        for (auto& vertex:mesh->vertices) {
            auto& p=vertex.p;
            auto& n=vertex.n;
            const float t=p.y/top;
            // Keep the root flare narrow. Spread the boughs around the
            // lower third and narrow the leaders toward the tip.
            const float root=std::max(0.f,1-8*t);
            const float radius=fit.spread*(1.48f+.3f*t-1.72f*t*t-.66f*root*root);
            const float slope=fit.spread*(.3f-3.44f*t+10.56f*root)/top;
            const float rise=1-fit.drop+2*fit.drop*t;
            if (!(radius>0 && rise>0)) throw std::runtime_error("conifer outside taper");
            // Inverse transpose of the local deformation, up to scale.
            n.y=(radius*n.y-slope*(p.x*n.x+p.z*n.z))/rise;
            n=glm::normalize(n);
            p*=scale*vec3(radius,1-fit.drop*(1-t),radius);
        }
    }
}

// The shader derives the four barycentric weights from the point. Only
// the tetrahedron ID is stored so all four corners follow one affine map.
unsigned cageCell(vec3 p) {
    vec3 q=(p-vec3(-72,0,-72))/vec3(24,21,24);
    vec3 box=glm::clamp(glm::floor(q),vec3(0),vec3(5)), r=q-box;
    unsigned a=r.x>=r.y && r.x>=r.z ? 0 : r.y>=r.z ? 1 : 2;
    unsigned b=(a+1)%3;
    if (r[3-a-b]>r[b]) b=3-a-b;
    return 6*unsigned(36*box.x+6*box.y+box.z)+2*a+(b>3-a-b);
}

struct Patch {
    unsigned first, end;
    Blade blade;
};
static Blade fit(const Mesh& mesh,std::span<const unsigned> corners) {
    vec2 low(1), high(0), uv(0);
    vec3 p(0), normal(0);
    for (auto i:corners) {
        const auto& v=mesh.vertices[i];
        low=glm::min(low,v.uv);
        high=glm::max(high,v.uv);
        uv+=v.uv;
        p+=v.p;
        normal+=v.n;
    }
    require(low.x>=0 && low.y>=0 && high.x<=1 && high.y<=1 && glm::length(normal)>.001f,
            "blade outside texture or missing front normal");
    uv/=float(corners.size());
    p/=float(corners.size());

    // Least-squares local UV plane. A bounding box in world space would
    // make blade widths depend on their rotation around the branch.
    float xx=0, yy=0, xy=0;
    vec3 x(0),y(0);
    for (auto i:corners) {
        const auto& v=mesh.vertices[i];
        vec2 d=v.uv-uv;
        xx+=d.x*d.x; yy+=d.y*d.y; xy+=d.x*d.y;
        x+=d.x*(v.p-p); y+=d.y*(v.p-p);
    }
    float det=xx*yy-xy*xy;
    require(det>1.e-12f,"singular leaf UV chart");
    vec3 u=(yy*x-xy*y)/det, v=(xx*y-xy*x)/det;
    // Leave a narrow transparent border for bilinear sampling at the
    // scan edges. Keep the centre fixed when adding the gutter.
    low-=.001f;
    high+=.001f;
    vec2 extent=high-low;
    vec3 w=u*extent.x,h=v*extent.y;
    require(glm::length(glm::cross(w,h))>1.e-6f && glm::length(w)<128 && glm::length(h)<128,
            "degenerate blade axes");
    auto mid=(low+high)*.5f-uv;
    vec3 c=p+mid.x*u+mid.y*v;
    // Keep the long dimension on the root-tip axis even for horizontal
    // charts. A quarter turn preserves winding and the texture handedness.
    if (extent.x>extent.y) { std::swap(w,h); w=-w; }
    return {c,w,.5f*h,glm::normalize(normal),low,extent,0,cageCell(c+.5f*h)};
}

static std::vector<Patch> components(const Mesh& m,std::vector<unsigned>& corners) {
    std::vector<unsigned> parent(m.vertices.size());
    std::iota(parent.begin(),parent.end(),0u);
    // The content pipeline splits meshes at 300k faces. A jacaranda
    // blade can also cross a UV seam. Reconnect exact positions only.
    auto order=parent;
    auto position=[&](unsigned i){return std::bit_cast<std::array<unsigned,3>>(m.vertices[i].p);};
    std::sort(order.begin(),order.end(),[&](unsigned i,unsigned j){
        auto a=position(i),b=position(j);
        return a==b ? i<j : a<b;
    });
    for (size_t i=1;i<order.size();++i)
        if (position(order[i-1])==position(order[i])) parent[order[i]]=parent[order[i-1]];
    auto root=[&](unsigned i) {
        while (parent[i]!=i) i=parent[i]=parent[parent[i]];
        return i;
    };
    for (size_t i=0;i<m.indices.size();i+=3) {
        unsigned a=root(m.indices[i]);
        for (unsigned k=1;k<3;++k) parent[root(m.indices[i+k])]=a;
    }
    std::vector<unsigned> counts(parent.size());
    for (auto i:m.indices) ++counts[root(i)];
    std::partial_sum(counts.begin(),counts.end(),counts.begin());
    corners.resize(m.indices.size());
    for (auto i=m.indices.rbegin();i!=m.indices.rend();++i) corners[--counts[root(*i)]]=*i;
    std::vector<Patch> result;
    for (size_t i=0;i<counts.size();++i) {
        unsigned first=counts[i],end=i+1==counts.size()?unsigned(corners.size()):counts[i+1];
        if (first==end) continue;
        require(end-first<=3072 && result.size()<(4u<<20)/44,"unsupported crown topology or too many leaves");
        result.push_back({first,end,fit(m,std::span(corners).subspan(first,end-first))});
    }
    require(!result.empty(),"empty crown");
    return result;
}

static constexpr unsigned W=128,H=256,Layers=128;
static size_t footprint(unsigned w,unsigned h) { return size_t(w)*h*Layers; }

// The colour layer keeps the cutout. Its +32 partner stores tangent
// normals, roughness and true occupancy for subpixel coverage.
static float scan(const Model& model,const Patch& patch,const std::vector<unsigned>& corners,
                  Image& sheet,Pixel* atlas,unsigned slot) {
    const auto& blade=patch.blade;
    auto tangent=glm::normalize(blade.width);
    auto down=glm::normalize(blade.halfLength-glm::dot(blade.halfLength,tangent)*tangent);
    auto* colour=atlas+W*H*blade.scan;
    auto* detail=colour+W*H*32;
    for (unsigned i=patch.first;i<patch.end;i+=3) {
        vec2 q[3];
        vec3 n[3];
        for (unsigned k=0;k<3;++k) {
            auto& v=model.crown.vertices[corners[i+k]];
            auto uv=(v.uv-blade.low)/blade.extent;
            if (blade.extent.x>blade.extent.y) uv=vec2(1-uv.y,uv.x);
            q[k]=uv*vec2(W,H);
            n[k]=v.n;
        }
        vec2 a=q[1]-q[0],b=q[2]-q[0];
        float det=a.x*b.y-a.y*b.x;
        if (std::abs(det)<1.e-6f) continue;
        auto lo=glm::max(vec2(0),glm::min(q[0],glm::min(q[1],q[2])));
        auto hi=glm::min(vec2(W,H),glm::max(q[0],glm::max(q[1],q[2])));
        for (unsigned y=unsigned(lo.y);y<hi.y;++y) for (unsigned x=unsigned(lo.x);x<hi.x;++x) {
            vec2 p=vec2(x,y)+.5f,d=p-q[0];
            float u=(d.x*b.y-d.y*b.x)/det,v=(a.x*d.y-a.y*d.x)/det;
            if (u<0 || v<0 || u+v>1) continue;
            auto uv=p/vec2(W,H);
            if (blade.extent.x>blade.extent.y) uv=vec2(uv.y,1-uv.x);
            auto value=model.diffuse.sample(blade.low+blade.extent*uv);
            auto normal=n[0]*(1-u-v)+n[1]*u+n[2]*v;
            if (glm::dot(normal,blade.normal)<0) normal=-normal;
            if (glm::length(normal)>.001f) normal=glm::normalize(normal);
            auto channel=[](float c){return uint8_t(std::clamp(c*127+128,1.f,255.f));};
            colour[y*W+x]=value;
            detail[y*W+x]={channel(glm::dot(normal,tangent)),channel(-glm::dot(normal,down)),166,value[3]};
        }
    }
    unsigned sums[3]{}, count=0;
    for (unsigned i=0;i<W*H;++i) if (colour[i][3]>=128) {
        ++count;
        for (unsigned k=0;k<3;++k) sums[k]+=colour[i][k];
    }
    require(count>0,"empty leaf alpha mask");
    for (unsigned i=0;i<W*H;++i) {
        if (!colour[i][3]) {
            for (unsigned k=0;k<3;++k) colour[i][k]=uint8_t(sums[k]/count);
            detail[i]={128,128,166,0};
        }
        sheet.pixels[((slot/4)*H+i/W)*sheet.w+(slot%4)*W+i%W]=colour[i];
    }
    return float(count)/(W*H);
}

static void mips(std::vector<Pixel>& atlas,const Species& tree) {
    unsigned w=W,h=H;
    size_t prev=0;
    for (unsigned level=1;level<9;++level) {
        size_t next=prev+footprint(w,h);
        unsigned nw=std::max(1u,w/2),nh=h/2;
        for (unsigned layer=tree.firstScan;layer<=tree.lastScan;++layer)
        for (unsigned y=0;y<nh;++y) for (unsigned x=0;x<nw;++x) {
            unsigned total=0, sums[6]{};
            for (unsigned k=0;k<4;++k) {
                size_t i=prev+(layer*h+2*y+k/2)*w+std::min(w-1,2*x+k%2);
                auto c=atlas[i],d=atlas[i+32*w*h];
                total+=d[3];
                for (unsigned j=0;j<3;++j) {
                    sums[j]+=c[j]*d[3];
                    sums[j+3]+=d[j]*d[3];
                }
            }
            size_t i=next+(layer*nh+y)*nw+x;
            auto& c=atlas[i];
            auto& d=atlas[i+32*nw*nh];
            c=atlas[prev+(layer*h+2*y)*w+2*x];
            d={128,128,166,0};
            if (total) for (unsigned j=0;j<3;++j) {
                c[j]=uint8_t(sums[j]/total); d[j]=uint8_t(sums[j+3]/total);
            }
            d[3]=uint8_t((total+2)/4);
            c[3]=uint8_t(std::min(255u,(total*5+8)/16));
        }
        prev=next; w=nw; h=nh;
    }
}

// Shared endpoints at the same petiole must not weld separate leaves
// back into one UV chart. The art recipe supplies one diamond per blade.
static Crown fitSolid(const Model& model,const Species& tree) {
    const auto& mesh=model.crown;
    const auto count=mesh.vertices.size()/4;
    require(count && count<=(4u<<20)/44 && mesh.vertices.size()==4*count &&
            mesh.indices.size()==6*count,"expected independent four-point blades");
    Crown result;
    for (unsigned i=0;i<count;++i) {
        const auto* v=&mesh.vertices[i*4];
        constexpr unsigned order[]={0,1,2,0,2,3};
        for (unsigned j=0;j<6;++j)
            require(mesh.indices[i*6+j]==4*i+order[j],"expected root, wing, tip, wing");
        vec3 w=v[1].p-v[3].p,h=(v[2].p-v[0].p)*.5f;
        auto normal=glm::cross(w,h);
        require(glm::length(normal)>1.e-6f && glm::length(w)<128 && glm::length(h)<64,
                "invalid blade axes");
        for (unsigned j=0;j<4;++j)
            require(glm::all(glm::greaterThanEqual(v[j].uv,vec2(0))) &&
                    glm::all(glm::lessThanEqual(v[j].uv,vec2(1))),"blade UV outside sheet");
        const unsigned layer=tree.firstScan+(v[0].uv.x>=.5f);
        result.blades.push_back({(v[0].p+v[2].p)*.5f,w,h,glm::normalize(normal),{},{},
                                 layer,cageCell(v[0].p),.5f});
    }
    std::stable_sort(result.blades.begin(),result.blades.end(),[](auto& a,auto& b){return a.cell<b.cell;});
    vec3 tint(1);
    if (const auto fit=conifer(tree.appearance); fit.height) {
        // Keep needle size independent of the stretch along each bough.
        // At fixed area a thin, longer blade gives fine tips without the
        // maple-like fans of a wide diamond. Retain the source directions.
        result.nearCount=fit.nearCount;
        // More of the fir shoots survive simplification. Bound the
        // remaining wood too, so the stand stays within its old cost.
        result.limbCap={84000,16300,3000,690};
        constexpr float aspect=13.f;
        // A diamond covers length squared / (2 * aspect). Start from
        // 1.21 height squared for the 45-degree stand. Sparse inputs
        // must not inflate a single needle to the size of a branch.
        const float length=fit.height*std::min(.03f,std::sqrt(2.f*aspect*1.21f/count));
        for (auto& blade:result.blades) {
            // Spend more area on the exposed lower boughs than the
            // tightly packed needles near the tip.
            const float size=length*(1.24f-.44f*blade.centre.y/fit.height);
            const auto along=glm::normalize(blade.halfLength);
            blade.width=glm::cross(along,blade.normal)*(size/aspect);
            blade.halfLength=along*(size*.5f);
        }
        result.radius={1.f,.99f,.95f,.90f};
        result.aspectLimit={aspect,12.f,5.f,2.8f};
        // Both rendering paths use these cooler tiles, including overlaps.
        tint=fit.tint;
        result.exposure={136,128,120,112};
    } else if (tree.family.starts_with("whitepoplar")) {
        result.radius={1.035f,1.125f,1.15f,1.185f};
        result.exposure={143,133,124,117};
        tint={.97f,1,1.01f};
    } else {
        result.radius={1.05f,1.12f,1.13f,1.14f};
        result.exposure={131,125,120,114};
        tint={.94f,1,1.10f};
    }
    require(model.diffuse.w==2*W && model.diffuse.h==H,"expected two 128x256 colour tiles");
    result.sheet={4*W,2*H,std::vector<Pixel>(8*W*H)};
    std::vector<Pixel> atlas(scanBytes/4);
    // Coverage lives in the geometry even on the ordinary L2/L3 draw.
    // No transparent border or empty tiles to bleed into the mips.
    for (unsigned y=0;y<H;++y) for (unsigned x=0;x<2*W;++x) {
        auto colour=model.diffuse.pixels[y*2*W+x];
        require(colour[3]==255,"expected opaque tissue");
        for (unsigned c=0;c<3;++c)
            colour[c]=uint8_t(std::min(255.f,colour[c]*tint[c]+.5f));
        for (unsigned l=0;l<4;++l) {
            auto value=colour;
            for (unsigned c=0;c<3;++c)
                value[c]=uint8_t(std::min(255u,(colour[c]*result.exposure[l]+64)/128));
            result.sheet.pixels[(y+l/2*H)*4*W+x+l%2*2*W]=value;
        }
        const auto at=((tree.firstScan+x/W)*H+y)*W+x%W;
        atlas[at]=colour;
        atlas[at+32*W*H]={128,128,166,255};
    }
    mips(atlas,tree);
    auto data=bytes(atlas);
    result.pictures.assign(data.begin(),data.end());
    return result;
}

Crown fitCrown(const Model& model,const Species& tree) {
    if (tree.solidBudget) return fitSolid(model,tree);
    std::vector<unsigned> corners;
    auto patches=components(model.crown,corners);
    // Island 01 uses the opposite scan front in the restored set.
    // Flip the lighting frame only. Never reverse indices or mirror UVs.
    if (tree.appearance=="tc1_1")
        for (auto& patch:patches) patch.blade.normal=-patch.blade.normal;
    Crown result;
    result.sheet={4*W,4*H,std::vector<Pixel>(16*W*H)};
    std::vector<Pixel> atlas(scanBytes/4);
    // Choose distinct source charts by farthest centre. Ties retain the
    // original component order, including when several charts coincide.
    std::vector<float> distance(patches.size(),10.f);
    for (unsigned layer=tree.firstScan;layer<=tree.lastScan;++layer) {
        size_t best=std::max_element(distance.begin(),distance.end())-distance.begin();
        auto& chart=patches[best];
        chart.blade.scan=layer;
        float coverage=scan(model,chart,corners,result.sheet,atlas.data(),layer-tree.firstScan);
        for (size_t i=0;i<patches.size();++i) {
            auto& b=patches[i].blade;
            vec2 delta=b.low-chart.blade.low+.5f*(b.extent-chart.blade.extent);
            float d=glm::dot(delta,delta);
            if (d<distance[i]) {
                b.scan=layer; b.coverage=coverage; distance[i]=d;
            }
        }
        if (*std::max_element(distance.begin(),distance.end())<1.e-8f) break;
    }
    mips(atlas,tree);
    auto data=bytes(atlas);
    result.pictures.assign(data.begin(),data.end());
    for (auto& patch:patches) result.blades.push_back(patch.blade);
    std::stable_sort(result.blades.begin(),result.blades.end(),[](auto& a,auto& b){return a.cell<b.cell;});
    return result;
}
}
