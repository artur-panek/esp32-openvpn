#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <lwip/netif.h>

class ESP32OpenVPNClient;

namespace esp32_openvpn_detail {

// Shared with clients so an application client can outlive its VPN owner.
// The worker deactivates this object before removing the bound interface.
class TcpControl {
public:
    TcpControl();
    ~TcpControl();
    TcpControl(const TcpControl&) = delete;
    TcpControl& operator=(const TcpControl&) = delete;

    bool valid() const { return mutex_ != nullptr; }
    void activate(uint32_t local, uint32_t peer, const char* interfaceName,
                  const std::atomic<uint32_t>* wifiGeneration, uint32_t generation);
    void deactivate();
    bool active() const;

private:
    struct Slot {
        int fd = -1;
        uint32_t token = 0;
        bool connected = false;
    };
    class Guard {
    public:
        explicit Guard(const TcpControl& control);
        ~Guard();
        explicit operator bool() const { return locked_; }
    private:
        SemaphoreHandle_t mutex_;
        bool locked_;
    };

    bool activeLocked() const;
    bool routeReadyLocked() const;
    Slot* socketLocked(int slot, uint32_t token);
    void closeLocked(Slot& slot);
    void closeAllLocked();

    SemaphoreHandle_t mutex_;
    Slot slots_[4];
    uint32_t nextToken_ = 0;
    uint32_t local_ = 0;
    uint32_t peer_ = 0;
    char interfaceName_[NETIF_NAMESIZE]{};
    const std::atomic<uint32_t>* wifiGeneration_ = nullptr;
    uint32_t generation_ = 0;
    bool ready_ = false;

    friend class ::ESP32OpenVPNClient;
};

} // namespace esp32_openvpn_detail
