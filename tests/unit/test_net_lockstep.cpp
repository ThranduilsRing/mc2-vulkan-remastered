// Trigger paths: code/net/, code/tactical_order_queue.*, code/mission_update.cpp.
#include "doctest.h"
#include "net/lockstep.h"
#include "net/runtime.h"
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
bool packetKind(const save::Bytes& packet, std::uint8_t kind) {
    return !packet.empty() && packet[0] == kind;
}
void deliverFrames(net::Lockstep& from, net::Lockstep& to) {
    for (auto& packet : from.takeOutgoing())
        if (packetKind(packet, 1)) to.receive(packet);
}
}
TEST_CASE("net lockstep needs both markers; delay is three") {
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
        CHECK(host.ready());   // The next step does not wait for the previous checksum.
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
TEST_CASE("net lockstep checksums may arrive up to 30 steps late; a partner who sends none stops at the limit") {
    net::Lockstep host(0), client(1);
    deliverFrames(host, client); deliverFrames(client, host);
    std::vector<save::Bytes> hostHashes, clientHashes;
    const auto step = [&](sim::Tick tick) {
        host.seal(); client.seal();
        deliverFrames(host, client); deliverFrames(client, host);
        REQUIRE(host.ready()); REQUIRE(client.ready());
        host.beginTick(); client.beginTick();
        host.finishTick({tick}); client.finishTick({tick});
        for (auto& packet : host.takeOutgoing()) if (packetKind(packet, 2)) hostHashes.push_back(std::move(packet));
        for (auto& packet : client.takeOutgoing()) if (packetKind(packet, 2)) clientHashes.push_back(std::move(packet));
    };
    for (sim::Tick tick = 1; tick <= net::maxChecksumLag; ++tick) step(tick);
    CHECK(host.completed() == net::maxChecksumLag); CHECK(client.completed() == net::maxChecksumLag);
    CHECK(host.confirmed() == 0); CHECK(client.confirmed() == 0);
    CHECK_FALSE(host.ready()); CHECK_FALSE(client.ready());   // step 31 waits for a confirmed checksum
    CHECK(host.error().empty()); CHECK(client.error().empty());
    CHECK(host.pendingChecksums() == static_cast<std::size_t>(net::maxChecksumLag));
    CHECK(client.pendingChecksums() == static_cast<std::size_t>(net::maxChecksumLag));
    // Only the client's checksums arrive: the host is confirmed, the client still blocks without error (timeout reports it).
    for (const auto& packet : clientHashes) host.receive(packet);
    CHECK(host.confirmed() == net::maxChecksumLag); CHECK(host.pendingChecksums() == 0);
    CHECK(host.error().empty()); CHECK(host.ready());
    CHECK(client.confirmed() == 0); CHECK_FALSE(client.ready()); CHECK(client.error().empty());
    // The host's late checksums arrive: equal ones confirm all 30 and both games continue.
    for (const auto& packet : hostHashes) client.receive(packet);
    CHECK(host.error().empty()); CHECK(client.error().empty());
    CHECK(client.confirmed() == net::maxChecksumLag); CHECK(client.pendingChecksums() == 0);
    step(net::maxChecksumLag + 1);
    CHECK(host.completed() == net::maxChecksumLag + 1); CHECK(client.completed() == net::maxChecksumLag + 1);
}
TEST_CASE("net lockstep a wrong late checksum stops both games at its step") {
    net::Lockstep host(0), client(1);
    deliverFrames(host, client); deliverFrames(client, host);
    std::vector<save::Bytes> hostHashes, clientHashes;
    for (sim::Tick tick = 1; tick <= 5; ++tick) {
        host.seal(); client.seal();
        deliverFrames(host, client); deliverFrames(client, host);
        REQUIRE(host.ready()); REQUIRE(client.ready());
        host.beginTick(); client.beginTick();
        host.finishTick({tick});
        client.finishTick(tick == 3 ? net::StateHash{tick, 9} : net::StateHash{tick});
        for (auto& packet : host.takeOutgoing()) hostHashes.push_back(std::move(packet));
        for (auto& packet : client.takeOutgoing()) clientHashes.push_back(std::move(packet));
    }
    for (const auto& packet : clientHashes) host.receive(packet);
    for (const auto& packet : hostHashes) client.receive(packet);
    REQUIRE(host.divergence()); REQUIRE(client.divergence());
    CHECK(host.divergence()->tick == 3); CHECK(client.divergence()->tick == 3);
    CHECK(host.divergence()->local == client.divergence()->remote);
    CHECK(host.error() == "MP_DESYNC tick=3"); CHECK(client.error() == "MP_DESYNC tick=3");
    CHECK_FALSE(host.ready()); CHECK_FALSE(client.ready());
}
TEST_CASE("net lockstep a doubled checksum is refused") {
    net::Lockstep host(0), client(1);
    deliverFrames(host, client); deliverFrames(client, host);
    host.beginTick(); client.beginTick();
    host.finishTick({1}); client.finishTick({1});
    auto hash = host.takeOutgoing();
    REQUIRE(hash.size() == 1);
    client.receive(hash[0]);
    CHECK(client.error().empty()); CHECK(client.confirmed() == 1); CHECK(client.pendingChecksums() == 0);
    client.receive(hash[0]);
    CHECK(client.error() == "MP invalid or duplicate state hash");
    net::Lockstep early(0), peer(1);
    deliverFrames(early, peer); deliverFrames(peer, early);
    early.beginTick(); early.finishTick({2});
    auto future = early.takeOutgoing();
    REQUIRE(future.size() == 1);
    peer.receive(future[0]);   // stored before the peer finished that step
    CHECK(peer.error().empty()); CHECK(peer.pendingChecksums() == 1);
    peer.receive(future[0]);
    CHECK(peer.error() == "MP invalid or duplicate state hash");
}
TEST_CASE("net lockstep match end waits until every open checksum is confirmed") {
    net::Lockstep host(0), client(1);
    deliverFrames(host, client); deliverFrames(client, host);
    std::vector<save::Bytes> hostHashes, clientHashes, hostEnd, clientEnd;
    for (sim::Tick tick = 1; tick <= 5; ++tick) {
        host.seal(); client.seal();
        deliverFrames(host, client); deliverFrames(client, host);
        REQUIRE(host.ready()); REQUIRE(client.ready());
        host.beginTick(); client.beginTick();
        host.finishTick({tick}); client.finishTick({tick});
        for (auto& packet : host.takeOutgoing()) hostHashes.push_back(std::move(packet));
        for (auto& packet : client.takeOutgoing()) clientHashes.push_back(std::move(packet));
    }
    host.finishMission(net::Outcome::Won); client.finishMission(net::Outcome::Won);
    for (auto& packet : host.takeOutgoing()) hostEnd.push_back(std::move(packet));
    for (auto& packet : client.takeOutgoing()) clientEnd.push_back(std::move(packet));
    REQUIRE(hostEnd.size() == 1); REQUIRE(clientEnd.size() == 1);
    client.receive(hostEnd[0]); host.receive(clientEnd[0]);
    CHECK_FALSE(host.endAgreed()); CHECK_FALSE(client.endAgreed());
    // Confirming only the last step is not enough: steps 1..4 are still open.
    client.receive(hostHashes.back()); host.receive(clientHashes.back());
    CHECK_FALSE(host.endAgreed()); CHECK_FALSE(client.endAgreed());
    for (std::size_t i = 0; i + 1 < hostHashes.size(); ++i) {
        client.receive(hostHashes[i]);
        host.receive(clientHashes[i]);
    }
    CHECK(host.error().empty()); CHECK(client.error().empty());
    CHECK(host.pendingChecksums() == 0); CHECK(client.pendingChecksums() == 0);
    CHECK(host.endAgreed()); CHECK(client.endAgreed());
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
            CHECK(host.ready()); // A late checksum within the limit does not hold the next step.
            for (const auto& packet : jittered) host.receive(packet);
            host.seal(); client.seal(); deliver(host, client); deliver(client, host);
        }
    }
    CHECK_THROWS(net::Lockstep(0, 2)); CHECK_THROWS(net::Lockstep(1, 13));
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
