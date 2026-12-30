#include "doctest.h"
#include "pak_zip.h"
#include "../../tools/asset_viewer/ArchiveIo.h"
#include "vfs.h"
#include "file.h"
#include "ffile.h"
#include "fastfile.h"
#include "fst_hash.h"
#include "mc2fmt.h"
#include "platform_windows.h"
#include "Gates/gate_name.h"
#include <zlib.h>
#include <filesystem>
#include <fstream>
#include <set>
#include <cstdlib>
#include <cstring>
#include <chrono>
#ifdef _WIN32
#include <process.h>
#define PAK_TEST_PID _getpid()
#else
#include <unistd.h>
#define PAK_TEST_PID getpid()
#endif
namespace fs = std::filesystem;
namespace {
using Bytes = std::vector<uint8_t>;
const fs::path fixtures = fs::path(MC2_REPO_ROOT) / "tests/fixtures/pak";
void le(Bytes& b, uint64_t v, unsigned n) { for (unsigned i=0; i<n; ++i) b.push_back(static_cast<uint8_t>(v >> (8*i))); }
uint64_t get(const Bytes& b, size_t p, unsigned n) {
    uint64_t v=0; for (unsigned i=0; i<n; ++i) v |= uint64_t(b.at(p+i)) << (8*i); return v;
}
void set(Bytes& b, size_t p, uint64_t v, unsigned n) { for (unsigned i=0; i<n; ++i) b.at(p+i)=static_cast<uint8_t>(v >> (8*i)); }
Bytes load(const fs::path& p) { std::ifstream f(p, std::ios::binary); return Bytes(std::istreambuf_iterator<char>(f), {}); }
void save(const fs::path& p, const Bytes& b) {
    if (!p.parent_path().empty()) fs::create_directories(p.parent_path());
    std::ofstream f(p, std::ios::binary); REQUIRE(f.good());
    f.write(reinterpret_cast<const char*>(b.data()), static_cast<std::streamsize>(b.size()));
}
const std::vector<std::pair<std::string,std::string>> payloads = {
    {"data/pak/store.bin", "abc"}, {"data/pak/zstd.txt", [] { std::string s; for(int i=0;i<100;++i) s += "hello Zstandard\n"; return s; }()},
    {"data/pak/128/strip.bin", "xyz"}
};
// Only changed archives are authored here: compressor output is not portable;
// unmodified sources use committed bytes matching the pak manifest.
void author(const fs::path& p, bool changed=false) {
    Bytes toc, body; le(toc, 0xCADDECAF,4); le(toc,payloads.size(),4);
    for (auto [name, raw] : payloads) {
        if (changed) raw += "changed";
        uLongf size=compressBound(static_cast<uLong>(raw.size())); Bytes compressed(size);
        REQUIRE(compress2(compressed.data(), &size, reinterpret_cast<const Bytef*>(raw.data()), static_cast<uLong>(raw.size()), Z_DEFAULT_COMPRESSION)==Z_OK);
        compressed.resize(size); le(toc,8+payloads.size()*266+body.size(),4); le(toc,size,4); le(toc,raw.size(),4); le(toc,0,4);
        toc.insert(toc.end(),name.begin(),name.end()); toc.resize(toc.size()+250-name.size(),0);
        body.insert(body.end(),compressed.begin(),compressed.end());
    }
    toc.insert(toc.end(),body.begin(),body.end()); save(p,toc);
}
struct Scratch {
    fs::path old=fs::current_path(), root=fs::temp_directory_path()/("mc2pak-unit-"+std::to_string(PAK_TEST_PID)+"-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    Scratch() {
        { std::error_code ec; fs::remove_all(root,ec); } fs::create_directories(root/"paks"); fs::current_path(root);
        maxFastFiles=16; numFastFiles=0; fastFiles=static_cast<FastFile**>(std::calloc(16,sizeof(FastFile*)));
        fs::copy_file(fixtures/"source-fst.bin","first.fst");
        fs::copy_file(fixtures/"source-fst.bin","second.fst");
        // Same size and TOC (so the pak manifest still matches) but different payload bytes, so
        // duplicate-key ordering between first.fst and second.fst is observable.
        { auto b=load("second.fst"); Bytef raw[]={'a','b','d'}; Bytef z[64]; uLongf n=sizeof z;
          REQUIRE(compress2(z,&n,raw,3,Z_DEFAULT_COMPRESSION)==Z_OK); REQUIRE(n==11);
          const size_t off=8+payloads.size()*266; for(size_t i=0;i<n;++i) b.at(off+i)=z[i]; save("second.fst",b); }
        fs::copy_file(fixtures/"stock.mc2pak","paks/stock.mc2pak");
    }
    void mount() { REQUIRE(FastFileInit("first.fst")); REQUIRE(FastFileInit("second.fst")); mc2::vfs::rebuild(); }
    ~Scratch() { FastFileFini(); fs::current_path(old); mc2::vfs::rebuild(); fs::remove_all(root); }
};
std::string read(const char* k) {
    File f; REQUIRE(f.open(k)==NO_ERR); std::string out(f.fileSize(),'\0');
    CHECK(f.read(reinterpret_cast<MemoryPtr>(out.data()),static_cast<long>(out.size()))==static_cast<long>(out.size())); return out;
}
size_t central(const Bytes& b, const std::string& name) {
    for(size_t p=0;p+46<b.size();++p) if(get(b,p,4)==0x02014b50 &&
        std::string(reinterpret_cast<const char*>(b.data()+p+46),static_cast<size_t>(get(b,p+28,2)))==name) return p;
    REQUIRE(false); return 0;
}
size_t dataOffset(const Bytes& b,size_t c) {
    auto l=static_cast<size_t>(get(b,c+42,4)); return l+30+static_cast<size_t>(get(b,l+26,2)+get(b,l+28,2));
}
}
TEST_CASE("pak/probe preserves location and packedLoose") {
    Scratch s;
    std::string error;
    mc2::vfs::PakWriter pack("paks/loose.mc2pak", {{"loose", "0000000000000000", 0, 0}});
    REQUIRE(pack.add("data/art/probe.tga", "loose", Bytes{'p'}, &error));
    REQUIRE(pack.add("data/art/shot.jpg.ktx2", "loose", Bytes{'k'}, &error));
    REQUIRE(pack.finish(&error));
    save("data/art/only-loose.tga", Bytes{'l'});
    SUBCASE("packed source") {}
    SUBCASE("loose shadows packed") { save("data/art/probe.tga", Bytes{'l'}); }
    s.mount();
    for (const char* name : {"data/art/probe.tga", "data/art/only-loose.tga",
                             "data/pak/store.bin", "data/art/missing.tga"}) {
        const auto opens = mc2::vfs::pakIo.pakOpens.load();
        auto probe = mc2::vfs::openRead(name, nullptr, true);
        CHECK(mc2::vfs::pakIo.pakOpens.load() == opens);
        auto opened = mc2::vfs::openRead(name);
        CHECK(probe.layer == opened.layer);
        CHECK(probe.owner == opened.owner);
        CHECK(probe.physicalPath == opened.physicalPath);
        CHECK(probe.packedLoose == opened.packedLoose);
        CHECK(probe.pakMember == opened.pakMember);
        CHECK((probe.fd != -1) == (opened.fd != -1));
        CHECK(probe.fst == opened.fst);
        CHECK(probe.fstMember == opened.fstMember);
        CHECK((probe.found() || probe.layer == "pak") == opened.found());
        if (probe.fd != -1) mc2::platform::CloseLooseFile(probe.fd);
        if (opened.fd != -1) mc2::platform::CloseLooseFile(opened.fd);
    }
    // A rebuilt picture is named by its member; the open needs the converter, the probe does not.
    const auto shot = mc2::vfs::openRead("data/art/shot.jpg", nullptr, true);
    CHECK(shot.layer == "pak");
    CHECK(shot.pakMember == "data/art/shot.jpg.ktx2");
    CHECK(shot.packedLoose);
}
TEST_CASE("pak/a real jpg under the name of a packed rebuilt picture still wins") {
    Scratch s;
    std::string error;
    mc2::vfs::PakWriter pack("paks/loose.mc2pak", {{"loose", "0000000000000000", 0, 0}});
    REQUIRE(pack.add("data/art/real.jpg.ktx2", "loose", Bytes{'k'}, &error));
    REQUIRE(pack.finish(&error));
    save("data/art/real.jpg", Bytes{'j'});
    s.mount();
    // The map's own jpeg (mod or loose) must be opened for real: the early answer is only for a packed rebuilt picture.
    const auto winner = mc2::vfs::lookup("data/art/real.jpg");
    REQUIRE(winner.has_value());
    CHECK(!winner->pak);
    auto probe = mc2::vfs::openRead("data/art/real.jpg", nullptr, true);
    CHECK(probe.layer == "base-loose");
    CHECK(probe.pakMember.empty());
    if (probe.fd != -1) mc2::platform::CloseLooseFile(probe.fd);
}
TEST_CASE("pak/identity authority digest and private RAM writes") {
    Scratch s; s.mount();
    for(const auto& [k,raw]:payloads) {
        auto chain=mc2::vfs::candidates(k); REQUIRE(chain.size()==3);
        CHECK(chain[0].provider==mc2::vfs::Provider::Pak);
        CHECK(chain[1].provider==mc2::vfs::Provider::Fst);
        for(size_t i=0;i<chain.size();++i) CHECK(chain[i].source.authorityRank==i);
        const auto opens=mc2::vfs::pakIo.pakOpens.load();
        CHECK(fileExists(k.c_str())==2); CHECK(mc2::vfs::pakIo.pakOpens.load()==opens);
        { File probe; REQUIRE(probe.open(k.c_str())==NO_ERR); }
        CHECK(mc2::vfs::pakIo.pakOpens.load()==opens+1);
        CHECK(read(k.c_str())==raw);
        const auto digest=mc2::vfs::contentDigest(k);
        File f; REQUIRE(f.open(k.c_str())==NO_ERR); unsigned char x='X'; CHECK(f.write(&x,1)==1); f.close();
        CHECK(read(k.c_str())==raw);
        fs::rename("paks/stock.mc2pak","paks/stock.mc2pak.off"); mc2::vfs::rebuild();
        CHECK(read(k.c_str())==raw); CHECK(mc2::vfs::contentDigest(k)==digest);
        fs::rename("paks/stock.mc2pak.off","paks/stock.mc2pak"); mc2::vfs::rebuild();
    }
    save("data/pak/store.bin",Bytes{'l','o','o','s','e'}); mc2::vfs::rebuild();
    CHECK(read("data/pak/store.bin")=="loose");
    CHECK(mc2::vfs::candidates("data/pak/128/store.bin")[0].viaStripAlias);
}
TEST_CASE("pak/provenance and earlier archive authority") {
    Scratch s;
    SUBCASE("changed source ineligible") {
        author("first.fst",true); s.mount();
        CHECK(mc2::vfs::candidates(payloads[0].first)[0].provider==mc2::vfs::Provider::Fst);
        CHECK(read(payloads[0].first.c_str())=="abcchanged");
    }
    SUBCASE("size-only source change") {
        auto bytes=load("first.fst"); bytes.push_back(0); save("first.fst",bytes); s.mount();
        CHECK(mc2::vfs::candidates(payloads[0].first)[0].provider==mc2::vfs::Provider::Fst);
        CHECK(read(payloads[0].first.c_str())==payloads[0].second);
    }
    SUBCASE("toc-only source change") {
        auto bytes=load("first.fst"); bytes[8+16+249]=1; save("first.fst",bytes); s.mount();
        CHECK(mc2::vfs::candidates(payloads[0].first)[0].provider==mc2::vfs::Provider::Fst);
        CHECK(read(payloads[0].first.c_str())==payloads[0].second);
    }
    SUBCASE("earlier archive adds key over matching later source") {
        // The packed winner came from first.fst; a newly registered earlier archive adds the key.
        author("earlier.fst",true); REQUIRE(FastFileInit("earlier.fst")); s.mount();
        auto c=mc2::vfs::candidates(payloads[0].first); REQUIRE(c.size()==4);
        CHECK(c[0].provider==mc2::vfs::Provider::Fst); CHECK(c[1].provider==mc2::vfs::Provider::Pak);
        CHECK(read(payloads[0].first.c_str())=="abcchanged");
    }
    SUBCASE("absent sources remain available") {
        mc2::vfs::rebuild(); CHECK(read(payloads[0].first.c_str())=="abc");
    }
}
TEST_CASE("pak/mod loose strip pak fst ranks") {
    Scratch s; s.mount();
    const char* active=mc2::gate::name<"MC2_ACTIVE_MOD">();
    struct Mods { const char* env; ~Mods(){ _putenv_s(env, ""); InitModSearchPaths("mods"); } } mods{active};
    const char* k="data/pak/128/strip.bin";
    save("data/pak/store.bin",Bytes{'s'});
    save("data/pak/strip.bin",Bytes{'s'});
    save(k,Bytes{'l'});
    save("mods/pakmod/data/pak/128/strip.bin",Bytes{'m'});
    save("mods/pakmod/data/pak/store.bin",Bytes{'m'});
    _putenv_s(active,"pakmod"); InitModSearchPaths("mods"); mc2::vfs::rebuild();
    auto c=mc2::vfs::candidates(payloads[0].first); REQUIRE(c.size()==5);
    CHECK(c[0].provider==mc2::vfs::Provider::Mod); CHECK(c[1].provider==mc2::vfs::Provider::Loose);
    CHECK(c[2].provider==mc2::vfs::Provider::Pak); CHECK(c[3].provider==mc2::vfs::Provider::Fst);
    for(size_t i=0;i<c.size();++i) CHECK(c[i].source.authorityRank==i);
    auto alias=mc2::vfs::candidates(k); REQUIRE(alias.size()==6);
    CHECK(alias[0].provider==mc2::vfs::Provider::Mod); CHECK(alias[1].provider==mc2::vfs::Provider::Loose);
    CHECK(alias[2].viaStripAlias); CHECK(alias[3].provider==mc2::vfs::Provider::Pak);
    CHECK(alias[4].provider==mc2::vfs::Provider::Fst); CHECK(read(k)=="m");
    for(size_t i=0;i<alias.size();++i) CHECK(alias[i].source.authorityRank==i);
}
TEST_CASE("pak/shared release sound follows active mod and hashes its bytes") {
    Scratch s;
    const char* active = mc2::gate::name<"MC2_ACTIVE_MOD">();
    struct ClearMod { const char* name; ~ClearMod() { _putenv_s(name, ""); InitModSearchPaths("mods"); } } clear{active};
    fs::create_directories("mods/soundmod/data");
    mc2::vfs::PakWriter sound("paks/sound.mc2pak", {{"sound", "0000000000000000", 0, 0}});
    std::string error;
    constexpr const char* key = "data/sound/voice.wav";
    REQUIRE(sound.add("loose/data/sound/voice.wav", "sound", Bytes{'b'}, &error));
    REQUIRE(sound.add("mods/soundmod/data/sound/voice.wav", "sound", Bytes{'m'}, &error));
    REQUIRE(sound.add("mods/soundmod/data/sound/alias.wav", "sound", Bytes{'m'}, &error));
    REQUIRE(sound.finish(&error));

    mc2::vfs::rebuild();
    CHECK(read(key) == "b");
    const auto base = mc2::vfs::contentDigest(key);
    REQUIRE(base != 0);
    _putenv_s(active, "soundmod");
    InitModSearchPaths("mods");
    mc2::vfs::rebuild();
    CHECK(read(key) == "m");
    CHECK(read("data/sound/alias.wav") == "m");
    const auto overrideDigest = mc2::vfs::contentDigest(key);
    CHECK(overrideDigest != 0);
    CHECK(overrideDigest != base);
}

