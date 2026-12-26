/* Private conversions shared by the ENet Unix and Winsock backends. */
#ifndef ENET_ADDRESS_INTERNAL_H
#define ENET_ADDRESS_INTERNAL_H
#include "enet/enet.h"

int enet_address_from_sock_addr(ENetAddress * address, const struct sockaddr * sockAddr);
int enet_address_to_sock_addr(const ENetAddress * address, void * sockAddr);
#endif
