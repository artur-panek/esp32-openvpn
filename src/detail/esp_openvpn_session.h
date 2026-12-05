#pragma once

#include <stddef.h>
#include <stdint.h>

namespace esp_openvpn {

struct Config {
    const char* caPem;
    const char* certPem;
    const char* keyPem;
    const char* tlsAuthKey;
    const char* serverName;
    const char* localIp;
    const char* remoteIp;
};

struct Callbacks {
    void* context;
    bool (*sendUdp)(void*, const uint8_t*, size_t);
    bool (*receiveIp)(void*, const uint8_t*, size_t);
};

// Call all methods on one task. Keep config strings alive until destroy().
// Callbacks must consume or copy their bytes before returning.
struct Session;
Session* create(const Config&, const Callbacks&);
void destroy(Session*);
bool start(Session*);
bool receive(Session*, const uint8_t*, size_t);
bool tick(Session*);
bool sendIp(Session*, const uint8_t*, size_t);
bool ready(const Session*);
// Messages have static storage so the worker can retain them after destroy().
const char* error(const Session*);

}  // namespace esp_openvpn
