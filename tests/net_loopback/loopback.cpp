// Standalone test, no game or list service. Only bind and connect to loopback.
#include "code/net/session.h"
#include "Platform/NativeFile.hpp"
#include <enet/enet.h>
#include <chrono>
#include <cstdio>
#include <thread>

// save_archive.cpp also contains the unused disk writer. Never link the game platform layer here.
namespace mc2::platform {
const char* WriteStagedFile(const std::filesystem::path&, std::span<const unsigned char>) {
    throw std::runtime_error("unexpected file write");
}
}

namespace {
using namespace mc2;
using namespace std::chrono_literals;

void require(bool ok, const char* what) {
    if (!ok) throw std::runtime_error(what);
}

void addresses(ENetAddressType family, ENetHost* dual) {
    ENetAddress address{};
    enet_address_build_any(&address, family);
    require(enet_address_is_any(&address), "wildcard");
    enet_address_build_loopback(&address, family);
    require(!enet_address_is_any(&address) && enet_address_is_loopback(&address), "loopback");
    char text[ENET_ADDRESS_MAX_LENGTH]{};
    ENetAddress other{};
    require(!enet_address_get_host_ip(&address, text, sizeof(text)) &&
            !enet_address_set_host_ip(&other, text) && enet_address_equal(&address, &other), "round trip");
    std::unique_ptr<ENetHost, decltype(&enet_host_destroy)> host(
        enet_host_create(family, &address, 1, 1, 0, 0), enet_host_destroy);
    require(host != nullptr, "loopback bind");
    auto bound = host->address;
    require(bound.port && enet_address_equal_host(&bound, &address) && !enet_address_equal(&bound, &address),
            "ephemeral port or address comparison");

    // Exercise one dual-stack client socket against both native loopback listeners.
    enet_address_convert_ipv6(&bound);
    char byte = 'A';
    ENetBuffer buffer{};
    buffer.data = &byte;
    buffer.dataLength = 1;
    require(enet_socket_send(dual->socket, &bound, &buffer, 1) == 1, "dual send");
    auto receive = [&](ENetHost* receiver) {
        ENetAddress from{};
        byte = 0;
        const auto deadline = std::chrono::steady_clock::now() + 1s;
        int n;
        while ((n = enet_socket_receive(receiver->socket, &from, &buffer, 1)) == 0 &&
               std::chrono::steady_clock::now() < deadline)
            std::this_thread::sleep_for(1ms);
        require(n == 1 && byte == 'A', "dual receive");
        return from;
    };
    const auto from = receive(host.get());
    require(enet_address_equal_host(&from, &address), "unexpected source");
    require(enet_socket_send(host->socket, &from, &buffer, 1) == 1, "native reply");
    const auto reply = receive(dual);
    require(enet_address_equal(&reply, &bound), "dual reply address");
}

void pairTest(std::string_view bind, std::string_view target) {
    net::Session host, guest;
    net::SimFiles files{{"data/objects/compbas.csv", save::Bytes(150000, 42)}};
    net::Identity id{net::simCodeHash(), net::simDataHash(files), "mc2_01", 12345, true};
    host.open(true, bind, id, files);
    id.content[0] ^= 1;
    guest.open(false, target, id);
    const auto until = [&](auto ready, const char* what) {
        const auto deadline = std::chrono::steady_clock::now() + 5s;
        while (!ready()) {
            if (!host.error().empty()) throw std::runtime_error(host.error());
            if (!guest.error().empty()) throw std::runtime_error(guest.error());
            require(std::chrono::steady_clock::now() < deadline, what);
            std::this_thread::sleep_for(2ms);
        }
    };
    auto connected = [&] {
        host.pump();
        guest.pump();
        return host.connected() && guest.connected();
    };
    until(connected, "join");
    require(host.dataReady() && guest.dataReady() && guest.matchFiles() == files, "file transfer");
    host.missionLoading(true);
    guest.missionLoading(true);
    host.missionLoading(false);
    require(!connected() && !guest.connected(), "early LOADED");
    guest.missionLoading(false);
    until(connected, "LOADED barrier");
    const save::Bytes a(8192, 17), b(4096, 29);
    host.send(a);
    guest.send(b);
    bool gotA = false, gotB = false;
    until([&] {
        for (auto& msg : guest.pump()) { require(!gotA && msg == a, "guest payload"); gotA = true; }
        for (auto& msg : host.pump()) { require(!gotB && msg == b, "host payload"); gotB = true; }
        return gotA && gotB;
    }, "reliable exchange");
    // Drive the real bounded disconnect path while both workers still service the socket.
    guest.send({});
    require(guest.error() == "invalid MP packet size", "local disconnect");
    const auto deadline = std::chrono::steady_clock::now() + 5s;
    while ((!host.transportClosed() || !guest.transportClosed()) && std::chrono::steady_clock::now() < deadline)
        std::this_thread::sleep_for(2ms);
    require(host.error() == "MP peer disconnected" && host.transportClosed() && guest.transportClosed(), "teardown");
    std::printf("%.*s join, files, LOADED, reliable data and disconnect passed\n", int(target.size()), target.data());
}
}

int main() try {
    require(enet_initialize() == 0, "ENet init");
    {
        std::unique_ptr<ENetHost, decltype(&enet_host_destroy)> dual(
            enet_host_create(ENET_ADDRESS_TYPE_ANY, nullptr, 1, 1, 0, 0), enet_host_destroy);
        require(dual != nullptr, "dual socket");
        addresses(ENET_ADDRESS_TYPE_IPV4, dual.get());
        addresses(ENET_ADDRESS_TYPE_IPV6, dual.get());
        std::puts("one dual socket to both native loopbacks passed");
    }
    enet_deinitialize();
    for (auto bad : {"[::1", "[::1]x", "[::1]:", "[::1]:0", "[::1]:65536", "[::1]:4x",
                     "[127.0.0.1]:9", "127.0.0.1:0", "::ffff:0.0.0.0", "[::ffff:0.0.0.0]:23460"}) {
        try {
            net::Session s;
            s.open(false, bad, {{}, {}, "mc2_01", 1});
        } catch (const std::runtime_error& e) {
            if (std::string_view(e.what()).starts_with("invalid MP endpoint")) continue;
            throw;
        }
        throw std::runtime_error("accepted invalid endpoint");
    }
    for (auto bad : {"0.0.0.0", "::", "[::]:23460"}) {
        try {
            net::Session s;
            s.open(false, bad, {{}, {}, "mc2_01", 1});
        } catch (const std::runtime_error& e) {
            if (std::string_view(e.what()).starts_with("invalid MP endpoint")) continue;
            throw;
        }
        throw std::runtime_error("accepted invalid destination");
    }
    pairTest("", "127.0.0.1:23460");
    pairTest("127.0.0.1:23482", "[::ffff:127.0.0.1]:23482");
    pairTest("::1", "[::1]:23460");
    pairTest("[::1]:23483", "[::1]:23483");
    return 0;
} catch (const std::exception& e) {
    std::fprintf(stderr, "FAIL %s\n", e.what());
    return 1;
}
