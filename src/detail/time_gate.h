#pragma once

#include <ctime>

namespace esp32_openvpn_detail {

// The system clock and observed SNTP synchronization outlive VPN instances.
// A trusted clock is an explicit assertion by the application, not a latch.
bool clockReady(std::time_t now, bool syncCompleted, bool trustedClock);

}
