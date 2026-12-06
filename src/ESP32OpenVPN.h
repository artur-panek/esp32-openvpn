#pragma once

#include <Arduino.h>
#include <Client.h>
#include <memory>

namespace esp32_openvpn_detail { class TcpControl; }

// One active tunnel per ESP32. The application owns Wi-Fi and the system clock.
class ESP32OpenVPN {
public:
    struct Config {
        // Numeric IPv4 endpoint; hostname lookup is not supported.
        const char* endpointIp = nullptr;
        uint16_t endpointPort = 1194;
        // Exact common name in the server certificate.
        const char* serverName = nullptr;
        // PEM CA certificate(s), client certificate and unencrypted private key.
        const char* caPem = nullptr;
        const char* certPem = nullptr;
        const char* privateKeyPem = nullptr;
        // OpenVPN static tls-auth key. The client uses key direction 1.
        const char* tlsAuthKey = nullptr;
        // Tunnel addresses. Only peerIp gets a route; Wi-Fi keeps the default.
        const char* localIp = "10.78.0.2";
        const char* peerIp = "10.78.0.1";
        // Set only after the application establishes a trustworthy current UTC
        // clock (for example, a maintained RTC or previously completed SNTP).
        // false waits until this library observes a completed SNTP update.
        bool trustedClock = false;
    };
    enum class State { Stopped, WaitingForWiFi, WaitingForTime, Connecting, Connected, Retrying, Error };

    ESP32OpenVPN();
    ~ESP32OpenVPN();
    ESP32OpenVPN(const ESP32OpenVPN&) = delete;
    ESP32OpenVPN& operator=(const ESP32OpenVPN&) = delete;

    // Starts a background worker. Strings must stay valid and unchanged until end() returns.
    // true means started, not yet authenticated. Call begin/end from one task.
    // Calling begin while active returns false and leaves the worker running.
    bool begin(const Config& config);
    // Waits for the worker to close sockets, remove the route and exit.
    void end();
    // True while the authenticated tunnel and peer route are usable.
    bool connected() const;
    // Last worker state; connection loss is retried automatically.
    State state() const;
    // Most recent diagnostic, or nullptr. The returned string has static lifetime.
    const char* lastError() const;
    // Configured addresses, retained after end(); zero before configuration.
    IPAddress localIP() const;
    IPAddress peerIP() const;

private:
    struct Impl;
    Impl* impl_ = nullptr;
    std::shared_ptr<esp32_openvpn_detail::TcpControl> control_;
    friend class ESP32OpenVPNClient;
};

// Arduino Client for the configured private peer only. No DNS or Wi-Fi fallback.
// A client object is used from one application task; the VPN worker is separate.
class ESP32OpenVPNClient : public Client {
public:
    explicit ESP32OpenVPNClient(ESP32OpenVPN& vpn);
    ~ESP32OpenVPNClient() override;
    ESP32OpenVPNClient(const ESP32OpenVPNClient&) = delete;
    ESP32OpenVPNClient& operator=(const ESP32OpenVPNClient&) = delete;

    // Closes the previous socket, then connects. Returns 1 on success, 0 on failure.
    // Address overloads accept only the configured numeric IPv4 peer.
    // At most four sockets can be open across clients of this VPN.
    int connect(uint16_t port);
    int connect(uint16_t port, uint32_t timeoutMs);
    int connect(IPAddress ip, uint16_t port) override;
    int connect(const char* host, uint16_t port) override;
    // Default is 5000 ms. connect(port, timeoutMs) overrides it for one call.
    void setConnectionTimeout(uint32_t milliseconds);
    // Returns bytes accepted, possibly fewer than requested. A failed or stalled
    // write closes the socket; each write has a five-second timeout.
    size_t write(uint8_t byte) override;
    size_t write(const uint8_t* buffer, size_t size) override;
    using Print::write;
    // Number of bytes ready to read without waiting.
    int available() override;
    // Reads are nonblocking. Returns -1 when no data is available or disconnected.
    int read() override;
    // Returns bytes read, -1 if unavailable, or 0 for a zero-length request.
    int read(uint8_t* buffer, size_t size) override;
    // Next byte without consuming it, or -1 if unavailable.
    int peek() override;
    // No application transmit buffer; leaves unread bytes in place.
    void flush() override;
    void stop() override;
    uint8_t connected() override;
    operator bool() override;

private:
    std::shared_ptr<esp32_openvpn_detail::TcpControl> control_;
    int slot_ = -1;
    uint32_t token_ = 0;
    uint32_t connectionTimeoutMs_ = 5000;
    int connectTo(uint32_t address, uint16_t port, uint32_t timeoutMs);
};
