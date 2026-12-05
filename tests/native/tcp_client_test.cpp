// Exercise the real TCP client and control against an instrumented socket stack.
// This tests ownership/routing policy, not the ESP32 TCP stack or VPN handshake.
#include "ESP32OpenVPN.h"
#include "detail/TcpControl.h"
#include <lwip/inet.h>
#include <lwip/sockets.h>
#include <algorithm>
#include <cassert>
#include <cerrno>
#include <cstring>
#include <functional>
#include <iostream>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace {
uint32_t clockMs = 0;
int mutexDepth = 0;
int coreDepth = 0;
std::atomic<uint32_t> wifiGeneration{1};
bool interfaceRegistered = true;
bool peerRouteValid = true;
bool connectsReady = true;
bool blockWrites = false;
size_t writeLimit = 10000;
int created = 0;
int closed = 0;
int connectCalls = 0;
int lastCreated = -1;
std::function<void()> onDelay;
netif tunnel{};
struct Socket {
    bool closeBudgetSet = false;
    bool nonblocking = false;
    bool boundDevice = false;
    bool boundLocal = false;
    bool eof = false;
    std::string input;
    std::string output;
};
std::map<int, Socket> sockets;

uint32_t address(const char* value) {
    in_addr parsed{};
    assert(inet_pton(AF_INET, value, &parsed) == 1);
    return parsed.s_addr;
}
void locked() { assert(mutexDepth == 1); }
Socket& socketAt(int fd) {
    locked();
    const auto found = sockets.find(fd);
    assert(found != sockets.end());
    return found->second;
}
void reset() {
    assert(sockets.empty());
    assert(mutexDepth == 0 && coreDepth == 0);
    clockMs = 0;
    wifiGeneration = 1;
    interfaceRegistered = peerRouteValid = connectsReady = true;
    blockWrites = false;
    writeLimit = 10000;
    created = closed = connectCalls = 0;
    lastCreated = -1;
    onDelay = {};
    tunnel = {{address("10.78.0.2")}, {address("10.78.0.1")}, true, true};
}
ESP32OpenVPN::Config config() { return {}; }
void run(const char* name, const std::function<void()>& test) {
    reset();
    test();
    assert(sockets.empty());
    assert(created == closed);
    std::cout << "PASS " << name << '\n';
}
} // namespace

