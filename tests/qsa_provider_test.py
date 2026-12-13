"""Verify the node's pinned C provider against a separate OpenSSL 3.5+ process.

Run: OPENSSL=/path/to/openssl python3 tests/qsa_provider_test.py
The CLI is a test oracle only. It is never linked into the node.
"""
import ctypes
import os
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]


class ProviderTest(unittest.TestCase):
    def test_external_signature(self):
        with tempfile.TemporaryDirectory() as work:
            path = Path(work)
            openssl = os.environ.get("OPENSSL", "openssl")

            def run(*args, data=None):
                return subprocess.run(args, cwd=path, input=data, capture_output=True,
                                      check=True).stdout

            run(os.environ.get("CC", "cc"), "-O2", "-shared", "-fPIC",
                "-I" + str(ROOT / "libraries/mldsa-native/mldsa"),
                str(ROOT / "libraries/chain/qsa_verify.c"), "-o", "verify.so")
            verify = ctypes.CDLL(str(path / "verify.so")).flon_qsa_verify_digest
            verify.argtypes = [ctypes.c_char_p] * 3
            verify.restype = ctypes.c_int
            pk = []
            for name in ("one", "two"):
                run(openssl, "genpkey", "-algorithm", "ML-DSA-65", "-out", name)
                spki = run(openssl, "pkey", "-in", name, "-pubout", "-outform", "DER")
                pk.append(spki[-1952:])
            message = bytes(range(32))
            (path / "message").write_bytes(message)
            def sign(context):
                return run(openssl, "pkeyutl", "-sign", "-rawin", "-inkey", "one",
                           "-pkeyopt", "context-string:" + context, "-in", "message")
            sig = sign("FLON-QS-TX-v1")
            self.assertEqual(len(sig), 3309)
            self.assertEqual(verify(pk[0], message, sig), 1)
            self.assertEqual(verify(pk[1], message, sig), 0)
            self.assertEqual(verify(pk[0], bytes(32), sig), 0)
            self.assertEqual(verify(pk[0], message, sign("other")), 0)


if __name__ == "__main__":
    unittest.main()
