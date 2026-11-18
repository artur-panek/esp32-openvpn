# ESP32OpenVPN

OpenVPN client for ESP32 with a TCP interface for private tunnel traffic.

Use it with ordinary Wi-Fi or with [ESP32Eduroam](https://github.com/artur-panek/esp32-eduroam). Wi-Fi authentication stays in the application or Wi-Fi library. OpenVPN runs in its own task, so it can keep moving packets while your application waits for a TCP response.

Uses OpenVPN 3 Core for the VPN protocol and adds ESP32 networking and an Arduino `Client` interface.

## Supported setup

Version 0.1.0 is a pre-release.

| | Supported setup |
| --- | --- |
| Hardware | Original ESP32 |
| Framework | Arduino-ESP32 3.3.12 |
| Build tools | PlatformIO and Arduino IDE |

The bundled build configurations pin this framework version. Other chips and core versions stop at a compile-time check until their networking and TLS integration have been verified.

- OpenVPN over IPv4 UDP, with a numeric endpoint address.
- Client certificate, private key, CA, expected server certificate CN and `tls-auth` key with client direction 1.
- TLS 1.2; AES-128-GCM or AES-256-GCM data encryption; SHA-256 control authentication.
- One configured private peer, reached through a `/32` route with MTU 1280.
- Up to four TCP connections through `ESP32OpenVPNClient`.
- Wi-Fi reconnection handled by the application; VPN reconnection handled by the library.

The client accepts the supported subnet topology and requires TLS exporter data keys. It rejects compression, gateway redirection and incompatible pushed settings. It does not import routes or DNS from the server. IPv6, TCP transport for OpenVPN, `tls-crypt`, username/password VPN authentication, arbitrary `.ovpn` files and a full Internet tunnel are outside this version's scope.

## PlatformIO

Clone this repository and build the basic example:

```sh
pio run -e basic
```

The first build downloads four pinned upstream dependencies and applies the ESP32 patches. Python 3 and Git must be available. The library's `library.json` registers its build script automatically.

For another project, add the repository to `lib_deps` and use the platform, framework versions and partition table from [platformio.ini](platformio.ini). Private repositories require your own GitHub access. The example partition table reserves a larger application slot on a 4 MB board and does not provide two OTA application slots.

To build the combined example, keep the `esp32-eduroam` checkout beside this checkout, then run:

```sh
pio run -d examples/Eduroam
```

## Arduino IDE

Download **ESP32OpenVPN-0.1.0.zip** from the [v0.1.0 release](https://github.com/artur-panek/esp32-openvpn/releases/tag/v0.1.0). Install **esp32 by Espressif Systems, version 3.3.12**, in Boards Manager. Import the ZIP with **Sketch → Include Library → Add .ZIP Library**.

The Verify workflow also provides an `ESP32OpenVPN` artifact. To generate the package locally:

```sh
python3 tools/package_arduino.py
```

The local command writes `dist/ESP32OpenVPN.zip`; install it using the same **Add .ZIP Library** menu. Both packages include the required upstream dependency headers, their exact revision list and their licenses. GitHub's **Source code (zip)** archive is missing those headers and is not an installable library package.

Open **File → Examples → ESP32OpenVPN → Basic** and select **ESP32 Dev Module**. Under **Tools → Partition Scheme**, choose **Huge APP (3MB No OTA/1MB SPIFFS)**. Keep `build_opt.h` and `partitions.csv` beside the sketch: they enable RTTI and provide the same 3 MiB application partition as that menu option. When starting your own sketch, copy both files and select the same partition scheme. The Arduino IDE package is compiled from source.

For the **Eduroam** example, also install the generated `ESP32Eduroam` ZIP. That library's own packaging instructions explain its certificate-verification archive. Downloading its source ZIP is not equivalent to installing its generated package.

## Configure an example

For **Basic**, copy `examples/Basic/secrets.example.h` to `secrets.h` in the same directory and enter your Wi-Fi credentials.

For **Eduroam**, copy its `secrets.example.h` to `secrets.h` instead. The bundled trust profile is for Thomas More. Use your institution's CA, RADIUS server name and identity settings when connecting elsewhere. Prepare an explicit UTC clock bootstrap from a computer whose clock you trust:

```sh
python3 tools/bootstrap_time.py
```

This writes `examples/Eduroam/time_config.h`. Regenerate it before flashing. Alternatively, set a trustworthy clock in the application before starting eduroam. By default, the VPN separately waits for a completed SNTP synchronization over Wi-Fi before beginning TLS; see [Clock](#clock) for applications that already maintain the system clock.

The [server example](server/README.md) creates a matching one-client OpenVPN service and a private HTTP health endpoint. It permits only TCP port 18765 inside that demonstration tunnel; another application needs a matching server policy.

Import a credential directory containing `ca.crt`, `client.crt`, `client.key` and `ta.key`:

```sh
python3 tools/import_openvpn.py /path/to/client-profile \
  --endpoint 203.0.113.10 --name esp-vpn-server
```

Replace the documentation address with your server's reachable IPv4 address. The importer validates the certificate/key pair and writes `examples/Basic/openvpn.secrets.h` atomically. For the combined example, add `--header examples/Eduroam/openvpn.secrets.h`. Generated credentials are ignored by Git and excluded from the Arduino package.

## API

```cpp
#include <ESP32OpenVPN.h>

ESP32OpenVPN vpn;
ESP32OpenVPNClient client(vpn);

// After arranging Wi-Fi and calling configTime(...):
ESP32OpenVPN::Config config;
config.endpointIp = serverAddress;
config.serverName = expectedCertificateName;
config.caPem = ca;
config.certPem = clientCertificate;
config.privateKeyPem = clientKey;
config.tlsAuthKey = controlKey;
config.localIp = "10.78.0.2";
config.peerIp = "10.78.0.1";

vpn.begin(config);

// Later, from the application task:
if (vpn.connected() && client.connect(18765)) {
    client.print("GET /health HTTP/1.1\r\nHost: 10.78.0.1\r\nConnection: close\r\n\r\n");
    // Read the response, then:
    client.stop();
}
```

Keep every configuration string alive and unchanged until `vpn.end()`. A successful `begin()` means the worker started. `connected()` means the authenticated tunnel is ready for traffic.

| Method | Behavior |
| --- | --- |
| `vpn.begin(config)` | Validates configuration and starts the worker. One active VPN instance is allowed. |
| `vpn.connected()` | Reports whether the tunnel is ready and still belongs to the current Wi-Fi connection. |
| `vpn.state()` | Returns `Stopped`, `WaitingForWiFi`, `WaitingForTime`, `Connecting`, `Connected`, `Retrying` or `Error`. |
| `vpn.lastError()` | Returns a static diagnostic message, or `nullptr` when no error is recorded. |
| `vpn.localIP()`, `vpn.peerIP()` | Return the configured tunnel addresses. |
| `vpn.end()` | Waits for the worker to close sockets, remove the route and release the session. |
| `client.connect(port, timeoutMs)` | Opens TCP to the configured peer; the default timeout is five seconds. |
| `client.connect(ip, port)` | Accepts only the configured peer address. The hostname overload accepts numeric IPv4 text only. |
| `client.setConnectionTimeout(ms)` | Sets the timeout used by the standard Arduino `connect` overloads. |
| `client.read`, `write`, `available`, `peek`, `stop` | Implement the Arduino `Client` interface. Reads are nonblocking; writes have a bounded timeout. |

Call `begin()` and `end()` from one application task. Use each TCP client object from one application task. The VPN task synchronizes its socket cleanup with those clients. A client remains safe if its VPN object is destroyed, but cannot reconnect after that destruction.

Sockets bind to the tunnel interface and local tunnel address before connecting. A Wi-Fi change, tunnel failure or `end()` invalidates and closes them before the interface is removed. TCP sessions do not survive a VPN reconnection: the application must call `connect()` again. Use `ESP32OpenVPNClient` for private traffic so these lifecycle rules apply.

The default Wi-Fi route and DNS configuration remain available for the public endpoint and SNTP. The library does not print credentials or server-supplied diagnostic text to Serial.

### Clock

With the default `config.trustedClock = false`, start SNTP in your application with `configTime(...)`. The VPN waits until it observes `SNTP_SYNC_STATUS_COMPLETED`. Reading that status consumes the notification, so the library remembers an observed synchronization for the rest of the running program, including after `end()`, another `begin()`, or replacement of the VPN object.

If your application already established current UTC from a maintained RTC or a completed synchronization, set `config.trustedClock = true` before `begin()`. This also covers applications that already consumed the SNTP completion status. The library then relies on your application to keep the clock accurate and does not read SNTP status. Leave this option false when the only time source is an approximate eduroam bootstrap or build timestamp.

Both paths require the system clock to be at least 2024-01-01 UTC before each connection attempt. Certificate validity dates remain checked during TLS authentication.

## Verification

The Verify workflow builds the Basic example with PlatformIO and Arduino CLI and produces the installable ZIP. Local validation also builds the Eduroam example with both libraries and exercises credential-import and TCP lifecycle regressions.

Run the host regressions with `sh tests/run_native.sh` and `python3 -m unittest discover -s tests -p 'test_*.py'`. They cover TCP ownership, peer restrictions, disconnect cleanup, clock synchronization and credential import. They do not emulate the ESP32 radio or a live OpenVPN handshake.

The library still needs testing on an ESP32 for authentication, traffic, Wi-Fi loss, tunnel loss and reconnection.

## License

Original library and example code is [MIT licensed](LICENSE). Bundled upstream headers and source patches retain their own licenses. See [THIRD_PARTY.md](THIRD_PARTY.md); the generated Arduino ZIP also includes upstream notices and pinned revisions.

## Support and Warranty

lmao
