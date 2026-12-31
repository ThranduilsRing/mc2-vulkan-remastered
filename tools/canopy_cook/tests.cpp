#include "cook.h"
#include "mclib/model_override_registry.h"
#include "mclib/assimp_import_flags.h"
#include <assimp/Importer.hpp>
#include <assimp/scene.h>
#include <algorithm>
#include "shaders/include/canopy_math.hglsl"
#include <glm/gtc/packing.hpp>
#include <chrono>
#include <fstream>
#include <iostream>

using namespace mc2::canopy;
using namespace mc2::canopy::tool;

static void summarize(std::string_view label,std::span<const uint32_t> words) {
    double length=0,width=0,height=0,sky=0;
    size_t n=words.size()/11;
    for (size_t i=0;i<n;++i) {
        auto pair=[&](size_t j){return glm::unpackHalf2x16(words[i*10+j]);};
        height+=pair(0).y;
        width+=glm::length(vec3(pair(1).y,pair(2)));
        length+=2*glm::length(vec3(pair(3),pair(4).x));
        sky+=words[i*10+9]>>24;
    }
    std::cout<<label<<" count "<<n<<" length "<<length/n<<" width "<<width/n
             <<" height "<<height/n<<" mean sky byte "<<sky/n<<'\n';
}
static void checkProvider(const fs::path& output,const char* golden=nullptr) {
    auto dir=output/"data/model_overrides";
    ModelOverrideRegistry registry;
    require(registry.loadFromFile((dir/"models.json").string(),dir.generic_string())>0,"no models loaded");
    if (std::ranges::any_of(registry.records(),[](const auto& r){return r.overrideClass=="snag";})) {
        for (auto name:{"oak2dead","maple1dead","birchclump1dead","willow3dead"})
            require(registry.resolveSnags(name).size()==3,"incomplete broadleaf snag family");
        require(registry.resolveSnags("pine3dead").size()==4,"incomplete conifer snag family");
    }
    for (auto& record:registry.records()) {
        if (record.overrideClass=="snag") {
            // The batcher maps nodes by index. Every step needs the same single opaque bark mesh.
            require(record.lods.size()==3 && record.materials.size()==1 && record.upAxisY,"invalid snag");
            for (unsigned l=0;l<4;++l) {
                auto file=dir/(l ? record.lods[l-1].sourceRelPath : record.sourceRelPath);
                Assimp::Importer importer;
                auto* scene=importer.ReadFile(file.string(),mc2mechanim::kImportPostProcessFlags);
                require(scene && scene->mNumMeshes==1,"invalid snag mesh "+file.string());
                const auto* mesh=scene->mMeshes[0];
                aiString bark;
                require(mesh->mNumFaces>4 && mesh->HasNormals() && mesh->HasTextureCoords(0) &&
                    scene->mMaterials[mesh->mMaterialIndex]->GetTexture(aiTextureType_DIFFUSE,0,&bark)==AI_SUCCESS &&
                    fs::is_regular_file(file.parent_path()/bark.C_Str()),"missing snag bark "+file.string());
                std::cout<<" accepted "<<record.appearanceName<<" L"<<l<<" "<<mesh->mNumFaces<<'\n';
            }
            continue;
        }
        auto chain=registry.readCanopy(record,"mc2_01");
        require(chain && record.materials.size()==3,"provider rejected "+record.appearanceName);
        require(!registry.readCanopy(record,"mc2_02"),"unlisted mission");
        if (record.canopyOnly) {
            const std::vector expected{(output/"data/tgl/1024").generic_string()};
            require(modelOverrideTextureDirs(record,record.sourceRelPath)==expected,"provider texture root");
            for (const auto& lod:record.lods)
                require(modelOverrideTextureDirs(record,lod.sourceRelPath)==expected,"LOD texture root");
            require(!registry.resolveBuilding(record.appearanceName.c_str()),"unscoped building fallback");
            for (auto mission:{"mc2_03","mc2_24","mc2_23"})
                require(bool(registry.readCanopy(record,mission)),"missing mission");
            // Only Pine3 on mc2_03 draws part of its placements as poplars.
            const bool mixed=record.appearanceName=="pine3";
            const auto mix=registry.readCanopyMix(record,"mc2_03");
            require((mixed ? mix==std::vector<std::string>{"oak1","oak2","oak3","poplar4"} : mix.empty()) &&
                    registry.readCanopyMix(record,"mc2_24").empty(),"mission mix");
        }
        for (unsigned l=0;l<2;++l) {
            auto file=dir/(l ? record.lods[0].sourceRelPath : record.sourceRelPath);
            auto rows=packets(read(file,64u<<20));
            require(chain->words[l].size()==11*chain->fits[l].count,"split offset");
            if (golden && chain->kind<pinnedSpecies) {
                const auto name=record.appearanceName+"."+std::to_string(l)+".leaves";
                std::vector<uint32_t> reference;
                require(decode(read(fs::path(golden)/name,4u<<20),chain->kind,l,reference),"invalid lab reference");
                std::cout<<'\n'<<name<<" identical "<<(reference==chain->words[l])<<'\n';
                summarize("lab",reference);
                summarize("cook",chain->words[l]);
            }
            for (const auto& p:chain->packets[l]) {
                auto& row=rows.at(p.node);
                require(row.digest==p.digest && row.leaves==p.leaves && row.material==p.material,"packet mismatch");
            }
        }
        std::cout<<" accepted "<<record.appearanceName<<'\n';
    }
}

static void write(const fs::path& file,const Bytes& data) {
    std::ofstream f(file,std::ios::binary);
    require(bool(f.write(reinterpret_cast<const char*>(data.data()),data.size())),"fixture write");
}

