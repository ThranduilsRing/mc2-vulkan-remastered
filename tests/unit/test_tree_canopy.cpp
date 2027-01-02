#include "doctest.h"
#include <algorithm>
#include <vector>
#include "shaders/include/canopy_math.hglsl"
#include "RenderCore/TreeCanopy.h"
#include "RenderCore/TreeVariation.h"
#include "RenderCore/PropLodState.h"
using namespace mc2::canopy;

TEST_CASE("mc2_03 solid chains cross from packed leaves to ordinary GLBs at play zoom") {
    // 1080p near and back camera fits and two intermediate views outside overlap.
    const float depths[]={386,750,2100,2700};
    for (const auto& tree:species) if (tree.solidBudget) {
        for (int level=0;level<4;++level) {
            float m[16]{};
            m[15]=depths[level];
            const float d=propLodProjectedDistance(m,{},1500.f/540.f,2.f);
            if (level) CHECK(d>1.06f*tree.distances[level-1]);
            if (level<3) CHECK(d<tree.distances[level]);
        }
    }
}

TEST_CASE("Canopy profiles have separate scan pairs and compatible alternates") {
    std::array<bool,128> used{};
    for (const auto& tree : species) {
        for (unsigned i=tree.firstScan;i<=tree.lastScan;++i) {
            REQUIRE((i&95u)==i);
            CHECK_FALSE(used[i]);
            CHECK_FALSE(used[i+32]);
            used[i]=used[i+32]=true;
        }
        if (tree.alternate.empty()) continue;
        unsigned found=0;
        for (const auto& other : species) if (tree.alternate==other.appearance) {
            ++found;
            CHECK(other.solidBudget>0);
            for (int l=0;l<3;++l) CHECK(tree.distances[l]==other.distances[l]);
        }
        CHECK(found==1);
    }
}

TEST_CASE("Tree variation is stable per foot and leaves the pivot fixed") {
    const auto a=mc2::treeVariation({12,3,9}),b=mc2::treeVariation({12,3,9});
    const auto c=mc2::treeVariation({13,3,9});
    CHECK(a.local==b.local);
    CHECK(a.tint==b.tint);
    CHECK(mc2::treeVariation({12,50,9}).local==a.local);   // the ground height under a falling tree must not change its look
    CHECK(std::string_view(standIn("Willow2"))=="tc1_1");
    CHECK(std::string_view(standIn("oak1"))=="tc1_4");
    CHECK(std::string_view(standIn("Oak2","mc2_20"))=="fir_b");
    CHECK(standIn("oak3dead","mc2_20")==nullptr);
    setMission("data\\missions\\MC2_18.fit");   // what the campaign or a saved game may hand over
    CHECK(std::string_view(standIn("oak1",currentMission))=="pine1");
    CHECK(standIn("pine1")==nullptr);
    CHECK(standIn("tc1_4")==nullptr);
    CHECK(mc2::treeVariation({12,3,9},.5f).local[1][1]==doctest::Approx(.5f*a.local[1][1]));
    CHECK(standIn("willow3dead")==nullptr);
    CHECK(a.local!=c.local);
    CHECK(a.tint!=c.tint);
    CHECK(a.local[1][1]>=.9f);
    CHECK(a.local[1][1]<=1.1f);
    CHECK(glm::vec4(0,0,0,1)*a.local==glm::vec4(0,0,0,1));
}

TEST_CASE("Canopy cook rejects a different species, old layout and incomplete records") {
    std::vector<uint32_t> words;
    for (unsigned k = 0; k < 4; ++k) for (unsigned l = 0; l < 2; ++l) {
        const auto& fit = species[k].fits[l];
        std::vector<uint8_t> bytes(fit.count * 44);
        CHECK_FALSE(decode(bytes, k, l, words));
        CHECK_FALSE(decode(bytes, (k+1)%4, l, words));
        bytes.pop_back();
        CHECK_FALSE(decode(bytes, k, l, words));
        bytes.resize(fit.count*40);
        CHECK_FALSE(decode(bytes, k, l, words));
    }
    CHECK_FALSE(decode({}, 0, 2, words));
    CHECK_FALSE(decode({}, 4, 0, words));
}

