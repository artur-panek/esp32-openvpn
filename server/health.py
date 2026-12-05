"""Single-peer health endpoint for the Linux OpenVPN example."""
from http.server import BaseHTTPRequestHandler, HTTPServer
import os
import socket


class TunnelServer(HTTPServer):
    def server_bind(self):
        self.socket.setsockopt(socket.SOL_SOCKET, socket.SO_BINDTODEVICE, b"espvpn0\0")
        super().server_bind()

    def verify_request(self, request, client_address):
        request.settimeout(5)
        return client_address[0] == "10.78.0.2"


class Health(BaseHTTPRequestHandler):
    def do_GET(self):
        if self.path != "/health":
            self.send_error(404)
            return
        body = b'{"status":"ok","service":"demo"}'
        self.send_response(200)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)


if __name__ == "__main__":
    import pwd

    with TunnelServer(("10.78.0.1", 18765), Health) as server:
        # Bind to the Linux interface before dropping root privileges.
        user = pwd.getpwnam("nobody")
        os.setgroups([])
        os.setgid(user.pw_gid)
        os.setuid(user.pw_uid)
        server.serve_forever()
