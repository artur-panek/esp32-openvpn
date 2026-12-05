#pragma once
#include <stdint.h>

// The importer writes the configured version to openvpn.secrets.h beside this sketch.
namespace ovpnSettings {
constexpr char endpointIp[] = "";
constexpr uint16_t endpointPort = 1194;
constexpr char serverName[] = "esp-vpn-server";
constexpr char localIp[] = "10.78.0.2";
constexpr char serverIp[] = "10.78.0.1";
constexpr uint16_t mtu = 1280;
constexpr uint16_t healthPort = 18765;
constexpr char ca[] = "";
constexpr char cert[] = "";
constexpr char key[] = "";
constexpr char tlsAuth[] = "";
}  // namespace ovpnSettings
