/* Adapted from lsalzman/enet PR 287. Share the socket conversions and use
   system address routines on all three desktop platforms. See IPV6.md. */
#define ENET_BUILDING_LIB 1
#include "enet/enet.h"
#include "address.h"
#include <string.h>
#ifdef _WIN32
#include <ws2tcpip.h>
#else
#include <netdb.h>
#endif

int
enet_address_set_host_ip (ENetAddress * address, const char * name)
{
    struct sockaddr_in v4 = { 0 };
    struct sockaddr_in6 v6 = { 0 };
    if (inet_pton(AF_INET, name, &v4.sin_addr) == 1)
    {
        v4.sin_family = AF_INET;
        v4.sin_port = htons(address->port);
        return enet_address_from_sock_addr(address, (struct sockaddr *) &v4);
    }
    if (inet_pton(AF_INET6, name, &v6.sin6_addr) == 1)
    {
        v6.sin6_family = AF_INET6;
        v6.sin6_port = htons(address->port);
        return enet_address_from_sock_addr(address, (struct sockaddr *) &v6);
    }
    return -1;
}

int
enet_address_set_host (ENetAddress * address, ENetAddressType type, const char * name)
{
    struct addrinfo hints = { 0 }, * results, * entry;
    enet_uint16 port = address->port;
    int rc = -1;

    hints.ai_family = type == ENET_ADDRESS_TYPE_IPV4 ? AF_INET :
                      type == ENET_ADDRESS_TYPE_IPV6 ? AF_INET6 : AF_UNSPEC;
    hints.ai_socktype = SOCK_DGRAM;
    if (getaddrinfo(name, NULL, &hints, &results) != 0)
        return -1;
    for (entry = results; entry; entry = entry->ai_next)
    {
        if (entry->ai_addr && enet_address_from_sock_addr(address, entry->ai_addr) == 0)
        {
            address->port = port;
            rc = 0;
            break;
        }
    }
    freeaddrinfo(results);
    return rc;
}

int
enet_address_get_host_ip (const ENetAddress * address, char * name, size_t nameLength)
{
    struct sockaddr_storage storage;
    int length = enet_address_to_sock_addr(address, &storage);
    if (!length || !nameLength)
        return -1;
    if (address->type == ENET_ADDRESS_TYPE_IPV4)
        return inet_ntop(AF_INET, &((struct sockaddr_in *) &storage)->sin_addr, name, nameLength) ? 0 : -1;
    return inet_ntop(AF_INET6, &((struct sockaddr_in6 *) &storage)->sin6_addr, name, nameLength) ? 0 : -1;
}

int
enet_address_get_host (const ENetAddress * address, char * name, size_t nameLength)
{
    struct sockaddr_storage storage;
    int length = enet_address_to_sock_addr(address, &storage);
    if (!length || !nameLength)
        return -1;
    if (getnameinfo((struct sockaddr *) &storage, length, name, nameLength, NULL, 0, NI_NAMEREQD) != 0)
        return enet_address_get_host_ip(address, name, nameLength);
    return 0;
}

static int
enet_address_from_sock_addr4(ENetAddress * address, const struct sockaddr_in* sockAddr)
{
    address->type = ENET_ADDRESS_TYPE_IPV4;
    address->port = ENET_NET_TO_HOST_16(sockAddr->sin_port);

    memcpy(&address->host.v4[0], &sockAddr->sin_addr.s_addr, 4 * sizeof(enet_uint8));

    return 0;
}

static int
enet_address_from_sock_addr6(ENetAddress * address, const struct sockaddr_in6* sockAddr)
{
    int i;

    address->type = ENET_ADDRESS_TYPE_IPV6;
    address->port = ENET_NET_TO_HOST_16(sockAddr->sin6_port);

    for (i = 0; i < 8; ++i)
        address->host.v6[i] = ((enet_uint16) sockAddr->sin6_addr.s6_addr[i * 2]) << 8 | sockAddr->sin6_addr.s6_addr[i * 2 + 1];

    return 0;
}

int
enet_address_from_sock_addr(ENetAddress * address, const struct sockaddr * sockAddr)
{
    switch (sockAddr->sa_family)
    {
        case AF_INET:
            return enet_address_from_sock_addr4(address, (struct sockaddr_in*) sockAddr);

        case AF_INET6:
            return enet_address_from_sock_addr6(address, (struct sockaddr_in6*) sockAddr);

        default:
            return -1;
    }
}

int
enet_address_to_sock_addr(const ENetAddress * address, void * sockAddr)
{
    switch (address->type)
    {
        case ENET_ADDRESS_TYPE_IPV4:
        {
            struct sockaddr_in* socketAddress = (struct sockaddr_in*) sockAddr;

            memset(socketAddress, 0, sizeof(struct sockaddr_in));
#ifdef __APPLE__
            socketAddress->sin_len = sizeof(*socketAddress);
#endif
            socketAddress->sin_family = AF_INET;
            socketAddress->sin_port = ENET_HOST_TO_NET_16(address->port);

            memcpy(&socketAddress->sin_addr, address->host.v4, 4);
            return sizeof(struct sockaddr_in);
        }

        case ENET_ADDRESS_TYPE_IPV6:
        {
            struct sockaddr_in6* socketAddress = (struct sockaddr_in6*) sockAddr;
            int i;

            memset(socketAddress, 0, sizeof(struct sockaddr_in6));
#ifdef __APPLE__
            socketAddress->sin6_len = sizeof(*socketAddress);
#endif
            socketAddress->sin6_family = AF_INET6;
            socketAddress->sin6_port = ENET_HOST_TO_NET_16(address->port);

            for (i = 0; i < 8; ++i)
            {
                socketAddress->sin6_addr.s6_addr[i * 2] = address->host.v6[i] >> 8;
                socketAddress->sin6_addr.s6_addr[i * 2 + 1] = (enet_uint8) address->host.v6[i];
            }

            return sizeof(struct sockaddr_in6);
        }

        default:
            return 0;
    }
}

