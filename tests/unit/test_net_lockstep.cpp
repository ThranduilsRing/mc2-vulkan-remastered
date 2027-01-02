// Trigger paths: code/net/, code/tactical_order_queue.*, code/mission_update.cpp.
#include "doctest.h"
#include "net/lockstep.h"
#include "net/offline_peer.h"
#include "net/runtime.h"
#include "net/script_view.h"
#include "sim_tick_clock.h"
#include <fstream>
#include <sstream>
using namespace mc2;
// 219: the agreed end of a match.
TEST_CASE("net match end: the end follows the last hash and agrees for every outcome") {
    for (auto outcome : {net::Outcome::Won, net::Outcome::Lost, net::Outcome::Draw}) {
        net::Lockstep host(0), client(1);
        for (const auto& packet : host.takeOutgoing()) client.receive(packet);
        for (const auto& packet : client.takeOutgoing()) host.receive(packet);
        host.beginTick(); client.beginTick();
        host.finishTick({}); client.finishTick({});
        host.finishMission(outcome); client.finishMission(outcome);
        auto tail = host.takeOutgoing();
        REQUIRE(tail.size() == 2);   // the hash of the last step, then the end
        CHECK_FALSE(host.endAgreed()); CHECK_FALSE(client.endAgreed());
        client.receive(tail[0]);
        CHECK_FALSE(client.endAgreed());
        client.receive(tail[1]);
        CHECK(client.endAgreed());
        for (const auto& packet : client.takeOutgoing()) host.receive(packet);
        CHECK(host.endAgreed());
        CHECK_FALSE(host.ready()); CHECK_FALSE(client.ready());   // no step after the end
        host.finishMission(outcome);
        CHECK(host.takeOutgoing().empty());
    }
}
TEST_CASE("net match end: a hash beyond the last step stops either arrival order") {
    for (bool early : {true, false}) {
        net::Lockstep a(0), b(1);
        for (auto& packet : a.takeOutgoing()) b.receive(packet);
        for (auto& packet : b.takeOutgoing()) a.receive(packet);
        a.beginTick(); a.finishTick({});
        b.beginTick(); b.finishTick({});
        b.beginTick(); b.finishTick({});
        if (!early) a.finishMission(net::Outcome::Draw);
        for (auto& packet : b.takeOutgoing()) a.receive(packet);
        if (early) a.finishMission(net::Outcome::Draw);
        CHECK(a.error() == "MP terminal step or outcome mismatch");
        CHECK_FALSE(a.endAgreed());
    }
}
TEST_CASE("net match end: a different outcome or last hash stops both games") {
    net::Lockstep host(0), client(1);
    for (const auto& packet : host.takeOutgoing()) client.receive(packet);
    for (const auto& packet : client.takeOutgoing()) host.receive(packet);
    host.beginTick(); client.beginTick();
    net::StateHash peerHash{};
    auto peerOutcome = net::Outcome::Won;
    SUBCASE("outcome") { peerOutcome = net::Outcome::Lost; }
    SUBCASE("hash") { peerHash[0] = 1; }
    host.finishTick({}); client.finishTick(peerHash);
    host.finishMission(net::Outcome::Won); client.finishMission(peerOutcome);
    for (const auto& packet : host.takeOutgoing()) client.receive(packet);
    for (const auto& packet : client.takeOutgoing()) host.receive(packet);
    CHECK_FALSE(host.error().empty()); CHECK_FALSE(client.error().empty());
    CHECK_FALSE(host.endAgreed()); CHECK_FALSE(client.endAgreed());
}
TEST_CASE("net match end: a game that finished the other's last step without ending stops instead of running on") {
    net::Lockstep host(0), client(1);
    for (const auto& packet : host.takeOutgoing()) client.receive(packet);
    for (const auto& packet : client.takeOutgoing()) host.receive(packet);
    host.beginTick(); client.beginTick();
    host.finishTick({}); client.finishTick({});
    client.finishMission(net::Outcome::Won);
    for (const auto& packet : client.takeOutgoing()) host.receive(packet);
    CHECK_FALSE(host.ready());
    host.seal();
    CHECK(host.error() == "MP terminal step or outcome mismatch");
}
namespace {
void deliver(net::Lockstep& from, net::Lockstep& to) {
    for (auto& packet : from.takeOutgoing()) to.receive(packet);
}
sim::OrderEnvelope command(std::uint32_t unit) {
    sim::OrderEnvelope e;
    e.issuer = sim::CommanderId{0};
    e.recipients = {{unit, 1}};
    e.payload.origin = sim::OrderOrigin::Player;
    e.payload.kind = sim::OrderKind::Stop;
    return e;
}
}
TEST_CASE("net lockstep needs both markers and previous matching hashes, delay is three") {
    net::Lockstep host(0), client(1);
    CHECK(host.queue(command(1))); CHECK(client.queue(command(2)));
    host.seal(); client.seal();
    CHECK(host.queue(command(1))); // late UI input waits for the next batch
    CHECK_FALSE(host.ready());
    deliver(host, client); deliver(client, host);
    for (sim::Tick tick = 1; tick <= 5; ++tick) {
        REQUIRE(host.ready()); REQUIRE(client.ready());
        const auto a = host.beginTick(), b = client.beginTick();
        CHECK(a == b);
        if (tick < 4) CHECK(a.empty());
        else if (tick == 4) {
            REQUIRE(a.size() == 2);
            CHECK(a[0].applyTick == 4); CHECK(a[0].sourceId == 100); CHECK(a[1].sourceId == 101);
        }
        else { REQUIRE(a.size() == 1); CHECK(a[0].applyTick == 5); CHECK(a[0].sequence == 1); }
        host.finishTick({tick, 2, 3, 4, 5});
        client.finishTick({tick, 2, 3, 4, 5});
        deliver(host, client); deliver(client, host);
        host.seal(); client.seal(); deliver(host, client); deliver(client, host);
    }
}
TEST_CASE("net lockstep delayed peer remains identical for 18000 ticks and catches first divergent tick") {
    net::Lockstep host(0), client(1);
    deliver(host, client); deliver(client, host);
    for (sim::Tick tick = 1; tick <= 18000; ++tick) {
        if (tick % 60 == 1) { REQUIRE(host.queue(command(1))); REQUIRE(client.queue(command(2))); }
        host.seal(); client.seal();
        // A transport shim holds one side's markers until after the other is serviced.
        auto delayed = client.takeOutgoing();
        deliver(host, client);
        for (auto& packet : delayed) host.receive(packet);
        REQUIRE(host.ready()); REQUIRE(client.ready());
        CHECK(host.beginTick() == client.beginTick());
        host.finishTick({tick, tick * 2, 3, 4, 5});
        deliver(host, client); // remote hash can arrive before local completion
        client.finishTick({tick, tick * 2, 3, 4, tick == 18000 ? 6u : 5u});
        deliver(client, host);
        if (tick < 18000) { REQUIRE(host.error().empty()); REQUIRE(client.error().empty()); }
    }
    REQUIRE(host.divergence()); REQUIRE(client.divergence());
    CHECK(host.divergence()->tick == 18000); CHECK(client.divergence()->tick == 18000);
    CHECK(host.divergence()->local == client.divergence()->remote);
    host.stop("MP peer disconnected"); client.stop("MP peer stalled");
    CHECK(host.error() == "MP_DESYNC tick=18000"); CHECK(client.error() == "MP_DESYNC tick=18000");
    CHECK_FALSE(host.ready()); CHECK_FALSE(client.ready());
}
TEST_CASE("net lockstep rejects forged source, duplicate batches, future markers and truncated packets") {
    net::Lockstep host(0), client(1);
    auto packets = host.takeOutgoing();
    client.receive(packets[0]); client.receive(packets[0]);
    CHECK_FALSE(client.error().empty());
    net::Lockstep reordered(1);
    reordered.receive(packets[1]); CHECK_FALSE(reordered.error().empty());
    net::Lockstep forged(1);
    auto packet = packets[0]; packet[4] = 6;
    forged.receive(packet); CHECK_FALSE(forged.error().empty());
    for (std::size_t n = 0; n < packets[0].size(); ++n) {
        net::Lockstep truncated(1);
        truncated.receive(std::span(packets[0]).first(n));
        CHECK_FALSE(truncated.error().empty());
    }
    net::Lockstep sender(0), receiver(1);
    deliver(sender, receiver); REQUIRE(sender.queue(command(1))); sender.seal();
    packet = sender.takeOutgoing().front();
    packet[24] = 101; // OrderEnvelope.sourceId, after kind/tick/count/applyTick
    receiver.receive(packet); CHECK(receiver.error() == "MP forged order source, tick or sequence");
}
// 240: mc2_14 has one authored unit; the second player got none.
TEST_CASE("net coop top-up: a network match has two units at least, solo and an empty roster add nothing") {
    CHECK(net::rosterTarget() == 0);   // the floor is not in rosterTarget(): it also switches the lance split
    for (std::uint32_t units : {0u, 1u, 2u, 8u}) {
        CHECK(net::coopTopUp(true, 0, units, units > 0) == (units == 1 ? 1u : 0u));
        CHECK(net::coopTopUp(true, 8, units, units > 0) == (units == 0 ? 0u : units < 8 ? 8 - units : 0u));
        CHECK(net::coopTopUp(false, 8, units, true) == 0);   // solo play never grows
    }
    CHECK(net::coopTopUp(true, 1, 1, true) == 1);   // --mp-roster 1 still gives the second player a unit
    CHECK(net::coopTopUp(true, 0, 1, false) == 0);  // only a vehicle: nothing to copy
    CHECK(net::coopTopUp(true, 0, 1, true, true) == 0);   // with seats the floor of two is not made up
    CHECK(net::coopTopUp(true, 4, 1, true, true) == 3);   // only on purpose
}
TEST_CASE("net lockstep partitions stock and larger rosters, additions stay with host") {
    // Stock mc2_01 (3 units) and smaller rosters keep the 05.1 rule: host unit 0, client the rest.
    CHECK(net::moverOwner(0, 1) == 0);
    CHECK(net::moverOwner(0, 2) == 0); CHECK(net::moverOwner(1, 2) == 1);
    CHECK(net::moverOwner(0, 3) == 0); CHECK(net::moverOwner(1, 3) == 1); CHECK(net::moverOwner(2, 3) == 1);
    CHECK(net::moverOwner(9, 3, false) == 0);
}
TEST_CASE("net lockstep co-op gives each player a lance: first half host, second half client (GAMEPLAY-05.3)") {
    const auto owned = [](std::uint32_t count, std::uint32_t slot) {
        std::uint32_t n = 0;
        for (std::uint32_t i = 0; i < count; ++i) n += net::moverOwner(i, count) == slot ? 1u : 0u;
        return n;
    };
    for (std::uint32_t count = 1; count <= 16; ++count) {
        CHECK(owned(count, 0) + owned(count, 1) == count);         // every initial unit has exactly one owner
        if (count >= 2) CHECK(owned(count, 1) >= 1);               // the client always commands something
        if (count >= 2) CHECK(owned(count, 1) >= owned(count, 0));   // an odd unit goes to the client
        if (count >= 4) CHECK(owned(count, 1) - owned(count, 0) <= 1u);   // halves from 4 units up
        // Contiguous: host units first (the roster follows the drop's lance order).
        for (std::uint32_t i = 1; i < count; ++i) CHECK(net::moverOwner(i, count) >= net::moverOwner(i - 1, count));
    }
    for (std::uint32_t i = 0; i < 8; ++i) CHECK(net::moverOwner(i, 8) == (i < 4 ? 0u : 1u));   // two lances: one each
    CHECK(net::moverOwner(1, 4) == 0); CHECK(net::moverOwner(2, 4) == 1);
    CHECK(net::moverOwner(1, 5) == 0); CHECK(net::moverOwner(2, 5) == 1);
    CHECK(net::moverOwner(12, 8, false) == 0);                     // reinforcements stay with the host
}
TEST_CASE("net lockstep UI during a running step enters the following delayed batch") {
    net::Lockstep host(0), client(1);
    host.seal(); client.seal(); deliver(host, client); deliver(client, host);
    REQUIRE(host.ready()); host.beginTick(); client.beginTick();
    REQUIRE(host.queue(command(1)));
    host.finishTick({}); client.finishTick({});
    deliver(host, client); deliver(client, host);
    host.seal(); client.seal(); deliver(host, client); deliver(client, host);
    for (sim::Tick tick = 2; tick <= 5; ++tick) {
        REQUIRE(host.ready()); REQUIRE(client.ready());
        auto a = host.beginTick(); CHECK(a == client.beginTick());
        if (tick < 5) CHECK(a.empty());
        else { REQUIRE(a.size() == 1); CHECK(a[0].applyTick == 5); }
        host.finishTick({}); client.finishTick({});
        deliver(host, client); deliver(client, host);
        host.seal(); client.seal(); deliver(host, client); deliver(client, host);
    }
}
TEST_CASE("net lockstep timeout or disconnect stops without releasing an unagreed tick") {
    for (const auto reason : {"MP peer disconnected", "MP peer timed out"}) {
        net::Lockstep host(0), client(1);
        deliver(host, client); deliver(client, host);
        REQUIRE(host.ready());
        host.stop(reason);
        CHECK_FALSE(host.ready()); CHECK(host.completed() == 0); CHECK(host.error() == reason);
    }
}
TEST_CASE("net lockstep negotiated delays survive loss and jitter without skipping an input") {
    for (const auto delay : {3u, 5u, 12u}) {
        net::Lockstep host(0, delay), client(1, delay);
        REQUIRE(host.queue(command(1)));
        host.seal(); client.seal();
        auto held = host.takeOutgoing();
        deliver(client, host);
        CHECK_FALSE(client.ready()); // Lost reliable data is still pending retransmission.
        CHECK(client.completed() == 0);
        for (const auto& packet : held) client.receive(packet);
        for (sim::Tick tick = 1; tick <= delay + 1; ++tick) {
            REQUIRE(host.ready()); REQUIRE(client.ready());
            const auto a = host.beginTick(); CHECK(a == client.beginTick());
            CHECK(a.size() == (tick == delay + 1 ? 1 : 0));
            host.finishTick({tick}); client.finishTick({tick});
            auto jittered = client.takeOutgoing();
            deliver(host, client);
            for (const auto& packet : jittered) host.receive(packet);
            host.seal(); client.seal(); deliver(host, client); deliver(client, host);
        }
    }
    CHECK_THROWS(net::Lockstep(0, 2)); CHECK_THROWS(net::Lockstep(1, 13));
}
namespace {
// Runs both games with every checksum of the client held back (the late link); returns the held packets, in order.
std::vector<save::Bytes> runWithLateClient(net::Lockstep& host, net::Lockstep& client, sim::Tick wanted, sim::Tick differAt) {
    std::vector<save::Bytes> held;
    deliver(host, client); deliver(client, host);
    host.seal(); client.seal(); deliver(host, client); deliver(client, host);   // batch 4: the first one past the bootstrap
    for (sim::Tick tick = 1; tick <= wanted && host.ready(); ++tick) {
        if (!client.error().empty()) break;   // it caught the difference from the host's checksum
        REQUIRE(client.ready());
        host.beginTick(); client.beginTick();
        host.finishTick({tick}); client.finishTick({tick, tick == differAt ? 1u : 0u});
        host.seal(); client.seal();
        for (auto& packet : client.takeOutgoing()) (packet[0] == 1 ? host.receive(packet) : held.push_back(packet));
        deliver(host, client);
    }
    return held;
}
}
TEST_CASE("net lockstep: a step starts while the other checksum is at most 30 back; late checksums confirm, a late difference names its step") {
    net::Lockstep host(0), client(1);
    const auto held = runWithLateClient(host, client, 100, 0);
    CHECK(host.completed() == 31);   // the 32nd would be 31 behind the last checksum from the other side
    CHECK_FALSE(host.ready());
    for (const auto& packet : held) host.receive(packet);
    CHECK(host.error().empty()); CHECK(host.ready());
    net::Lockstep late(0), partner(1);
    const auto lateHeld = runWithLateClient(late, partner, 100, 7);
    for (const auto& packet : lateHeld) late.receive(packet);
    CHECK(late.error() == "MP_DESYNC tick=7"); REQUIRE(late.divergence()); CHECK(late.divergence()->tick == 7);
}
TEST_CASE("net lockstep: a missing or doubled checksum stops, the match end waits for every step") {
    net::Lockstep host(0), client(1);
    const auto held = runWithLateClient(host, client, 5, 0);   // 5 checksums, in order
    net::Lockstep skipped(0), doubled(0);
    skipped.receive(held[1]); CHECK_FALSE(skipped.error().empty());
    doubled.receive(held[0]); CHECK(doubled.error().empty()); doubled.receive(held[0]); CHECK_FALSE(doubled.error().empty());
    net::Lockstep open(0), other(1);
    auto tail = runWithLateClient(open, other, 5, 0);
    open.finishMission(net::Outcome::Won); other.finishMission(net::Outcome::Won);
    for (auto& packet : other.takeOutgoing()) tail.push_back(packet);
    for (const auto& packet : open.takeOutgoing()) other.receive(packet);
    for (std::size_t i = 0; i < tail.size(); ++i) { CHECK_FALSE(open.endAgreed()); open.receive(tail[i]); }
    CHECK(open.endAgreed()); CHECK(other.endAgreed());
}
TEST_CASE("net lockstep ready markers cannot create wall clock credit") {
    for (const auto fps : {30, 60, 144, 240}) {
        net::Lockstep host(0), client(1);
        sim::TickClock clock;
        deliver(host, client); deliver(client, host);
        for (int frame = 0; frame < fps * 10; ++frame) {
            host.seal(); client.seal(); deliver(host, client); deliver(client, host);
            const auto due = clock.advance(1.0 / fps, 1.0);
            for (int tick = 0; tick < due; ++tick) {
                REQUIRE(host.ready()); REQUIRE(client.ready());
                CHECK(host.beginTick() == client.beginTick());
                host.finishTick({}); client.finishTick({});
                deliver(host, client); deliver(client, host);
                host.seal(); client.seal(); deliver(host, client); deliver(client, host);
            }
        }
        CHECK(host.completed() == 300); CHECK(client.completed() == 300);
    }
}
TEST_CASE("net scripted player orders use the mission submit callback including rejection") {
    unsigned called = 0;
    auto submit = [&](sim::OrderEnvelope order) { ++called; return order.recipients == command(1).recipients; };
    CHECK(net::submitScriptOrder(command(1), submit));
    CHECK_FALSE(net::submitScriptOrder(command(2), submit));
    CHECK(called == 2);
    CHECK_FALSE(net::submitScriptOrder(command(1), {}));
}
TEST_CASE("net soak3 recorded stream isolates live Permission and rejection preserves subsequent admissions") {
    struct Admission : sim::OrderAdmissionValidator {
        bool allowed = true;
        bool permitted(const sim::OrderSource&, const sim::OrderEnvelope&) const override { return allowed; }
    } admission;
    struct Apply : sim::OrderApplication {
        std::uint32_t validateCommand(const sim::OrderEnvelope&) const override { return 0; }
        std::uint32_t validateRecipient(const sim::OrderEnvelope&, sim::ObjectRef, std::uint32_t) const override { return 0; }
        sim::ApplicationOutcome applyRecipient(const sim::OrderEnvelope&, sim::ObjectRef, std::uint32_t) override { return {}; }
        sim::ApplicationOutcome applySupport(const sim::OrderEnvelope&) override { return {}; }
    } apply;
    std::ifstream file(std::filesystem::path(MC2_TEST_FIXTURE_DIR) / "mp_soak3_orders.txt");
    REQUIRE(file.good());
    std::vector<sim::OrderEnvelope> stream;
    std::string line;
    while (std::getline(file, line)) {
        std::istringstream row(line);
        std::string marker, hex; sim::Tick tick;
        REQUIRE(bool(row >> marker >> tick >> hex));
        save::Bytes bytes;
        for (std::size_t i = 0; i < hex.size(); i += 2)
            bytes.push_back(static_cast<std::uint8_t>(std::stoul(hex.substr(i, 2), nullptr, 16)));
        sim::OrderEnvelope order;
        REQUIRE(save::decodeRecord(bytes, order)); REQUIRE(order.applyTick == tick);
        stream.push_back(order);
    }
    REQUIRE(stream.size() == 15);
    REQUIRE(stream.back().applyTick == 2104); REQUIRE(stream.back().sequence == 7);
    for (const bool reject : {false, true}) {
        sim::TacticalOrderQueue queue;
        REQUIRE(queue.registerSource({100, sim::SourceKind::Peer}));
        REQUIRE(queue.registerSource({101, sim::SourceKind::Peer}));
        for (sim::Tick tick = 1; tick <= 2104; ++tick) {
            for (const auto& order : stream) if (order.applyTick == tick) {
                admission.allowed = !(reject && tick == 2104);
                const auto result = queue.submit(order, admission);
                if (!admission.allowed) { REQUIRE_FALSE(result); CHECK(result.error() == sim::OrderError::Permission); }
                else REQUIRE(result); // Excludes Late/Source/Sequence/Shape/Capacity for the recorded stream.
            }
            REQUIRE(queue.beginTick(tick));
            for (const auto& receipt : queue.receipts()) REQUIRE(queue.apply(receipt.receiptId, apply));
            REQUIRE(queue.endTick());
            for (const auto& receipt : queue.receipts()) REQUIRE(queue.acknowledge(receipt.receiptId));
            queue.retireAcknowledged(queue.nextReceiptId() - 1);
        }
        admission.allowed = false;
        auto next = stream.back(); next.applyTick = 2105; next.sequence = 8;
        const auto denied = net::admitAgreedOrder(queue, next, admission);
        REQUIRE_FALSE(denied); CHECK(denied.error() == sim::OrderError::Permission);
        admission.allowed = true; next.applyTick = 2106; next.sequence = 9;
        REQUIRE(net::admitAgreedOrder(queue, next, admission));
        save::Archive snapshot; queue.serialize(snapshot); CHECK(snapshot.good());
    }
}

