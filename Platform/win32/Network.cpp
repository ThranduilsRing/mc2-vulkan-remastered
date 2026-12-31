#include "../Network.hpp"
#include <winsock2.h>
#include <ws2tcpip.h>
#include <algorithm>
#include <string_view>

std::string mc2::platform::MachineName()
{
    char name[MAX_COMPUTERNAME_LENGTH + 1]{};
    DWORD size = sizeof(name);
    return GetComputerNameA(name, &size) ? std::string(name, size) : std::string();
}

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
