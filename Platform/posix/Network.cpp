#include "../Network.hpp"
#include <arpa/inet.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#include <algorithm>

std::string mc2::platform::MachineName()
{
    char name[256]{};   // the last byte stays 0: a cut name need not be terminated
    return gethostname(name, sizeof(name) - 1) == 0 ? std::string(name) : std::string();
}

// The adapters themselves: many Linux systems give the PC's own name only 127.0.1.1.
std::vector<std::string> mc2::platform::LocalIpv4Addresses()
{
    std::vector<std::string> result;
    ifaddrs* adapters = nullptr;
    if (getifaddrs(&adapters) != 0) return result;
    for (const auto* entry = adapters; entry; entry = entry->ifa_next) {
        if (!entry->ifa_addr || entry->ifa_addr->sa_family != AF_INET) continue;
        if (!(entry->ifa_flags & IFF_UP) || (entry->ifa_flags & IFF_LOOPBACK)) continue;
        char ip[INET_ADDRSTRLEN]{};
        if (inet_ntop(AF_INET, &reinterpret_cast<const sockaddr_in*>(entry->ifa_addr)->sin_addr, ip, sizeof(ip)) &&
            std::ranges::find(result, ip) == result.end()) result.emplace_back(ip);
    }
    freeifaddrs(adapters);
    return result;
}