static void exercise(const fs::path& root) {
    for (unsigned a=0;a<3;++a) for (unsigned b=0;b<3;++b) if (a!=b) {
        vec3 r(.1f);
        r[a]=.7f; r[b]=.4f;
        unsigned cell=cageCell(vec3(-72,0,-72)+r*vec3(24,21,24));
        require(cell/2==a && canopySecond(cell,a)==b,"cage axis permutation");
    }
    require(cageCell(vec3(-72,0,-72))==0 && cageCell(vec3(72,126,72))==1290,"cage edges");
    Level fixture;
    for (int i=0;i<3;++i) {
        auto& m=fixture.meshes[i];
        for (vec2 uv:{vec2(0,0),vec2(1,0),vec2(1,1),vec2(0,1)})
            m.vertices.push_back({{uv.x,20+uv.y,float(i)},{0,0,-1},uv});
        m.indices={0,1,3,1,2,3};
    }
    std::array<std::string,3> names={"a.tga","b.tga","c.tga"};
    for (auto& name:names) write(root/name,tga({2,2,std::vector<Pixel>(4,{55,122,44,255})}));
    auto file=root/"tree.glb";
    auto glb=encode(fixture,names);
    write(file,glb);
    auto cook=[&](auto name){cookProvider(root/name,root,{{0,file}});};
    Model model;
    auto& blade=model.crown;
    blade.vertices={{{0,10,0},{0,0,1},{.25f,0}}, {{1,11,0},{0,0,1},{.5f,.5f}},
                    {{0,12,0},{0,0,1},{.25f,1}}, {{-1,11,0},{0,0,1},{0,.5f}}};
    blade.indices={0,1,2,0,2,3};
    model.diffuse={256,256,std::vector<Pixel>(256*256,{80,80,50,255})};
    model.wood[0]=fixture.meshes[0];
    model.wood[1]=fixture.meshes[2];
    auto& pine=species[pinnedSpecies];
    auto crown=fitCrown(model,pine);
    require(2*glm::length(crown.blades.front().halfLength)<3,"oversized isolated needle");
    require(crown.pictures[1]>crown.pictures[0] && crown.pictures[2]>50,"cool green scan");
    for (unsigned l=0;l<4;++l) {
        auto level=reduce(model,crown,pine,l);
        auto& v=level.meshes[1].vertices;
        require(v.size()==4 && v[1].p.z<0 && v[0].p.z==0,"blade lost its crease");
        const auto pixel=crown.sheet.sample(v[1].uv);
        require(pixel[3]==255 && pixel[1]>pixel[0],"transparent or neutral pine sheet");
        if (l<2) require(glm::length(v[2].p-v[0].p)>11*glm::length(v[1].p-v[3].p),"broad needle");
        require((level.leaves[0].tag>>24)==100,"unexpected kite area");
    }
    for (const auto& tree:species) if (tree.appearance=="pine3" || tree.appearance=="fir_b") {
        auto scaled=model;
        for (auto& wood:scaled.wood) wood=blade;
        fitStand(scaled,tree);
        float top=scaled.crown.vertices[2].p.y;
        require(std::abs(top-(tree.appearance=="pine3" ? 112.f : 88.f))<.01f,"leader height");
        require(scaled.crown.vertices[0].p.y/top<10.f/12,"high bough");
        for (auto& wood:scaled.wood)
            require(wood.vertices[1].p==scaled.crown.vertices[1].p,"detached shoot");
    }
    // A capped near stream must still cover the full sorted sequence.
    crown.blades.resize(4,crown.blades.front());
    for (unsigned i=0;i<4;++i) crown.blades[i].centre.x=float(i);
    crown.nearCount=2;
    auto sample=reduce(model,crown,pine,0);
    require(sample.fit.count==2 && glm::unpackHalf2x16(sample.leaves.back().axes[0]).x==3,"near stratification");
    model.diffuse.pixels.back()[3]=0;
    bool rejected=false;
    try { fitCrown(model,pine); } catch (const std::runtime_error&) { rejected=true; }
    require(rejected,"transparent spray accepted");
    cook("first");
    cook("second");
    checkProvider(root/"first");
    for (auto& e:fs::recursive_directory_iterator(root/"first")) if (e.is_regular_file()) {
        auto copy=root/"second"/e.path().lexically_relative(root/"first");
        require(read(e.path(),64u<<20)==read(copy,64u<<20),"non-deterministic output");
    }
    auto reject=[&](const Bytes& data) {
        write(file,data);
        try { cook("bad"); }
        catch (const std::exception&) {
            require(!fs::exists(root/"bad") && !fs::exists(root/"bad.partial"),"published partial cook");
            return;
        }
        throw std::runtime_error("malformed model accepted");
    };
    glb.pop_back();
    reject(glb);
    fixture.meshes[1].indices[0]=4;
    reject(encode(fixture,names));
    fixture.meshes[1].indices[0]=0;
    fixture.meshes[0].vertices[0].p.x=std::numeric_limits<float>::infinity();
    reject(encode(fixture,names));
    fixture.meshes[0].vertices[0].p.x=0;
    names[1]="../escape.tga";
    reject(encode(fixture,names));
    for (auto& v:fixture.meshes[1].vertices) v.uv=vec2(0);
    names[1]="b.tga";
    reject(encode(fixture,names));
}

int main(int argc,char** argv) try {
    if (argc>=2) checkProvider(argv[1],argc==3 ? argv[2] : nullptr);
    else {
        auto tmp=fs::temp_directory_path()/("canopy-test-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        require(fs::create_directory(tmp),"fixture directory");
        try { exercise(tmp); }
        catch (...) { fs::remove_all(tmp); throw; }
        fs::remove_all(tmp);
    }
    return 0;
} catch (const std::exception& e) {
    std::cerr<<e.what()<<'\n';
    return 1;
}
