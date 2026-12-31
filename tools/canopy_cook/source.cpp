#include "cook.h"
#include <nlohmann/json.hpp>
#include "RenderCore/KtxLoader.h"
#include <fstream>

namespace mc2::canopy::tool {
using json = nlohmann::json;
Bytes read(const fs::path& path, size_t limit) {
    std::ifstream f(path,std::ios::binary|std::ios::ate);
    std::streamoff size=f.tellg();
    require(size>0 && uint64_t(size)<=limit,"missing, empty or oversized file "+path.string());
    Bytes data(static_cast<size_t>(size));
    require(bool(f.seekg(0).read(reinterpret_cast<char*>(data.data()),size)),"short read "+path.string());
    return data;
}
template<class T> static T get(const Bytes& b,size_t at) {
    require(at<=b.size() && sizeof(T)<=b.size()-at,"truncated binary field");
    T v;
    std::memcpy(&v,b.data()+at,sizeof(T));
    return v;
}

Pixel Image::sample(vec2 uv) const {
    auto x=unsigned(std::clamp(uv.x,0.f,1.f)*(w-1)+.5f);
    auto y=unsigned(std::clamp(uv.y,0.f,1.f)*(h-1)+.5f);
    return pixels[y*w+x];
}
Bytes tga(const Image& image) {
    Bytes b(18);
    b[2]=2; b[16]=32; b[17]=40;
    std::memcpy(b.data()+12,&image.w,2);
    std::memcpy(b.data()+14,&image.h,2);
    b.reserve(18+4*image.pixels.size());
    for (auto p:image.pixels) b.insert(b.end(),{p[2],p[1],p[0],p[3]});
    return b;
}

// Packed MC2 assets carry RGBA8 in a Zstandard KTX2. Only level zero is
// needed because the scan mips use a different alpha convention.
static Image texture(const fs::path& path) {
    const bool packed=!fs::exists(path);
    const auto b=read(packed ? fs::path(path.string()+".ktx2") : path,128u<<20);
    Image img{};
    img.w=packed ? get<uint32_t>(b,20) : get<uint16_t>(b,12);
    img.h=packed ? get<uint32_t>(b,24) : get<uint16_t>(b,14);
    require(img.w && img.h && img.w<=4096 && img.h<=4096,"bad texture extent "+path.string());
    img.pixels.resize(img.w*img.h);
    if (packed) {
        auto format=get<uint32_t>(b,12);
        require((format==37 || format==43) && (get<uint32_t>(b,44)==0 || get<uint32_t>(b,44)==2),
                "expected RGBA8 KTX2 "+path.string());
        auto result=RenderCore::ktxParse(b);
        require(result.image && result.image->pixels.size()>=4*img.pixels.size(),"invalid KTX2 "+path.string());
        std::memcpy(img.pixels.data(),result.image->pixels.data(),4*img.pixels.size());
    } else {
        unsigned stride=b.at(16)/8;
        require(!b[1] && b[2]==2 && (b[16]==24 || b[16]==32) && !(b.at(17)&0xd0) &&
                b.size()>=18+b[0]+stride*img.pixels.size(),"expected uncompressed 24/32-bit TGA "+path.string());
        for (unsigned y=0;y<img.h;++y) for (unsigned x=0;x<img.w;++x) {
            const auto* p=b.data()+18+b[0]+(y*img.w+x)*stride;
            img.pixels[((b[17]&32)?y:img.h-1-y)*img.w+x]={p[2],p[1],p[0],uint8_t(stride==4?p[3]:255)};
        }
    }
    return img;
}

static unsigned number(const json& j) {
    require(j.is_number_unsigned() && j.get<uint64_t>()<=UINT32_MAX,"invalid GLB unsigned integer");
    return j.get<unsigned>();
}
struct Stream {
    size_t offset, stride;
    unsigned count, type;
};

// Preserve every UV seam. Geometry connectivity is resolved separately
// so welding positions never destroys texture or normal information.
Model load(const fs::path& glb,const fs::path& textures) {
    const auto b=read(glb,384u<<20);
    const size_t js=get<uint32_t>(b,12), bin=28+js;
    require(get<unsigned>(b,0)==0x46546c67 && get<unsigned>(b,4)==2 && get<unsigned>(b,8)==b.size() &&
            get<unsigned>(b,16)==0x4e4f534a && js<=4u<<20 && js%4==0 && bin<=b.size() &&
            get<unsigned>(b,bin-4)==0x004e4942 && get<unsigned>(b,bin-8)==b.size()-bin,"invalid GLB 2 framing");
    const auto doc=json::parse(b.begin()+20,b.begin()+20+js);
    const auto& buffer=doc.at("buffers").at(0);
    const auto length=number(buffer.at("byteLength"));
    require(doc.at("asset").at("version")=="2.0" && doc.at("buffers").size()==1 && !buffer.contains("uri") &&
            length<=b.size()-bin && b.size()-bin-length<4 && !doc.contains("skins") &&
            !doc.contains("extensionsRequired"),"expected a static single-buffer GLB");
    auto stream=[&](const json& id,const char* shape,unsigned dims) {
        const auto& a=doc.at("accessors").at(number(id));
        const auto& v=doc.at("bufferViews").at(number(a.at("bufferView")));
        const auto type=number(a.at("componentType")), count=number(a.at("count"));
        require(a.at("type")==shape && !a.contains("sparse") && number(v.at("buffer"))==0 &&
                (dims==1 ? type==5123 || type==5125 : type==5126),"unsupported GLB accessor");
        const size_t width=dims*(type==5123 ? 2 : 4);
        const size_t stride=v.contains("byteStride") ? number(v.at("byteStride")) : width;
        const size_t base=v.contains("byteOffset") ? number(v.at("byteOffset")) : 0;
        const size_t start=a.contains("byteOffset") ? number(a.at("byteOffset")) : 0;
        const size_t len=number(v.at("byteLength"));
        require(count && count<=16000000 && stride>=width && stride<=252 && base+len<=length &&
                start+(count-1)*stride+width<=len,"GLB accessor outside its view");
        return Stream{bin+base+start,stride,count,type};
    };
    Model model;
    std::array<Mesh*,3> slots{};
    unsigned woods=0;
    require(doc.at("materials").size()==3,"expected one masked leaf and two wood materials");
    for (unsigned i=0;i<3;++i) {
        const auto& mat=doc.at("materials").at(i);
        const auto tex=number(mat.at("pbrMetallicRoughness").at("baseColorTexture").at("index"));
        const auto source=number(doc.at("textures").at(tex).at("source"));
        auto name=doc.at("images").at(source).at("uri").get<std::string>();
        require(name.ends_with(".tga") && name.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-.")==std::string::npos &&
                name.find("..")==std::string::npos,"expected local TGA basename");
        auto image=texture(textures/name);
        if (mat.value("alphaMode","OPAQUE")=="MASK") {
            slots[i]=&model.crown;
            model.diffuse=std::move(image);
        } else {
            require(woods<2 && mat.value("alphaMode","OPAQUE")=="OPAQUE","unexpected wood material");
            slots[i]=&model.wood[woods];
            model.bark[woods++]=tga(image);
        }
    }
    require(woods==2,"missing wood material");
    const auto& nodes=doc.at("nodes");
    require(nodes.size()==doc.at("meshes").size() && nodes.size()<=128 && doc.at("scenes").size()==1 &&
            (!doc.contains("scene") || number(doc.at("scene"))==0) &&
            doc.at("scenes").at(0).at("nodes").size()==nodes.size(),"expected flat MC2 model");
    for (size_t i=0;i<nodes.size();++i) {
        const auto& node=nodes.at(i);
        require(number(node.at("mesh"))==i && number(doc.at("scenes").at(0).at("nodes").at(i))==i &&
                !node.contains("matrix") && !node.contains("translation") && !node.contains("rotation") &&
                !node.contains("scale") && !node.contains("children"),"bake node transforms before cooking");
        for (const auto& p:doc.at("meshes").at(i).at("primitives")) {
            auto& mesh=*slots.at(number(p.at("material")));
            const auto& a=p.at("attributes");
            auto pos=stream(a.at("POSITION"),"VEC3",3), normal=stream(a.at("NORMAL"),"VEC3",3);
            auto uv=stream(a.at("TEXCOORD_0"),"VEC2",2), index=stream(p.at("indices"),"SCALAR",1);
            require((!p.contains("mode") || number(p.at("mode"))==4) && index.count%3==0 &&
                    pos.count==normal.count && pos.count==uv.count && mesh.vertices.size()+pos.count<=6000000 &&
                    mesh.indices.size()+index.count<=16000000,"bad triangle or attribute counts");
            const auto first=unsigned(mesh.vertices.size());
            for (unsigned k=0;k<pos.count;++k) {
                const vec3 axis(-1,-1,1); // Same legacy tree basis as ImportGeometryFromFile.
                Vertex v{axis*get<vec3>(b,pos.offset+k*pos.stride),axis*get<vec3>(b,normal.offset+k*normal.stride),
                         get<vec2>(b,uv.offset+k*uv.stride)};
                require(glm::length(v.p)<512 && glm::length(v.n)>.01f && glm::length(v.n)<2 &&
                        glm::length(v.uv)<1024,"invalid position, normal or UV");
                mesh.vertices.push_back(v);
            }
            for (unsigned k=0;k<index.count;++k) {
                const size_t at=index.offset+k*index.stride;
                unsigned n=index.type==5123 ? get<uint16_t>(b,at) : get<unsigned>(b,at);
                require(n<pos.count,"index outside primitive");
                mesh.indices.push_back(first+n);
            }
        }
    }
    for (auto* m:slots) require(!m->indices.empty(),"empty tree primitive");
    return model;
}
}
