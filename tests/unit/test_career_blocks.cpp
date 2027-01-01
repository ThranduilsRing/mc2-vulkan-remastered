// Trigger: code/career_state.h (Block, setBytes), code/career_archive.h (v4 blocks). Through the REAL FitIniFile, as test_career.cpp does.
#include "doctest.h"
#include "career_archive.h"
#include "inifile.h"
#include <cstdio>
#include <fstream>
#include <iterator>
#include <string>

using namespace mc2::career;

namespace {
struct Scratch {
    std::string path;
    explicit Scratch(const char* name) : path(std::string("career_blocks_") + name + ".fit") { std::remove(path.c_str()); }
    ~Scratch() { std::remove(path.c_str()); }
    std::string bytes() const { std::ifstream in(path, std::ios::binary); return {std::istreambuf_iterator<char>(in), {}}; }
};
template<class Tail> std::string build(const char* name, Tail tail) {
    Scratch s(name);
    {
        FitIniFile f; REQUIRE(f.create(s.path.c_str()) == NO_ERR);
        f.writeBlock("General"); f.writeIdLong("PilotCount", 3);
        tail(f); f.close();
    }
    return s.bytes();
}
template<class Fn> void withFile(const char* name, const std::string& bytes, Fn fn) {
    Scratch s(name);
    { std::ofstream out(s.path, std::ios::binary); out.write(bytes.data(), static_cast<std::streamsize>(bytes.size())); }
    FitIniFile f; REQUIRE(f.open(s.path.c_str()) == NO_ERR);
    fn(f); f.close();
}
std::string saved(const char* name, const State& s, Save expect = Save::wrote) {
    return build(name, [&](FitIniFile& f) { CHECK(save(f, s, "") == expect); });
}
State company() { State s; REQUIRE(s.start("Blocks Co", 5000)); return s; }
std::vector<unsigned char> sample(std::size_t n) {
    std::vector<unsigned char> v(n);
    for (std::size_t i = 0; i < n; ++i) v[i] = static_cast<unsigned char>(i * 37 + i / 251);
    return v;
}
std::string replaceOnce(std::string text, const std::string& from, const std::string& to) {
    const auto at = text.find(from); REQUIRE(at != std::string::npos);
    return text.replace(at, from.size(), to);
}
// The [Career] body as it sits in the file, from the line after its header to the next section.
std::size_t bodySize(const std::string& bytes, const char* next) {
    const auto head = bytes.find("[Career]\r\n"); REQUIRE(head != std::string::npos);
    const auto to = bytes.find(next, head); REQUIRE(to != std::string::npos);
    return to - head - 10;
}
// An active company whose [Career] body is exactly `target` bytes, made of valid blocks and one row of 'p's that takes up the difference.
State sized(std::size_t target, std::string* pad) {
    State s = company();
    const auto gap = [&] { Measure m; REQUIRE(emit(m, s)); return static_cast<long>(target) - static_cast<long>(m.bytes); };
    for (int n = 0; gap() > 1100; ++n) {
        if (n % 400 == 0) s.blocks.push_back({std::format("b{:02}", n / 400), 1, {}});
        s.blocks.back().rows.push_back({std::format("k{}", n % 400), std::string(500, 'x')});
    }
    for (int n = 400; gap() > 520; ++n) s.blocks.back().rows.push_back({std::format("k{}", n), std::string(100, 'x')});
    s.blocks.back().rows.push_back({"pad", "p"});
    *pad = std::string(static_cast<std::size_t>(1 + gap()), 'p');
    s.blocks.back().rows.back().second = *pad;
    return s;
}
}

TEST_CASE("Career blocks: a block nobody knows is written back unchanged") {
    State s = company();
    REQUIRE(set(*blockFor(s, "zeta_unknown"), "a", "one"));
    REQUIRE(set(*blockFor(s, "zeta_unknown"), "empty", ""));
    Block* known = blockFor(s, "alpha");
    known->version = 3;
    REQUIRE(set(*known, "n", 42L));
    REQUIRE(s.blocks.front().name == "alpha");   // kept sorted
    const auto first = saved("rt1", s);
    State back;
    withFile("rt1r", first, [&](FitIniFile& f) { REQUIRE(read(f, back) == Read::ok); });
    CHECK(number(*findBlock(back, "alpha"), "n", -1) == 42);
    CHECK(findBlock(back, "alpha")->version == 3);
    CHECK(text(*findBlock(back, "zeta_unknown"), "a", "") == "one");
    CHECK(saved("rt2", back) == first);
}

