#include "openvpn_netif.h"
#include <cstring>
#include <lwip/ip4.h>
#include <lwip/tcpip.h>

namespace {
struct CoreLock {
    CoreLock() { LOCK_TCPIP_CORE(); }
    ~CoreLock() { UNLOCK_TCPIP_CORE(); }
};
}

err_t OpenVpnNetif::init(netif* n) {
    n->name[0] = 'o';
    n->name[1] = 'v';
    n->output = output;
    n->flags = 0; // lwIP can match an exact gateway on a non-broadcast netif.
    return ERR_OK;
}

err_t OpenVpnNetif::output(netif* n, pbuf* p, const ip4_addr_t* dest) {
    auto* self = static_cast<OpenVpnNetif*>(n->state);
    if (!netif_is_up(n) || !netif_is_link_up(n) || !ip4_addr_eq(dest, netif_ip4_gw(n))) return ERR_RTE;
    if (!p || p->tot_len > n->mtu) return ERR_BUF;
    pbuf* copy = pbuf_clone(PBUF_RAW, PBUF_RAM, p);
    if (!copy) return ERR_MEM;
    if (xQueueSend(self->tx_, &copy, 0) == pdTRUE) return ERR_OK;
    pbuf_free(copy);
    return ERR_MEM;
}

bool OpenVpnNetif::attach(const ip4_addr_t& local, const ip4_addr_t& server, uint16_t mtu) {
    if (attached()) return false;
    tx_ = xQueueCreate(6, sizeof(pbuf*));
    if (!tx_) return false;
    CoreLock lock;
    const ip4_addr_t mask{0xffffffffu};
    iface_ = {};
    if (netif_add(&iface_, &local, &mask, &server, this, init, ip4_input)) {
        iface_.mtu = mtu;
        netif_set_up(&iface_);
        netif_set_link_up(&iface_);
        if (netif_index_to_name(netif_get_index(&iface_), name_) && ip4_route(&server) == &iface_) return true;
        netif_set_down(&iface_);
        netif_remove(&iface_);
    }
    vQueueDelete(tx_);
    tx_ = nullptr;
    return false;
}

bool OpenVpnNetif::routesToPeer() const {
    CoreLock lock;
    return attached() && netif_is_up(&iface_) && netif_is_link_up(&iface_) &&
           ip4_route(netif_ip4_gw(&iface_)) == &iface_;
}

bool OpenVpnNetif::inject(const uint8_t* bytes, size_t length) {
    if (!attached() || length < 20 || length > iface_.mtu || bytes[0] >> 4 != 4) return false;
    const unsigned headerBytes = (bytes[0] & 15) * 4u;
    if (headerBytes < 20 || headerBytes > length || ((size_t(bytes[2]) << 8) | bytes[3]) != length) return false;
    // This tunnel has exactly one configured remote IPv4 host.
    uint32_t src, dst;
    memcpy(&src, bytes + 12, sizeof(src));
    memcpy(&dst, bytes + 16, sizeof(dst));
    CoreLock lock;
    if (!netif_is_up(&iface_) || src != netif_ip4_gw(&iface_)->addr || dst != netif_ip4_addr(&iface_)->addr) return false;
    pbuf* p = pbuf_alloc(PBUF_RAW, length, PBUF_RAM);
    if (!p) return false;
    if (pbuf_take(p, bytes, length) != ERR_OK) {
        pbuf_free(p);
        return false;
    }
    ip4_input(p, &iface_); // always consumes the pbuf
    return true;
}

pbuf* OpenVpnNetif::takeOutgoing() {
    pbuf* p = nullptr;
    if (tx_) xQueueReceive(tx_, &p, 0);
    return p;
}

void OpenVpnNetif::down() {
    if (!attached()) return;
    CoreLock lock;
    netif_set_link_down(&iface_);
    netif_set_down(&iface_);
}

void OpenVpnNetif::detach() {
    if (!attached()) return;
    CoreLock lock;
    netif_set_link_down(&iface_);
    netif_set_down(&iface_);
    netif_remove(&iface_);
    while (pbuf* p = takeOutgoing()) pbuf_free(p);
    vQueueDelete(tx_);
    tx_ = nullptr;
    name_[0] = 0;
}
