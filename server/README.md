# Linux VPS example for one ESP32

This example gives the ESP32 `10.78.0.2` and serves `GET /health` at `10.78.0.1:18765` on a dedicated OpenVPN interface. The response is `{"status":"ok","service":"demo"}`. The VPN and health services run until you stop them or the VPS reboots.

## 1. Create the client's key on the workstation

Use Bash on Linux, macOS or WSL with Python 3, OpenSSL and OpenSSH. Run these commands from the repository root. Set `VPS` to your own SSH login and host, and connect using your verified SSH host key. Keep the value of `PROFILE` for the import step.

```bash
VPS=your-user@your-vps.example
umask 077
PROFILE=$(mktemp -d "$HOME/esp-vpn-client.XXXXXXXX")
printf 'Client profile directory: %s\n' "$PROFILE"
openssl genpkey -algorithm EC -pkeyopt ec_paramgen_curve:P-256 -out "$PROFILE/client.key"
openssl req -new -sha256 -key "$PROFILE/client.key" -subj /CN=esp-board -out "$PROFILE/client.csr"
ssh "$VPS" 'mkdir -m 700 "$HOME/esp-vpn-demo-input"'
scp server/demo.sh server/openvpn.conf.example server/health.py "$PROFILE/client.csr" "$VPS:esp-vpn-demo-input/"
```

Only the signing request and the three server files go to the VPS. Keep the private key in the local profile directory.

## 2. Start the server on Ubuntu

The example uses systemd, a TUN-capable host, OpenVPN 2.6 or 2.7, iptables and Python 3. The original board test used Ubuntu's OpenVPN 2.7.0. Install missing tools, then identify the IPv4 address assigned to the VPS network interface that receives the incoming connection.

```bash
sudo apt-get update
sudo apt-get install openvpn openssl iptables iproute2 python3
ip -br -4 addr
```

Replace both example values below with that interface name and its assigned address. A VPS behind provider NAT can have a private bind address and a different public endpoint for the ESP32. Allow inbound **UDP/1194** to the VPS in the provider firewall. Check any existing container port publications or DNAT rules for that port.

```bash
WAN_IF=ens3
BIND_IPV4=192.0.2.10
STAGE="$HOME/esp-vpn-demo-input"
sudo bash "$STAGE/demo.sh" start "$WAN_IF" "$BIND_IPV4" "$STAGE/client.csr"
for f in ca.crt client.crt ta.key; do
    sudo install -o "$(id -u)" -g "$(id -g)" -m 600 "/run/esp-vpn-demo/$f" "$STAGE/$f"
done
```

The helper checks interface addresses, UDP port availability, the private health address and port, routed subnet conflicts and existing demo resources. It creates a dedicated CA and signs short-lived P-256 certificates with separate client and server usages. The client pins server name `esp-vpn-server`. Only the client certificate for `esp-board` with the matching client configuration can connect. Both sides use TLS 1.2, SHA-256 `tls-auth` and an AES-256-GCM data channel. The server uses a `/29` to assign the two addresses. The ESP32 installs only the `10.78.0.1/32` route. [OpenVPN configuration](openvpn.conf.example)

The IPv4 firewall accepts public UDP/1194 on the selected interface. Inside the tunnel it permits only TCP/18765 from `10.78.0.2` to `10.78.0.1` and drops forwarded traffic. The HTTP service binds to both the private IP and `espvpn0`, checks the source address and drops privileges before serving requests. [Server setup and rollback](demo.sh) · [Health endpoint](health.py)

The transient OpenVPN unit sees its own configuration at `/etc/openvpn` through a private systemd bind mount. This keeps the runtime files in `/run` and uses the configuration path supported by Ubuntu's packaged AppArmor profile.

## 3. Import the client profile

Back in the same workstation shell, fetch the issued certificates and the shared control-channel authentication key. Replace `PUBLIC_IPV4` with the public IPv4 address reachable from the ESP32. The examples request the private health endpoint.

```bash
PUBLIC_IPV4=192.0.2.10
for f in ca.crt client.crt ta.key; do
    scp "$VPS:esp-vpn-demo-input/$f" "$PROFILE/$f"
done
openssl verify -CAfile "$PROFILE/ca.crt" -purpose sslclient "$PROFILE/client.crt"
python3 tools/import_openvpn.py "$PROFILE" --endpoint "$PUBLIC_IPV4" --name esp-vpn-server
```

Configure Wi-Fi and flash the board as described in the [firmware instructions](../README.md).

## Verify on the VPS

```bash
sudo journalctl -u esp-vpn-demo.service -n 30 --no-pager
sudo awk '/^CLIENT_LIST/' /run/esp-vpn-demo/status.txt
sudo journalctl -u esp-vpn-demo-health.service -f -o cat
```

After authentication, the status file lists `esp-board`, its tunnel IP, byte counters and negotiated cipher. A successful probe produces a `GET /health` line with status 200 in the health service journal and the matching JSON in the ESP32 serial monitor. Press Ctrl+C to leave the journal.

## Stop the example

```bash
sudo bash "$HOME/esp-vpn-demo-input/demo.sh" stop
sudo ss -Hlun 'sport = :1194'
sudo iptables -S | grep -- esp-vpn-demo
```

The helper stops the two transient units and removes the tagged firewall rules and its private runtime directory. Both checks should produce empty output. The empty lock file at `/run/esp-vpn-demo.lock` coordinates concurrent starts and stops for the current boot. Remove any provider firewall rule created for this test. Remove `esp-vpn-demo-input/ta.key` from the VPS staging directory after your local copy is secure. A VPS reboot or rollback discards the server CA and keys. Starting a fresh example requires fetching the newly issued files, rebuilding and reflashing the firmware.