TEST_CASE("Canopy half axes, scan, sign and cage bounds") {
    Leaf leaf{};
    leaf.tag = (100u<<24) | 8;
    leaf.axes[1] = 0x3c000000;
    leaf.axes[3] = 0x3c000000;
    CHECK(valid(leaf, species[0]));
    leaf.axes[4] = 1u<<16;
    CHECK(valid(leaf, species[0]));
    CHECK_FALSE(valid(leaf, species[1]));
    leaf.axes[4] = 1296u<<17;
    CHECK_FALSE(valid(leaf, species[0]));
    leaf.axes[4] = 0;
    leaf.axes[0] = 0x7c00;
    CHECK_FALSE(valid(leaf, species[0]));
    leaf.axes[0] = leaf.axes[3] = 0;
    CHECK_FALSE(valid(leaf, species[0]));
}

TEST_CASE("Canopy uses horizontal focal length at crown depth for either sign of scale") {
    Fit fit{1,1,2,10};
    float clip[16]{}, m[16]{};
    clip[0]=1;
    clip[15]=2*.7853981634f*1024/16;
    m[5]=1;
    CHECK(sourceCard(fit,m,clip,2048));
    clip[15]+=.001f;
    CHECK_FALSE(sourceCard(fit,m,clip,2048));
    m[5]=-1; clip[0]=-1;
    CHECK_FALSE(sourceCard(fit,m,clip,2048));
    clip[11]=1;
    CHECK(sourceCard(fit,m,clip,2048));
    clip[15]=900;
    CHECK_FALSE(sourceCard(fit,m,clip,2048));
    CHECK(room(16383,maxCommands-1,1u<<18));
    CHECK_FALSE(room(16384,1,1));
    CHECK_FALSE(room(1,maxCommands,1));
    CHECK_FALSE(room(1,1,(1u<<18)+1));
}

TEST_CASE("Canopy visibility uses the current main view and the shared packet prefix") {
    CHECK(canSplit(false,true,true));
    CHECK_FALSE(canSplit(true,true,true));
    CHECK_FALSE(canSplit(false,false,true));
    CHECK_FALSE(canSplit(false,true,false));
    CHECK(kiteIndices(0xffffffffu).empty());
    constexpr unsigned largest=(4u<<20)/44; // v2 derives the prefix from measured fits
    auto indices=kiteIndices(largest);
    REQUIRE(indices.size()==largest*6);
    CHECK(indices[3]==1);
    CHECK(indices[4]==2);
    CHECK(indices[5]==3);
    for (auto& tree : species) for (unsigned level : {0u,1u}) {
        const auto count=tree.solidBudget ? (level ? tree.solidBudget : largest) : tree.fits[level].count;
        // Last winner on the back face, after compaction to a nonzero slot.
        const unsigned id=canopyId(18,2*count-1);
        const unsigned prim=canopyPrimitive(id);
        CHECK(indices.at(3*prim+2)==4*count-1);
        CHECK(indices.at(3*prim)/4==count-1);
        CHECK(canopyNumber(id)-1==18);
    }
}

TEST_CASE("Pruned kites keep record and winner order in each group of four") {
    CHECK_FALSE(labKites(0,false,8));
    CHECK_FALSE(labKites(1,true,8));
    CHECK_FALSE(labKites(1,false,7));
    CHECK(prunedIndices(7).empty());
    REQUIRE(labKites(1,false,11500));
    const auto full=kiteIndices(11500), thin=prunedIndices(11500);
    REQUIRE(thin.size()==full.size()*3/4);
    for (unsigned j=0;j<thin.size()/6;++j) {
        auto at=3*canopyPrimitive(canopyId(18,2*j));
        auto leaf=thin[at]/4;
        REQUIRE(leaf/4==j/3);
        if (j) CHECK(leaf>thin[at-6]/4);
        CHECK(std::equal(thin.begin()+at,thin.begin()+at+6,full.begin()+6*leaf));
    }
}

TEST_CASE("Reverse Z and equal depth choose the same source after HZB compaction") {
    const unsigned compact[]{2,7,12};
    const float depth[]{.1f,.3f,.6f,.2f,.1f,.2f,.1f,.4f,.2f,.1f,.1f,.1f,.6f};
    auto winner=[&](bool direct) {
        float z=.5f;
        unsigned id=0;
        for (unsigned i=0;i<(direct?13:3);++i) {
            unsigned slot=direct?i:compact[i];
            if (depth[slot]>=z) {
                z=depth[slot];
                id=canopyId(slot,0x3ffffu);
            }
        }
        return id;
    };
    CHECK(canopyNumber(0)==0);
    CHECK(canopyId(16382,0x3ffffu)==0xffffffffu);
    CHECK(winner(false)==winner(true));
    CHECK(canopyNumber(winner(false))==13);
    CHECK(canopyPrimitive(winner(true))==0x3ffffu);
}

