#!/usr/bin/env python3
"""Host-only qualification for RMGU's experimental A17 CVE-2026-98260 candidate.

Inspects the static ELF, bridge and profile bytes and checks the source safety
gates. Never executes the ARM64 binary or touches a device.
"""
from __future__ import annotations

import hashlib
from pathlib import Path
import subprocess
import sys
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))
import build_cve98260 as build_tool

CVE = ROOT / "app/src/main/cpp/cve98260"
ASSETS = ROOT / "app/src/main/assets/cve98260"
BRIDGE = CVE / "bridge" / "dirtyfrag-android13-5.15-kernelsu.ko"

EXPECTED_PROFILE = {
    "release": "5.15.197-android13-3-34492332",
    "version": "#1 SMP PREEMPT Mon Dec 14 09:45:12 KST 2026",
    "timer_site": "0xffffffc0081ba768",
    "timer_alloc": "0x108",
    "cred_low21": "0x113434",
    "cred_req": "0xb0",
    "cred_alloc": "0xc0",
    "cred_uid_off": "4",
    "selinux_state": "0xffffffc00a5d8fa0",
    "kdp_ro_cred": "1",
    "defex_creds_fast_hash": "0xffffffc00a65d568",
    "verified": "0",
}


class Cve98260HostTest(unittest.TestCase):
    def test_provenance_and_pins(self):
        proc = subprocess.run(
            [sys.executable, str(ROOT / "tools/build_cve98260.py"), "--check"],
            cwd=ROOT, capture_output=True, text=True,
        )
        self.assertEqual(0, proc.returncode, (proc.stdout + proc.stderr)[-500:])
        exp = (ASSETS / "exploit").read_bytes()
        prof = (ASSETS / "profiles" / "A176BXXS9DZL2.profile").read_bytes()
        kt = (ROOT / "app/src/main/java/dev/busung/s25uroot/Cve98260Catalog.kt").read_text(encoding="utf-8")
        self.assertIn(f"const val EXPLOIT_SIZE = {len(exp)}L", kt, "EXPLOIT_SIZE pin mismatch")
        self.assertIn(f'const val EXPLOIT_SHA256 = "{hashlib.sha256(exp).hexdigest()}"', kt, "EXPLOIT_SHA256 pin mismatch")
        self.assertIn(f'const val PROFILE_SHA256 = "{hashlib.sha256(prof).hexdigest()}"', kt, "PROFILE_SHA256 pin mismatch")

    def test_profile_exact_identity_and_values(self):
        files = build_tool.profile_files()
        self.assertEqual(1, len(files), "expected exactly one A17 profile")
        fields = build_tool.parse_profile_bytes(files[0].read_bytes())
        for key, want in EXPECTED_PROFILE.items():
            self.assertEqual(want, fields[key], f"profile {key}")
        timer_site = int(fields["timer_site"], 16)
        self.assertEqual(0x768, timer_site & 0xFFF, "timer_site page offset vs live trace")
        slide = 0xFFFFFFC008392768 - timer_site
        self.assertEqual(0, slide & 0xFFF, "slide derived from reporter live trace must be page-aligned")
        self.assertEqual("0", fields["trace_kmem_alloc"], "trace IDs must probe at runtime")

    def test_elf_static_and_contains_bridge(self):
        data = (ASSETS / "exploit").read_bytes()
        build_tool.elf_checks(data)
        bridge = BRIDGE.read_bytes()
        self.assertIn(b"vermagic=5.15.202", bridge, "bridge vermagic")
        self.assertIn(b"cleanup_module", bridge, "bridge module_exit symbol")
        self.assertIn(b"name=dfroot", bridge, "bridge module name")
        self.assertIn(b"late-load --package-name me.weishu.kernelsu", bridge, "bridge late-load command")
        self.assertIn(b"already returns zero, skipping", bridge, "bridge size-guard log")
        for marker in (b"/dev/dfm0", b"/dev/dfm1", b"df-noro", b"df-wipe-requested", b"df-disable-modules"):
            self.assertIn(marker, bridge, f"bridge missing marker {marker!r}")
        import json
        bprov = json.loads((BRIDGE.parent / "provenance.json").read_text(encoding="utf-8"))
        rec = bprov["images"][BRIDGE.name]
        self.assertEqual(len(bridge), rec["size"], "bridge provenance size")
        self.assertEqual(hashlib.sha256(bridge).hexdigest(), rec["sha256"], "bridge provenance sha256")

    def test_source_gates_and_no_onesu_endgame(self):
        src = (CVE / "cve98260.c").read_text(encoding="utf-8")
        prof = (CVE / "profile.c").read_text(encoding="utf-8")
        vp = (CVE / "vuln_precheck.h").read_text(encoding="utf-8")
        child = (CVE / "bridge_child.c").read_text(encoding="utf-8")
        main = (CVE / "main.c").read_text(encoding="utf-8")

        self.assertNotIn("ko_patch_cli(", src, "ko_patch call must not exist")
        for text in (src, vp, prof):
            self.assertNotIn("CVE98260_RELEASE", text, "release override must not exist")

        self.assertIn('strcmp(p.version, u.version) != 0', prof, "exact uname version check")
        self.assertIn('strcmp(p.release, u.release) != 0', prof, "exact release check")
        self.assertIn("p.kdp_ro_cred != 1", prof, "KDP evict mode required")
        self.assertIn("getuid() != 2000", prof, "shell UID 2000 required")
        self.assertIn("same_boot_marker_present(getenv(\"CVE_PARKED_FILE\"))", prof, "same-boot parked marker check")
        self.assertIn("int force = 0;", vp, "precheck force bypass disabled")

        self.assertIn("is not page-aligned", src, "slide page-alignment guard log")
        self.assertGreaterEqual(src.count("& 0xFFFULL) != 0"), 2, "slide guards in calibrate_base and run_plant")

        self.assertIn("MODULE_INIT_IGNORE_VERMAGIC", child, "bridge loader vermagic fallback")
        self.assertIn("e == ENODEV", child, "bridge ENODEV success contract")
        # test5 fix: dfroot_init intentionally returns ENODEV after running UMH;
        # bridge_child must report normalized ksu_ret = 0 on ok and exit 0 so the
        # parent does not treat ENODEV (ksu_ret=-1, exit 0x200) as a loader failure.
        self.assertIn("rep.ksu_ret = 0;", child, "bridge child normalizes ENODEV success to ksu_ret=0")
        self.assertNotIn("rep.ksu_ret = (int)rc;", child, "bridge child no longer copies raw -1 ENODEV rc into ksu_ret")
        self.assertIn("_exit(ok ? 0 : 2);", child, "bridge child exits 0 on ENODEV bridge success")
        self.assertIn("rep.ksu_ret != 0", src, "parent still rejects non-zero ksu_ret reports")

        self.assertIn('"ksugrant"', main, "ksugrant refused in main")
        self.assertIn('"shell"', main, "shell refused in main")

        lc = (CVE / "lifecycle.h").read_text(encoding="utf-8")
        self.assertIn('"rmgnext-cve9826"', lc, "lifecycle tracks truncated post-exec rmgnext-cve98260 comm")

        # 5.15 mm_page_alloc gfp_flags offset fix: offsets come from tracefs format files, not hardcoded p+24
        self.assertIn("field_u64(b, p, fp_pa_gfp)", src, "page_alloc gfp read uses format-derived offset")
        self.assertNotIn('"/format"', src, "no tracefs format file open dependency")
        self.assertIn("fp_pa_gfp = (struct trace_field_pos){20, 4};", src, "BTF-exact 5.15 gfp offset 20 size 4")
        self.assertIn("if (trace_fields_init() != 0)", src, "trace fields initialized before parse")
        self.assertIn("if (verify_page_alloc_fields(raw, evs) != 0)", src, "live page_alloc self-check before UAF")
        self.assertLess(src.index("verify_page_alloc_fields(raw, evs)"),
                        src.index("g_base = calibrate_base(raw, evs)"), "self-check runs before calibrate_base/UAF")
        self.assertNotIn("migratetype = p + 36", src, "old hardcoded 6.12 migratetype offset removed")

        # test4 trigger: on DZL2 exec_mmap uses uninterruptible down_read on mmap_lock,
        # so mprotect lockers cannot force -EINTR; contend exec_update_lock with /proc
        # readers and send SIGKILL after de_thread ESRCH on the old TID instead.
        self.assertNotIn("prepare_fragmented_range", src, "old VMA mprotect trigger removed")
        self.assertNotIn("static int locker_fn", src, "old mprotect locker_fn removed")
        self.assertIn("exec_update_lock", src, "DZL2 exec_update_lock trigger documented")
        self.assertIn("pread(g_reader_fds[slot], buf, sizeof(buf), 0)", src, "reader swarm uses pread")
        self.assertIn("nspawn < READER_OK_MIN || good_sum < 200", src, "reader warmup fail-closed gate")
        self.assertIn("syscall(SYS_tgkill, tgid, tid, 0)", src, "killer waits for old TID ESRCH after de_thread")
        self.assertIn("si.si_code != CLD_KILLED", src, "reap requires SIGKILL death")
        self.assertIn("burst missed; holding zombie", src, "burst miss still holds zombie without reaping")

        # Java entry Support Check accepts exact A17 profile
        bpol = (ROOT / "app/src/main/java/dev/busung/s25uroot/BackendRunPolicy.kt").read_text(encoding="utf-8")
        self.assertIn("Cve98260Catalog.matches(snapshot)", bpol, "initialSupportRefusal includes A17")


if __name__ == "__main__":
    unittest.main()