struct FakeMutex { std::mutex value; };
SemaphoreHandle_t xSemaphoreCreateMutex() { return new FakeMutex; }
int xSemaphoreTake(SemaphoreHandle_t mutex, uint32_t wait) {
    assert(wait == portMAX_DELAY);
    assert(mutexDepth == 0);
    mutex->value.lock();
    ++mutexDepth;
    return pdTRUE;
}
void xSemaphoreGive(SemaphoreHandle_t mutex) {
    assert(mutexDepth == 1);
    --mutexDepth;
    mutex->value.unlock();
}
void vSemaphoreDelete(SemaphoreHandle_t mutex) {
    assert(mutexDepth == 0);
    delete mutex;
}
uint32_t millis() { return clockMs; }
void delay(uint32_t milliseconds) {
    // A worker may deactivate the interface while a client is waiting.
    assert(mutexDepth == 0 && coreDepth == 0);
    clockMs += milliseconds;
    if (onDelay) onDelay();
}
void fakeLockCore() { assert(coreDepth == 0); ++coreDepth; }
void fakeUnlockCore() { assert(coreDepth == 1); --coreDepth; }
netif* netif_find(const char* name) {
    assert(coreDepth == 1);
    return interfaceRegistered && std::strcmp(name, "ov2") == 0 ? &tunnel : nullptr;
}
netif* ip4_route(const ip4_addr_t* destination) {
    assert(coreDepth == 1);
    assert(destination->addr == tunnel.gateway.addr);
    return interfaceRegistered && peerRouteValid ? &tunnel : nullptr;
}
int lwip_socket(int domain, int type, int protocol) {
    locked();
    assert(domain == AF_INET && type == SOCK_STREAM && protocol == IPPROTO_TCP);
    int fd = 3;
    while (sockets.count(fd)) ++fd;
    sockets.emplace(fd, Socket{});
    ++created;
    lastCreated = fd;
    return fd;
}
int lwip_fcntl(int fd, int command, int value) {
    assert(command == F_SETFL && value == O_NONBLOCK);
    socketAt(fd).nonblocking = true;
    return 0;
}
int lwip_setsockopt(int fd, int level, int option, const void* value, socklen_t length) {
    auto& socket = socketAt(fd);
    assert(level == SOL_SOCKET);
    if (option == SO_SNDTIMEO) {
        assert(length == sizeof(timeval));
        const auto* timeout = static_cast<const timeval*>(value);
        assert(timeout->tv_sec == 0 && timeout->tv_usec == 1000);
        socket.closeBudgetSet = true;
        return 0;
    }
    assert(option == SO_BINDTODEVICE);
    assert(length == sizeof(ifreq));
    assert(std::strcmp(static_cast<const ifreq*>(value)->ifr_name, "ov2") == 0);
    socket.boundDevice = true;
    return 0;
}
int lwip_bind(int fd, const sockaddr* raw, socklen_t length) {
    auto& socket = socketAt(fd);
    assert(length == sizeof(sockaddr_in));
    const auto* local = reinterpret_cast<const sockaddr_in*>(raw);
    assert(local->sin_family == AF_INET && local->sin_addr.s_addr == tunnel.address.addr);
    assert(local->sin_port == 0);
    socket.boundLocal = true;
    return 0;
}
int lwip_connect(int fd, const sockaddr* raw, socklen_t length) {
    auto& socket = socketAt(fd);
    assert(socket.closeBudgetSet && socket.nonblocking && socket.boundDevice && socket.boundLocal);
    assert(length == sizeof(sockaddr_in));
    const auto* peer = reinterpret_cast<const sockaddr_in*>(raw);
    assert(peer->sin_family == AF_INET && peer->sin_addr.s_addr == tunnel.gateway.addr);
    assert(peer->sin_port != 0);
    ++connectCalls;
    errno = EINPROGRESS;
    return -1;
}
int lwip_select(int count, fd_set* reads, fd_set* writes, fd_set* errors, timeval* timeout) {
    locked();
    assert(!reads && writes && errors && timeout);
    assert(timeout->tv_sec == 0 && timeout->tv_usec == 0);
    assert(FD_ISSET(count - 1, writes) && FD_ISSET(count - 1, errors));
    socketAt(count - 1);
    return connectsReady ? 1 : 0;
}
int lwip_getsockopt(int fd, int level, int option, void* value, socklen_t* length) {
    socketAt(fd);
    assert(level == SOL_SOCKET && option == SO_ERROR && *length == sizeof(int));
    *static_cast<int*>(value) = 0;
    return 0;
}
int lwip_send(int fd, const void* buffer, size_t size, int flags) {
    auto& socket = socketAt(fd);
    assert(socket.nonblocking && flags == 0);
    if (blockWrites) { errno = EAGAIN; return -1; }
    const auto count = std::min(size, writeLimit);
    socket.output.append(static_cast<const char*>(buffer), count);
    return static_cast<int>(count);
}
int lwip_recv(int fd, void* buffer, size_t size, int flags) {
    auto& socket = socketAt(fd);
    assert(socket.nonblocking && (flags == 0 || flags == MSG_PEEK));
    if (socket.input.empty()) {
        if (socket.eof) return 0;
        errno = EAGAIN;
        return -1;
    }
    const auto count = std::min(size, socket.input.size());
    std::memcpy(buffer, socket.input.data(), count);
    if (!(flags & MSG_PEEK)) socket.input.erase(0, count);
    return static_cast<int>(count);
}
int lwip_ioctl(int fd, long command, void* value) {
    auto& socket = socketAt(fd);
    assert(command == FIONREAD);
    *static_cast<int*>(value) = static_cast<int>(socket.input.size());
    return 0;
}
int lwip_close(int fd) {
    socketAt(fd);
    // A bound netif must remain registered until every socket is closed.
    assert(interfaceRegistered);
    sockets.erase(fd);
    ++closed;
    return 0;
}

// Minimal owner shim: activate the real TcpControl as the protocol worker does.
// This shim does not exercise the protocol worker or the OpenVPN handshake.
ESP32OpenVPN::ESP32OpenVPN() : control_(std::make_shared<esp32_openvpn_detail::TcpControl>()) {}
ESP32OpenVPN::~ESP32OpenVPN() { end(); }
bool ESP32OpenVPN::begin(const Config&) {
    control_->activate(tunnel.address.addr, tunnel.gateway.addr, "ov2", &wifiGeneration, wifiGeneration.load());
    return control_->active();
}
void ESP32OpenVPN::end() { control_->deactivate(); }
bool ESP32OpenVPN::connected() const { return control_->active(); }

