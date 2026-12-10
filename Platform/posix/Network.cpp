#include "../Network.hpp"
#include <arpa/inet.h>
#include <netdb.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#include <algorithm>
#include <string_view>

std::vector<std::string> mc2::platform::LocalIpv4Addresses()
{
    std::vector<std::string> result;
    char hostname[256]{};
    addrinfo hints{}, *addresses = nullptr;
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_DGRAM;
    if (gethostname(hostname, sizeof(hostname)) == 0 && getaddrinfo(hostname, nullptr, &hints, &addresses) == 0) {
        for (auto* entry = addresses; entry; entry = entry->ai_next) {
            if (entry->ai_family != AF_INET || !entry->ai_addr) continue;
            char ip[INET_ADDRSTRLEN]{};
            if (inet_ntop(AF_INET, &reinterpret_cast<const sockaddr_in*>(entry->ai_addr)->sin_addr, ip, sizeof(ip)) &&
                std::string_view(ip).substr(0, 4) != "127." && std::ranges::find(result, ip) == result.end()) result.emplace_back(ip);
        }
        freeaddrinfo(addresses);
    }
    return result;
}
