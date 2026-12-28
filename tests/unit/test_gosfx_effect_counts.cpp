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
}

TEST_CASE_FIXTURE(CountsPlatform, "gosfx_counts/effect event count: good, too large, cut off")
{
    gosFX::Effect__Specification spec;
    spec.BuildDefaults();
    auto* ev = new gosFX::Event;
    ev->m_time = 0.5f;
    ev->m_flags = 0;
    ev->m_effectID = 0;
    ev->m_localToParent = glm::mat4(1.0f);
    spec.AdoptEvent(ev);
    Stuff::DynamicMemoryStream prefix(16);  // class id and name: the event count follows
    prefix << spec.GetClassID() << spec.m_name;
    const size_t off = prefix.GetBytesUsed();
    Stuff::DynamicMemoryStream out(16);
    spec.Save(&out);
    const auto good = bytesOf(out);

    struct Row { const char* what; unsigned count; size_t size; size_t events; };
    const Row rows[] = {
        {"good", 1, good.size(), 1},
        {"too large", 0x7fffffffu, good.size(), 0},
        {"cut off", 1, off + sizeof(unsigned), 0},
    };
    for (const Row& r : rows) {
        CAPTURE(r.what);
        auto bytes = good;
        std::memcpy(bytes.data() + off, &r.count, sizeof r.count);
        Stuff::MemoryStream in(bytes.data(), r.size);
        std::unique_ptr<gosFX::Effect__Specification> loaded(gosFX::Effect__Specification::Create(&in, 15));
        REQUIRE(loaded != nullptr);
        CHECK(loaded->m_events.size() == r.events);
        if (r.events == 0)
            CHECK(in.GetBytesRemaining() == 0);
    }
}

TEST_CASE_FIXTURE(CountsPlatform, "gosfx_counts/debris count: good, too large, negative")
{
    struct Row { const char* what; int count; size_t remaining; };
    const Row rows[] = {{"good empty", 0, 16}, {"too large", 5000, 0}, {"negative", -1, 0}};
    for (const Row& r : rows) {
        CAPTURE(r.what);
        Stuff::DynamicMemoryStream s(16);
        MidLevelRenderer::WriteMLRVersion(&s);
        s << r.count;
        const unsigned char tail[16] = {};
        s.WriteBytes(tail, sizeof tail);
        auto bytes = bytesOf(s);
        Stuff::MemoryStream in(bytes.data(), bytes.size());
        gosFX::DebrisCloud__Specification spec;
        spec.LoadGeometry(&in);
        CHECK(spec.debrisPieces.empty());
        CHECK(in.GetBytesRemaining() == r.remaining);
    }
}
