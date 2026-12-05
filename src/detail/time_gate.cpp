#include "time_gate.h"

#include <atomic>

namespace esp32_openvpn_detail {
namespace {
std::atomic<bool> observedSync{false};
constexpr std::time_t minimumTime = 1704067200; // 2024-01-01 UTC
}

bool clockReady(std::time_t now, bool syncCompleted, bool trustedClock) {
    // Check on every attempt, including after synchronization or an explicit
    // trustedClock assertion, so resetting the clock cannot bypass this floor.
    if (now < minimumTime) return false;
    if (syncCompleted) observedSync.store(true);
    return trustedClock || observedSync.load();
}

}
