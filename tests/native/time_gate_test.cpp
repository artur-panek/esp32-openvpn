#include "detail/time_gate.h"

#include <cassert>
#include <cstdio>

using esp32_openvpn_detail::clockReady;

namespace {
constexpr std::time_t minimumTime = 1704067200; // 2024-01-01 UTC
constexpr std::time_t currentTime = 1794960000;

// Model the SDK's getter: COMPLETED can be observed only once per update.
struct SyncStatus {
    bool completed = false;
    bool consume() {
        const bool result = completed;
        completed = false;
        return result;
    }
};

// Each object represents a new worker or VPN instance, sharing only the system
// clock and SDK synchronization status with its predecessor.
struct Worker {
    SyncStatus& status;
    bool ready(std::time_t now, bool trustedClock = false) {
        return clockReady(now, !trustedClock && status.consume(), trustedClock);
    }
};
}

int main() {
    SyncStatus status;
    Worker first{status};

    // A plausible timestamp alone is insufficient in the default mode.
    assert(!first.ready(currentTime));
    assert(!first.ready(minimumTime));
    assert(!first.ready(0));

    // Explicit clock trust is local to the call, never a lasting SNTP latch.
    assert(first.ready(currentTime, true));
    assert(first.ready(minimumTime, true));
    assert(!first.ready(currentTime));
    assert(!first.ready(0, true));
    assert(!first.ready(minimumTime - 1, true));
    status.completed = true;
    assert(first.ready(currentTime, true));
    assert(status.completed); // Explicit trust leaves the SDK notification alone.
    status.completed = false;
    assert(!first.ready(currentTime));

    // A completion reported while the clock is unset must not unlock TLS later.
    status.completed = true;
    assert(!first.ready(0));
    assert(!status.completed);
    assert(!first.ready(currentTime));

    // An application that consumed the getter may explicitly assert its clock.
    status.completed = true;
    assert(status.consume());
    assert(!first.ready(currentTime));
    assert(first.ready(currentTime, true));
    assert(!first.ready(currentTime));

    // A genuine observed synchronization survives the consumptive SDK getter.
    status.completed = true;
    assert(first.ready(currentTime));
    assert(!status.completed);
    assert(first.ready(currentTime));
    Worker restarted{status};
    assert(restarted.ready(currentTime));
    Worker replacement{status};
    assert(replacement.ready(currentTime));

    // The time floor still applies after the synchronization has been latched.
    assert(!replacement.ready(0));
    assert(!replacement.ready(minimumTime - 1));
    assert(!replacement.ready(0, true));
    assert(replacement.ready(minimumTime));

    std::puts("Clock gate regression passed");
}