int main() {
    run("only the configured numeric peer is accepted", [] {
        ESP32OpenVPN vpn;
        assert(vpn.begin(config()));
        ESP32OpenVPNClient client(vpn);
        assert(!client.connect("private.example", 80));
        assert(!client.connect("10.78.0.10", 80));
        assert(!client.connect("0.0.0.0", 80));
        assert(!client.connect(nullptr, 80));
        assert(!client.connect(IPAddress(address("10.78.0.10")), 80));
        assert(!client.connect(IPAddress(0), 80));
        assert(!client.connect(IPAddress(address("10.78.0.1"), IPv6), 80));
        assert(!client.connect(static_cast<uint16_t>(0)));
        assert(created == 0 && connectCalls == 0);
        assert(client.connect("10.78.0.1", 80));
        assert(connectCalls == 1);
    });
    run("four bounded slots and reuse after stop", [] {
        ESP32OpenVPN vpn;
        assert(vpn.begin(config()));
        std::vector<std::unique_ptr<ESP32OpenVPNClient>> clients;
        for (int i = 0; i < 5; ++i) clients.emplace_back(new ESP32OpenVPNClient(vpn));
        for (int i = 0; i < 4; ++i) assert(clients[i]->connect(80));
        assert(!clients[4]->connect(80));
        assert(created == 4);
        clients[1]->stop();
        assert(clients[4]->connect(80));
        assert(sockets.size() == 4);
    });
    run("stale slot and descriptor cannot affect a new client", [] {
        ESP32OpenVPN vpn;
        assert(vpn.begin(config()));
        ESP32OpenVPNClient stale(vpn);
        assert(stale.connect(80));
        const int oldFd = lastCreated;
        vpn.end();
        assert(sockets.empty());
        assert(vpn.begin(config()));
        ESP32OpenVPNClient current(vpn);
        assert(current.connect(80));
        assert(lastCreated == oldFd); // Both the slot and fd have been reused.
        assert(!stale.connected());
        assert(stale.write(static_cast<uint8_t>('x')) == 0);
        assert(stale.read() == -1 && stale.available() == 0 && stale.peek() == -1);
        stale.stop();
        assert(current.connected() && sockets.size() == 1);
        assert(current.write(static_cast<uint8_t>('y')) == 1);
        assert(sockets.at(oldFd).output == "y");
    });
    run("Wi-Fi generation change closes before another send", [] {
        ESP32OpenVPN vpn;
        assert(vpn.begin(config()));
        ESP32OpenVPNClient client(vpn);
        assert(client.connect(80));
        ++wifiGeneration;
        assert(!vpn.connected());
        assert(client.write(static_cast<uint8_t>('x')) == 0);
        assert(sockets.empty());
        assert(!client.connect(80));
        assert(vpn.begin(config()));
        assert(client.connect(80));
    });
    run("deactivate closes before netif removal", [] {
        ESP32OpenVPN vpn;
        assert(vpn.begin(config()));
        ESP32OpenVPNClient first(vpn), second(vpn);
        assert(first.connect(80) && second.connect(80));
        vpn.end();
        assert(sockets.empty() && closed == 2);
        interfaceRegistered = false;
        assert(!first.connected() && !second.connected());
        first.stop();
        second.stop();
    });
    run("client safely outlives owner", [] {
        auto vpn = std::unique_ptr<ESP32OpenVPN>(new ESP32OpenVPN);
        assert(vpn->begin(config()));
        ESP32OpenVPNClient client(*vpn);
        assert(client.connect(80));
        vpn.reset();
        interfaceRegistered = false;
        assert(!client.connected());
        assert(!client.connect(80));
        assert(client.write(static_cast<uint8_t>('x')) == 0);
        assert(client.read() == -1);
        client.stop();
    });
    run("route change fails closed", [] {
        ESP32OpenVPN vpn;
        assert(vpn.begin(config()));
        ESP32OpenVPNClient client(vpn);
        assert(client.connect(80));
        peerRouteValid = false;
        assert(!vpn.connected());
        assert(client.write(static_cast<uint8_t>('x')) == 0);
        assert(sockets.empty());
        assert(!client.connect(80));
    });
    run("connect timeout waits outside the socket mutex", [] {
        ESP32OpenVPN vpn;
        assert(vpn.begin(config()));
        ESP32OpenVPNClient client(vpn);
        connectsReady = false;
        assert(!client.connect(80, 12));
        assert(clockMs == 12 && sockets.empty());
        client.setConnectionTimeout(7);
        assert(!client.connect("10.78.0.1", 80));
        assert(clockMs == 19 && sockets.empty());
        assert(!client.connect(80));
        assert(clockMs == 26 && sockets.empty());
        assert(!client.connect(80, 2));
        assert(clockMs == 28 && sockets.empty());
    });
    run("worker may deactivate while connect waits", [] {
        ESP32OpenVPN vpn;
        assert(vpn.begin(config()));
        ESP32OpenVPNClient client(vpn);
        connectsReady = false;
        onDelay = [&] { vpn.end(); interfaceRegistered = false; };
        assert(!client.connect(80, 12));
        assert(clockMs == 1 && sockets.empty());
    });
    run("stalled write is bounded and partial writes are reported", [] {
        ESP32OpenVPN vpn;
        assert(vpn.begin(config()));
        ESP32OpenVPNClient client(vpn);
        assert(client.connect(80));
        const uint8_t data[] = {'a', 'b', 'c', 'd'};
        writeLimit = 2;
        onDelay = [] { blockWrites = true; };
        assert(client.write(data, sizeof(data)) == 2);
        assert(clockMs == 5000 && sockets.empty());
        assert(!client.connected());
    });
    run("reads do not wait or discard buffered data", [] {
        ESP32OpenVPN vpn;
        assert(vpn.begin(config()));
        ESP32OpenVPNClient client(vpn);
        assert(client.connect(IPAddress(address("10.78.0.1")), 80));
        sockets.at(lastCreated).input = "abc";
        assert(client.available() == 3 && client.peek() == 'a');
        client.flush();
        assert(client.available() == 3 && client.connected());
        assert(client.read() == 'a');
        uint8_t response[2];
        assert(client.read(response, sizeof(response)) == 2);
        assert(response[0] == 'b' && response[1] == 'c');
        assert(client.read() == -1 && client.peek() == -1 && client.connected());
        sockets.at(lastCreated).eof = true;
        assert(!client.connected());
        assert(clockMs == 0 && sockets.empty());
    });
}