TEST_CASE("Career blocks: a long value comes back whole, and a damaged one not at all") {
    State s = company();
    Block& b = *blockFor(s, "start");
    const auto data = sample(3000);
    REQUIRE(setBytes(b, "rec", data));
    REQUIRE(valid(s));
    State back;
    withFile("lv", saved("lv1", s), [&](FitIniFile& f) { REQUIRE(read(f, back) == Read::ok); });
    CHECK(bytes(*findBlock(back, "start"), "rec") == data);

    const auto damaged = [&](auto change) { Block c = b; change(c); return bytes(c, "rec"); };
    CHECK_FALSE(damaged([](Block& c) { std::erase_if(c.rows, [](const auto& r) { return r.first == "rec3"; }); }));
    CHECK_FALSE(damaged([](Block& c) { c.rows.push_back({"rec3", c.rows.back().second}); }));
    CHECK_FALSE(damaged([](Block& c) { for (auto& r : c.rows) if (r.first == "rec2") r.second[5] = 'g'; }));
    CHECK_FALSE(damaged([](Block& c) { for (auto& r : c.rows) if (r.first == "recLen") r.second = "2999"; }));

    REQUIRE(setBytes(b, "rec", sample(10)));    // a shorter value leaves no row of the old one
    CHECK(bytes(b, "rec") == sample(10));
    CHECK(b.rows.size() == 3);
    std::vector<unsigned char> none;
    REQUIRE(setBytes(b, "rec", none));
    CHECK(bytes(b, "rec") == none);
}

TEST_CASE("Career blocks: a state past a bound is invalid and nothing is written") {
    const auto refused = [](const char* name, auto change) {
        State s = company(); change(s);
        CHECK_FALSE(valid(s));
        CHECK(saved(name, s, Save::invalid).find("[Career]") == std::string::npos);
    };
    refused("b33", [](State& s) { for (int i = 0; i < 33; ++i) s.blocks.push_back({std::format("b{:02}", i), 1, {}}); });
    refused("r513", [](State& s) {
        s.blocks.push_back({"big", 1, {}});
        for (int i = 0; i < 513; ++i) s.blocks[0].rows.push_back({std::format("k{}", i), "v"});
    });
    refused("space", [](State& s) { s.blocks.push_back({"a", 1, {{"bad key", "v"}}}); });
    refused("twin", [](State& s) { s.blocks.push_back({"a", 1, {}}); s.blocks.push_back({"a", 1, {}}); });
    refused("order", [](State& s) { s.blocks.push_back({"b", 1, {}}); s.blocks.push_back({"a", 1, {}}); });
    refused("dupkey", [](State& s) { s.blocks.push_back({"a", 1, {{"k", "1"}, {"k", "2"}}}); });
    State big = company();   // every bound kept, but past what an older build can keep raw: refused at write
    for (int i = 0; i < 5; ++i) {
        big.blocks.push_back({std::format("b{}", i), 1, {}});
        for (int j = 0; j < 512; ++j) big.blocks[i].rows.push_back({std::format("key{}", j), std::string(500, 'x')});
    }
    CHECK(valid(big));
    CHECK(saved("bigraw", big, Save::io_error).find("[Career]") == std::string::npos);
}

TEST_CASE("Career blocks: a v4 file that holds fewer blocks than it counts is refused whole") {
    State s = company();
    REQUIRE(set(*blockFor(s, "one"), "k", "v"));
    auto bytes = saved("cnt", s);
    const auto at = bytes.find("l BlockCount = 1"); REQUIRE(at != std::string::npos);
    bytes[at + 15] = '2';
    State state; state.company = "untouched";
    withFile("cntr", bytes, [&](FitIniFile& f) { CHECK(read(f, state) == Read::bad); });
    CHECK(state.company == "untouched");
    CHECK(state.blocks.empty());
}

TEST_CASE("Career blocks: a company without blocks writes the v3 bytes it always did") {
    const std::string body = build("v3", [&](FitIniFile& f) { REQUIRE(save(f, company(), "") == Save::wrote); });
    const std::string frozen =
        "l Version = 3\r\nl Phase = 1\r\nst Company = \"Blocks Co\"\r\nst Location = \"ember_quay\"\r\nl Funds = 5000\r\n"
        "l Reputation = 0\r\nl Day = 0\r\nl Seed = 1\r\nl NextId = 1\r\nl HasContract = 0\r\nl Won = 0\r\nl Fees = 0\r\n"
        "l PilotCount = 0\r\nl MechCount = 0\r\nl Order = 0\r\nl CompletedCount = 0\r\nst CareerFile = \"\"\r\n";
    const auto head = body.find("[Career]\r\n"); REQUIRE(head != std::string::npos);
    const auto from = head + 10;
    CHECK(body.compare(from, frozen.size(), frozen) == 0);
    CHECK(body.find_first_not_of("\r\n", from + frozen.size()) == body.find("FITend", from));
}

