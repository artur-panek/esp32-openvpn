#include "ESP32OpenVPN.h"
#include "detail/TcpControl.h"
#include "detail/esp_openvpn_session.h"
#include "detail/openvpn_netif.h"
#include "detail/time_gate.h"

#include <WiFi.h>
#include <atomic>
#include <cstring>
#include <new>
#include <esp_arduino_version.h>
#include <esp_sntp.h>
#include <freertos/semphr.h>
#include <lwip/dns.h>
#include <lwip/inet.h>
#include <lwip/ip4.h>
#include <lwip/sockets.h>
#include <lwip/tcpip.h>

#if !CONFIG_IDF_TARGET_ESP32 || ESP_ARDUINO_VERSION != ESP_ARDUINO_VERSION_VAL(3, 3, 12)
#error "ESP32OpenVPN currently requires the original ESP32 and Arduino-ESP32 3.3.12."
#endif

namespace {
constexpr uint32_t handshakeMs = 45000;
constexpr uint32_t retryMin = 5000;
constexpr uint32_t retryMax = 60000;
std::atomic<uint32_t> wifiGeneration{0};
std::atomic<void*> activeOwner{nullptr};

void wifiEvent(arduino_event_id_t event) {
    if (event == ARDUINO_EVENT_WIFI_STA_DISCONNECTED || event == ARDUINO_EVENT_WIFI_STA_GOT_IP ||
        event == ARDUINO_EVENT_WIFI_STA_LOST_IP) ++wifiGeneration;
}

bool parseHost(const char* text, ip4_addr_t& address) {
    if (!text || inet_pton(AF_INET, text, &address.addr) != 1) return false;
    const uint32_t host = lwip_ntohl(address.addr);
    return (host >> 24) != 0 && (host >> 24) != 127 && (host >> 28) < 14;
}
bool textPresent(const char* value, size_t limit) {
    return value && *value && strnlen(value, limit + 1) <= limit;
}
}

struct ESP32OpenVPN::Impl {
    explicit Impl(ESP32OpenVPN& parent) : owner(parent), done(xSemaphoreCreateBinary()) {}
    ~Impl() { if (done) vSemaphoreDelete(done); }
    ESP32OpenVPN& owner;
    Config config;
    ip4_addr_t local{}, peer{}, endpoint{};
    OpenVpnNetif tunnel;
    int underlay = -1;
    TaskHandle_t task = nullptr;
    SemaphoreHandle_t done = nullptr;
    std::atomic<bool> stopping{false};
    std::atomic<State> state{State::Stopped};
    std::atomic<const char*> error{nullptr};
    uint8_t datagram[4096]{};