namespace {
// Raw input frame: kind 1, tick, no orders, then the skip word (the wire layout of Lockstep::sendFrame).
save::Bytes rawFrame(sim::Tick tick, std::uint32_t skip) {
    save::Archive a;
    std::uint32_t kind = 1;
    std::vector<sim::OrderEnvelope> none;
    a(kind, tick); a.sequence(none, 128); a(skip);
    return a.bytes();
}
}
TEST_CASE("net lockstep skip: either peer may ask, both see it on the same agreed step, once") {
    for (std::uint32_t asker : {0u, 1u}) {
        net::Lockstep host(0), client(1);
        deliver(host, client); deliver(client, host);
        auto& from = asker ? client : host;
        CHECK(from.requestSkip());
        CHECK_FALSE(from.requestSkip()); // a second press is the same request
        sim::Tick agreedAt = 0;
        for (sim::Tick tick = 1; tick <= 12; ++tick) {
            host.seal(); client.seal(); deliver(host, client); deliver(client, host);
            REQUIRE(host.ready()); REQUIRE(client.ready());
            host.beginTick(); client.beginTick();
            CHECK(host.skipAgreed() == client.skipAgreed());
            if (host.skipAgreed()) { CHECK(agreedAt == 0); agreedAt = tick; }
            host.finishTick({tick, 2, 3, 4, 5}); client.finishTick({tick, 2, 3, 4, 5});
            CHECK_FALSE(host.skipAgreed()); // only between beginTick and finishTick
            deliver(host, client); deliver(client, host);
        }
        CHECK(agreedAt == 4); // sealed with the first batch after the bootstrap markers: delay + 1
        CHECK(host.error().empty()); CHECK(client.error().empty());
    }
}
TEST_CASE("net lockstep skip: both asking is one agreed step; forged or repeated skip words stop the match") {
    net::Lockstep host(0), client(1);
    deliver(host, client); deliver(client, host);
    CHECK(host.requestSkip()); CHECK(client.requestSkip());
    for (sim::Tick tick = 1; tick <= 4; ++tick) {
        host.seal(); client.seal(); deliver(host, client); deliver(client, host);
        host.beginTick(); client.beginTick();
        CHECK(host.skipAgreed() == (tick == 4)); CHECK(client.skipAgreed() == (tick == 4));
        host.finishTick({tick, 2, 3, 4, 5}); client.finishTick({tick, 2, 3, 4, 5});
        deliver(host, client); deliver(client, host);
    }
    net::Lockstep forged(1);
    forged.receive(rawFrame(1, 2));
    CHECK(forged.error() == "MP forged skip flag");
    net::Lockstep repeated(1);
    repeated.receive(rawFrame(1, 1)); CHECK(repeated.error().empty());
    repeated.receive(rawFrame(2, 1)); CHECK(repeated.error() == "MP duplicate skip");
    net::Lockstep plain(1);
    plain.receive(rawFrame(1, 0)); plain.receive(rawFrame(2, 1)); plain.receive(rawFrame(3, 0));
    CHECK(plain.error().empty());
    net::Lockstep stopped(0);
    stopped.stop("test");
    CHECK_FALSE(stopped.requestSkip());
}
TEST_CASE("net hello: the host's difficulty and ammo travel; other values join, a malformed value is refused") {
    net::Identity host, client;
    host.mission = client.mission = "mc2_01";
    host.difficulty = 2; host.unlimitedAmmo = 0;
    client.difficulty = 0; client.unlimitedAmmo = 1;
    net::Identity seen;
    CHECK(net::checkHello(net::hello(host), client, &seen).empty()); // the client adopts what the host sent
    CHECK(seen.difficulty == 2); CHECK(seen.unlimitedAmmo == 0);
    CHECK(net::checkHello(net::hello(client), host, &seen).empty());
    CHECK(seen.difficulty == 0); CHECK(seen.unlimitedAmmo == 1);
    for (const auto [difficulty, ammo] : {std::pair{4u, 1u}, std::pair{1u, 2u}, std::pair{0xffffffffu, 0u}}) {
        auto bad = host;
        bad.difficulty = difficulty; bad.unlimitedAmmo = ammo;
        seen = {};
        CHECK(net::checkHello(net::hello(bad), client, &seen) == "malformed handshake (match settings)");
        CHECK(seen.mission.empty());
    }
    CHECK(net::validMatchSettings(3, 1)); CHECK_FALSE(net::validMatchSettings(4, 0));
}