TEST_CASE("pak/shared release campaign ranks above selected add-ons") {
    Scratch s;
    const char* active = mc2::gate::name<"MC2_ACTIVE_MOD">();
    const char* deps = mc2::gate::name<"MC2_MOD_DEPS">();
    struct ClearMods {
        const char* active;
        const char* deps;
        ~ClearMods() { _putenv_s(active, ""); _putenv_s(deps, ""); InitModSearchPaths("mods"); }
    } clear{active, deps};
    constexpr const char* key = "data/art/shared.tga";
    save("data/art/shared.tga", Bytes{'b'});
    save("mods/addon/data/art/shared.tga", Bytes{'a'});
    fs::create_directories("mods/campaign/data");
    save("mods/campaign/.release-shared", Bytes{'s','h','a','r','e','d','-','1','\n'});
    std::string error;
    const std::vector<mc2::vfs::PakZip::Source> sources{{"shared", "0000000000000000", 0, 0}};
    mc2::vfs::PakWriter first("paks/shared-1.mc2pak", sources);
    REQUIRE(first.add("data/art/other.tga", "shared", Bytes{'o'}, &error));
    REQUIRE(first.finish(&error));
    mc2::vfs::PakWriter second("paks/shared-1-2.mc2pak", sources);
    REQUIRE(second.add(key, "shared", Bytes{'b'}, &error));
    REQUIRE(second.finish(&error));

    _putenv_s(deps, "addon");
    InitModSearchPaths("mods");
    mc2::vfs::rebuild();
    REQUIRE(read(key) == "a");
    _putenv_s(active, "campaign");
    InitModSearchPaths("mods");
    mc2::vfs::rebuild();
    CHECK(read(key) == "b");
    CHECK(read("data/art/other.tga") == "o");
    save("mods/campaign/.release-packs", {});
    mc2::vfs::rebuild();
    CHECK(read(key) == "a");
    const std::string declared = "paks/shared-1-2.mc2pak\n";
    save("mods/campaign/.release-packs", Bytes(declared.begin(), declared.end()));
    mc2::vfs::rebuild();
    CHECK(read(key) == "b");
    CHECK(mc2::vfs::candidates("data/art/other.tga").empty());
}