TEST_CASE("Career blocks: quoted values stay data across FIT scan boundaries") {
    Block probe;
    for (const char* bad : {"x[note", "[Other]", "l Block1Rows = 0", "a=b"}) CHECK_FALSE(set(probe, "k", bad));
    State s = company();
    s.blocks.push_back({"a", 1, {{"k", "x[note"}}});
    CHECK_FALSE(valid(s));

    // Values of every length around the scan chunk and the row limit, in two blocks so a later block's fields follow them.
    for (std::size_t n : {0, 1, 100, 239, 240, 241, 250, 253, 254, 255, 256, 270, 479, 480, 481, 510}) {
        State t = company();
        REQUIRE(set(*blockFor(t, "a"), "k", std::string(n, 'v')));
        REQUIRE(set(*blockFor(t, "b"), "k", "later"));
        CAPTURE(n);
        const auto first = saved("scan1", t);
        State back;
        withFile("scanr", first, [&](FitIniFile& f) { REQUIRE(read(f, back) == Read::ok); });
        CHECK(text(*findBlock(back, "a"), "k", "?") == std::string(n, 'v'));
        CHECK(text(*findBlock(back, "b"), "k", "?") == "later");
        CHECK(saved("scan2", back) == first);
    }
}

TEST_CASE("Career blocks: malformed tables are refused and preserved raw") {
    State s = company();
    Block& a = *blockFor(s, "a");
    REQUIRE(set(a, "p", "one")); REQUIRE(set(a, "q", "two"));
    REQUIRE(set(*blockFor(s, "b"), "r", "three"));
    const auto good = saved("mal", s);
    const std::vector<std::pair<const char*, std::string>> damaged{
        {"duplicate value", replaceOnce(good, "st Block0V0 = \"one\"\r\n", "st Block0V0 = \"one\"\r\nst Block0V0 = \"two\"\r\n")},
        {"duplicate count", replaceOnce(good, "l BlockCount = 2\r\n", "l BlockCount = 2\r\nl BlockCount = 1\r\n")},
        {"case variant", replaceOnce(good, "st Block1V0 = \"three\"\r\n", "st Block1V0 = \"three\"\r\nst BLOCK1v0 = \"zz\"\r\n")},
        {"partly numeric count", replaceOnce(good, "l BlockCount = 2", "l BlockCount = 2x")},
        {"underdeclared rows", replaceOnce(good, "l Block0Rows = 2", "l Block0Rows = 1")},
        {"underdeclared blocks", replaceOnce(good, "l BlockCount = 2", "l BlockCount = 1")},
        {"field after the end", replaceOnce(good, "l Block1Rows = 1\r\n", "") + "l Block1Rows = 1\r\n"},
        {"inactive company", replaceOnce(good, "l Phase = 1", "l Phase = 0")},
    };
    for (const auto& [why, bytes] : damaged) {
        CAPTURE(why);
        State state; state.company = "untouched";
        std::optional<std::string> raw;
        withFile("malr", bytes, [&](FitIniFile& f) {
            CHECK(read(f, state) == Read::bad);
            raw = captureRaw(f);
        });
        CHECK(state.company == "untouched");
        REQUIRE(raw);
        CHECK(raw->find("Block") != std::string::npos);
        build("malw", [&](FitIniFile& f) { CHECK(save(f, State{}, *raw) == Save::kept_raw); });
    }
}

TEST_CASE("Career blocks: the raw body limit is shared by read and write") {
    for (const std::size_t target : {maxRawBytes, maxRawBytes - 11, maxRawBytes - 1}) {
        CAPTURE(target);
        std::string pad;
        const State s = sized(target, &pad);
        REQUIRE(valid(s));
        const auto bytes = build("lim", [&](FitIniFile& f) {
            REQUIRE(save(f, s, "") == Save::wrote);
            f.writeBlock("After"); f.writeIdLong("X", 1);   // the limit holds with another section behind the block
        });
        REQUIRE(bodySize(bytes, "[After]") == target);
        State back;
        withFile("limr", bytes, [&](FitIniFile& f) {
            REQUIRE(read(f, back) == Read::ok);
            const auto raw = captureRaw(f);
            REQUIRE(raw);
            CHECK(raw->size() == target);
        });
        if (target == maxRawBytes) {
            // One byte more, every field still valid: the reader refuses it and the writer does too.
            State over = s;
            over.blocks.back().rows.back().second += 'p';
            CHECK(valid(over));
            CHECK(saved("limw", over, Save::io_error).find("[Career]") == std::string::npos);
            State refused; refused.company = "untouched";
            withFile("limo", replaceOnce(bytes, pad, pad + "p"), [&](FitIniFile& f) { CHECK(read(f, refused) == Read::bad); });
            CHECK(refused.company == "untouched");
        }
    }
}
