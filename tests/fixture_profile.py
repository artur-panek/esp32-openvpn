"""Generate short-lived test credentials in an empty directory."""
import os
from pathlib import Path
import secrets
import subprocess
import sys


def create_profile(directory):
    directory.mkdir(exist_ok=True)
    if any(directory.iterdir()):
        raise ValueError("Use an empty directory for the disposable profile")
    config = directory / "openssl.cnf"
    config.write_text(
        "[req]\ndistinguished_name=dn\n[dn]\n"
        "[ca]\nbasicConstraints=critical,CA:TRUE\nkeyUsage=critical,keyCertSign\n"
        "[client]\nextendedKeyUsage=clientAuth\nkeyUsage=critical,digitalSignature\n",
        encoding="ascii",
    )
    env = dict(os.environ, OPENSSL_CONF=str(config))
    new_ec_key = ["-newkey", "ec", "-pkeyopt", "ec_paramgen_curve:P-256", "-nodes"]
    commands = [
        ["req", "-x509", *new_ec_key, "-subj", "/CN=Test CA", "-days", "1", "-extensions", "ca",
         "-keyout", "ca.key", "-out", "ca.crt"],
        ["req", "-new", *new_ec_key, "-subj", "/CN=Test Client", "-keyout", "client.key", "-out", "client.csr"],
        ["x509", "-req", "-in", "client.csr", "-CA", "ca.crt", "-CAkey", "ca.key", "-CAcreateserial",
         "-days", "1", "-extfile", str(config), "-extensions", "client", "-out", "client.crt"],
    ]
    for argv in commands:
        subprocess.run(["openssl", *argv], cwd=directory, env=env, capture_output=True, check=True)
    (directory / "ta.key").write_text(
        "-----BEGIN OpenVPN Static key V1-----\n" + "".join(secrets.token_hex(16) + "\n" for _ in range(16))
        + "-----END OpenVPN Static key V1-----\n", encoding="ascii",
    )


if __name__ == "__main__":
    create_profile(Path(sys.argv[1]).resolve())
