#!/usr/bin/env python3
"""Host-only qualification for the bundled CVE-2026-99491 payload.

These tests inspect and model the ported source. They never execute the ARM64
exploit or touch a device's kernel, Shizuku service or root backend.
"""
from __future__ import annotations

import hashlib
import json
from pathlib import Path
import re
import struct
import subprocess
import sys
import unittest

ROOT = Path(__file__).resolve().parents[1]
CVE = ROOT / "app/src/main/cpp/cve99491"
ASSETS = ROOT / "app/src/main/assets/cve99491"
DF = ROOT / "app/src/main/cpp/dirtyfrag"
SPRAY_LEN = 1664
EXPECTED_RELEASES = {
    "S942BXXS7BZL3": "6.12.69-android16-6-pc8e829d-abogkiS942BXXS7BZL3-4k",
    "S947BXXU7ZZLC": "6.12.69-android16-6-pef2bbf9-abogkiS947BXXU7ZZLC-4k",
    "S9480ZCU6BZL1": "6.12.69-android16-6-pbf4a183-abogkiS9480ZCU6BZL1-4k",
    "S9480ZHS6BZL3": "6.12.69-android16-6-p89c1a0b-abogkiS9480ZHS6BZL3-4k",
    "S948BXXS7BZL3": "6.12.69-android16-6-p84ec37b-abogkiS948BXXS7BZL3-4k",
    "S948BXXU7ZZLC": "6.12.69-android16-6-p79489ee-abogkiS948BXXU7ZZLC-4k",
    "S948USQS7BZL5": "6.12.69-android16-6-p84ec37b-abogkiS948USQS7BZL5-4k",
    "S948USQU7ZZLC": "6.12.69-android16-6-p79489ee-abogkiS948USQU7ZZLC-4k",
    "S741BXXS4AZL2": "6.6.127-android15-8-abogkiS741BXXS4AZL2-4k",
}
DEFAULT_LAYOUT = {
    "input_dev_req": 1592,
    "input_dev_alloc": 2048,
    "cred_req": 184,
    "cred_alloc": 192,
    "signal_struct_size": 1120,
    "dev_evbit": 0x28,
    "dev_swbit": 0xC8,
    "dev_swstate": 0x1C0,
    "dev_num": 0x5E0,
    "dev_max": 0x5E4,
    "dev_vals": 0x5E8,
    "cred_uid": 0x08,
    "cred_euid": 0x18,
    "cred_fsuid": 0x20,
    "cred_cap_inh": 0x30,
    "cred_cap_prm": 0x38,
    "cred_cap_eff": 0x40,
    "cred_cap_bset": 0x48,
    "cred_cap_amb": 0x50,
}
S26FE_LAYOUT = {
    **DEFAULT_LAYOUT,
    "input_dev_req": 1632,
    "signal_struct_size": 1136,
    "dev_swstate": 0x1D0,
    "dev_num": 0x608,
    "dev_max": 0x60C,
    "dev_vals": 0x610,
}


