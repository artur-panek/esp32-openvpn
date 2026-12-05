"""Build an Arduino IDE library ZIP with the pinned dependency headers included."""

from __future__ import annotations

import argparse
import json
from pathlib import Path
import shutil
import tempfile
import zipfile

from prepare_dependencies import ROOT, SOURCES, prepare


HEADERS = {".h", ".hpp", ".hxx", ".ipp", ".inl", ".inc", ".tcc"}
PROJECT_FILES = HEADERS | {".cpp", ".c", ".ino", ".csv", ".md", ".txt", ".py", ".sh", ".patch", ".json", ".properties", ".example", ".ini"}
PRIVATE_NAMES = {"secrets.h", "credentials.h", "openvpn.secrets.h", "time_config.h"}


def copy_tree(source: Path, destination: Path, suffixes: set[str]) -> None:
    for path in sorted(source.rglob("*")):
        relative = path.relative_to(source)
        if not path.is_file() or path.is_symlink():
            continue
        if (path.name in PRIVATE_NAMES or ".secrets." in path.name or ".local." in path.name
                or any(part.startswith(".") or part in {"__pycache__", "build", "credentials", "runtime"}
                       for part in relative.parts)):
            continue
        if path.suffix not in suffixes and not path.name.upper().startswith(("LICENSE", "COPYING")):
            continue
        target = destination / relative
        target.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(path, target)


def stage(package: Path, dependencies: Path) -> None:
    for name in ("library.properties", "library.json", "platformio.ini", "LICENSE", "README.md", "THIRD_PARTY.md"):
        path = ROOT / name
        if not path.is_file():
            raise FileNotFoundError(f"Required package file is missing: {path}")
        shutil.copyfile(path, package / name)
    if not (ROOT / "src/ESP32OpenVPN.h").is_file():
        raise FileNotFoundError("src/ESP32OpenVPN.h is missing")
    for folder in ("src", "tools", "port", "licenses", "server", "docs"):
        if (ROOT / folder).is_dir():
            copy_tree(ROOT / folder, package / folder, PROJECT_FILES)

    # Both packages ship the same public sketches. Importers may create other headers beside them.
    manifest = json.loads((ROOT / "library.json").read_text(encoding="utf-8"))
    for name in manifest["export"]["include"]:
        if name.startswith("examples/"):
            source = ROOT / name
            if source.is_symlink():
                raise ValueError(f"Expected a regular example file: {name}")
            target = package / name
            target.parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(source, target)

    copy_tree(dependencies / "core/openvpn", package / "src/openvpn", HEADERS)
    copy_tree(dependencies / "fmt/include", package / "src", HEADERS)
    copy_tree(dependencies / "asio/asio/include", package / "src", HEADERS)
    # Arduino adds only src/ to its include path. Preserve upstream config.hpp
    # before applying the Espressif overlay, which normally uses include_next.
    config = package / "src/asio/detail/config.hpp"
    shutil.copyfile(config, config.with_name("config_upstream.hpp"))
    copy_tree(dependencies / "esp-asio/components/asio/port/include", package / "src", HEADERS)
    overlay = config.read_text(encoding="utf-8")
    marker = '#include_next "asio/detail/config.hpp"'
    if overlay.count(marker) != 1:
        raise RuntimeError("The Espressif Asio overlay changed; check its include path")
    config.write_text(overlay.replace(marker, '#include "config_upstream.hpp"'), encoding="utf-8")

    notices = package / "extras/upstream"
    notices.mkdir(parents=True)
    for source, target in (
        ("core/LICENSE.md", "OpenVPN-LICENSE.md"),
        ("fmt/LICENSE", "fmt-LICENSE.txt"),
        ("asio/asio/LICENSE_1_0.txt", "Asio-LICENSE.txt"),
        ("esp-asio/components/asio/LICENSE", "Espressif-Asio-LICENSE.txt"),
    ):
        shutil.copyfile(dependencies / source, notices / target)
    shutil.copytree(dependencies / "core/LICENSES", notices / "LICENSES")
    revisions = {name: {"repository": url, "revision": revision}
                 for name, url, revision, _, _ in SOURCES}
    (notices / "revisions.json").write_text(json.dumps(revisions, indent=2) + "\n", encoding="utf-8")
    (notices / "README.md").write_text(
        "Pinned upstream headers retain their copyright notices and licenses.\n\n"
        "The patches in port/ are applied before packaging. For Arduino's single\n"
        "include directory, Espressif's Asio config overlay includes a preserved\n"
        "config_upstream.hpp instead of using include_next.\n",
        encoding="utf-8",
    )


def package_arduino(output: Path, cache: Path) -> Path:
    output = output.resolve()
    dependencies = prepare(cache)
    output.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="esp32-openvpn-package-") as work:
        package = Path(work) / "ESP32OpenVPN"
        package.mkdir()
        stage(package, dependencies)
        with tempfile.NamedTemporaryFile(dir=output.parent, suffix=".zip", delete=False) as temporary:
            archive = Path(temporary.name)
        try:
            with zipfile.ZipFile(archive, "w", compression=zipfile.ZIP_DEFLATED, compresslevel=9) as bundle:
                for path in sorted(package.rglob("*")):
                    if path.is_file():
                        entry = zipfile.ZipInfo(path.relative_to(package.parent).as_posix(), (1980, 1, 1, 0, 0, 0))
                        entry.compress_type = zipfile.ZIP_DEFLATED
                        entry.external_attr = 0o100644 << 16
                        bundle.writestr(entry, path.read_bytes())
            archive.replace(output)
        finally:
            archive.unlink(missing_ok=True)
    return output


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path, default=ROOT / "dist/ESP32OpenVPN.zip")
    parser.add_argument("--cache", type=Path, default=ROOT / ".cache/dependencies")
    args = parser.parse_args()
    print(package_arduino(args.output, args.cache))