    bool fail(const char* message) { error.store(message); return false; }
    bool sameWifi(uint32_t generation) const {
        return !stopping.load() && wifiGeneration.load() == generation && WiFi.status() == WL_CONNECTED;
    }
    bool stationRoute(int index, char* name) {
        LOCK_TCPIP_CORE();
        netif* sta = index > 0 ? netif_get_by_index(index) : nullptr;
        bool ok = sta && netif_default == sta && netif_is_up(sta) && netif_is_link_up(sta) &&
                  !ip4_addr_isany(netif_ip4_addr(sta)) && ip4_route(&endpoint) == sta &&
                  !ip4_addr_net_eq(&local, netif_ip4_addr(sta), netif_ip4_netmask(sta)) &&
                  !ip4_addr_net_eq(&peer, netif_ip4_addr(sta), netif_ip4_netmask(sta)) &&
                  netif_index_to_name(index, name);
        for (unsigned i = 0; ok && i < DNS_MAX_SERVERS; ++i) {
            const ip_addr_t* dns = dns_getserver(i);
            if (IP_IS_V4(dns) && !ip_addr_isany(dns)) {
                ok = !ip4_addr_eq(ip_2_ip4(dns), &local) && !ip4_addr_eq(ip_2_ip4(dns), &peer) &&
                     ip4_route(ip_2_ip4(dns)) == sta;
            }
        }
        UNLOCK_TCPIP_CORE();
        return ok;
    }
    bool openUdp(int index) {
        ifreq station{};
        if (!stationRoute(index, station.ifr_name))
            return fail("Wi-Fi route missing or tunnel addresses conflict with Wi-Fi/DNS");
        sockaddr_in dst{};
        dst.sin_family = AF_INET;
        dst.sin_port = htons(config.endpointPort);
        dst.sin_addr.s_addr = endpoint.addr;
        underlay = lwip_socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        if (underlay < 0 || lwip_setsockopt(underlay, SOL_SOCKET, SO_BINDTODEVICE, &station, sizeof(station)) ||
            lwip_fcntl(underlay, F_SETFL, O_NONBLOCK) ||
            lwip_connect(underlay, reinterpret_cast<sockaddr*>(&dst), sizeof(dst)))
            return fail("Could not open the Wi-Fi-bound UDP socket");
        return true;
    }
    static bool udpSend(void* context, const uint8_t* bytes, size_t length) {
        auto* self = static_cast<Impl*>(context);
        return self->underlay >= 0 && lwip_send(self->underlay, bytes, length, 0) == static_cast<ssize_t>(length);
    }
    static bool ipReceive(void* context, const uint8_t* bytes, size_t length) {
        return static_cast<Impl*>(context)->tunnel.inject(bytes, length);
    }
    bool pump(esp_openvpn::Session* session) {
        for (unsigned i = 0; i < 8; ++i) {
            const int len = lwip_recv(underlay, datagram, sizeof(datagram), 0);
            if (len < 0) {
                if (errno == EWOULDBLOCK || errno == EAGAIN) break;
                return fail("OpenVPN UDP receive failed");
            }
            if (len > 0 && len < static_cast<int>(sizeof(datagram)) &&
                !esp_openvpn::receive(session, datagram, len)) return false;
        }
        while (pbuf* packet = tunnel.takeOutgoing()) {
            const uint16_t length = packet->tot_len;
            const bool copied = length <= sizeof(datagram) && pbuf_copy_partial(packet, datagram, length, 0) == length;
            pbuf_free(packet);
            if (!copied || !esp_openvpn::sendIp(session, datagram, length))
                return fail("OpenVPN could not send the tunnel packet");
        }
        return esp_openvpn::tick(session);
    }
    bool run(uint32_t generation) {
        const int station = WiFi.STA.impl_index();
        if (!openUdp(station)) return false;
        state.store(State::Connecting);
        esp_openvpn::Config profile{config.caPem, config.certPem, config.privateKeyPem,
                                    config.tlsAuthKey, config.serverName, config.localIp, config.peerIp};
        esp_openvpn::Callbacks callbacks{this, udpSend, ipReceive};
        auto* session = esp_openvpn::create(profile, callbacks);
        if (!session) return fail("Could not allocate the OpenVPN session");
        bool running = esp_openvpn::start(session);
        bool established = false;
        const uint32_t started = millis();
        uint32_t routeChecked = started;
        while (running && sameWifi(generation)) {
            running = pump(session);
            if (!running) break;
            if (!esp_openvpn::ready(session)) {
                if (established || millis() - started >= handshakeMs) {
                    fail("OpenVPN handshake timed out or the data channel closed");
                    break;
                }
            } else {
                if (!established) {
                    if (!tunnel.attach(local, peer, 1280)) {
                        fail("Could not install the private peer route");
                        break;
                    }
                    owner.control_->activate(local.addr, peer.addr, tunnel.name(), &wifiGeneration, generation);
                    established = true;
                    error.store(nullptr);
                    state.store(State::Connected);
                }
                if (millis() - routeChecked >= 1000) {
                    char name[NETIF_NAMESIZE]{};
                    if (!stationRoute(station, name) || !tunnel.routesToPeer()) {
                        fail("Wi-Fi or private peer route changed");
                        break;
                    }
                    routeChecked = millis();
                }
            }
            delay(5);
        }
        if (!running) {
            if (const char* reason = esp_openvpn::error(session)) fail(reason);
        }
        // Close every leased socket while its bound netif still exists. Clients
        // keep shared control state, so they also remain safe after VPN destruction.
        owner.control_->deactivate();
        tunnel.down();
        tunnel.detach();
        esp_openvpn::destroy(session);
        return established;
    }
    void worker() {
        uint32_t backoff = retryMin;
        while (!stopping.load()) {
            const uint32_t generation = wifiGeneration.load();
            if (!sameWifi(generation) || !static_cast<uint32_t>(WiFi.localIP())) {
                state.store(State::WaitingForWiFi);
                backoff = retryMin;
                delay(100);
                continue;
            }
            const bool syncCompleted = !config.trustedClock &&
                esp_sntp_get_sync_status() == SNTP_SYNC_STATUS_COMPLETED;
            if (!esp32_openvpn_detail::clockReady(time(nullptr), syncCompleted, config.trustedClock)) {
                state.store(State::WaitingForTime);
                delay(100);
                continue;
            }
            const bool wasUp = run(generation);
            if (underlay >= 0) { lwip_close(underlay); underlay = -1; }
            if (wasUp || !sameWifi(generation)) backoff = retryMin;
            if (!sameWifi(generation)) continue;
            state.store(State::Retrying);
            const uint32_t began = millis();
            while (sameWifi(generation) && millis() - began < backoff) delay(100);
            backoff = min(backoff * 2, retryMax);
        }
        owner.control_->deactivate();
        state.store(State::Stopped);
    }
    static void taskEntry(void* context) {
        auto* self = static_cast<Impl*>(context);
        self->worker();
        xSemaphoreGive(self->done);
        vTaskDelete(nullptr);
    }
};

