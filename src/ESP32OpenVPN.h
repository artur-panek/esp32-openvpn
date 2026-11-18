#pragma once

#include <Arduino.h>
#include <Client.h>
#include <memory>

namespace esp32_openvpn_detail { class TcpControl; }

// One active tunnel per ESP32. The application owns Wi-Fi and the system clock.
class ESP32OpenVPN {
public:
    struct Config {
        const char* endpointIp = nullptr;
        uint16_t endpointPort = 1194;
        const char* serverName = nullptr;
        const char* caPem = nullptr;
        const char* certPem = nullptr;
        const char* privateKeyPem = nullptr;
        const char* tlsAuthKey = nullptr;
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

    // Starts a background worker. Config strings must remain valid until end().
    // true means started, not yet authenticated. Call begin/end from one task.
    bool begin(const Config& config);
    // Waits for the worker to close sockets, remove the route and exit.
    void end();
    bool connected() const;
    State state() const;
    const char* lastError() const;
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

    int connect(uint16_t port, uint32_t timeoutMs = 5000);
    int connect(IPAddress ip, uint16_t port) override;
    int connect(const char* host, uint16_t port) override;
    void setConnectionTimeout(uint32_t milliseconds);
    size_t write(uint8_t byte) override;
    size_t write(const uint8_t* buffer, size_t size) override;
    using Print::write;
    int available() override;
    int read() override;
    int read(uint8_t* buffer, size_t size) override;
    int peek() override;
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