int enet_address_equal_host(const ENetAddress * firstAddress, const ENetAddress * secondAddress)
{
    if (firstAddress->type != secondAddress->type)
        return 0;

    if (firstAddress->type == ENET_ADDRESS_TYPE_IPV4)
        return memcmp(firstAddress->host.v4, secondAddress->host.v4, sizeof(firstAddress->host.v4)) == 0;
    if (firstAddress->type == ENET_ADDRESS_TYPE_IPV6)
        return memcmp(firstAddress->host.v6, secondAddress->host.v6, sizeof(firstAddress->host.v6)) == 0;
    return 0;
}

int enet_address_equal(const ENetAddress * firstAddress, const ENetAddress * secondAddress)
{
    return firstAddress->port == secondAddress->port && enet_address_equal_host(firstAddress, secondAddress);
}

int
enet_address_is_any(const ENetAddress * address)
{
    switch (address->type)
    {
        case ENET_ADDRESS_TYPE_IPV4:
        {
            enet_uint8 zero[4] = { 0 };
            return memcmp(&address->host.v4[0], zero, 4 * sizeof(enet_uint8)) == 0;
        }

        case ENET_ADDRESS_TYPE_IPV6:
        {
            enet_uint16 zero[8] = { 0 };
            return memcmp(&address->host.v6[0], zero, 8 * sizeof(enet_uint16)) == 0;
        }

        default:
            break;
    }

    return 0;
}

int
enet_address_is_broadcast(const ENetAddress * address)
{
    /* there's no broadcast address in ipv6 */
    if (address->type == ENET_ADDRESS_TYPE_IPV4 &&
        address->host.v4[0] == 0xFF &&
        address->host.v4[1] == 0xFF &&
        address->host.v4[2] == 0xFF &&
        address->host.v4[3] == 0xFF)
    {
        return 1;
    }

    return 0;
}

int
enet_address_is_loopback(const ENetAddress * address)
{
    switch (address->type)
    {
        case ENET_ADDRESS_TYPE_IPV4:
            return address->host.v4[0] == 127;

        case ENET_ADDRESS_TYPE_IPV6:
        {
            enet_uint16 loopback[8] = { 0, 0, 0, 0, 0, 0, 0, 1 };
            return memcmp(&address->host.v6[0], loopback, 8 * sizeof(enet_uint16)) == 0;
        }

        default:
            break;
    }

    return 0;
}

void enet_address_build_any(ENetAddress * address, ENetAddressType type)
{
    address->type = type;

    switch (type)
    {
        case ENET_ADDRESS_TYPE_IPV4:
        {
            memset(&address->host.v4, 0, sizeof(address->host.v4));
            address->port = ENET_PORT_ANY;
            break;
        }

        case ENET_ADDRESS_TYPE_IPV6:
        {
            memset(&address->host.v6, 0, sizeof(address->host.v6));
            address->port = ENET_PORT_ANY;
            break;
        }

        default:
            break;
    }
}

void enet_address_build_loopback(ENetAddress * address, ENetAddressType type)
{
    address->type = type;

    switch (type)
    {
        case ENET_ADDRESS_TYPE_IPV4:
        {
            enet_uint8 loopbackIpV4[4] = { 127, 0, 0, 1 };

            memcpy(&address->host.v4, loopbackIpV4, sizeof(address->host.v4));
            address->port = ENET_PORT_ANY;
            break;
        }

        case ENET_ADDRESS_TYPE_IPV6:
        {
            enet_uint16 loopbackIpV6[8] = { 0, 0, 0, 0, 0, 0, 0, 1 };

            memcpy(&address->host.v6, loopbackIpV6, sizeof(address->host.v6));
            address->port = ENET_PORT_ANY;
            break;
        }

        default:
            break;
    }
}

void enet_address_convert_ipv6(ENetAddress * address)
{
    enet_uint8 ipv4[4];

    if (address->type == ENET_ADDRESS_TYPE_IPV4)
    {
        /* Turn into IPv4-mapped IPv6 */
        address->type = ENET_ADDRESS_TYPE_IPV6;
        memcpy(&ipv4[0], &address->host.v4[0], 4 * sizeof(enet_uint8)); /* save IPv4 before modifying the IPv6 because of the union */

        address->host.v6[0] = 0;
        address->host.v6[1] = 0;
        address->host.v6[2] = 0;
        address->host.v6[3] = 0;
        address->host.v6[4] = 0;
        address->host.v6[5] = 0xFFFF;
        address->host.v6[6] = ((enet_uint16) ipv4[0]) << 8 | ipv4[1];
        address->host.v6[7] = ((enet_uint16) ipv4[2]) << 8 | ipv4[3];
    }
}
/* Canonicalize a mapped destination before choosing a single-family socket.
   Keep the mapped form on the wire side of a dual-stack socket. */
void enet_address_unmap_ipv4(ENetAddress * address)
{
    static const enet_uint16 mapped[6] = { 0, 0, 0, 0, 0, 0xFFFF };
    if (address->type == ENET_ADDRESS_TYPE_IPV6 &&
        memcmp(address->host.v6, mapped, sizeof(mapped)) == 0)
    {
        enet_uint16 high = address->host.v6[6], low = address->host.v6[7];
        address->type = ENET_ADDRESS_TYPE_IPV4;
        address->host.v4[0] = high >> 8;
        address->host.v4[1] = (enet_uint8) high;
        address->host.v4[2] = low >> 8;
        address->host.v4[3] = (enet_uint8) low;
    }
}