def digest(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def normalized(path: Path) -> bytes:
    return path.read_bytes().replace(b"\r\n", b"\n")


def profile(path: Path) -> dict[str, object]:
    result: dict[str, object] = dict(DEFAULT_LAYOUT)
    for line in normalized(path).decode().splitlines():
        if not line or line.startswith("#") or "=" not in line:
            continue
        key, value = line.split("=", 1)
        result[key] = value if key in {"release", "beta", "android", "oneui"} else int(value, 0)
    return result


class Cve99491HostTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.binary = (ASSETS / "exploit").read_bytes()
        cls.provenance = json.loads((ASSETS / "provenance.json").read_text())
        cls.exp = (CVE / "exp.c").read_text()
        cls.endgame = (CVE / "rmgu_endgame.c").read_text()

    def test_pinned_build_check(self):
        subprocess.run([sys.executable, "tools/build_cve99491.py", "--check"], cwd=ROOT, check=True)

    def test_static_aarch64_elf_and_output_identity(self):
        data = self.binary
        self.assertEqual(b"\x7fELF\x02\x01\x01", data[:7])
        self.assertEqual(183, struct.unpack_from("<H", data, 18)[0])
        phoff = struct.unpack_from("<Q", data, 32)[0]
        phentsize, phnum = struct.unpack_from("<HH", data, 54)
        self.assertEqual(56, phentsize)
        types = [struct.unpack_from("<I", data, phoff + i * phentsize)[0] for i in range(phnum)]
        self.assertNotIn(3, types, "dynamic interpreter found in supposedly static payload")
        self.assertEqual(self.provenance["output"]["size"], len(data))
        self.assertEqual(self.provenance["output"]["sha256"], digest(data))

    def test_android_catalog_pins_the_same_artifact(self):
        catalog = (ROOT / "app/src/main/java/dev/busung/s25uroot/Cve99491Catalog.kt").read_text()
        self.assertIn(f"const val EXPLOIT_SIZE = {len(self.binary)}L", catalog)
        self.assertIn(f'const val EXPLOIT_SHA256 = "{digest(self.binary)}"', catalog)
        for path in (ASSETS / "profiles").glob("*.profile"):
            self.assertIn(f'"{path.stem}"', catalog)
            self.assertIn(digest(normalized(path)), catalog)

    def test_all_five_existing_bridges_are_embedded_unchanged(self):
        flavors = ("kernelsu", "kernelsu-next", "resukisu", "kowsu", "sukisu")
        for flavor in flavors:
            bridge = (DF / "ko" / f"dirtyfrag-android16-6.12-{flavor}.ko").read_bytes()
            self.assertEqual(13544, len(bridge))
            self.assertIn(bridge, self.binary, flavor)
            self.assertIn(f'"{flavor}"', self.endgame)

    def test_s26fe_bridge_and_profile_driven_sizes(self):
        bridge_66 = (DF / "ko" / "dirtyfrag-android15-6.6-kernelsu.ko").read_bytes()
        self.assertEqual(13072, len(bridge_66))
        self.assertIn(bridge_66, self.binary, "6.6 kernelsu bridge must be embedded unchanged")
        self.assertIn("rmgu_ko_kernelsu_66", (CVE / "ko_images.S").read_text())
        self.assertIn("bridge_66", self.endgame)
        self.assertIn('strncmp(name.release, "6.12.", 5)', self.endgame)
        self.assertIn('strncmp(name.release, "6.6.", 4)', self.endgame)
        self.assertIn('strcmp(flavor, "kernelsu") != 0', self.endgame)

        # Every size used to recognize live records must come from the profile so
        # 6.6 (input_dev 1632, signal_struct 1136) and 6.12 (1592, 1120) both work.
        self.assertNotIn("u64(p, 24) == 1592", self.exp)
        self.assertNotIn("u64(p, 24) != 0xb8ULL", self.exp)
        self.assertNotIn("u64(p, 24) != 1120ULL", self.exp)
        self.assertNotIn("u64(raw3, i3 + 16) == 1592ULL", self.exp)
        self.assertIn("u64(p, 24) == INPUT_DEV_REQ && u64(p, 32) == INPUT_DEV_ALLOC", self.exp)
        self.assertIn("u64(p, 24) != CRED_REQ || u64(p, 32) != CRED_ALLOC", self.exp)
        self.assertIn("u64(p, 24) != SIGNAL_STRUCT_SIZE", self.exp)

        fe = profile(ASSETS / "profiles/S741BXXS4AZL2.profile")
        self.assertEqual(0xFFFFFFC080BC5724, fe["site_slide_input"])
        self.assertEqual(0xFFFFFFC0800E51C8, fe["site_cred"])
        self.assertEqual(0xFFFFFFC08233B3B4, fe["site_paranoid"])

    def test_exact_s948_profile_inventory_and_hashes(self):
        files = sorted((ASSETS / "profiles").glob("*.profile"))
        self.assertEqual(set(EXPECTED_RELEASES), {path.stem for path in files})
        records = {Path(item["path"]).name: item for item in self.provenance["profiles"]}
        for path in files:
            parsed = profile(path)
            self.assertEqual(EXPECTED_RELEASES[path.stem], parsed["release"])
            self.assertEqual(records[path.name]["sha256"], digest(normalized(path)))
            for key in (
                "site_slide_input", "site_cred", "site_paranoid", "addr_selinux_state",
                "addr_kptr_restrict", "addr_kdp_enable", "addr_creds_hash",
            ):
                self.assertGreater(parsed[key], 0, f"{path.name}:{key}")
            expected_layout = S26FE_LAYOUT if path.stem == "S741BXXS4AZL2" else DEFAULT_LAYOUT
            for key, expected in expected_layout.items():
                self.assertEqual(expected, parsed[key], f"{path.name}:{key}")
        fe = profile(ASSETS / "profiles/S741BXXS4AZL2.profile")
        self.assertEqual(0, fe["tested"], "S26 FE candidate must remain tested=0 until RMGU device validation")

    def test_s9480_bzl3_cred_site_is_the_allocator_return_instruction(self):
        # prepare_creds starts at 0xffffffc080144b98. Its allocator BL is at
        # +0x28, so the trace site is the following instruction at +0x2c.
        # The initial profile mistakenly used +0x48, after memmove, and every
        # credential scan missed (issue #98).
        p = profile(ASSETS / "profiles/S9480ZHS6BZL3.profile")
        self.assertEqual(0xFFFFFFC080144BC4, p["site_cred"])
        self.assertEqual(184, p["cred_req"])
        self.assertEqual(192, p["cred_alloc"])
        self.assertEqual(1, p["tested"], "CI 199 validated this exact profile on SM-S9480")

    def test_fake_input_builders_stay_inside_the_spray_and_model_the_stores(self):
        target = 0xFFFFFFC080123450
        for path in (ASSETS / "profiles").glob("*.profile"):
            p = profile(path)
            for key, width in (("dev_evbit", 8), ("dev_swbit", 8), ("dev_swstate", 8),
                               ("dev_num", 4), ("dev_max", 4), ("dev_vals", 8)):
                self.assertGreaterEqual(p[key], 0)
                self.assertLessEqual(p[key] + width, SPRAY_LEN, f"{path.name}:{key}")
            for fixed in (False, True):
                buf = bytearray(SPRAY_LEN)
                struct.pack_into("<Q", buf, p["dev_evbit"], 0x20 if fixed else 0x21)
                struct.pack_into("<Q", buf, p["dev_swbit"], 1 << 14)
                struct.pack_into("<Q", buf, p["dev_swstate"], (1 << 14) if fixed else 0)
                struct.pack_into("<I", buf, p["dev_num"], 0)
                struct.pack_into("<I", buf, p["dev_max"], 0x1000)
                struct.pack_into("<Q", buf, p["dev_vals"], target)
                store = struct.pack("<HHI", 5, 14, 0) if fixed else struct.pack("<HHI", 0, 0, 0)
                self.assertEqual(8, len(store))
                self.assertEqual(target, struct.unpack_from("<Q", buf, p["dev_vals"])[0])
                self.assertEqual(0, struct.unpack_from("<I", buf, p["dev_num"])[0])
                if fixed:
                    self.assertEqual(b"\x05\x00\x0e\x00\x00\x00\x00\x00", store)
                else:
                    self.assertEqual(b"\0" * 8, store)
        self.assertIn("uint64_t evbit = 0x21;", self.exp)
        self.assertIn("uint64_t evbit = 0x20;", self.exp)

    def test_touch_descriptor_allows_the_samsung_teardown(self):
        touch = self.exp[self.exp.index("static const unsigned char rdesc_touch"):
                         self.exp.index("static const unsigned char rdesc_pad")]
        self.assertIn("0x09, 0x54, 0x15, 0x00, 0x25, 0x7f", touch)
        self.assertNotIn("0x09, 0x42", touch)
        self.assertNotIn("0x05, 0x01, 0x09, 0x30", touch)
        self.assertIn("learn fallback value=0", self.exp)
        self.assertIn("static int ncpu(void)", self.exp)
        self.assertIn("kmprobe freed=", self.exp)
        self.assertIn("trace_scan_min", self.exp)

    def test_capability_store_sequence_contains_sys_module(self):
        cred = bytearray(DEFAULT_LAYOUT["cred_alloc"])
        offsets = (0x30, 0x32, 0x38, 0x3A, 0x40, 0x42, 0x48, 0x4A, 0x50, 0x52)
        for offset in offsets:
            cred[offset:offset + 8] = struct.pack("<HHI", 5, 14, 0)
        effective = struct.unpack_from("<Q", cred, DEFAULT_LAYOUT["cred_cap_eff"])[0]
        self.assertEqual(0x0000000E00050005, effective)
        self.assertTrue(effective & (1 << 16), "CAP_SYS_MODULE missing")
        self.assertIn("0x30, 0x32, 0x38, 0x3a, 0x40, 0x42, 0x48, 0x4a, 0x50, 0x52", self.exp)

    def test_preflight_precedes_exploit_and_invalid_cred_is_refused(self):
        main = self.exp[self.exp.index("int main(int argc, char **argv)"):]
        self.assertLess(main.index("ksu_materialize()"), main.index("exploit_main(argc, argv)"))
        self.assertIn("CVE99491_PROFILE is required", self.endgame)
        self.assertLess(
            self.endgame.index("s26u_profile_init();"),
            self.endgame.index("incomplete or invalid CVE-2026-99491 runtime profile"),
        )
        self.assertIn("struct s26u_profile g_prof;", self.endgame)
        header = (CVE / "s26u_profile.h").read_text()
        self.assertIn("extern struct s26u_profile g_prof;", header)
        self.assertNotIn("static struct s26u_profile g_prof", header)
        self.assertIn("strcmp(name.release, g_prof.release)", self.endgame)
        self.assertIn("valid_profile_layout", self.endgame)
        rootw = self.exp.index("if (getenv(\"ROOTW\"))")
        condition = self.exp.index("if (!cred ||", rootw)
        guard = self.exp.index("refusing invalid credential pointer", condition)
        defex = self.exp.index("ADDR_CREDS_HASH + slide", guard)
        self.assertLess(condition, guard)
        self.assertLess(guard, defex)
        self.assertIn("(cred >> 48) != 0xffffULL", self.exp[condition:defex])
        refused = self.exp[guard:defex]
        self.assertIn("continue;", refused)
        self.assertNotIn("return ", refused)
        self.assertIn("slide leak retry", self.exp)
        self.assertIn("learn retry", self.exp)
        self.assertNotIn("usleep(180000)", self.exp)

    def test_parker_exit_and_short_marker_check_do_not_print_false_failure(self):
        main = self.exp[self.exp.index("int main(int argc, char **argv)"):]
        parker = main.index('!strcmp(argv[1], "xsleep")')
        self.assertLess(parker, main.index("s26u_profile_init();"))
        self.assertLess(parker, main.index("ksu_materialize()"))
        parker_exit = main[parker:main.index("s26u_profile_init();")]
        self.assertIn("return 0;", parker_exit)
        self.assertNotIn("pause()", parker_exit)
        self.assertNotIn("pause()", main)
        self.assertIn("if (r != 0 && r != 2)", main)
        self.assertIn("#define RMGU_BRIDGE_WAIT_MS 5000L", self.endgame)
        self.assertIn("no bridge markers after the short check; app verification continues",
                      self.endgame)
        self.assertNotIn("#define RMGU_BRIDGE_WAIT_MS 130000L", self.endgame)

    def test_loaded_profile_is_visible_to_the_endgame_unit(self):
        import os
        import tempfile
        profile_text = (ASSETS / "profiles" / "S948BXXU7ZZLC.profile").read_text()
        with tempfile.TemporaryDirectory() as temporary:
            work = Path(temporary)
            (work / "profile.txt").write_text(profile_text)
            (work / "define.c").write_text(
                '#include "s26u_runtime.h"\n'
                "struct s26u_profile g_prof;\nint g_s26u_profile_ready;\n"
            )
            (work / "loader.c").write_text(
                '#include "s26u_runtime.h"\n'
                "void load_profile(void) { s26u_profile_init(); }\n"
            )
            (work / "reader.c").write_text(
                '#include "s26u_runtime.h"\n'
                "const char *seen_release(void) { return g_prof.release; }\n"
                "unsigned long long seen_site(void) { return g_prof.site_slide_input; }\n"
            )
            (work / "main.c").write_text(
                "#include <string.h>\n"
                "void load_profile(void);\n"
                "const char *seen_release(void);\n"
                "unsigned long long seen_site(void);\n"
                "int main(void) {\n"
                "  load_profile();\n"
                "  if (strcmp(seen_release(), "
                "\"6.12.69-android16-6-p79489ee-abogkiS948BXXU7ZZLC-4k\") != 0) return 2;\n"
                "  return seen_site() == 0xffffffc080383294ULL ? 0 : 3;\n"
                "}\n"
            )
            binary = work / "profile-share"
            compile = subprocess.run(
                ["gcc", "-Wall", "-Wextra", "-Werror", f"-I{CVE}", "-o", str(binary),
                 str(work / "define.c"), str(work / "loader.c"),
                 str(work / "reader.c"), str(work / "main.c")],
                cwd=work, text=True, capture_output=True,
            )
            self.assertEqual(compile.returncode, 0, compile.stderr)
            env = os.environ.copy()
            env["CVE99491_PROFILE"] = str(work / "profile.txt")
            run = subprocess.run([str(binary)], cwd=work, env=env, text=True, capture_output=True)
            self.assertEqual(run.returncode, 0, run.stdout + run.stderr)
            self.assertIn("profile loaded", run.stdout)

    def test_no_onesu_module_install_or_reboot_endgame_was_linked(self):
        forbidden = (
            "OneSU", "ko_patch", "ksu_module.bin", "CVE_KSU_PATCHED", "grant_root",
            "stage_install", "SYS_reboot", "soft_reboot", "late-load --allow-shell",
        )
        code = re.sub(r"/\*.*?\*/", "", self.endgame, flags=re.S)
        code = re.sub(r"//[^\n]*", "", code)
        for token in forbidden:
            self.assertNotIn(token, code)
        for required in ("RMGU_FLAVOR", "SYS_memfd_create", "SYS_finit_module", "SYS_init_module",
                         "ENODEV", "/dev/dfm0", "/dev/dfm1", "backend_live"):
            self.assertIn(required, self.endgame)
        self.assertFalse(list(ASSETS.rglob("*.ko-syms.txt")))
        self.assertFalse(list(ASSETS.rglob("ksu_module.bin")))

    def test_provenance_covers_every_reviewed_input(self):
        sources = {Path(item["path"]).name for item in self.provenance["sources"]}
        self.assertEqual({"exp.c", "hold.c", "s26u_constants.h", "s26u_profile.h",
                          "s26u_runtime.h", "rmgu_endgame.c", "ko_images.S"}, sources)
        self.assertEqual("a569e377eaa0f7a361e12bfc75b4311d35ae624f",
                         self.provenance["upstream"]["commit"])
        for item in self.provenance["sources"]:
            path = ROOT / item["path"]
            self.assertEqual(item["sha256"], digest(normalized(path)), path.name)


if __name__ == "__main__":
    unittest.main()
