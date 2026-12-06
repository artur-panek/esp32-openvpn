#include "ESP32OpenVPN.h"
#include "detail/TcpControl.h"

#include <cerrno>
#include <climits>
#include <cstring>
#include <lwip/inet.h>
#include <lwip/sockets.h>

using esp32_openvpn_detail::TcpControl;

namespace {
constexpr uint32_t writeTimeoutMs = 5000;
uint32_t boundedTimeout(uint32_t timeout) { return timeout > INT32_MAX ? INT32_MAX : timeout; }
bool wouldBlock() { return errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR; }
}

ESP32OpenVPNClient::ESP32OpenVPNClient(ESP32OpenVPN& vpn) : control_(vpn.control_) {}
ESP32OpenVPNClient::~ESP32OpenVPNClient() { stop(); }

void ESP32OpenVPNClient::setConnectionTimeout(uint32_t milliseconds) {
    connectionTimeoutMs_ = boundedTimeout(milliseconds);
}

int ESP32OpenVPNClient::connect(uint16_t port) {
    return connectTo(0, port, connectionTimeoutMs_);
}

int ESP32OpenVPNClient::connect(uint16_t port, uint32_t timeoutMs) {
    return connectTo(0, port, boundedTimeout(timeoutMs));
}

int ESP32OpenVPNClient::connect(IPAddress ip, uint16_t port) {
    if (ip.type() != IPv4 || !static_cast<uint32_t>(ip)) { stop(); return 0; }
    return connectTo(static_cast<uint32_t>(ip), port, connectionTimeoutMs_);
}

int ESP32OpenVPNClient::connect(const char* host, uint16_t port) {
    in_addr address{};
    // Resolve no hostnames: a DNS lookup must never redirect the private socket.
    if (!host || inet_pton(AF_INET, host, &address) != 1 || !address.s_addr) { stop(); return 0; }
    return connectTo(address.s_addr, port, connectionTimeoutMs_);
}

int ESP32OpenVPNClient::connectTo(uint32_t address, uint16_t port, uint32_t timeoutMs) {
    stop();
    if (!control_ || !port) return 0;
    const uint32_t began = millis();
    {
        TcpControl::Guard guard(*control_);
        if (!guard || !control_->routeReadyLocked() || (address && address != control_->peer_) ||
            control_->nextToken_ == UINT32_MAX) return 0;
        int freeSlot = -1;
        for (int i = 0; i < 4; ++i) {
            if (control_->slots_[i].fd < 0) { freeSlot = i; break; }
        }
        if (freeSlot < 0) return 0;
        const int fd = lwip_socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        if (fd < 0) return 0;
        // lwIP's close retry also uses SO_SNDTIMEO. Without a positive value,
        // close can hold this mutex for its default 20-second retry budget.
        // Its polling interval still determines the actual close latency.
        timeval closeBudget{};
        closeBudget.tv_usec = 1000;
        ifreq device{};
        std::strcpy(device.ifr_name, control_->interfaceName_);
        sockaddr_in local{};
        local.sin_family = AF_INET;
        local.sin_addr.s_addr = control_->local_;
        if (lwip_setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &closeBudget, sizeof(closeBudget)) < 0 ||
            lwip_fcntl(fd, F_SETFL, O_NONBLOCK) < 0 ||
            lwip_setsockopt(fd, SOL_SOCKET, SO_BINDTODEVICE, &device, sizeof(device)) < 0 ||
            lwip_bind(fd, reinterpret_cast<const sockaddr*>(&local), sizeof(local)) < 0 ||
            !control_->routeReadyLocked()) {
            lwip_close(fd);
            return 0;
        }
        auto& socket = control_->slots_[freeSlot];
        socket.fd = fd;
        socket.token = ++control_->nextToken_;
        slot_ = freeSlot;
        token_ = socket.token;
        sockaddr_in peer{};
        peer.sin_family = AF_INET;
        peer.sin_port = htons(port);
        peer.sin_addr.s_addr = control_->peer_;
        const int result = lwip_connect(fd, reinterpret_cast<const sockaddr*>(&peer), sizeof(peer));
        if (result == 0 && control_->activeLocked()) {
            socket.connected = true;
            return 1;
        }
        if (result == 0 || (errno != EINPROGRESS && errno != EWOULDBLOCK)) {
            control_->closeLocked(socket);
            slot_ = -1;
            token_ = 0;
            return 0;
        }
    }
    for (;;) {
        bool failed = false;
        {
            TcpControl::Guard guard(*control_);
            auto* socket = guard ? control_->socketLocked(slot_, token_) : nullptr;
            if (!socket) { slot_ = -1; token_ = 0; return 0; }
            fd_set writable, errors;
            FD_ZERO(&writable);
            FD_ZERO(&errors);
            FD_SET(socket->fd, &writable);
            FD_SET(socket->fd, &errors);
            timeval immediate{};
            const int ready = lwip_select(socket->fd + 1, nullptr, &writable, &errors, &immediate);
            if (ready > 0) {
                int error = 0;
                socklen_t size = sizeof(error);
                if (lwip_getsockopt(socket->fd, SOL_SOCKET, SO_ERROR, &error, &size) == 0 &&
                    error == 0 && control_->activeLocked()) {
                    socket->connected = true;
                    return 1;
                }
                failed = true;
            } else if (ready < 0 && errno != EINTR) failed = true;
            if (failed || millis() - began >= timeoutMs) {
                control_->closeLocked(*socket);
                slot_ = -1;
                token_ = 0;
                return 0;
            }
        }
        delay(1);
    }
}