TEST_CASE("net ownership follows the resolved watch ID even for a runtime recipient") {
    net::setRoster({{1, 1}, {2, 1}}, {61, 72});
    const sim::ObjectRef alias{0x80000005u, 72};
    CHECK_FALSE(net::owns(alias, 0)); CHECK(net::owns(alias, 1));
    CHECK(net::unitSlot(73) == 0); // a genuine reinforcement
    net::setRoster({}, {});
}

TEST_CASE("net ABL camera advances scripted goals only at fixed ticks") {
    net::ScriptCamera camera;
    camera.position.set({2, 3, 4});
    camera.position.moveTo({6, 7, 8}, 2 * sim::kTickSecondsF);
    camera.zoom.set(45);
    camera.tick();
    CHECK(camera.position.value.x == 4);
    CHECK(camera.position.goal.x == 6);
    camera.tick();
    CHECK(camera.position.value.x == 6);
    CHECK(camera.zoom.value == 45);
    camera = {};
    CHECK(camera.position.value.x == 0);
}

TEST_CASE("net ABL a script never answers from this PC alone in a match") {
    for (bool local : {false, true}) {
        CHECK(net::matchAnswer(true, local, false) == false);    // mw4event: the same on both PCs whatever each save holds
        CHECK(net::matchAnswer(false, local, false) == local);   // solo play keeps the campaign's answer
    }
    CHECK(net::matchAnswer(true, 7L, 0L) == 0L);
}

