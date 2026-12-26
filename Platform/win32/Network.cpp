#include "../Network.hpp"
#include <winsock2.h>
#include <ws2tcpip.h>
#include <algorithm>
#include <string_view>

std::vector<std::string> mc2::platform::LocalIpv4Addresses()
{
    std::vector<std::string> result;
    WSADATA wsa{};
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) return result;   // reference counted: balanced by the cleanup below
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
    WSACleanup();
    return result;
}

std::vector<std::string> mc2::platform::LocalIpv6Addresses()
{
    std::vector<std::string> result;
    WSADATA wsa{};
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) return result;
    char hostname[256]{};
    addrinfo hints{}, *addresses = nullptr;
    hints.ai_family = AF_INET6;
    hints.ai_socktype = SOCK_DGRAM;
    if (gethostname(hostname, sizeof(hostname)) == 0 && getaddrinfo(hostname, nullptr, &hints, &addresses) == 0) {
        for (auto* entry = addresses; entry; entry = entry->ai_next) {
            if (entry->ai_family != AF_INET6 || !entry->ai_addr) continue;
            char ip[INET6_ADDRSTRLEN]{};
            if (!inet_ntop(AF_INET6, &reinterpret_cast<const sockaddr_in6*>(entry->ai_addr)->sin6_addr, ip, sizeof(ip))) continue;
            const std::string_view text(ip);
            if (text == "::" || text == "::1" || text.starts_with("::ffff:")) continue;
            if (text.size() >= 3 && text[0] == 'f' && text[1] == 'e' &&
                (text[2] == '8' || text[2] == '9' || text[2] == 'a' || text[2] == 'b')) continue;   // link-local needs a scope
            if (std::ranges::find(result, ip) == result.end()) result.emplace_back(ip);
        }
        freeaddrinfo(addresses);
    }
    WSACleanup();
    return result;
}
