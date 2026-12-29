#include "cook.h"
#include <meshoptimizer.h>
#include "mclib/assimp_import_flags.h"
#include <assimp/Importer.hpp>
#include <assimp/scene.h>
#include <nlohmann/json.hpp>
#include <fstream>
#include <iostream>

namespace mc2::canopy::tool {
using json=nlohmann::json;

Bytes encode(const Level& level,const std::array<std::string,3>& textures) {
    json doc;
    doc["asset"]={{"version","2.0"},{"generator","MC2 canopy 2"}};
    doc["scene"]=0;
    doc["scenes"].push_back({{"nodes",{0,1,2}}});
    Bytes bin;
    auto stream=[&](auto& data,unsigned type,const char* shape) {
        auto index=doc["accessors"].size();
        auto raw=bytes(data);
        doc["bufferViews"].push_back({{"buffer",0},{"byteOffset",bin.size()},{"byteLength",raw.size()}});
        bin.insert(bin.end(),raw.begin(),raw.end());
        doc["accessors"].push_back({{"bufferView",index},{"count",data.size()},{"componentType",type},{"type",shape}});
        return index;
    };
    for (unsigned m=0;m<3;++m) {
        auto& mesh=level.meshes[m];
        std::vector<vec3> positions,normals;
        std::vector<vec2> uv;
        std::vector<Pixel> colours;
        vec3 lo(1.e6f),hi(-1.e6f);
        for (auto& v:mesh.vertices) {
            const vec3 axis(-1,-1,1);
            vec3 p=v.p*axis;
            positions.push_back(p);
            lo=glm::min(lo,p); hi=glm::max(hi,p);
            normals.push_back(v.n*axis);
            uv.push_back(v.uv);
            colours.push_back({uint8_t(v.light>>16),uint8_t(v.light>>8),uint8_t(v.light),255});
        }
        auto pos=stream(positions,5126,"VEC3");
        doc["accessors"][pos]["min"]={lo.x,lo.y,lo.z};
        doc["accessors"][pos]["max"]={hi.x,hi.y,hi.z};
        auto colour=stream(colours,5121,"VEC4");
        doc["accessors"][colour]["normalized"]=true;
        json attrs={{"POSITION",pos},{"COLOR_0",colour},{"NORMAL",stream(normals,5126,"VEC3")},
                    {"TEXCOORD_0",stream(uv,5126,"VEC2")}};
        json prim={{"attributes",attrs},{"material",m},{"indices",stream(mesh.indices,5125,"SCALAR")}};
        doc["meshes"].push_back({{"primitives",json::array({prim})}});
        doc["nodes"].push_back({{"mesh",m},{"name","canopy"+std::to_string(m)}});
        doc["images"].push_back({{"uri",textures[m]}});
        doc["textures"].push_back({{"source",m}});
        json mat={{"alphaMode",m==1?"MASK":"OPAQUE"},{"doubleSided",true}};
        mat["pbrMetallicRoughness"]={{"baseColorTexture",{{"index",m}}},{"metallicFactor",0},{"roughnessFactor",.8}};
        doc["materials"].push_back(mat);
    }
    doc["buffers"].push_back({{"byteLength",bin.size()}});
    auto text=doc.dump();
    while (text.size()%4) text+=' ';
    Bytes result;
    auto word=[&](uint32_t x) {
        auto* p=reinterpret_cast<const uint8_t*>(&x);
        result.insert(result.end(),p,p+4);
    };
    word(0x46546c67); word(2); word(uint32_t(28+text.size()+bin.size()));
    word(uint32_t(text.size())); word(0x4e4f534a);
    result.insert(result.end(),text.begin(),text.end());
    word(uint32_t(bin.size())); word(0x004e4942);
    result.insert(result.end(),bin.begin(),bin.end());
    return result;
}

// Hash the importer result, including its join and UV round trip. Raw
// accessor numbers are not vertex IDs in the immutable prop buffer.
std::vector<Packet> packets(const Bytes& glb) {
    Assimp::Importer importer;
    auto* scene=importer.ReadFileFromMemory(glb.data(),glb.size(),mc2mechanim::kImportPostProcessFlags,"glb");
    require(scene && scene->mNumMeshes==3,"generated GLB failed Assimp import");
    std::vector<Packet> rows;
    struct Packed { vec3 position,normal; vec2 uv; unsigned id,light; };
    static_assert(sizeof(Packed)==40);
    for (unsigned m=0;m<3;++m) {
        const auto& mesh=*scene->mMeshes[m];
        require(mesh.mMaterialIndex==m && mesh.HasNormals() && mesh.HasTextureCoords(0) && mesh.HasVertexColors(0),
                "generated material order or vertex layout changed");
        std::vector<Packed> source,packed;
        for (unsigned i=0;i<mesh.mNumVertices;++i) {
            auto p=aiMatrix4x4()*mesh.mVertices[i];
            auto n=aiMatrix3x3()*mesh.mNormals[i];
            n.Normalize();
            auto uv=mesh.mTextureCoords[0][i];
            auto c=mesh.mColors[0][i];
            auto light=0xff000000u|(unsigned(std::lround(c.r*255))<<16)|
                       (unsigned(std::lround(c.g*255))<<8)|unsigned(std::lround(c.b*255));
            // All override tree nodes have alphaTestOn, so no depth
            // layering. The batcher still adds a zero lift (signed zero).
            source.push_back({{-p.x+0.f,-p.y+0.f,p.z+0.f},{-n.x,-n.y,n.z},{uv.x,1-uv.y},i,light});
        }
        std::vector<unsigned> indices,remap(source.size(),UINT32_MAX);
        std::vector<float> positions;
        for (unsigned t=0;t<mesh.mNumFaces;++t) {
            const auto& f=mesh.mFaces[t];
            require(f.mNumIndices==3,"expected triangles after import");
            for (auto i:std::span(f.mIndices,3)) {
                if (remap.at(i)==UINT32_MAX) {
                    remap[i]=unsigned(packed.size());
                    packed.push_back(source[i]);
                    auto p=source[i].position;
                    positions.insert(positions.end(),{p.x,p.y,p.z});
                }
                indices.push_back(remap[i]);
            }
        }
        // Match registerType's final order, after deduplication.
        std::vector<unsigned> tmp(indices.size());
        meshopt_optimizeVertexCache(tmp.data(),indices.data(),indices.size(),packed.size());
        meshopt_optimizeOverdraw(indices.data(),tmp.data(),indices.size(),positions.data(),packed.size(),12,1.05f);
        meshopt_optimizeVertexFetch(packed.data(),indices.data(),indices.size(),packed.data(),packed.size(),40);
        uint64_t hash=content::fastHash(bytes(indices),content::fastHash(bytes(packed)));
        Packet row{m,m,hash,m==1};
        require(matchesPacket(row,m,bytes(packed),indices),"post-import packet outside canopy limits");
        if (m!=1) {
            std::vector<uint32_t> far;
            require(appendWood(bytes(packed),indices,far) && !far.empty(),"empty reduced wood");
            std::cout<<" wood "<<indices.size()/3<<"/"<<far.size()/3;
        }
        rows.push_back(row);
    }
    return rows;
}

static uint64_t save(const fs::path& file,std::span<const uint8_t> data) {
    std::ofstream out(file,std::ios::binary);
    out.write(reinterpret_cast<const char*>(data.data()),data.size());
    out.close();
    require(bool(out),"cannot write "+file.string());
    return content::fastHash(data);
}
static uint64_t save(const fs::path& file,const json& doc) {
    auto s=doc.dump(2)+"\n";
    return save(file,std::span(reinterpret_cast<const uint8_t*>(s.data()),s.size()));
}
static uint64_t save(const fs::path& file,const Bytes& data) {
    return save(file,std::span(data));
}

void cookProvider(const fs::path& output,const fs::path& textures,
                  const std::vector<std::pair<unsigned,fs::path>>& inputs) {
    auto stage=output;
    stage+=".partial";
    require(!inputs.empty() && !fs::exists(output) && fs::create_directory(stage),"expected a new output directory and unused .partial sibling");
    try {
        auto dir=stage/"data/model_overrides",tgl=stage/"data/tgl/1024";
        fs::create_directories(tgl);
        json models,doc={{"version",2},{"missions",{{"mc2_01",true}}}};
        Bytes pictures(scanBytes);
        size_t total=0;
        for (auto& [kind,input]:inputs) {
            require(kind<std::size(species),"unknown species");
            const auto& tree=species[kind];
            std::string name(tree.appearance),family(tree.family);
            require(fs::create_directories(dir/family),"duplicate tree "+name);
            auto model=load(input,textures);
            fitStand(model,tree);
            const auto crown=fitCrown(model,tree);
            // Each family owns disjoint colour and detail layers.
            for (size_t i=0;i<scanBytes;++i) pictures[i]|=crown.pictures[i];
            auto& chain=doc["chains"][name];
            chain["family"]=family;
            std::array<std::string,3> names={"canopy_"+name+"_0.tga","a_canopy_"+name+".tga","canopy_"+name+"_2.tga"};
            json entry={{"type","model"},{"replaces","tree:"+name},{"renderOnly",true},{"scale",1},{"fallback","stock"}};
            if (tree.solidBudget) {
                entry["canopyOnly"]=true;
                for (auto mission:{"mc2_03","mc2_24","mc2_23"}) doc["missions"][mission]=true;
            }
            entry["materials"]["version"]=2;
            const auto sheet=tga(crown.sheet);
            for (unsigned m=0;m<3;++m) {
                const auto& data=m==1 ? sheet : model.bark[m/2];
                require(data.size()<=64u<<20,"texture exceeds provider limit");
                chain["textures"][names[m]]=save(tgl/names[m],data);
                total+=data.size();
                entry["materials"]["slots"].push_back({{"slot",m},{"reviewed",true},{"class","wood"},
                    {"alphaMode",m==1?"MASK":"OPAQUE"},{"doubleSided",true},{"roughness",.8}});
            }
            for (unsigned i=0;i<4;++i) {
                auto level=reduce(model,crown,tree,i);
                auto path=family+"/lod"+std::to_string(i)+".glb";
                if (!i) entry["source"]=path;
                else entry["lods"].push_back({{"source",path},{"distance",tree.distances[i-1]},{"lod",i}});
                auto glb=encode(level,names);
                require(glb.size()<=64u<<20,"GLB exceeds provider limit");
                chain["sources"].push_back(save(dir/path,glb));
                total+=glb.size();
                auto& fit=level.fit;
                std::cout<<name<<" L"<<i<<" blades "<<fit.count<<" length "<<fit.length<<" height "<<fit.height<<" GLB "<<glb.size();
                if (i<2) {
                    Bytes data;
                    for (auto raw:{bytes(level.leaves),bytes(level.split)}) data.insert(data.end(),raw.begin(),raw.end());
                    fit.digest=save(dir/(name+"."+std::to_string(i)+".leaves"),data);
                    std::vector<uint32_t> out;
                    require(decodeFit(data,tree,fit,out),"invalid packed leaves");
                    chain["fits"].push_back({{"count",fit.count},{"digest",fit.digest},{"length",fit.length},{"height",fit.height}});
                    json rows=json::array();
                    for (auto row:packets(glb)) rows.push_back({{"node",row.node},{"material",row.material},
                                                              {"digest",row.digest},{"leaves",row.leaves}});
                    chain["packets"].push_back(rows);
                    total+=data.size();
                    std::cout<<" leaves "<<data.size();
                }
                std::cout<<'\n';
            }
            models["overrides"].push_back(entry);
        }
        // mc2_03 has pines only. About one Pine3 in five is drawn as a poplar
        // (1 to 4); the runtime weights each listed tree 1 to the pine's 16.
        if (doc["chains"].contains("pine3") && doc["chains"].contains("oak1") && doc["chains"].contains("oak2") &&
            doc["chains"].contains("oak3") && doc["chains"].contains("poplar4"))
            doc["mix"]["mc2_03"]["pine3"]={"oak1","oak2","oak3","poplar4"};
        doc["models"]=save(dir/"models.json",models);
        doc["pictures"]=save(dir/"pictures.bin",pictures);
        save(dir/"canopy.json",doc);
        total+=pictures.size()+fs::file_size(dir/"models.json")+fs::file_size(dir/"canopy.json");
        fs::rename(stage,output);
        std::cout<<"canopy v2 pictures "<<pictures.size()<<" total "<<total<<" bytes\n";
    } catch (...) {
        std::error_code ec;
        fs::remove_all(stage,ec);
        throw;
    }
}
}
