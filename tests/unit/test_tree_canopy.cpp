#include "doctest.h"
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
    CHECK(room(8191,1599,1u<<18));
    CHECK_FALSE(room(8192,1,1));
    CHECK_FALSE(room(1,1600,1));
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
        const unsigned id=canopyId(18,2*count-1,false);
        const unsigned prim=canopyPrimitive(id);
        CHECK(indices.at(3*prim+2)==4*count-1);
        CHECK(indices.at(3*prim)/4==count-1);
        CHECK(canopyNumber(id)-1==18);
        CHECK_FALSE(canopyFront(id));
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
        auto at=3*canopyPrimitive(canopyId(18,2*j,false));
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
                id=canopyId(slot,0x3ffffu,slot!=12);
            }
        }
        return id;
    };
    CHECK(canopyNumber(0)==0);
    CHECK(canopyId(8190,0x3ffffu,false)==0xffffffffu);
    CHECK(winner(false)==winner(true));
    CHECK(canopyNumber(winner(false))==13);
    CHECK_FALSE(canopyFront(winner(false)));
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
    const uint32_t id=0x80000000u | (1u<<13) | 8191;
    CHECK(out[3*((id>>13)&0x3ffffu)]==3);
    CHECK((id&8191u)-1==8190);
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