TEST_CASE("pak/stock compatibility filters hoisted object tables, sound, and terrain textures") {
    Scratch s;
    const auto* active = mc2::gate::name<"MC2_ACTIVE_MOD">();
    const auto* deps = mc2::gate::name<"MC2_MOD_DEPS">();
    struct Clear {
        const char* active;
        const char* deps;
        ~Clear() { _putenv_s(active, ""); _putenv_s(deps, ""); InitModSearchPaths("mods"); }
    } clear{active, deps};
    fs::create_directories("mods/mc2x-compat/data/tgl");
    const std::string skin = "shared_skin.tga";
    Bytes shape{0xaf, 0xec, 0xfd, 0xba, 1, 0, 0, 0, 1, 0, 0, 0};
    shape.insert(shape.end(), skin.begin(), skin.end());
    shape.resize(12 + 268);
    save("mods/mc2x-compat/data/tgl/atlasleftarm.tgl", shape);
    fs::create_directories("mods/campaign/data");
    const std::string list = "paks/shared-1.mc2pak\npaks/sound.mc2pak\n";
    save("mods/mc2x-compat/.release-packs", Bytes(list.begin(), list.end()));
    const std::vector<mc2::vfs::PakZip::Source> sources{{"mod", "0000000000000000", 0, 0}};
    std::string error;
    const char* table = "data/objects/object2.pak";
    const char* voice = "data/sound/voice.wav";
    const char* texture = "data/tgl/128/shared_skin.tga";
    const char* terrain = "data/textures/128/shared_terrain.tga";
    mc2::vfs::PakWriter shared("paks/shared-1.mc2pak", sources);
    REQUIRE(shared.add(table, "mod", Bytes{'x'}, &error));
    REQUIRE(shared.add(texture, "mod", Bytes{'t'}, &error));
    REQUIRE(shared.add(terrain, "mod", Bytes{'g'}, &error));
    REQUIRE(shared.finish(&error));
    mc2::vfs::PakWriter sound("paks/sound.mc2pak", sources);
    REQUIRE(sound.add("mods/mc2x-compat/data/sound/voice.wav", "mod", Bytes{'x'}, &error));
    REQUIRE(sound.finish(&error));
    _putenv_s(deps, "mc2x-compat");
    InitModSearchPaths("mods");
    mc2::vfs::rebuild();
    CHECK(mc2::vfs::candidates(table).empty());
    CHECK(mc2::vfs::candidates(voice).empty());
    CHECK(mc2::vfs::candidates(terrain).empty());
    CHECK(read(texture) == "t");
    _putenv_s(active, "campaign");
    InitModSearchPaths("mods");
    mc2::vfs::rebuild();
    CHECK(read(table) == "x");
    CHECK(read(voice) == "x");
    CHECK(read(terrain) == "g");
}

