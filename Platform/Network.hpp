#pragma once
#include <string>
#include <vector>
namespace mc2::platform {
// Numeric non-loopback IPv4 addresses of this machine, without initializing or tearing down the game transport
// (the lobby calls it from the UI thread while a session worker may be using ENet). Empty when the host cannot say.
std::vector<std::string> LocalIpv4Addresses();
}
