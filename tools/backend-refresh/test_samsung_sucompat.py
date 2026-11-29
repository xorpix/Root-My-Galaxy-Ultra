#!/usr/bin/env python3
"""Check Next Samsung patch syntax and compile its fallback code on the host.

Exercises routing guards, reentry, registration unwind and teardown. Kernel
registration/entry are mock boundaries; this does not qualify live kernel use.
"""
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

HERE = Path(__file__).resolve().parent


class SamsungSucompatTest(unittest.TestCase):
    def test_patches_parse_without_recount(self):
        patches = (HERE / "kernelsu-next-compat.patch",
                   HERE.parent.parent / "backends/kernelsu-next/samsung-compat-33686.patch")
        for patch in patches:
            with self.subTest(patch=patch):
                result = subprocess.run(["git", "apply", "--numstat", str(patch)],
                                        capture_output=True, text=True, timeout=10)
                self.assertEqual(result.returncode, 0, result.stdout + result.stderr)

    def test_actual_next_patch_fallback(self):
        if Path("/system/bin/getprop").exists():
            self.skipTest("Native controls run on a build host, never the live phone")
        patch = (HERE / "kernelsu-next-compat.patch").read_text()
        added = "\n".join(line[1:] for line in patch.splitlines()
                          if line.startswith("+") and not line.startswith("+++"))
        with tempfile.TemporaryDirectory() as directory:
            source = Path(directory) / "patched-fallback.c"
            source.write_text(added)
            result = subprocess.run([sys.executable, str(HERE / "sucompat_harness.py"), str(source)],
                                    capture_output=True, text=True, timeout=30)
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)


if __name__ == "__main__":
    unittest.main()
