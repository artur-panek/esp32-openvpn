# ESP32OpenVPN

[![Release](https://img.shields.io/github/v/release/sidelobe-labs/esp32-openvpn.svg)](https://github.com/sidelobe-labs/esp32-openvpn/releases/latest)
[![Arduino-ESP32](https://img.shields.io/badge/Arduino--ESP32-3.3.12-blue.svg)](https://github.com/espressif/arduino-esp32)
[![CI](https://github.com/sidelobe-labs/esp32-openvpn/actions/workflows/verify.yml/badge.svg?branch=main)](https://github.com/sidelobe-labs/esp32-openvpn/actions/workflows/verify.yml)
[![Original code: MIT](https://img.shields.io/badge/original%20code-MIT-brightgreen.svg)](LICENSE)

OpenVPN client for the original ESP32 using the Arduino-ESP32 framework **3.3.12**. Provides TCP connections to one private IPv4 peer. Wi-Fi must be in station mode and supply the default route.

Maintained by [Sidelobe Labs](https://sidelobe.dev). The initial implementation was written by Artur Panek.

The first working version came out of a university project: an ESP32 needed to reach a service on a private network. The VPN client was separated from that application so it could be reused on other devices and projects.

The optional Eduroam example uses [ESP32Eduroam](https://github.com/artur-panek/esp32-eduroam), a separate library maintained outside this repository.

## Installation

### PlatformIO

Add the library to the application's `platformio.ini`:

```ini
[env:esp32]
platform = platformio/espressif32 @ 8.0.0
platform_packages =
    platformio/framework-arduinoespressif32 @ 4.30312.261116
    platformio/framework-arduinoespressif32-esp32-libs @ 3.3.12
board = esp32doit-devkit-v1
framework = arduino
board_build.partitions = partitions.csv
lib_deps = https://github.com/sidelobe-labs/esp32-openvpn.git#v1.0.1
```

Copy [partitions.csv](examples/Basic/partitions.csv) to the project root. The first build uses Python 3 and Git to fetch and patch the pinned headers. To build the included [Basic sketch](examples/Basic/Basic.ino), run `pio run -e basic` in this repository. For the [Eduroam sketch](examples/Eduroam/Eduroam.ino), clone [ESP32Eduroam](https://github.com/artur-panek/esp32-eduroam) alongside this repository and run `pio run -d examples/Eduroam`.

### Arduino IDE

1. In Boards Manager, install **esp32 by Espressif Systems 3.3.12**. Select **ESP32 Dev Module** and **Huge APP (3MB No OTA/1MB SPIFFS)** for a board with 4 MB flash.
2. Download [ESP32OpenVPN-1.0.1.zip](https://github.com/sidelobe-labs/esp32-openvpn/releases/download/v1.0.1/ESP32OpenVPN-1.0.1.zip) and install it through **Sketch → Include Library → Add .ZIP Library**. Use the release ZIP rather than GitHub's source archive; the release includes the required upstream headers.
3. Open **File → Examples → ESP32OpenVPN → Basic** and save a copy. Keep `build_opt.h` and `partitions.csv` beside the sketch. The **Eduroam** example also requires [ESP32Eduroam](https://github.com/artur-panek/esp32-eduroam).

## Configure the examples

Copy `secrets.example.h` to `secrets.h` in the sketch directory and set the Wi-Fi credentials. For Eduroam, use the CA and RADIUS name from your institution's profile. If the board has no current clock before joining eduroam, generate the bootstrap timestamp shortly before flashing:

```sh
python3 tools/bootstrap_time.py --output examples/Eduroam/time_config.h
```

The [server configuration](server/README.md) provisions one peer and an HTTP health endpoint. Import the CA certificate (`ca.crt`), client certificate (`client.crt`), unencrypted client private key (`client.key`) and shared `tls-auth` key (`ta.key`):

```sh
python3 tools/import_openvpn.py /path/to/profile --endpoint 203.0.113.10 \
    --name esp-vpn-server --header examples/Basic/openvpn.secrets.h
```

Use your server's IPv4 address and certificate common name. Set the output paths to the sketch you will flash.

## Server profile and routing

- UDP over IPv4, TLS 1.2, mutual certificate authentication, and `tls-auth` with SHA-256 and client key direction 1. The client verifies the CA chain, certificate dates, digital-signature key usage, TLS server extended key usage and exact certificate common name.
- The server must push `topology subnet`, the configured local address with a subnet mask covering the peer, a peer ID and AES-128-GCM or AES-256-GCM. It must negotiate TLS exporter keys (`tls-ekm`). If supplied, `route-gateway` must equal the configured peer.
- The tunnel has MTU 1280. Only the peer gets a /32 route. Pushed routes, DNS and keepalive settings are ignored. Redirects and compression are rejected. The tunnel addresses must be distinct from the endpoint, outside the Wi-Fi subnet and clear of its DNS server addresses.
- The library accepts a fixed profile through `Config`. It has no `.ovpn` parser, username/password VPN authentication, `tls-crypt`, TCP transport or IPv6 support.

## How it works

OpenVPN 3 Core handles the handshake and encrypted data channel. An ESP32-specific layer connects it to UDP transport, mbedTLS and a background worker. Decrypted IPv4 packets pass through a dedicated [lwIP network interface](src/detail/openvpn_netif.cpp).

Only the configured private peer gets a `/32` route; Wi-Fi keeps the normal default route. [`ESP32OpenVPNClient`](src/ESP32OpenVPNClient.cpp) binds its TCP sockets to the tunnel interface and rejects other destinations. If the tunnel drops, those sockets close instead of falling back to Wi-Fi.

It's deliberately a one-peer TCP client, not a general-purpose VPN router.

## API

The public interface is in [`ESP32OpenVPN.h`](src/ESP32OpenVPN.h). Start Wi-Fi and SNTP (`configTime(...)`) before calling `begin()`. The worker waits for a station IP and an observed SNTP update. Set `Config::trustedClock = true` if the application has already set the system clock from a trusted source such as an RTC. Both modes require a clock at or after 2024-01-01 UTC and check certificate validity during TLS.

| `Config` field | Value |
| --- | --- |
| `endpointIp`, `endpointPort` | Server's numeric IPv4 address and UDP port; port defaults to 1194. |
| `serverName` | Exact common name in the server certificate. |
| `caPem` | Trusted CA certificate(s) in PEM format. |
| `certPem`, `privateKeyPem` | Client certificate and unencrypted private key in PEM format. |
| `tlsAuthKey` | OpenVPN static key for `tls-auth`, with client key direction 1. |
| `localIp`, `peerIp` | Tunnel IPv4 addresses; default to `10.78.0.2` and `10.78.0.1`. |
| `trustedClock` | Defaults to `false`; waits for an observed SNTP update. |

```cpp
#include <ESP32OpenVPN.h>
#include "openvpn.secrets.h"

ESP32OpenVPN vpn;
ESP32OpenVPNClient peer(vpn);

bool startVpn() {
    ESP32OpenVPN::Config cfg;
    cfg.endpointIp = ovpnSettings::endpointIp;
    cfg.endpointPort = ovpnSettings::endpointPort;
    cfg.serverName = ovpnSettings::serverName;
    cfg.caPem = ovpnSettings::ca;
    cfg.certPem = ovpnSettings::cert;
    cfg.privateKeyPem = ovpnSettings::key;
    cfg.tlsAuthKey = ovpnSettings::tlsAuth;
    cfg.localIp = ovpnSettings::localIp;
    cfg.peerIp = ovpnSettings::serverIp;
    return vpn.begin(cfg);
}
```

The `Config` object can be local to `setup()`. Its strings must stay valid and unchanged until `end()` returns.

- `begin(cfg)` returns true once the worker starts. One VPN can run per device. Calling it while active returns false and leaves the worker running. `connected()` checks whether the authenticated tunnel and peer route are usable.
- `state()` distinguishes startup errors (`Error`) from failed sessions the worker will retry (`Retrying`). `lastError()` returns a static diagnostic string or `nullptr`. `localIP()` and `peerIP()` report the configured addresses, retained after `end()`.
- `peer.connect(port)` opens a tunnel-bound TCP socket and returns 1 on success or 0 on failure. Up to four sockets can be open. The `IPAddress` and string overloads accept only the configured numeric IPv4 peer. `setConnectionTimeout(ms)` sets the default connect timeout (5000 ms). `connect(port, ms)` overrides it for one call.
- Use `read()`, `write()` and `stop()` through the Arduino `Client` interface. Reads are nonblocking and return `-1` when no data is available. Writes have a five-second timeout and return the bytes accepted; a failed or stalled write closes the socket. `flush()` leaves unread bytes in place.
- The worker retries failed sessions with a 5–60 s backoff. Existing sockets close when the tunnel or Wi-Fi fails. Wait for `vpn.connected()` and call `peer.connect(port)` again. The bound client never falls back to Wi-Fi.
- Call `begin()` and `end()` from one task. Use each TCP client from one task. `end()` waits for worker cleanup and closes all clients. A client that outlives its VPN stays disconnected.

## Checks

Run `sh tests/run_native.sh` for socket and clock tests, and `python3 -m unittest discover -s tests -p 'test_*.py'` for profile import. The firmware builds in CI; I haven't tested a complete VPN session on the board yet.

## License

Original code is [MIT licensed](LICENSE). Bundled headers and source patches retain their [upstream licenses](THIRD_PARTY.md).

## Reporting issues

Use [GitHub Issues](https://github.com/sidelobe-labs/esp32-openvpn/issues) for reproducible bugs. Include the board, Arduino-ESP32 version and relevant serial output. Remove credentials and private connection details before posting; never attach client keys, certificates, VPN profiles or Wi-Fi passwords.

The project is maintained on a best-effort basis and is provided without warranty. See [LICENSE](LICENSE).