TEST_CASE("Cage sway keeps roots still and adjacent tetrahedra continuous") {
    CHECK(canopyAmplitude(0)==0);
    CHECK(canopyAmplitude(78.4f)==doctest::Approx(.381375f));
    CHECK(canopyAmplitude(150)==1.5f);
    // Swapping equal largest coordinates crosses a cell face. The intermediate
    // corners differ, but their contribution on that face must vanish.
    for (unsigned j=0;j<6;++j) {
        unsigned a=j/2,b=canopySecond(j,a),c=3-a-b;
        REQUIRE(a!=b);
        REQUIRE(c<3);
        auto sample=[&](unsigned mask) {
            return canopyAmplitude(63.f+((mask&2)?21.f:0.f)) *
                std::sin(1.3f+((mask&1)?.408f:0.f)+((mask&4)?.552f:0.f));
        };
        auto affine=[&](unsigned first) {
            float f=sample(0), g=sample(1u<<first), h=sample(7u-(1u<<c));
            return f+.75f*(g-f)+.75f*(h-g)+.15f*(sample(7)-h);
        };
        CHECK(affine(a)==doctest::Approx(affine(b)));
    }
}

TEST_CASE("Wood retains winding, order and primitive-to-source mapping after collapsed sides") {
    std::vector<uint8_t> vb(5*40);
    vb[40]=1; vb[80]=2; vb[120]=3;
    std::vector<uint32_t> indices{0,1,2,0,4,3,3,2,1}, out;
    CHECK(appendWood(vb,indices,out));
    CHECK(out==std::vector<uint32_t>{0,1,2,3,2,1});
    const uint32_t id=canopyId(16382,1);
    CHECK(out[3*(canopyPrimitive(id))]==3);
    CHECK(canopyNumber(id)-1==16382);
    auto hash=mc2::content::fastHash(vb);
    Packet packet{0,5,mc2::content::fastHash({reinterpret_cast<uint8_t*>(indices.data()),36},hash),false};
    CHECK(matchesPacket(packet,5,vb,indices));
    CHECK_FALSE(matchesPacket(packet,4,vb,indices));
    std::swap(indices[0],indices[1]);
    CHECK_FALSE(matchesPacket(packet,5,vb,indices));
    indices[0]=~0u;
    CHECK_FALSE(appendWood(vb,indices,out));
    CHECK_FALSE(matchesPacket(packet,5,vb,indices));
}

#include "Gates/canopy_status.h"
TEST_CASE("Restored leaves require both options and all device features") {
    CHECK(startup(false,true,true,true)==State::Off);
    CHECK(startup(true,false,true,true)==State::Off);
    CHECK(startup(true,true,false,true)==State::Unsupported);
    CHECK(startup(true,true,true,false)==State::Unsupported);
    CHECK(startup(true,true,true,true)==State::Waiting);
}

TEST_CASE("Near conifer blades open into needles and keep their covered area") {
    auto look=[](float open) {
        float area=0; int most=0;
        for (int side=0;side<2;++side) for (int i=0;i<64;++i) {
            int runs=0; bool was=false;
            for (int j=0;j<512;++j) {   // along the twig: how many separate needles does this line cross?
                const bool in=canopySpray((i+.5f)/64,(j+.5f)/512,side,open);
                area+=in; runs+=in && !was; was=in;
            }
            most=(std::max)(most,runs);
        }
        return std::pair(area*canopySprayWide(open),most);
    };
    const auto solid=look(0), full=look(1);
    CHECK(solid.second==1);
    CHECK(full.second>=6);        // the old rule drew one solid blade at any distance
    for (int k=1;k<=8;++k) {
        const float share=look(k/8.f).first/solid.first;
        CAPTURE(k); CHECK(share>.8f); CHECK(share<1.7f);
    }
}
TEST_CASE("Ferns and leaf cover do not turn into widened plates at middle distance") {
    for (uint kind : {4u,6u}) {
        CHECK(700*plantNearScale(kind)<450);    // all blades at 700 units; the strands' limit is 450
        CHECK(plantWiden(kind,1.8f)<1.4f);
        CHECK(plantWiden(kind,.5f)==.5f);       // blades that fold away still do
    }
    for (uint kind : {0u,1u,2u,3u,5u,7u}) { CHECK(plantNearScale(kind)==1); CHECK(plantWiden(kind,1.8f)==1.8f); }
}

