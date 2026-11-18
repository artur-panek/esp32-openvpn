#include <ESP32OpenVPN.h>
#include <WiFi.h>

#if __has_include("secrets.h")
#include "secrets.h"
#else
#include "secrets.example.h"
#endif
#if __has_include("openvpn.secrets.h")
#include "openvpn.secrets.h"
#else
#include "openvpn.example.h"
#endif

ESP32OpenVPN vpn;
ESP32OpenVPNClient client(vpn);
ESP32OpenVPN::State previous = ESP32OpenVPN::State::Stopped;
uint32_t lastRequest = 0;

void setup() {
    Serial.begin(115200);
    if (!*wifiSettings::ssid) {
        Serial.println("Copy secrets.example.h to secrets.h and enter your Wi-Fi settings.");
        return;
    }
    WiFi.mode(WIFI_STA);
    WiFi.setAutoReconnect(true);
    WiFi.begin(wifiSettings::ssid, wifiSettings::password);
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
                while (client.available()) Serial.write(client.read());
                delay(5);
            }
            client.stop();
        }
    }
    delay(10);
}
