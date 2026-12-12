"""Convert a dedicated OpenVPN credential directory into a private build header."""
import argparse
import ipaddress
import os
from pathlib import Path
import re
import ssl
import tempfile


def pem(path, kind, *, multiple=False):
    data = path.read_text(encoding='ascii').strip()
    pattern = r"-----BEGIN (" + kind + r")-----\n[A-Za-z0-9+/=\n]+\n-----END \1-----"
    if multiple:
        pattern = r"(?:" + pattern + r"(?:\n+|$))+"
    pem_text = data + "\n"
    if len(pem_text) > 16384 or not re.fullmatch(pattern, data):
        raise ValueError("Invalid PEM in " + path.name)
    return pem_text


def build(directory, dst, endpoint, client, server, port, name, health_port):
    addresses = [ipaddress.IPv4Address(ip) for ip in (endpoint, client, server)]
    if len(set(addresses)) != 3 or any(
        ip.packed[0] in (0, 127) or ip.packed[0] >= 224
        for ip in addresses
    ):
        raise ValueError("The endpoint and both tunnel addresses must be distinct unicast hosts")
    if not 1 <= port <= 65535 or not 1 <= health_port <= 65535:
        raise ValueError("Ports must be between 1 and 65535")
    if not re.fullmatch(r"[a-zA-Z0-9.-]{1,253}", name):
        raise ValueError("Invalid server certificate name")
    static = (directory / "ta.key").read_text(encoding='ascii').strip()
    marker = re.search(r"^-----BEGIN OpenVPN Static key V1-----\n((?:[0-9a-fA-F]+\n)+)-----END OpenVPN Static key V1-----$", static, re.M)
    if not marker:
        raise ValueError("Expected a standard OpenVPN static key file")
    raw = bytes.fromhex(''.join(marker[1].split()))
    if len(raw) != 256 or not any(raw):
        raise ValueError("Expected a nonzero 2048-bit OpenVPN static key")
    keys = {
        "ca": pem(directory / "ca.crt", "CERTIFICATE", multiple=True),
        "cert": pem(directory / "client.crt", "CERTIFICATE"),
        "key": pem(directory / "client.key", "(?:RSA |EC )?PRIVATE KEY"),
        "tlsAuth": marker[0] + "\n",
    }
    # Parse the certificates and verify the private key matches before replacing a working header.
    context = ssl.SSLContext(ssl.PROTOCOL_TLS_CLIENT)
    try:
        context.load_verify_locations(cadata=keys["ca"])
    except ssl.SSLError:
        raise ValueError("ca.crt must contain a readable CA certificate") from None
    try:
        context.load_cert_chain(directory / "client.crt", directory / "client.key", password=b"")
    except ssl.SSLError:
        raise ValueError("Expected a readable client.crt and its matching unencrypted client.key") from None
    lines = ["#pragma once", "#include <stdint.h>", "namespace ovpnSettings {"]
    for field, ip in zip(("endpointIp", "localIp", "serverIp"), addresses):
        lines.append(f'constexpr char {field}[] = "{ip}";')
    lines.extend([
        f'constexpr char serverName[] = "{name}";',
        f"constexpr uint16_t endpointPort = {port};",
        f"constexpr uint16_t healthPort = {health_port};",
        "constexpr uint16_t mtu = 1280;",
    ])
    for field, value in keys.items():
        lines.append(f'constexpr char {field}[] = R"VPN({value})VPN";')
    lines.append("}")

    tmp = None
    try:
        with tempfile.NamedTemporaryFile(mode="w", encoding="ascii", dir=dst.parent,
                                         prefix=".openvpn-", suffix=".tmp", delete=False) as out:
            tmp = Path(out.name)
            out.write("\n".join(lines) + "\n")
        os.replace(tmp, dst)
    finally:
        if tmp is not None:
            tmp.unlink(missing_ok=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("directory", type=Path)
    parser.add_argument("--header", type=Path, default=Path(__file__).resolve().parents[1] / "examples/Basic/openvpn.secrets.h")
    parser.add_argument("--endpoint", required=True)
    parser.add_argument("--local-ip", default="10.78.0.2")
    parser.add_argument("--server-ip", default="10.78.0.1")
    parser.add_argument("--port", type=int, default=1194)
    parser.add_argument("--name", default="esp-vpn-server", help="expected server certificate CN")
    parser.add_argument("--health-port", type=int, default=18765)
    args = parser.parse_args()
    try:
        build(args.directory, args.header, args.endpoint, args.local_ip, args.server_ip, args.port, args.name, args.health_port)
    except (OSError, ValueError) as error:
        parser.exit(1, str(error) + "\n")
    print("Imported the client certificates and keys into the private build header.")


if __name__ == "__main__":
    main()