ESP32OpenVPN::ESP32OpenVPN() {
    try { control_ = std::make_shared<esp32_openvpn_detail::TcpControl>(); }
    catch (const std::bad_alloc&) { return; }
    impl_ = new (std::nothrow) Impl(*this);
}
ESP32OpenVPN::~ESP32OpenVPN() { end(); delete impl_; }

bool ESP32OpenVPN::begin(const Config& config) {
    if (!impl_) return false;
    if (!impl_->done || !control_ || !control_->valid()) {
        impl_->state.store(State::Error);
        return false;
    }
    if (impl_->task) return impl_->fail("OpenVPN is already started");
    ip4_addr_t endpoint{}, local{}, peer{};
    if (!textPresent(config.caPem, 16384) || !textPresent(config.certPem, 16384) ||
        !textPresent(config.privateKeyPem, 16384) || !textPresent(config.tlsAuthKey, 2048) ||
        !textPresent(config.serverName, 253) || !config.endpointPort ||
        !parseHost(config.endpointIp, endpoint) || !parseHost(config.localIp, local) ||
        !parseHost(config.peerIp, peer) || ip4_addr_eq(&local, &peer) ||
        ip4_addr_eq(&endpoint, &local) || ip4_addr_eq(&endpoint, &peer)) {
        impl_->state.store(State::Error);
        return impl_->fail("Missing credentials or invalid endpoint, peer or local address");
    }
    void* empty = nullptr;
    if (!activeOwner.compare_exchange_strong(empty, this)) {
        impl_->state.store(State::Error);
        return impl_->fail("Only one OpenVPN instance can run at a time");
    }
    // This callback refers only to process-lifetime state, never to an instance.
    static const auto eventId = WiFi.onEvent(wifiEvent);
    (void)eventId;
    impl_->config = config;
    impl_->endpoint = endpoint;
    impl_->local = local;
    impl_->peer = peer;
    impl_->stopping.store(false);
    impl_->error.store(nullptr);
    impl_->state.store(State::WaitingForWiFi);
    if (xTaskCreate(Impl::taskEntry, "openvpn", 18432, impl_, 1, &impl_->task) != pdPASS) {
        impl_->task = nullptr;
        activeOwner.store(nullptr);
        impl_->state.store(State::Error);
        return impl_->fail("Insufficient heap for the OpenVPN worker");
    }
    return true;
}
void ESP32OpenVPN::end() {
    if (impl_ && impl_->task) {
        impl_->stopping.store(true);
        xSemaphoreTake(impl_->done, portMAX_DELAY);
        impl_->task = nullptr;
        void* expected = this;
        activeOwner.compare_exchange_strong(expected, nullptr);
    }
    if (control_) control_->deactivate();
    if (impl_) { impl_->state.store(State::Stopped); impl_->config = {}; }
}
bool ESP32OpenVPN::connected() const { return control_ && control_->active(); }
ESP32OpenVPN::State ESP32OpenVPN::state() const { return impl_ ? impl_->state.load() : State::Error; }
const char* ESP32OpenVPN::lastError() const {
    return impl_ && impl_->done && control_ && control_->valid() ? impl_->error.load() : "Insufficient heap for OpenVPN";
}
IPAddress ESP32OpenVPN::localIP() const { return IPAddress(impl_ ? impl_->local.addr : 0); }
IPAddress ESP32OpenVPN::peerIP() const { return IPAddress(impl_ ? impl_->peer.addr : 0); }
