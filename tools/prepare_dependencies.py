"""Fetch the pinned OpenVPN headers and apply the ESP32 port patches."""

from __future__ import annotations

import argparse
import hashlib
import os
from pathlib import Path
import subprocess
import time


ROOT = Path(__file__).resolve().parents[1]
SOURCES = (
    ("core", "https://github.com/OpenVPN/openvpn3.git",
     "bfe28287f6b1a6c2c96a12525184c50e47f02d9f", "openvpn3-esp32.patch",
     ("openvpn", "LICENSE.md", "LICENSES")),
    ("fmt", "https://github.com/fmtlib/fmt.git",
     "40626af88bd7df9a5fb80be7b25ac85b122d6c21", None,
     ("include", "LICENSE")),
    ("asio", "https://github.com/chriskohlhoff/asio.git",
     "03ae834edbace31a96157b89bf50e5ee464e5ef9", "asio-esp32.patch",
     ("asio/include", "asio/LICENSE_1_0.txt")),
    ("esp-asio", "https://github.com/espressif/esp-protocols.git",
     "aba9f6d12afa7ef1e7983da8b7aa957205ffa457", None,
     ("components/asio/port/include", "components/asio/LICENSE")),
)


def fingerprint() -> str:
    digest = hashlib.sha256(Path(__file__).read_bytes())
    for _, _, _, patch, _ in SOURCES:
        if patch:
            digest.update((ROOT / "port" / patch).read_bytes())
    return digest.hexdigest()[:16]


def prepare(cache: Path) -> Path:
    cache = Path(cache).resolve()
    cache.mkdir(parents=True, exist_ok=True)
    destination = cache / fingerprint()
    with (cache / "install.lock").open("a+b") as lock:
        if os.name == "nt":
            import msvcrt

            if lock.seek(0, os.SEEK_END) == 0:
                lock.write(b"\0")
                lock.flush()
            lock.seek(0)
            while True:
                try:
                    msvcrt.locking(lock.fileno(), msvcrt.LK_NBLCK, 1)
                    break
                except OSError as error:
                    if error.errno != 13:
                        raise
                    time.sleep(0.1)
        else:
            import fcntl

            fcntl.flock(lock, fcntl.LOCK_EX)

        if (destination / "installed").is_file():
            return destination
        for name, url, revision, patch, paths in SOURCES:
            checkout = destination / name
            subprocess.run(["git", "init", "--quiet", str(checkout)], check=True)
            git = ["git", "-c", "core.autocrlf=false", "-C", str(checkout)]
            present = subprocess.run(
                [*git, "cat-file", "-e", f"{revision}^{{commit}}"],
                stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
            )
            if present.returncode:
                subprocess.run([*git, "fetch", "--quiet", "--depth=1", url, revision], check=True)
            fetched = subprocess.check_output(
                [*git, "rev-parse", f"{revision}^{{commit}}"], text=True,
            ).strip()
            if fetched != revision:
                raise RuntimeError(f"Unexpected revision for {name}")
            subprocess.run([*git, "checkout", "--force", "--quiet", revision, "--", *paths], check=True)
            if patch:
                data = (ROOT / "port" / patch).read_bytes().replace(b"\r\n", b"\n")
                subprocess.run([*git, "apply", "--whitespace=nowarn", "-"], input=data, check=True)
        (destination / "installed").touch()
    return destination


def include_paths(destination: Path) -> list[Path]:
    return [destination / "core", destination / "fmt/include",
            destination / "esp-asio/components/asio/port/include", destination / "asio/asio/include"]


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cache", type=Path, default=ROOT / ".cache/dependencies")
    args = parser.parse_args()
    for directory in include_paths(prepare(args.cache)):
        print(directory)