TEST_CASE("net ABL callout start and completion share a simulation clock") {
    net::ScriptCallout callout;
    CHECK(callout.start(0, 0, false));
    CHECK_FALSE(callout.start(0, 0, false));
    callout.tick();
    CHECK_FALSE(callout.running);
    CHECK(callout.start(1, 2, true));
    CHECK_FALSE(callout.running);
    CHECK(callout.start(sim::kTickSecondsF, 1, false));
    for (int i = 0; i < 17; ++i) callout.tick();
    CHECK(callout.running);
    callout.tick();
    CHECK_FALSE(callout.running);
}

// 1784: a replaced link. The pair runs steps; with `cut` the packets of a step are thrown away both ways.
namespace {
struct Pair {
    net::Lockstep host{0}, client{1};
    sim::Tick tick = 0;
    Pair() { deliver(host, client); deliver(client, host); }
    bool step(bool cut, net::StateHash mine = {}, net::StateHash theirs = {}) {
        ++tick;
        host.seal(); client.seal();
        if (cut) { host.takeOutgoing(); client.takeOutgoing(); }
        else { deliver(host, client); deliver(client, host); }
        if (!host.ready() || !client.ready()) return false;
        host.beginTick(); client.beginTick();
        mine[0] = tick;
        theirs[0] = tick;
        host.finishTick(mine); client.finishTick(theirs);
        if (cut) { host.takeOutgoing(); client.takeOutgoing(); }
        else { deliver(host, client); deliver(client, host); }
        return true;
    }
    void relink() {
        host.beginResume(); client.beginResume();
        for (int round = 0; round < 12; ++round) { deliver(host, client); deliver(client, host); }
    }
};
}
TEST_CASE("net 1784 the last 64 batches with their exact bytes and the last 64 hashes are kept, no more") {
    Pair p;
    for (int i = 0; i < 300; ++i) REQUIRE(p.step(false));
    unsigned batches = 0;
    for (sim::Tick t = 0; t < 400; ++t) if (const auto* b = p.host.batch(t)) { ++batches; CHECK_FALSE(b->empty()); }
    CHECK(batches == 64);
    CHECK(p.host.digest(300)); CHECK(p.host.digest(237)); CHECK_FALSE(p.host.digest(236));
}
TEST_CASE("net 1784 a link cut at a step (the game that cannot run it waits): resume, then ordinary steps, and both go on identical") {
    Pair p;
    for (int i = 0; i < 40; ++i) REQUIRE(p.step(false));
    for (int i = 0; i < 25; ++i) p.step(true);
    p.relink();
    CHECK(p.host.error().empty()); CHECK(p.client.error().empty());
    CHECK(p.host.completed() == p.client.completed());
    CHECK(p.host.resumed()); CHECK(p.client.resumed());
    p.host.endResume(); p.client.endResume();
    for (int i = 0; i < 400; ++i) REQUIRE(p.step(false));
    CHECK(p.host.error().empty()); CHECK(p.client.error().empty());
}
TEST_CASE("net 1784 the resume is not over before this game has sent its own state") {
    Pair p;
    for (int i = 0; i < 10; ++i) REQUIRE(p.step(false));
    p.host.beginResume(); p.client.beginResume();
    deliver(p.client, p.host);              // the other state arrives in the same pump as the marker
    CHECK_FALSE(p.host.resumed());
    deliver(p.host, p.client); deliver(p.client, p.host);
    CHECK(p.host.resumed()); CHECK(p.client.resumed());
}
TEST_CASE("net 1784 unequal progress: the trailing game gets each missing record once and catches up") {
    Pair p;
    for (int i = 0; i < 30; ++i) REQUIRE(p.step(false));
    ++p.tick;
    p.host.seal(); p.client.seal();
    deliver(p.client, p.host);                      // the client's batch arrives, the host's does not
    p.host.takeOutgoing();
    REQUIRE(p.host.ready());
    p.host.beginTick(); p.host.finishTick({p.tick});
    p.host.takeOutgoing();
    p.host.beginResume(); p.client.beginResume();
    unsigned records = 0;
    for (int round = 0; round < 12; ++round) {
        for (const auto& packet : p.host.takeOutgoing()) { ++records; p.client.receive(packet); }
        deliver(p.client, p.host);
    }
    CHECK(p.client.error().empty()); CHECK(p.host.error().empty());
    CHECK(p.client.catchingUp());
    REQUIRE(p.client.ready());
    p.client.beginTick(); p.client.finishTick({p.tick});
    for (int round = 0; round < 6; ++round) { deliver(p.client, p.host); deliver(p.host, p.client); }
    CHECK(p.host.resumed()); CHECK(p.client.resumed());
    CHECK(records <= 4);                             // the state, one batch, one hash, the receipt: none twice
}
TEST_CASE("net 1784 hashes that disagree at an overlapping step end the match with the desync sentence") {
    Pair p;
    for (int i = 0; i < 10; ++i) REQUIRE(p.step(false));
    net::StateHash other{};
    other[3] = 9;
    REQUIRE(p.step(true, {}, other));
    p.relink();
    CHECK(p.host.error().rfind("MP_DESYNC", 0) == 0);
    CHECK(p.client.error().rfind("MP_DESYNC", 0) == 0);
}
TEST_CASE("net 1784 a resume state from far ahead stops with the invalid-state sentence") {
    Pair p;
    for (int i = 0; i < 10; ++i) REQUIRE(p.step(false));
    p.host.beginResume();
    save::Archive a;
    std::uint32_t kind = 4, end = 0;
    sim::Tick step = 5000;
    std::uint64_t got = 0, sent = 0;
    std::vector<net::StateHash> none;
    a(kind, step, got, sent, end);
    a.sequence(none, net::historyBatches);
    p.host.receive(a.bytes());
    CHECK(p.host.error() == "MP_DESYNC invalid resume state");
}
// C04 (reviews/fable-1231/2b test 2): a cut of the link at any record, 1 to 3 times, loses nothing and doubles nothing. The model is
// the session's: records in flight are dropped, a game sends nothing between the cut and the moment it takes the new link over
// (session.cpp `markerPending`), a paused game runs no step unless it is catching up (runtime.cpp `recoveryPaused`).
namespace {
struct CutSide {
    net::Lockstep game;
    std::deque<save::Bytes> inbox;     // an empty entry is the replaced link
    bool marker = false;
    std::vector<std::pair<std::uint32_t, std::uint64_t>> asked, applied;
    explicit CutSide(std::uint32_t slot) : game(slot) {}
};
struct CutMatch {
    CutSide side[2]{CutSide{0}, CutSide{1}};
    std::uint32_t state;
    explicit CutMatch(std::uint32_t seed) : state(seed * 2654435761u + 1u) {}
    std::uint32_t roll(std::uint32_t n) { state = state * 1664525u + 1013904223u; return (state >> 8) % n; }
    void send(std::uint32_t s) {
        for (auto& packet : side[s].game.takeOutgoing()) if (!side[s].marker) side[1 - s].inbox.push_back(std::move(packet));
    }
    void ask(std::uint32_t s) {
        auto order = command(1 + roll(4));
        const auto number = static_cast<std::uint64_t>(side[s].asked.size());
        if (side[s].game.queue(std::move(order))) side[s].asked.emplace_back(net::peerSourceBase + s, number);
    }
    void cut() {
        for (auto& s : side) {
            s.inbox.resize(roll(static_cast<std::uint32_t>(s.inbox.size()) + 1));   // what was in flight behind this record is lost
            s.inbox.emplace_back();
            s.marker = true;
        }
    }
    // What every frame does, also after the end of the match: take what came in, and leave the pause once both stand equal.
    void pump(std::uint32_t s) {
        auto& me = side[s];
        for (auto n = roll(6); n && !me.inbox.empty(); --n) {
            if (me.inbox.front().empty()) { me.game.beginResume(); me.marker = false; }
            else me.game.receive(me.inbox.front());
            me.inbox.pop_front();
        }
        if (me.game.resuming() && me.game.resumed()) me.game.endResume();
    }
    // One frame of one game. `orders`: the player may click; `until`: no step beyond it (0 = no limit).
    void frame(std::uint32_t s, bool orders, sim::Tick until = 0) {
        auto& me = side[s];
        pump(s);
        if (orders && roll(3) == 0) ask(s);                                  // while waiting, paused or before the seal
        if (me.marker || (me.game.resuming() && !me.game.catchingUp())) { send(s); return; }
        me.game.seal();
        send(s);
        if ((until && me.game.completed() >= until) || roll(4) == 0 || !me.game.ready()) return;
        net::StateHash hash{me.game.completed() + 1};
        for (const auto& order : me.game.beginTick()) {
            me.applied.emplace_back(order.sourceId, order.sequence);
            hash[1] = hash[1] * 1099511628211ull + order.sourceId * 131u + order.sequence;
        }
        if (orders && roll(3) == 0) ask(s);                                  // during a running step
        me.game.finishTick(hash);
        send(s);
    }
};
}
TEST_CASE("net lockstep: any cut of the link, 1 to 3 times at a random record, loses and doubles nothing (property)") {
    for (std::uint32_t seed = 1; seed <= 300; ++seed) {
        CAPTURE(seed);
        CutMatch m(seed);
        std::uint32_t cuts = 1 + m.roll(3);
        for (int i = 0; i < 900; ++i) {
            if (cuts && m.roll(220) == 0) { m.cut(); --cuts; }
            m.frame(m.roll(2), true);
        }
        while (cuts--) { m.cut(); for (int i = 0; i < 40; ++i) m.frame(m.roll(2), true); }
        // Both play on to one common last step with no new orders, then end there.
        const auto last = (std::max)(m.side[0].game.completed(), m.side[1].game.completed()) + net::inputDelay + 4;
        for (int i = 0; i < 4000 && (m.side[0].game.completed() < last || m.side[1].game.completed() < last || m.side[0].game.resuming() || m.side[1].game.resuming()); ++i)
            m.frame(m.roll(2), false, last);
        for (auto& s : m.side) {
            REQUIRE(s.game.error() == "");
            REQUIRE(s.game.completed() == last);
            REQUIRE_FALSE(s.game.resuming());
            s.game.finishMission(net::Outcome::Won);
        }
        if (seed % 3 == 0) m.cut();                    // the end record itself is lost on the way
        const auto settled = [&] {
            for (auto& s : m.side) if (!s.game.endAgreed() || s.game.resuming() || !s.inbox.empty()) return false;
            return true;
        };
        for (int i = 0; i < 600 && !settled(); ++i) { const auto s = m.roll(2); m.pump(s); m.send(s); }
        auto wanted = m.side[0].asked;
        wanted.insert(wanted.end(), m.side[1].asked.begin(), m.side[1].asked.end());
        std::ranges::sort(wanted);
        for (auto& s : m.side) {
            CHECK(s.game.error() == "");
            CHECK(s.game.endAgreed());
            CHECK_FALSE(s.game.resuming());
            auto got = s.applied;
            std::ranges::sort(got);
            CHECK(got == wanted);                      // every accepted order, once, on both
        }
        CHECK(m.side[0].applied == m.side[1].applied);  // and in the same order
    }
}
// The two-seat fixture: a real second seat between two Lockstep objects, and the comparison of two runs.
TEST_CASE("net offline peer: the other seat's batches come back, a step needs both, its hash is ours") {
    net::Lockstep game(0);
    net::OfflinePeer peer(0, net::inputDelay, {});
    CHECK(game.queue(command(1))); CHECK(peer.queueOther(command(2)));
    game.seal();
    const auto exchange = [&] {
        for (const auto& packet : game.takeOutgoing()) peer.send(packet);
        peer.sealOther();
        for (const auto& packet : peer.pump()) game.receive(packet);
    };
    CHECK_FALSE(game.ready());   // nothing of the other seat has arrived
    exchange();
    for (sim::Tick tick = 1; tick <= 4; ++tick) {
        REQUIRE(game.ready());
        const auto orders = game.beginTick();
        if (tick == 4) {
            REQUIRE(orders.size() == 2);
            CHECK(orders[0].sourceId == net::peerSourceBase); CHECK(orders[1].sourceId == net::peerSourceBase + 1);
        } else CHECK(orders.empty());
        const net::StateHash hash{tick, 2, 3, 4, 5};
        peer.answer(hash);
        game.finishTick(hash);
        game.seal();
        exchange();
        exchange();
    }
    CHECK(game.error().empty()); CHECK(peer.error().empty());
    CHECK(game.confirmed() == 4);
}
TEST_CASE("net coop fixture: the compare names the first differing step and part; a cut trace is never equal") {
    const auto rows = [](unsigned steps, unsigned badStep, unsigned badPart, bool ended = true) {
        std::ostringstream out;
        for (unsigned step = 1; step <= steps; ++step) {
            out << "H " << step;
            for (unsigned part = 0; part < 5; ++part) out << ' ' << std::hex << (step == badStep && part == badPart ? 99u : part + 1) << std::dec;
            out << '\n';
        }
        if (ended) out << "T " << steps << " Won\nEND agreed=1 link=open wait_ms=0\n";
        return out.str();
    };
    const auto unusable = [&](const std::string& second) {
        std::istringstream a(rows(5, 0, 0)), b(second);
        return net::compareFixtureTraces(a, b).find("unusable") != std::string::npos;
    };
    const auto compare = [](const std::string& a, const std::string& b) { std::istringstream first(a), second(b); return net::compareFixtureTraces(first, second); };
    CHECK(compare(rows(5, 0, 0), rows(5, 0, 0)) == "[COOP_FIXTURE v1] equal steps=5 end_step=5 outcome=Won");
    CHECK(compare(rows(5, 0, 0), rows(5, 3, 2)) == "[COOP_FIXTURE v1] first_difference step=3 part=abl");
    CHECK(compare(rows(5, 0, 0), rows(4, 0, 0)) == "[COOP_FIXTURE v1] first_difference step=5 part=clock");
    const auto full = rows(5, 0, 0);
    const auto cutAfterT = full.substr(0, full.find("END"));
    CHECK(unusable(rows(5, 0, 0, false)));
    CHECK(unusable(cutAfterT));
    CHECK(unusable("H 1 1 2 3 4\nT 1 Won\n"));
    CHECK(unusable(full + "H 6 1 2 3 4 5\n"));
    CHECK(unusable("STOP MP_DESYNC tick=3\n" + full));
    CHECK(unusable("R 4 101 0 Late(6)\n" + full));
    CHECK(unusable(cutAfterT + "END agreed=0 link=lost wait_ms=5000\n"));
    for (const char* cut : {"END", "END agreed=1", "END agreed=1 link=open", "END agreed=1 link=open wait_ms=", "END agreed=1 link=open wait_ms=5x",
                            "END agreed=1 link=open wait_ms=0 extra"})
        CHECK(unusable(cutAfterT + cut + "\n"));
    // A cut file has no newline at its end: digits alone do not make the row whole, in either argument.
    const auto unterminated = cutAfterT + "END agreed=1 link=open wait_ms=13";
    CHECK(unusable(unterminated));
    CHECK(unusable(full.substr(0, full.size() - 1)));
    CHECK(compare(unterminated, full).find("unusable trace=first") != std::string::npos);
    {   // the complete END is the positive case of the same loop
        std::istringstream a(full), b(cutAfterT + "END agreed=1 link=open wait_ms=137\n");
        CHECK(net::compareFixtureTraces(a, b).find("equal") != std::string::npos);
    }
    CHECK(unusable("H 1 zz 2 3 4 5\n" + full.substr(full.find('\n') + 1)));
    CHECK(unusable(full.substr(0, full.find("T 5")) + "T 5 win\nEND agreed=1 link=open wait_ms=0\n"));
    CHECK(compare(cutAfterT, full).find("unusable trace=first") != std::string::npos);
}
// Two seats with their own commanders: the issuer on the wire is the commander of the sending seat.
TEST_CASE("net lockstep seats: the own commander is accepted, any other issuer is refused") {
    // Seat 0 is always commander 0, so the guest's orders (seat 1) are the ones whose issuer the seat table decides.
    const owner::Seats pair{{0, 3}}, other{{0, 4}}, shared;
    const auto play = [](const owner::Seats& sending, const owner::Seats& receiving) {
        net::Lockstep host(0, net::inputDelay, &receiving), guest(1, net::inputDelay, &sending);
        for (const auto& packet : host.takeOutgoing()) guest.receive(packet);
        for (const auto& packet : guest.takeOutgoing()) host.receive(packet);
        REQUIRE(guest.queue(command(1)));
        host.seal(); guest.seal();
        for (const auto& packet : guest.takeOutgoing()) host.receive(packet);
        return host.error();
    };
    CHECK(play(pair, pair).empty());
    CHECK(play(pair, other) == "MP forged order source, tick or sequence");
    CHECK(play(shared, pair) == "MP forged order source, tick or sequence");
    CHECK(play(pair, shared) == "MP forged order source, tick or sequence");
    CHECK(play(shared, shared).empty());
}