TEST_CASE("A leaf edge gliding through a pixel changes it in two steps") {
    const float at[2]={.25f,.75f};   // the two looks from the left; the leaf covers everything left of the edge
    float last=0, biggest=0;
    for (int k=0;k<=100;++k) {
        const float share=canopyShare(at[0]<k/100.f ? 7u : 0u, at[1]<k/100.f ? 7u : 0u);
        biggest=(std::max)(biggest,share-last); last=share;
    }
    CHECK(last==1);
    CHECK(biggest<=.5f);   // one look per pixel: a jump from 0 to 1, the blinking of the crowns
}

TEST_CASE("Far trees lose leaves without a jump and without a hole") {
    for (uint count : {700u,4096u,5003u}) for (uint seed : {0u,13u,31u}) {
        std::vector<float> before(count,1.f);
        float area=float(count);
        for (int step=0;step<=500;++step) {
            const float halved=step*.01f, growth=leafGrowth(halved);
            std::vector<float> size(count,0.f);
            for (uint j=0;j<canopyDrawn(count,halved);++j) {
                const uint record=canopyRecord(j,halved,seed);
                REQUIRE(record<count);
                REQUIRE(size[record]==0);   // no leaf twice
                size[record]=canopyRecordSize(j,halved,growth);
            }
            float sum=0, jump=0;
            uint late=0;
            for (uint i=0;i<count;++i) {
                sum+=size[i]*size[i];
                if (i<(count&~31u)) jump=(std::max)(jump,std::abs(size[i]-before[i])); else late+=before[i]>0 && size[i]==0;
            }
            CHECK(jump<.05f);
            CHECK(late<32);
            CHECK(std::abs(sum-area)<.05f*count);
            CHECK(sum>.4f*count);
            before=size; area=sum;
        }
    }
}

TEST_CASE("Far wood moves less than a pixel and gets coarser only with distance") {
    Fit fit{}; fit.height=68;
    const float m[12]={1,0,0,0, 0,1,0,0, 0,0,1,0}, width=2560;
    unsigned before=0;
    for (float z=100; z<40000; z*=1.1f) {
        const float clip[16]={1.2f,0,0,0, 0,2,0,0, 0,0,0,1, 0,0,1,z};   // straight ahead, z units away
        const unsigned step=woodStep(fit,m,clip,width);
        CHECK(step>=before); CHECK(step<=woodSteps);
        if (step) CHECK(woodError(step)*.5f*width*1.2f/z<1.f);
        before=step;
    }
    CHECK(before==woodSteps);
}

TEST_CASE("Coarse wood kept in a side file comes back equal and a bad file is refused") {
    std::vector<WoodLists> kinds(2);
    kinds[0][0]={0,1,2,2,1,3};
    kinds[0][1]={0,1,2};
    kinds[1][0]={4,5,6};
    const uint64_t models[]={11,22};
    const uint64_t key=woodCacheKey(models);
    const size_t vertexCounts[]={4,7};
    const auto bytes=woodCachePack(key,kinds);
    std::vector<WoodLists> back;
    REQUIRE(woodCacheRead(bytes,key,vertexCounts,back));
    CHECK(back==kinds);
    std::vector<WoodLists> none;
    CHECK_FALSE(woodCacheRead(std::span(bytes).first(bytes.size()-1),key,vertexCounts,none));
    CHECK_FALSE(woodCacheRead(std::span(bytes).first(bytes.size()/2),key,vertexCounts,none));
    const uint64_t other[]={11,23};
    CHECK_FALSE(woodCacheRead(bytes,woodCacheKey(other),vertexCounts,none));
    const size_t fewer[]={4,6};   // an index reaches past its kind's vertices
    CHECK_FALSE(woodCacheRead(bytes,key,fewer,none));
    CHECK(none.empty());
}

TEST_CASE("The mission name is one object shared by the tree header and its own header") {
    const auto before=mc2::mission_name::currentMission;
    CHECK(&mc2::canopy::currentMission==&mc2::mission_name::currentMission);
    mc2::canopy::setMission("MC2_15.fit");
    CHECK(mc2::mission_name::currentMission=="mc2_15");
    mc2::mission_name::currentMission=before;
}

TEST_CASE("A field of near and far ferns side by side stays in the leaf pass") {
    CHECK(mc2::canopy::room(7688,2*7688/3,2));   // map 24, near the ground: 1600 commands were not enough
    CHECK_FALSE(mc2::canopy::room(7688,mc2::canopy::maxCommands,2));
}