size_t ESP32OpenVPNClient::write(uint8_t byte) { return write(&byte, 1); }

size_t ESP32OpenVPNClient::write(const uint8_t* buffer, size_t size) {
    if (!control_ || !buffer || !size) return 0;
    size_t sent = 0;
    const uint32_t began = millis();
    while (sent < size) {
        {
            TcpControl::Guard guard(*control_);
            auto* socket = guard ? control_->socketLocked(slot_, token_) : nullptr;
            if (!socket || !socket->connected) return sent;
            const size_t count = size - sent > INT_MAX ? INT_MAX : size - sent;
            const int result = lwip_send(socket->fd, buffer + sent, count, 0);
            if (result > 0) sent += static_cast<size_t>(result);
            else if (result == 0 || !wouldBlock()) {
                control_->closeLocked(*socket);
                return sent;
            }
            if (sent == size) return sent;
            if (millis() - began >= writeTimeoutMs) {
                // A partial write is returned to the caller; do not keep a
                // stalled connection alive for another unbounded request.
                control_->closeLocked(*socket);
                return sent;
            }
        }
        delay(1);
    }
    return sent;
}

int ESP32OpenVPNClient::available() {
    if (!control_) return 0;
    TcpControl::Guard guard(*control_);
    auto* socket = guard ? control_->socketLocked(slot_, token_) : nullptr;
    if (!socket || !socket->connected) return 0;
    int bytes = 0;
    if (lwip_ioctl(socket->fd, FIONREAD, &bytes) == 0) return bytes > 0 ? bytes : 0;
    control_->closeLocked(*socket);
    return 0;
}

int ESP32OpenVPNClient::read() {
    uint8_t byte;
    return read(&byte, 1) == 1 ? byte : -1;
}

int ESP32OpenVPNClient::read(uint8_t* buffer, size_t size) {
    if (!size) return 0;
    if (!control_ || !buffer) return -1;
    TcpControl::Guard guard(*control_);
    auto* socket = guard ? control_->socketLocked(slot_, token_) : nullptr;
    if (!socket || !socket->connected) return -1;
    const int result = lwip_recv(socket->fd, buffer, size > INT_MAX ? INT_MAX : size, 0);
    if (result > 0) return result;
    if (result == 0 || !wouldBlock()) control_->closeLocked(*socket);
    return -1;
}

int ESP32OpenVPNClient::peek() {
    if (!control_) return -1;
    TcpControl::Guard guard(*control_);
    auto* socket = guard ? control_->socketLocked(slot_, token_) : nullptr;
    if (!socket || !socket->connected) return -1;
    uint8_t byte;
    const int result = lwip_recv(socket->fd, &byte, 1, MSG_PEEK);
    if (result > 0) return byte;
    if (result == 0 || !wouldBlock()) control_->closeLocked(*socket);
    return -1;
}

void ESP32OpenVPNClient::flush() {
    // There is no application-side transmit buffer. Like NetworkClient,
    // flush does not discard unread response bytes.
}

void ESP32OpenVPNClient::stop() {
    if (control_) {
        TcpControl::Guard guard(*control_);
        if (guard && slot_ >= 0 && slot_ < 4 && token_ &&
            control_->slots_[slot_].token == token_) control_->closeLocked(control_->slots_[slot_]);
    }
    slot_ = -1;
    token_ = 0;
}

uint8_t ESP32OpenVPNClient::connected() {
    if (!control_) return 0;
    TcpControl::Guard guard(*control_);
    auto* socket = guard ? control_->socketLocked(slot_, token_) : nullptr;
    if (!socket || !socket->connected) return 0;
    uint8_t byte;
    const int result = lwip_recv(socket->fd, &byte, 1, MSG_PEEK);
    if (result > 0 || (result < 0 && wouldBlock())) return 1;
    control_->closeLocked(*socket);
    return 0;
}

ESP32OpenVPNClient::operator bool() { return connected(); }
