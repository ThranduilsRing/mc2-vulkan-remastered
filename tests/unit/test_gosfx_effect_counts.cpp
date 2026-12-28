#include "doctest.h"
#include "gosfxheaders.hpp"
#include "Gates/gate_cold.h"
#include <cstring>
#include <vector>

// gosFX spec readers refuse a count the stream cannot hold: nothing is built from it and the stream is left at its end.
namespace {
struct CountsPlatform {
    CountsPlatform()
    {
        mc2::gate::markMainEntered();
        Stuff::InitializeClasses();
        MidLevelRenderer::InitializeClasses(64 * 1024, 16 * 1024, 1024, 4096, true);
        gosFX::InitializeClasses();
    }
    ~CountsPlatform()
    {
        gosFX::TerminateClasses();
        MidLevelRenderer::TerminateClasses();
        Stuff::TerminateClasses();
    }
};

std::vector<unsigned char> bytesOf(Stuff::DynamicMemoryStream& s)
{
    const auto used = s.GetBytesUsed();
    s.Rewind();
    const auto* p = static_cast<const unsigned char*>(s.GetPointer());
    return {p, p + used};
}

// Saved effect spec with one event; the event count sits after the class id and the name.
std::vector<unsigned char> savedEffect(size_t& countOffset)
{
    gosFX::Effect__Specification spec;
    spec.BuildDefaults();
    auto* ev = new gosFX::Event;
    ev->m_time = 0.5f;
    ev->m_flags = 0;
    ev->m_effectID = 0;
    ev->m_localToParent = glm::mat4(1.0f);
    spec.AdoptEvent(ev);
    Stuff::DynamicMemoryStream prefix(16);
    prefix << spec.GetClassID() << spec.m_name;
    countOffset = prefix.GetBytesUsed();
    Stuff::DynamicMemoryStream out(16);
    spec.Save(&out);
    return bytesOf(out);
}
}

TEST_CASE_FIXTURE(CountsPlatform, "gosfx_counts/effect event count: good, too large, cut off")
{
    size_t off = 0;
    auto good = savedEffect(off);
    {
        Stuff::MemoryStream in(good.data(), good.size());
        std::unique_ptr<gosFX::Effect__Specification> spec(gosFX::Effect__Specification::Create(&in, 15));
        REQUIRE(spec != nullptr);
        CHECK(spec->m_events.size() == 1);
    }
    {
        auto big = good;
        const unsigned huge = 0x7fffffffu;
        std::memcpy(big.data() + off, &huge, sizeof huge);
        Stuff::MemoryStream in(big.data(), big.size());
        std::unique_ptr<gosFX::Effect__Specification> spec(gosFX::Effect__Specification::Create(&in, 15));
        REQUIRE(spec != nullptr);
        CHECK(spec->m_events.empty());
        CHECK(in.GetBytesRemaining() == 0);
    }
    {
        Stuff::MemoryStream in(good.data(), off + sizeof(unsigned));  // cut right after the count
        std::unique_ptr<gosFX::Effect__Specification> spec(gosFX::Effect__Specification::Create(&in, 15));
        REQUIRE(spec != nullptr);
        CHECK(spec->m_events.empty());
    }
}

TEST_CASE_FIXTURE(CountsPlatform, "gosfx_counts/debris count: good, too large, cut off")
{
    auto header = [](Stuff::DynamicMemoryStream& s, int count) {
        MidLevelRenderer::WriteMLRVersion(&s);
        s << count;
        const unsigned char tail[16] = {};
        s.WriteBytes(tail, sizeof tail);
    };
    {
        Stuff::DynamicMemoryStream s(16);
        header(s, 0);
        auto b = bytesOf(s);
        Stuff::MemoryStream in(b.data(), b.size());
        gosFX::DebrisCloud__Specification spec;
        spec.LoadGeometry(&in);
        CHECK(spec.debrisPieces.empty());
        CHECK(in.GetBytesRemaining() == 16);  // a good empty cloud reads on from where it stopped
    }
    {
        Stuff::DynamicMemoryStream s(16);
        header(s, 5000);
        auto b = bytesOf(s);
        Stuff::MemoryStream in(b.data(), b.size());
        gosFX::DebrisCloud__Specification spec;
        spec.LoadGeometry(&in);
        CHECK(spec.debrisPieces.empty());
        CHECK(in.GetBytesRemaining() == 0);
    }
    {
        Stuff::DynamicMemoryStream s(16);
        header(s, -1);
        auto b = bytesOf(s);
        Stuff::MemoryStream in(b.data(), b.size());
        gosFX::DebrisCloud__Specification spec;
        spec.LoadGeometry(&in);
        CHECK(spec.debrisPieces.empty());
        CHECK(in.GetBytesRemaining() == 0);
    }
}
