#include "cook.h"
#include <numeric>

namespace mc2::canopy::tool {
namespace {
constexpr int side=512;
struct Projection {
    vec3 x,y,z;
    std::vector<float> depth;
    float scale;
    vec3 centre;

    vec3 project(vec3 p) const {
        p-=centre;
        return {side*.5f+scale*glm::dot(x,p),side*.5f+scale*glm::dot(y,p),glm::dot(z,p)};
    }
    // A small depth map per direction includes wood. Use the equal-area
    // kite for the occluder instead of a fully opaque texture rectangle.
    void triangle(vec3 a,vec3 b,vec3 c) {
        vec3 lo=glm::max(glm::min(a,glm::min(b,c)),vec3(0));
        vec3 hi=glm::min(glm::max(a,glm::max(b,c)),vec3(side));
        b-=a; c-=a;
        float det=b.x*c.y-b.y*c.x;
        if (std::abs(det)<1.e-6f) return;
        for (int j=int(lo.y);j<hi.y;++j) for (int i=int(lo.x);i<hi.x;++i) {
            float dx=i+.5f-a.x,dy=j+.5f-a.y;
            float u=(dx*c.y-dy*c.x)/det,v=(b.x*dy-b.y*dx)/det;
            if (u>=0 && v>=0 && u+v<=1) {
                auto& d=depth[j*side+i];
                d=std::max(d,a.z+b.z*u+c.z*v);
            }
        }
    }
    float visibility(vec3 point) const {
        vec3 p=project(point);
        unsigned visible=0;
        for (int j=-1;j<=1;++j) for (int i=-1;i<=1;++i) {
            int u=int(p.x)+i,v=int(p.y)+j;
            visible+=u<0 || u>=side || v<0 || v>=side || depth[v*side+u]<=p.z+1.5f/scale;
        }
        return visible/9.f;
    }
};

uint32_t quant(float x,unsigned maxValue) {
    return uint32_t(std::clamp(x,0.f,1.f)*maxValue+.5f);
}
struct Light {
    float front{},back{},sun[8]{};
    void sky() {
        // The eight rays are all above the horizon. Using positive
        // cosine alone blacks out downward faces. Approximate diffuse
        // sky with the open fraction plus a smaller directional term.
        float open=std::accumulate(std::begin(sun),std::end(sun),0.f)/8;
        float tilt=.2f*(front-back);
        front=std::clamp(.9f*open+tilt,0.f,1.f);
        back=std::clamp(.9f*open-tilt,0.f,1.f);
    }
    uint32_t v3() const {
        uint32_t word=(quant(std::sqrt(front),7)<<21)|(quant(std::sqrt(back),7)<<18)|
                      (quant(std::sqrt((front+back)*.5f),3)<<16);
        for (int i=0;i<8;++i) word|=quant(sun[i],3)<<(2*i);
        return word;
    }
    uint32_t split() const {
        uint32_t word=(quant(std::sqrt(front),15)<<24)|(quant(std::sqrt(back),15)<<28);
        for (int i=0;i<8;++i) word|=quant(sun[i],7)<<(3*i);
        return word;
    }
};
}

void light(Level& level,bool solid) {
    const auto& cards=level.meshes[1].vertices;
    vec3 lo=cards[0].p,hi=lo;
    std::vector<Light> samples;
    for (auto& mesh:level.meshes) {
        for (auto& v:mesh.vertices) {
            lo=glm::min(lo,v.p); hi=glm::max(hi,v.p);
        }
        samples.resize(samples.size()+mesh.vertices.size());
    }
    samples.resize(samples.size()+level.leaves.size());
    Projection map{};
    map.depth.resize(side*side);
    map.centre=(lo+hi)*.5f;
    map.scale=(side-4)/glm::length(hi-lo);
    vec3 sun[8];
    for (unsigned k=0;k<8;++k) {
        // Same azimuth origin and rotation as canopyPhase in the shader.
        float a=k*.7853981634f;
        map.z=glm::normalize(vec3(-.444052f*std::cos(a)-.658078f*std::sin(a),.608f,
                                    .658078f*std::cos(a)-.444052f*std::sin(a)));
        sun[k]=map.z;
        map.x=glm::normalize(glm::cross(map.z,vec3(0,1,0)));
        map.y=glm::cross(map.x,map.z);
        std::fill(map.depth.begin(),map.depth.end(),-1.e6f);
        for (unsigned m:{0u,2u}) {
            auto& mesh=level.meshes[m];
            auto p=[&](size_t i){return map.project(mesh.vertices[mesh.indices[i]].p);};
            for (size_t i=0;i<mesh.indices.size();i+=3) map.triangle(p(i),p(i+1),p(i+2));
        }
        for (size_t j=0;j<level.leaves.size();++j) {
            auto v=&cards[4*j];
            if (solid) {
                map.triangle(map.project(v[0].p),map.project(v[1].p),map.project(v[3].p));
                map.triangle(map.project(v[1].p),map.project(v[2].p),map.project(v[3].p));
                continue;
            }
            vec3 c=(v[0].p+v[2].p)*.5f;
            vec3 w=(v[1].p-v[0].p)*(.005f*(level.leaves[j].tag>>24)),h=(v[3].p-v[0].p)*.5f;
            map.triangle(map.project(c-h),map.project(c+w),map.project(c-w));
            map.triangle(map.project(c+h),map.project(c+w),map.project(c-w));
        }
        size_t i=0;
        auto observe=[&](vec3 p,vec3 n) {
            auto& l=samples[i++];
            l.sun[k]=map.visibility(p);
            float d=glm::dot(n,map.z);
            l.front+=l.sun[k]*std::max(0.f,d)*.2f;
            l.back+=l.sun[k]*std::max(0.f,-d)*.2f;
        };
        for (auto& mesh:level.meshes) for (auto& v:mesh.vertices) observe(v.p,v.n);
        for (size_t j=0;j<cards.size();j+=4) observe((cards[j].p+cards[j+2].p)*.5f,cards[j].n);
    }
    for (auto& sample:samples) sample.sky();
    size_t start=0;
    for (auto& mesh:level.meshes) for (auto& v:mesh.vertices) v.light=samples[start++].v3();
    for (size_t i=0;i<level.leaves.size();++i) {
        auto& leaf=level.leaves[i];
        const auto& centre=samples[start+i];
        leaf.light[0]=cards[4*i].light;
        leaf.light[1]=centre.v3();
        leaf.light[2]=cards[4*i+2].light;
        level.split.push_back(centre.split());
        // Word nine is directional flux, already weighted by the cosine.
        size_t first=i/48*48,end=std::min(first+48,level.leaves.size());
        if (first==i) {
            float sky=0,direct[8]{};
            for (size_t j=first;j<end;++j) {
                const auto& l=samples[start+j];
                sky+=.5f*(l.front+l.back);
                for (int k=0;k<8;++k) direct[k]+=l.sun[k]*std::abs(glm::dot(cards[4*j].n,sun[k]));
            }
            leaf.mean=quant(std::sqrt(sky/(end-first)),255)<<24;
            for (int k=0;k<8;++k) leaf.mean|=quant(std::sqrt(direct[k]/(end-first)),7)<<(3*k);
        } else leaf.mean=level.leaves[first].mean;
    }
}
}
