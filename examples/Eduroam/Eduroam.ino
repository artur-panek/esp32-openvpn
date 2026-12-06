#include <ESP32Eduroam.h>
#include <ESP32OpenVPN.h>
#include <WiFi.h>
#include "eduroam_profile.h"

#if __has_include("secrets.h")
#include "secrets.h"
#else
#include "secrets.example.h"
#endif
#if __has_include("time_config.h")
#include "time_config.h"
#else
constexpr time_t bootstrapTime = 0;
#endif
#if __has_include("openvpn.secrets.h")
#include "openvpn.secrets.h"
#else
#include "openvpn.example.h"
#endif

ESP32Eduroam eduroam;
ESP32OpenVPN vpn;
ESP32OpenVPNClient client(vpn);
bool eduroamStarted = false;
ESP32OpenVPN::State previous = ESP32OpenVPN::State::Stopped;
uint32_t lastRequest = 0;

void setup() {
    Serial.begin(115200);
    ESP32Eduroam::Config wifi;
    wifi.username = exampleSecrets::username;
    wifi.password = exampleSecrets::password;
    wifi.identity = exampleSecrets::identity;
    wifi.radiusName = eduroamProfile::serverName;
    wifi.caPem = eduroamProfile::caPem;
    wifi.bootstrapTime = bootstrapTime;
    eduroamStarted = eduroam.begin(wifi);
    if (!eduroamStarted) {
        Serial.printf("eduroam: %s\n", eduroam.lastError());
        return;
    }
    configTime(0, 0, "time.cloudflare.com", "pool.ntp.org");
    ESP32OpenVPN::Config config;
    config.endpointIp = ovpnSettings::endpointIp;
    config.endpointPort = ovpnSettings::endpointPort;
    config.serverName = ovpnSettings::serverName;
    config.caPem = ovpnSettings::ca;
    config.certPem = ovpnSettings::cert;
    config.privateKeyPem = ovpnSettings::key;
    config.tlsAuthKey = ovpnSettings::tlsAuth;
    config.localIp = ovpnSettings::localIp;
    config.peerIp = ovpnSettings::serverIp;
    if (!vpn.begin(config)) Serial.printf("OpenVPN: %s\n", vpn.lastError());
}

void loop() {
    if (eduroamStarted) eduroam.poll();
    const auto state = vpn.state();
    if (state != previous) {
        Serial.printf("OpenVPN state: %d\n", static_cast<int>(state));
        if (const char* error = vpn.lastError()) Serial.println(error);
        previous = state;
    }
    if (vpn.connected() && millis() - lastRequest >= 15000) {
        lastRequest = millis();
        if (client.connect(ovpnSettings::healthPort)) {
            client.print("GET /health HTTP/1.1\r\nHost: ");
            client.print(ovpnSettings::serverIp);
            client.print("\r\nConnection: close\r\n\r\n");
            const uint32_t started = millis();
            while (client.connected() && millis() - started < 3000) {
                eduroam.poll();
                while (client.available()) Serial.write(client.read());
                delay(5);
            }
            client.stop();
        }
    }
    delay(10);
}