TEST_CASE("pak/corruption structural bounds and unsupported fallback") {
    Scratch s; auto bytes=load("paks/stock.mc2pak"); const auto k=payloads[0].first;
    const auto c=central(bytes,k), l=static_cast<size_t>(get(bytes,c+42,4)); bool reject=false, zstd=false;
    SUBCASE("CRC entry eviction") { bytes[dataOffset(bytes,c)]^=1; }
    SUBCASE("lazy local header signature (mount stays valid, entry evicted on first read)") { bytes[l]^=1; }
    SUBCASE("lazy local header name") { bytes[l+30]^=1; }
    SUBCASE("central directory signature") { bytes[c]^=1; reject=true; }
    SUBCASE("truncated EOCD") { bytes.resize(bytes.size()-10); reject=true; }
    SUBCASE("oversized allocation claim") { set(bytes,c+24,(1ull<<30)+1,4); set(bytes,l+22,(1ull<<30)+1,4); reject=true; }
    SUBCASE("offset overflow") { set(bytes,c+42,UINT32_MAX-1,4); reject=true; }
    SUBCASE("encrypted") { set(bytes,c+8,1,2); set(bytes,l+6,1,2); reject=true; }
    SUBCASE("descriptor") { set(bytes,c+8,8,2); set(bytes,l+6,8,2); reject=true; }
    SUBCASE("unsupported method") { set(bytes,c+10,14,2); set(bytes,l+8,14,2); }
    SUBCASE("zstd frame size differs") {
        zstd=true;
        auto z=central(bytes,payloads[1].first); auto zl=static_cast<size_t>(get(bytes,z+42,4));
        set(bytes,z+24,payloads[1].second.size()+1,4); set(bytes,zl+22,payloads[1].second.size()+1,4);
    }
    save("paks/stock.mc2pak",bytes); s.mount();
    if(!reject) REQUIRE(mc2::vfs::candidates(payloads[2].first)[0].provider==mc2::vfs::Provider::Pak);
    for(const auto& [name,raw]:payloads) { CHECK(read(name.c_str())==raw); CHECK(read(name.c_str())==raw); }
    if(reject) {
        CHECK(!mc2::vfs::PakZip("paks/stock.mc2pak").valid());  // the [PAK_REJECT] outcome
        for(const auto& e:mc2::vfs::candidates(k)) CHECK(e.provider!=mc2::vfs::Provider::Pak);
    }
    else {
        const auto& damaged=zstd ? payloads[1] : payloads[0];
        for(const auto& e:mc2::vfs::candidates(damaged.first)) CHECK(e.provider!=mc2::vfs::Provider::Pak);
        CHECK(mc2::vfs::candidates(payloads[2].first)[0].provider==mc2::vfs::Provider::Pak);
        CHECK(read(damaged.first.c_str())==damaged.second);
    }
}
TEST_CASE("pak/Store Deflate Zstandard odd offsets and ZIP64 records") {
    Scratch s;
    for(const char* name:{"stock.mc2pak","deflate.mc2pak","local64.mc2pak","zip64.mc2pak"}) {
        mc2::vfs::PakZip zip((fixtures/name).string()); REQUIRE(zip.valid());
        for(const auto& [k,raw]:payloads) {
            auto e=zip.find(k); REQUIRE(e); auto b=zip.read(*e); REQUIRE(b);
            CHECK(std::string(b->begin(),b->end())==raw);
        }
    }
}
TEST_CASE("pak/stock_identity") {
    const char* install=std::getenv("PAK_IDENTITY_INSTALL");
    if(!install) return;
    REQUIRE(fs::is_directory(install));
    const auto old=fs::current_path();
    struct Restore { fs::path old; ~Restore(){ FastFileFini(); fs::current_path(old); mc2::vfs::rebuild(); } } restore{old};
    fs::current_path(install);
    mc2::vfs::PakZip zip("paks/stock.mc2pak"); REQUIRE(zip.valid());
    maxFastFiles=16; numFastFiles=0; fastFiles=static_cast<FastFile**>(std::calloc(16,sizeof(FastFile*)));
    const char* names[]={"mission","tgl","art","textures","misc","camera","effect","insignia"};
    for(auto n:names) {
        auto path=std::string(n)+".fst"; if(!fs::exists(path)) path="data/assets/"+path;
        REQUIRE(FastFileInit(path.c_str()));
    }
    std::set<std::string> seen; uint64_t fstBytes=0,pakBytes=0,duplicates=0,mismatches=0;
    for(long a=0;a<numFastFiles;++a) {
        auto* ff=fastFiles[a]; auto* info=ff->getFilesInfo();
        for(long i=0;i<ff->getNumFiles();++i) {
            const auto k=mc2::vfs::key(info[i].pfe->name);
            if(!seen.insert(k).second) { ++duplicates; continue; }
            auto pe=zip.find(k); REQUIRE(pe); auto packed=zip.read(*pe); REQUIRE(packed);
            auto member=ff->openFast(elfHash(k.c_str()),k.c_str()); REQUIRE(member>=0);
            Bytes raw(ff->sizeFast(member));
            CHECK(ff->readFast(member,raw.data(),static_cast<DWORD>(raw.size()))==static_cast<long>(raw.size()));
            ff->closeFast(member); fstBytes+=raw.size(); pakBytes+=packed->size();
            if(raw!=*packed) { ++mismatches; mc2::fmt::print_out("[PAK_IDENTITY_MISMATCH] key={}\n",k); }
        }
    }
    mc2::fmt::print_out("[PAK_IDENTITY] keys={} mismatches={} fst_bytes={} pak_bytes={} shadowed={}\n",seen.size(),
        static_cast<unsigned long long>(mismatches),static_cast<unsigned long long>(fstBytes),
        static_cast<unsigned long long>(pakBytes),static_cast<unsigned long long>(duplicates));
    CHECK(mismatches==0);
}

