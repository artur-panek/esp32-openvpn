#!/usr/bin/env bash
# Ubuntu / systemd, OpenVPN 2.6+ and iptables.
set -euo pipefail
umask 077
runtime=/run/esp-vpn-demo
vpn=esp-vpn-demo
health=esp-vpn-demo-health
source_dir=$(cd -- "$(dirname -- "$0")" && pwd)

die() { echo "$*" >&2; exit 1; }

check_host() {
    for tool in ip ss iptables python3 openvpn openssl systemd-run systemctl; do
        command -v "$tool" >/dev/null || die "Missing $tool"
    done
    [[ -c /dev/net/tun ]] || die "TUN device unavailable"
    [[ ! -e "$runtime" && ! -L "$runtime" ]] || die "Existing $runtime"
    [[ "$wan" =~ ^[a-zA-Z0-9_.:-]{1,15}$ ]] || die "Invalid interface"
    for unit in "$vpn" "$health"; do
        [[ $(systemctl show "$unit.service" -p LoadState --value) == not-found ]] || die "Existing $unit"
    done
    if ip link show dev espvpn0 >/dev/null 2>&1; then die "Existing espvpn0 interface"; fi
    local rules sockets
    rules=$(iptables -w -S)
    [[ "$rules" != *"$vpn"* ]] || die "Existing demo firewall rules"
    sockets=$(ss -Huan 'sport = :1194')
    [[ -z "$sockets" ]] || die "UDP port 1194 is in use"
    python3 - "$wan" "$bind" <<'PY'
import ipaddress, json, socket, subprocess, sys
iface, bind = sys.argv[1:]
ipaddress.IPv4Address(bind)
def ip(*args):
    return json.loads(subprocess.check_output(["ip", "-j", "-4", *args]))
if not any(a.get("local") == bind for i in ip("addr", "show", "dev", iface) for a in i["addr_info"]):
    raise SystemExit(f"{bind} is not an IPv4 address of {iface}")
subnet = ipaddress.ip_network("10.78.0.0/29")
for route in ip("route", "show", "table", "all"):
    prefix = route.get("dst")
    if prefix and prefix not in ("default", "0.0.0.0/0") and subnet.overlaps(ipaddress.ip_network(prefix, strict=False)):
        raise SystemExit(f"Address conflict: {subnet} overlaps {prefix}")

# Linux IP_FREEBIND permits this preflight before OpenVPN assigns the address.
# An existing loopback-only service on the same port can coexist with the demo.
with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as probe:
    probe.setsockopt(socket.IPPROTO_IP, getattr(socket, "IP_FREEBIND", 15), 1)
    try:
        probe.bind(("10.78.0.1", 18765))
    except OSError as error:
        raise SystemExit(f"Cannot bind the health listener at 10.78.0.1:18765: {error}")
PY
}

# Rules are inserted at the head of their chains. Add denies first, then
# the two specific ingress permits. Remove only exact rules bearing our tag.
rule() {
    local chain=$1 verdict=$2
    shift 2
    local spec=("$chain" "$@" -m comment --comment "$vpn" -j "$verdict")
    if [[ "$action" == add ]]; then
        iptables -w -I "${spec[@]}"
    elif iptables -w -C "${spec[@]}" 2>/dev/null; then
        iptables -w -D "${spec[@]}"
    else
        [[ $? == 1 ]] || die "Could not inspect firewall"
    fi
}
firewall() {
    local action=$1
    rule FORWARD DROP -i espvpn0
    rule FORWARD DROP -o espvpn0
    rule INPUT DROP '!' -i espvpn0 -d 10.78.0.1
    rule INPUT DROP -i espvpn0
    rule INPUT ACCEPT -i espvpn0 -s 10.78.0.2 -d 10.78.0.1 -p tcp --dport 18765
    rule INPUT ACCEPT -i "$wan" -d "$bind" -p udp --dport 1194
}
rollback() {
    if [[ ! -e "$runtime" && ! -L "$runtime" ]]; then return; fi
    [[ "$(realpath -e -- "$runtime")" == "$runtime" && -f "$runtime/owner" &&
       ! -L "$runtime/owner" && "$(stat -c '%u:%a' "$runtime")" == 0:700 &&
       "$(cat "$runtime/owner")" == "$vpn" ]] || die "Unrecognized runtime directory"
    local unit wan bind
    read -r wan bind < "$runtime/binding"
    for unit in "$health" "$vpn"; do
        if [[ "$(systemctl show "$unit.service" -p LoadState --value)" != not-found ]]; then
            systemctl stop "$unit.service"
        fi
    done
    firewall remove
    cd /
    rm -rf --one-file-system -- "$runtime"
}

