#include "TcpControl.h"

#include <cstring>
#include <lwip/ip4.h>
#include <lwip/sockets.h>
#include <lwip/tcpip.h>

namespace esp32_openvpn_detail {

TcpControl::Guard::Guard(const TcpControl& control)
    : mutex_(control.mutex_), locked_(mutex_ && xSemaphoreTake(mutex_, portMAX_DELAY) == pdTRUE) {}
TcpControl::Guard::~Guard() { if (locked_) xSemaphoreGive(mutex_); }

TcpControl::TcpControl() : mutex_(xSemaphoreCreateMutex()) {}
TcpControl::~TcpControl() {
    deactivate();
    if (mutex_) vSemaphoreDelete(mutex_);
}

bool TcpControl::activeLocked() const {
    return ready_ && wifiGeneration_ && wifiGeneration_->load() == generation_;
}

bool TcpControl::routeReadyLocked() const {
    if (!activeLocked()) return false;
    const ip4_addr_t peer{peer_};
    LOCK_TCPIP_CORE();
    const netif* iface = netif_find(interfaceName_);
    const bool valid = iface && netif_is_up(iface) && netif_is_link_up(iface) &&
                       netif_ip4_addr(iface)->addr == local_ && netif_ip4_gw(iface)->addr == peer_ &&
                       ip4_route(&peer) == iface;
    UNLOCK_TCPIP_CORE();
    return valid && activeLocked();
}

bool TcpControl::active() const {
    Guard guard(*this);
    return guard && routeReadyLocked();
}

void TcpControl::closeLocked(Slot& slot) {
    if (slot.fd >= 0) lwip_close(slot.fd);
    slot.fd = -1;
    slot.token = 0;
    slot.connected = false;
}

void TcpControl::closeAllLocked() {
    for (auto& slot : slots_) closeLocked(slot);
}

void TcpControl::activate(uint32_t local, uint32_t peer, const char* interfaceName,
                          const std::atomic<uint32_t>* wifiGeneration, uint32_t generation) {
    Guard guard(*this);
    if (!guard) return;
    ready_ = false;
    closeAllLocked();
    if (!local || !peer || local == peer || !interfaceName || !*interfaceName ||
        std::strlen(interfaceName) >= sizeof(interfaceName_) || !wifiGeneration) return;
    local_ = local;
    peer_ = peer;
    std::strcpy(interfaceName_, interfaceName);
    wifiGeneration_ = wifiGeneration;
    generation_ = generation;
    ready_ = true;
}

void TcpControl::deactivate() {
    Guard guard(*this);
    if (!guard) return;
    ready_ = false;
    closeAllLocked();
    wifiGeneration_ = nullptr;
    interfaceName_[0] = 0;
    local_ = peer_ = 0;
}

TcpControl::Slot* TcpControl::socketLocked(int slot, uint32_t token) {
    if (slot < 0 || slot >= 4 || !token || slots_[slot].fd < 0 || slots_[slot].token != token)
        return nullptr;
    if (!routeReadyLocked()) {
        closeLocked(slots_[slot]);
        return nullptr;
    }
    return &slots_[slot];
}

} // namespace esp32_openvpn_detail