// ---- pak writer + alias table + archive extract (container plan: dedupe) ----
extern "C" unsigned ZSTD_versionNumber(void);        // the engine's decoder (basisu/zstd, 1.4.9)
extern "C" unsigned mc2z_ZSTD_versionNumber(void);   // the writer's compressor (3rdparty/zstd, 1.5.7, renamed symbols)
namespace {
Bytes patterned(size_t n, unsigned seed) { Bytes b(n); uint32_t s = seed * 2654435761u + 1; for (auto& c : b) { s = s * 1664525u + 1013904223u; c = static_cast<uint8_t>(s >> 24); } return b; }
Bytes text(size_t reps) { std::string s; for (size_t i = 0; i < reps; ++i) s += "hello Zstandard alias table\n"; return Bytes(s.begin(), s.end()); }
struct PakScratch {
    fs::path root = fs::temp_directory_path() / ("mc2pak-writer-" + std::to_string(PAK_TEST_PID) + "-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    PakScratch() { std::error_code ec; fs::remove_all(root, ec); fs::create_directories(root); }
    ~PakScratch() { std::error_code ec; fs::remove_all(root, ec); }
};
Bytes writePak(const fs::path& out, bool zip64) {
    mc2::vfs::PakWriteOptions opt; opt.forceZip64 = zip64; opt.level = 3;
    mc2::vfs::PakWriter w(out.string(), {{"loose", "0123456789abcdef", 0, 0}}, opt); std::string err;
    CHECK(w.add("a/text.txt", "loose", text(100), &err)); CHECK(w.add("a/noise.bin", "loose", patterned(4096, 1), &err));
    CHECK(w.add("a/empty.bin", "loose", {}, &err)); CHECK(w.add("a/tex.ktx2", "loose", text(99), &err));
    CHECK(w.add("b/copy-of-text.txt", "loose", text(100), &err)); CHECK(w.add("b/copy-of-empty.bin", "loose", {}, &err));
    CHECK(w.finish(&err)); return load(out);
}
}
TEST_CASE("pak/writer round trip, method choice, ZIP64, 1.5.7 frames decode with the 1.4.9 engine decoder") {
    CHECK(ZSTD_versionNumber() == 10409); CHECK(mc2z_ZSTD_versionNumber() == 10507);  // two different zstds, both linked
    PakScratch s;
    for (bool zip64 : {false, true}) {
        const auto path = s.root / (zip64 ? "z64.mc2pak" : "plain.mc2pak"); const auto bytes = writePak(path, zip64);
        bool sawLocator = false; for (size_t p = 0; p + 4 <= bytes.size(); ++p) if (get(bytes, p, 4) == 0x07064b50) sawLocator = true;
        CHECK(sawLocator == zip64);
        mc2::vfs::PakZip pak(path.string()); REQUIRE(pak.valid());
        auto read = [&](const char* k) { auto* e = pak.find(k); REQUIRE(e); auto r = pak.read(*e); REQUIRE(r.has_value()); return *r; };
        CHECK(read("a/text.txt") == text(100)); CHECK(read("a/noise.bin") == patterned(4096, 1));
        CHECK(read("a/empty.bin").empty()); CHECK(read("a/tex.ktx2") == text(99));
        CHECK(pak.find("a/text.txt")->method == 93);      // compressed by 1.5.7, decoded here by the engine's 1.4.9 reader path
        CHECK(pak.find("a/noise.bin")->method == 0);      // incompressible: Store
        CHECK(pak.find("a/tex.ktx2")->method == 0);       // .ktx2 is always Store
        CHECK(pak.find("a/empty.bin")->method == 0);
        // Aliases are in-memory rows over the target's bytes: one local header per payload, every name readable.
        CHECK(pak.find("b/copy-of-text.txt")->aliasOf == "a/text.txt"); CHECK(read("b/copy-of-text.txt") == text(100));
        CHECK(pak.find("b/copy-of-empty.bin")->aliasOf == "a/empty.bin"); CHECK(read("b/copy-of-empty.bin").empty());
        size_t locals = 0, centrals = 0;
        for (size_t p = 0; p + 4 <= bytes.size(); ++p) { locals += get(bytes, p, 4) == 0x04034b50; centrals += get(bytes, p, 4) == 0x02014b50; }
        CHECK(centrals == 6);  // mc2pak.json, text, noise, empty, ktx2(tex), mc2pak.aliases: aliases add no central record
        CHECK(locals >= centrals);
    }
    CHECK(writePak(s.root / "again.mc2pak", false) == writePak(s.root / "again2.mc2pak", false));  // deterministic
}
TEST_CASE("pak/failed packing preserves existing files and directories") {
    PakScratch s; mc2::vfs::PakWriteOptions opt; std::string err;
    const auto tree = s.root / "tree", out = s.root / "out";
    save(tree / "mc2pak.json", text(3));
    save(s.root / "out.tmp", text(7));
    save(s.root / "out.tmp.0", text(9));
    CHECK_FALSE(mc2::vfs::packDirectory(tree.string(), out.string(), opt, nullptr, &err));
    CHECK(load(s.root / "out.tmp") == text(7));
    CHECK(load(s.root / "out.tmp.0") == text(9));
    fs::rename(tree / "mc2pak.json", tree / "valid.txt");
    REQUIRE(fs::create_directory(out));
    CHECK_FALSE(mc2::vfs::packDirectory(tree.string(), out.string(), opt, nullptr, &err));
    CHECK(fs::is_directory(out));
}
TEST_CASE("pak/pack directory dedupes by content; extract refuses names that escape the output folder") {
    PakScratch s; const auto tree = s.root / "tree";
    for (auto [name, b] : std::vector<std::pair<const char*, Bytes>>{{"Data/TGL/one.tga", text(50)}, {"data/tgl/two.tga", text(50)}, {"data/tgl/three.tga", text(50)}, {"mods/x.txt", text(7)}}) save(tree / name, b);
    mc2::vfs::PakWriteOptions opt; opt.level = 3; mc2::vfs::PakWriteStats st; std::string err;
    REQUIRE(mc2::vfs::packDirectory((tree).string(), (s.root / "a.mc2pak").string(), opt, &st, &err));
    REQUIRE(mc2::vfs::packDirectory(tree.string(), (s.root / "b.mc2pak").string(), opt, nullptr, &err));
    CHECK(load(s.root / "a.mc2pak") == load(s.root / "b.mc2pak"));
    CHECK(st.total.files == 4); CHECK(st.total.aliases == 2); CHECK(st.folders.at("data/tgl").aliases == 2); CHECK(st.folders.at("mods").aliases == 0);
    CHECK(st.total.uniqueBytes == text(50).size() + text(7).size());
    auto src = ArchiveSource::open((s.root / "a.mc2pak").string(), &err); REQUIRE(src);
    std::vector<size_t> all; for (size_t i = 0; i < src->rows().size(); ++i) all.push_back(i);
    size_t written = 0, refused = 0; REQUIRE(archiveExtract(*src, all, (s.root / "out").string(), &written, &refused, &err));
    CHECK(written == 4); CHECK(load(s.root / "out/data/tgl/three.tga") == text(50)); CHECK(load(s.root / "out/mods/x.txt") == text(7));
    // zip-slip: a name with .. must be named and refused, never written outside <outdir>.
    { mc2::vfs::PakWriter w((s.root / "slip.mc2pak").string(), {{"loose", "0123456789abcdef", 0, 0}}, opt);
      REQUIRE(w.add("../evil.txt", "loose", text(3), &err)); REQUIRE(w.add("ok.txt", "loose", text(4), &err)); REQUIRE(w.finish(&err)); }
    auto slip = ArchiveSource::open((s.root / "slip.mc2pak").string(), &err); REQUIRE(slip);
    all.assign({0, 1}); REQUIRE(slip->rows().size() == 2);
    CHECK_FALSE(archiveExtract(*slip, all, (s.root / "slipout").string(), &written, &refused, &err));
    CHECK(refused == 1); CHECK(err.find("refused") != std::string::npos);
    CHECK_FALSE(fs::exists(s.root / "evil.txt")); CHECK(fs::exists(s.root / "slipout/ok.txt"));
    for (const char* bad : {"../x", "a/../../x", "/abs", "c:/x", "a\\b", "","./x"}) CHECK_FALSE(archiveEntrySafe(bad));
    CHECK(archiveEntrySafe("data/tgl/x.fit"));
}

// ---- crafted alias tables: every malformed table makes the whole pak invalid (reject), a good one loads ----
namespace {
Bytes storeZip(const std::vector<std::pair<std::string, std::string>>& files) {
    Bytes out, cd;
    for (const auto& [name, data] : files) {
        const auto crc = crc32(0, reinterpret_cast<const Bytef*>(data.data()), static_cast<uInt>(data.size())); const auto at = out.size();
        le(out, 0x04034b50, 4); le(out, 20, 2); le(out, 0, 2); le(out, 0, 2); le(out, 0, 2); le(out, 0x21, 2); le(out, crc, 4);
        le(out, data.size(), 4); le(out, data.size(), 4); le(out, name.size(), 2); le(out, 0, 2);
        out.insert(out.end(), name.begin(), name.end()); out.insert(out.end(), data.begin(), data.end());
        le(cd, 0x02014b50, 4); le(cd, 20, 2); le(cd, 20, 2); le(cd, 0, 2); le(cd, 0, 2); le(cd, 0, 2); le(cd, 0x21, 2); le(cd, crc, 4);
        le(cd, data.size(), 4); le(cd, data.size(), 4); le(cd, name.size(), 2); le(cd, 0, 2); le(cd, name == "mc2pak.json" || name == "mc2pak.aliases" ? 0 : 5, 2);
        le(cd, 0, 2); le(cd, 0, 2); le(cd, 0, 4); le(cd, at, 4); cd.insert(cd.end(), name.begin(), name.end());
        if (name != "mc2pak.json" && name != "mc2pak.aliases") cd.insert(cd.end(), {'l', 'o', 'o', 's', 'e'});
    }
    const auto start = out.size(); out.insert(out.end(), cd.begin(), cd.end());
    le(out, 0x06054b50, 4); le(out, 0, 4); le(out, files.size(), 2); le(out, files.size(), 2); le(out, cd.size(), 4); le(out, start, 4); le(out, 0, 2);
    return out;
}
bool aliasPakValid(const fs::path& p, const std::string& table) {
    save(p, storeZip({{"mc2pak.json", R"({"format":1,"sources":[{"name":"loose","size":0,"toc_hash":"0123456789abcdef","entries":2}]})"},
                      {"a.txt", "aaa"}, {"b.txt", "bbb"}, {"mc2pak.aliases", table}}));
    mc2::vfs::PakZip pak(p.string()); return pak.valid();
}
}
TEST_CASE("pak/alias table rejects malformed tables") {
    PakScratch s; const auto p = s.root / "alias.mc2pak";
    CHECK(aliasPakValid(p, "c.txt\ta.txt\tloose\n"));                      // control: a good table loads
    CHECK_FALSE(aliasPakValid(p, "c.txt\tmissing.txt\tloose\n"));           // missing target
    CHECK_FALSE(aliasPakValid(p, "c.txt\ta.txt\tloose\nd.txt\tc.txt\tloose\n"));  // alias of an alias
    CHECK_FALSE(aliasPakValid(p, "a.txt\ta.txt\tloose\n"));                 // self / collides with a real entry
    CHECK_FALSE(aliasPakValid(p, "b.txt\ta.txt\tloose\n"));                 // shadows an existing name
    CHECK_FALSE(aliasPakValid(p, "c.txt\ta.txt\tloose\r\n"));               // CRLF: source "loose\r" is unknown
    CHECK_FALSE(aliasPakValid(p, std::string("c\0x.txt\ta.txt\tloose\n", 20))); // NUL in the alias name
    CHECK_FALSE(aliasPakValid(p, "c.txt\ta.txt\tloose\nc.txt\ta.txt\tloose\n")); // duplicate alias
    CHECK_FALSE(aliasPakValid(p, "c.txt\ta.txt\n"));                        // missing field
}

TEST_CASE("pak/extras pack mounts with no setting and ranks above loose.mc2pak, below loose files") {
    Scratch s;
    std::string error;
    const std::vector<mc2::vfs::PakZip::Source> sources{{"loose", "0000000000000000", 0, 0}};
    mc2::vfs::PakWriter base("paks/loose.mc2pak", sources);
    REQUIRE(base.add("data/art/shared.tga", "loose", Bytes{'L'}, &error));
    REQUIRE(base.add("data/art/base_only.tga", "loose", Bytes{'b'}, &error));
    REQUIRE(base.finish(&error));
    mc2::vfs::PakWriter extras("paks/extras.mc2pak", sources);
    REQUIRE(extras.add("data/art/shared.tga", "loose", Bytes{'E'}, &error));
    REQUIRE(extras.add("data/tree_maker/models.json", "loose", Bytes{'T'}, &error));
    REQUIRE(extras.finish(&error));
    mc2::vfs::PakWriter more("paks/extras-2.mc2pak", sources);
    REQUIRE(more.add("data/missile_models/part2.ase", "loose", Bytes{'2'}, &error));
    REQUIRE(more.finish(&error));

    mc2::vfs::rebuild();
    CHECK(read("data/tree_maker/models.json") == "T");
    CHECK(read("data/missile_models/part2.ase") == "2");
    CHECK(read("data/art/base_only.tga") == "b");
    CHECK(read("data/art/shared.tga") == "E");
    const auto chain = mc2::vfs::candidates("data/art/shared.tga");
    REQUIRE(chain.size() == 2);
    CHECK(chain[0].provider == mc2::vfs::Provider::Loose);
    CHECK(chain[1].provider == mc2::vfs::Provider::Loose);
    save("data/art/shared.tga", Bytes{'D'});
    mc2::vfs::rebuild();
    CHECK(read("data/art/shared.tga") == "D");
    fs::remove("paks/extras.mc2pak");
    fs::remove("data/art/shared.tga");
    mc2::vfs::rebuild();
    CHECK(read("data/art/shared.tga") == "L");
}