issue_certificates() {
    openssl req -in client.csr -noout -verify
    [[ $(openssl req -in client.csr -noout -subject -nameopt RFC2253) == 'subject=CN=esp-board' ]] ||
        die "Expected a CSR for esp-board"
    openssl req -new -x509 -newkey ec -pkeyopt ec_paramgen_curve:P-256 -nodes -sha256 -days 365 \
        -subj /CN=ESP-VPN-Demo-CA -keyout ca.key -out ca.crt \
        -addext 'basicConstraints=critical,CA:true' -addext 'keyUsage=critical,keyCertSign,cRLSign'
    openssl req -new -newkey ec -pkeyopt ec_paramgen_curve:P-256 -nodes -sha256 \
        -subj /CN=esp-vpn-server -keyout server.key -out server.csr
    printf '%s\n' 'basicConstraints=critical,CA:false' 'keyUsage=critical,digitalSignature' > leaf.ext
    { cat leaf.ext; printf '%s\n' 'extendedKeyUsage=serverAuth' 'subjectAltName=DNS:esp-vpn-server'; } > server.ext
    { cat leaf.ext; echo 'extendedKeyUsage=clientAuth'; } > client.ext
    openssl x509 -req -in server.csr -CA ca.crt -CAkey ca.key -CAcreateserial -days 180 -sha256 \
        -extfile server.ext -out server.crt
    openssl x509 -req -in client.csr -CA ca.crt -CAkey ca.key -CAserial ca.srl -days 180 -sha256 \
        -extfile client.ext -out client.crt
    openssl verify -CAfile ca.crt -purpose sslserver -verify_hostname esp-vpn-server server.crt
    openssl verify -CAfile ca.crt -purpose sslclient client.crt
    openvpn --genkey secret ta.key
}

start() {
    local csr
    csr=$(realpath -e -- "$1")
    check_host
    mkdir -m 700 -- "$runtime"
    cd "$runtime"
    printf '%s %s\n' "$wan" "$bind" > binding
    printf '%s\n' "$vpn" > owner
    trap 'result=$?; trap - EXIT; if ((result)); then rollback; fi; exit "$result"' EXIT
    install -m 600 -- "$csr" client.csr
    mkdir -p config/ccd
    install -m 600 -- "$source_dir/openvpn.conf.example" config/server.conf
    install -m 600 -- "$source_dir/health.py" "$source_dir/demo.sh" .
    issue_certificates
    mv -- server.crt server.key config/
    install -m 600 -- ca.crt ta.key config/
    echo 'ifconfig-push 10.78.0.2 255.255.255.248' > config/ccd/esp-board
    ln -s config/status.txt status.txt
    firewall add
    # Some Ubuntu AppArmor profiles allow the packaged daemon's configuration
    # under /etc/openvpn. This bind exists only in the transient unit.
    systemd-run --collect --quiet --unit "$vpn" \
        --property="BindPaths=$runtime/config:/etc/openvpn" --property=WorkingDirectory=/etc/openvpn \
        "$(command -v openvpn)" --config server.conf --local "$bind"
    for _ in {1..30}; do
        if ip -4 -o addr show dev espvpn0 2>/dev/null | grep -Fq '10.78.0.1/29'; then break; fi
        sleep 0.2
    done
    ip -4 -o addr show dev espvpn0 | grep -F '10.78.0.1/29'
    systemd-run --collect --quiet --unit "$health" --property="BindsTo=$vpn.service" \
        --property="After=$vpn.service" --property=NoNewPrivileges=yes \
        "$(command -v python3)" -I "$runtime/health.py"
    for _ in {1..30}; do
        if ss -Hltn 'sport = :18765' | grep -Fq '10.78.0.1%espvpn0:18765'; then break; fi
        sleep 0.2
    done
    systemctl is-active --quiet "$vpn"
    systemctl is-active --quiet "$health"
    ss -Hlun 'sport = :1194' | grep -F "$bind:1194"
    ss -Hltn 'sport = :18765' | grep -F '10.78.0.1%espvpn0:18765'
    trap - EXIT
    echo "Demo is ready. Import ca.crt, client.crt and ta.key with your local client.key."
}

[[ $EUID == 0 ]] || die "Run this helper with sudo on the VPS"
# The lock lives outside the runtime directory so rollback cannot unlink a
# lock that another invocation is waiting on. The kernel releases it on exit.
exec 9>>/run/esp-vpn-demo.lock
flock --exclusive 9
case ${1:-} in
    start)
        [[ $# == 4 ]] || die "Usage: demo.sh start WAN_INTERFACE BIND_IPV4 CLIENT_CSR"
        wan=$2
        bind=$3
        start "$4"
        ;;
    stop) rollback ;;
    *) die "Usage: demo.sh start WAN_INTERFACE BIND_IPV4 CLIENT_CSR | stop" ;;
esac
