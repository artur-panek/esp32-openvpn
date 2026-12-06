#pragma once

#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <lwip/netif.h>

// One IPv4 point-to-point interface. Only the TLS-authenticated VPN worker
// may attach, inject, or detach it. lwIP calls output with its core locked.
class OpenVpnNetif {
public:
    bool attach(const ip4_addr_t& local, const ip4_addr_t& server, uint16_t mtu);
    bool inject(const uint8_t* bytes, size_t length);
    pbuf* takeOutgoing();
    void down();
    void detach();
    bool routesToPeer() const;
    const char* name() const { return name_; }
    bool attached() const { return tx_ != nullptr; }
private:
    netif iface_{};
    QueueHandle_t tx_ = nullptr;
    char name_[NETIF_NAMESIZE]{};
    static err_t init(netif* iface);
    static err_t output(netif* iface, pbuf* p, const ip4_addr_t* dest);
};
