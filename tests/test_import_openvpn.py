"""Check that profile imports preserve an existing working header on failure."""
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest

from fixture_profile import create_profile


IMPORTER = Path(__file__).resolve().parents[1] / "tools/import_openvpn.py"


@unittest.skipUnless(shutil.which("openssl"), "OpenSSL is required to generate test certificates")
class ImportTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        temp = tempfile.TemporaryDirectory()
        cls.addClassCleanup(temp.cleanup)
        cls.profile = Path(temp.name) / "profile"
        create_profile(cls.profile)
        cls.other_profile = Path(temp.name) / "other"
        create_profile(cls.other_profile)

    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.directory = Path(temp.name)
        for name in ("ca.crt", "client.crt", "client.key", "ta.key"):
            shutil.copyfile(self.profile / name, self.directory / name)
        self.header = self.directory / "openvpn.secrets.h"
        self.header.write_bytes(b"existing header")

    def run_import(self, *extra):
        return subprocess.run(
            [sys.executable, str(IMPORTER), str(self.directory), "--header", str(self.header),
             "--endpoint", "203.0.113.10", *extra],
            capture_output=True, text=True,
        )

    def assert_rejected(self, expected_error, *extra):
        result = self.run_import(*extra)
        self.assertNotEqual(result.returncode, 0)
        self.assertIn(expected_error, result.stderr)
        self.assertEqual(self.header.read_bytes(), b"existing header")
        self.assertEqual(list(self.directory.glob(".openvpn-*.tmp")), [])

    def test_matching_client_credentials(self):
        result = self.run_import()
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn("203.0.113.10", self.header.read_text(encoding="ascii"))
        self.assertNotIn("PRIVATE KEY", result.stdout + result.stderr)

    def test_ca_bundle(self):
        bundle = (self.profile / "ca.crt").read_text(encoding="ascii")
        bundle += (self.other_profile / "ca.crt").read_text(encoding="ascii")
        (self.directory / "ca.crt").write_text(bundle, encoding="ascii")
        result = self.run_import()
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn(bundle, self.header.read_text(encoding="ascii"))

    def test_ca_bundle_length_includes_final_newline(self):
        first = (self.profile / "ca.crt").read_text(encoding="ascii").strip()
        last = (self.other_profile / "ca.crt").read_text(encoding="ascii").strip()
        padding = "\n" * (16383 - len(first) - len(last))
        ca = self.directory / "ca.crt"
        ca.write_text(first + padding + last, encoding="ascii")
        result = self.run_import()
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn(first + padding + last + "\n", self.header.read_text(encoding="ascii"))

        self.header.write_bytes(b"existing header")
        ca.write_text(first + padding + "\n" + last, encoding="ascii")
        self.assert_rejected("Invalid PEM in ca.crt")

    def test_ca_bundle_with_trailing_text(self):
        bundle = (self.profile / "ca.crt").read_text(encoding="ascii")
        bundle += (self.other_profile / "ca.crt").read_text(encoding="ascii")
        (self.directory / "ca.crt").write_text(bundle + "invalid\n", encoding="ascii")
        self.assert_rejected("Invalid PEM in ca.crt")

    def test_ca_bundle_with_corrupt_certificate(self):
        bundle = (self.profile / "ca.crt").read_text(encoding="ascii")
        bundle += "-----BEGIN CERTIFICATE-----\nQUJD\n-----END CERTIFICATE-----\n"
        (self.directory / "ca.crt").write_text(bundle, encoding="ascii")
        self.assert_rejected("ca.crt must contain a readable CA certificate")

    def test_mismatched_client_key(self):
        shutil.copyfile(self.profile / "ca.key", self.directory / "client.key")
        self.assert_rejected("matching unencrypted client.key")

    def test_corrupt_ca(self):
        (self.directory / "ca.crt").write_text(
            "-----BEGIN CERTIFICATE-----\nQUJD\n-----END CERTIFICATE-----\n", encoding="ascii",
        )
        self.assert_rejected("ca.crt")

    def test_unroutable_or_duplicate_host(self):
        for addr in ("0.0.0.0", "0.1.2.3", "127.0.0.1", "224.0.0.1",
                     "240.0.0.1", "255.255.255.255", "10.78.0.2"):
            with self.subTest(addr=addr):
                self.assert_rejected("distinct unicast hosts", "--server-ip", addr)


if __name__ == "__main__":
    unittest.main()
