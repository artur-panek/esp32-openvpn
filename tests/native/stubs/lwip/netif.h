#pragma once
#include <cstdint>
constexpr int NETIF_NAMESIZE = 6;
struct ip4_addr_t { uint32_t addr; };
struct netif {
    ip4_addr_t address;
    ip4_addr_t gateway;
    bool up;
    bool link;
};
netif* netif_find(const char* name);
inline bool netif_is_up(const netif* iface) { return iface->up; }
inline bool netif_is_link_up(const netif* iface) { return iface->link; }
inline const ip4_addr_t* netif_ip4_addr(const netif* iface) { return &iface->address; }
inline const ip4_addr_t* netif_ip4_gw(const netif* iface) { return &iface->gateway; }
