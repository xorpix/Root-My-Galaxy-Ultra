#!/usr/bin/env python3
"""Host-only qualification for RMGU's experimental A17 CVE-2026-98260 candidate.

Inspects the static ELF, bridges, per-flavor android13-5.15 daemons and profile
bytes and checks the source safety gates. Never executes the ARM64 binary or
touches a device.
"""
from __future__ import annotations

import hashlib
import json
from pathlib import Path
import subprocess
import sys
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))
import build_cve98260 as build_tool
from test_backend_bundle import extract_driver

CVE = ROOT / "app/src/main/cpp/cve98260"
ASSETS = ROOT / "app/src/main/assets/cve98260"
BRIDGE_DIR = CVE / "bridge"
BRIDGE = BRIDGE_DIR / "dirtyfrag-android13-5.15-kernelsu.ko"
TCLEAN = BRIDGE_DIR / "a17tclean.ko"
TCLEAN_SRC = CVE / "tclean" / "a17tclean.c"

EXPECTED_FLAVORS = {
    "kernelsu": (32778, "me.weishu.kernelsu", b"late-load --package-name me.weishu.kernelsu"),
    "kernelsu-next": (33769, "com.rifsxd.ksunext", b"late-load --package-name com.rifsxd.ksunext"),
    "resukisu": (35353, "org.bakasu.bakasu", b"late-load --package-name org.bakasu.bakasu"),
    "kowsu": (32805, "com.kowx712.supermanager", None),
    "sukisu": (35204, "com.sukisu.nova", None),
}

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
        self.assertEqual(1, len(files), "expected exactly one A17 firmware profile")
        fields = build_tool.parse_profile_bytes(files[0].read_bytes())
        for key, want in EXPECTED_PROFILE.items():
            self.assertEqual(want, fields[key], f"profile {key}")
        timer_site = int(fields["timer_site"], 16)
        self.assertEqual(0x768, timer_site & 0xFFF, "timer_site page offset vs live trace")
        slide = 0xFFFFFFC008392768 - timer_site
        self.assertEqual(0, slide & 0xFFF, "slide derived from reporter live trace must be page-aligned")
        self.assertEqual("0", fields["trace_kmem_alloc"], "trace IDs must probe at runtime")

    def test_elf_static_and_contains_all_five_bridges(self):
        data = (ASSETS / "exploit").read_bytes()
        build_tool.elf_checks(data)
        bprov = json.loads((BRIDGE_DIR / "provenance.json").read_text(encoding="utf-8"))
        for flavor in EXPECTED_FLAVORS:
            path = BRIDGE_DIR / f"dirtyfrag-android13-5.15-{flavor}.ko"
            bridge = path.read_bytes()
            self.assertIn(bridge, data, f"exploit must embed unchanged {path.name}")
            self.assertIn(b"vermagic=5.15.202", bridge, f"{flavor} bridge vermagic")
            self.assertIn(b"cleanup_module", bridge, f"{flavor} bridge module_exit symbol")
            self.assertIn(b"name=dfroot", bridge, f"{flavor} bridge module name")
            self.assertIn(b"already returns zero, skipping", bridge, f"{flavor} bridge size-guard log")
            self.assertNotIn(b"allow_shell", bridge, f"{flavor} bridge must not pass allow_shell")
            for marker in (b"/dev/dfm0", b"/dev/dfm1", b"df-noro", b"df-wipe-requested", b"df-disable-modules"):
                self.assertIn(marker, bridge, f"{flavor} bridge missing marker {marker!r}")
            _ver, _pkg, expected_cmd = EXPECTED_FLAVORS[flavor]
            if expected_cmd is not None:
                self.assertIn(expected_cmd, bridge, f"{flavor} bridge late-load command")
            else:
                self.assertNotIn(b"--package-name", bridge, f"{flavor} bridge uses daemon default package")
            rec = bprov["images"][path.name]
            self.assertEqual(len(bridge), rec["size"], "bridge provenance size")
            self.assertEqual(hashlib.sha256(bridge).hexdigest(), rec["sha256"], "bridge provenance sha256")

        # A17-only kernel zombie CPU timerqueue cleanup module embedded unchanged.
        tc = TCLEAN.read_bytes()
        self.assertIn(tc, data, "exploit must embed unchanged a17tclean.ko")
        self.assertIn(b"vermagic=5.15.202", tc)
        self.assertIn(b"cleanup_module", tc, "a17tclean must have module_exit CFI entry")
        self.assertIn(b"name=a17tclean", tc)
        self.assertIn(b"remaining_dirty", tc)
        self.assertIn(b"cleaned_bases", tc)
        self.assertNotIn(b"allow_shell", tc)
        trec = bprov["images"][TCLEAN.name]
        self.assertEqual(len(tc), trec["size"])
        self.assertEqual(hashlib.sha256(tc).hexdigest(), trec["sha256"])

    def test_five_android13_5_15_daemons_embed_matching_drivers(self):
        manifest = json.loads((ASSETS / "backends-manifest.json").read_text(encoding="utf-8"))
        self.assertEqual("android13-5.15", manifest["kmi"])
        self.assertEqual(set(EXPECTED_FLAVORS), set(manifest["flavors"]))
        kt = (ROOT / "app/src/main/java/dev/busung/s25uroot/Cve98260Catalog.kt").read_text(encoding="utf-8")
        df_ksud = (ROOT / "app/src/main/assets/df/ksud").read_bytes()
        seen_daemons = set()
        seen_drivers = set()

        for flavor, (version, _pkg, _cmd) in EXPECTED_FLAVORS.items():
            info = manifest["flavors"][flavor]
            self.assertEqual(version, info["version"], f"{flavor} driver version")
            self.assertEqual(7, info["uapi"], f"{flavor} UAPI")
            self.assertEqual(f"cve98260/ksud/{flavor}", info["ksudAsset"])
            ksud = (ASSETS / "ksud" / flavor).read_bytes()
            self.assertEqual(info["ksud"]["size"], len(ksud), f"{flavor} ksud size")
            self.assertEqual(info["ksud"]["sha256"], hashlib.sha256(ksud).hexdigest(), f"{flavor} ksud sha256")
            self.assertIn(f'ksudAssetPath = "cve98260/ksud/{flavor}"', kt)
            self.assertIn(f"ksudSize = {len(ksud)}L", kt)
            self.assertIn(f'ksudSha256 = "{hashlib.sha256(ksud).hexdigest()}"', kt)

            # Not shared 6.12 daemons and not diabl0w's df/ksud.
            self.assertNotEqual(df_ksud, ksud, f"{flavor} must not reuse df/ksud")
            shared = (ROOT / "app/src/main/assets/azhl" / flavor / "ksud").read_bytes()
            self.assertNotEqual(shared, ksud, f"{flavor} must not reuse 6.12 azhl ksud")
            self.assertIn(b".ksud-stage", ksud, f"{flavor} ksud must have RMGU patched late-load staging")
            self.assertIn(info["daemon_version"].encode(), ksud, f"{flavor} ksud version string")
            self.assertNotIn(ksud, seen_daemons, f"{flavor} daemon must be distinct")
            seen_daemons.add(ksud)

            # Exact built driver embedded in this daemon, built for android13-5.15.
            ko_record = info["kernelsu.ko"]
            driver = extract_driver(ksud, ko_record)
            self.assertEqual(ko_record["size"], len(driver), f"{flavor} embedded driver size")
            self.assertEqual(ko_record["sha256"], hashlib.sha256(driver).hexdigest(), f"{flavor} embedded driver sha256")
            self.assertIn(b"vermagic=5.15.202", driver, f"{flavor} driver must be built for android13-5.15")
            self.assertIn(b"name=kernelsu", driver)
            six12_sha = json.loads(
                (ROOT / "backends" / flavor / "build-manifest.json").read_text(encoding="utf-8")
            )["outputs"]["kernelsu.ko"]["sha256"]
            self.assertNotEqual(six12_sha, ko_record["sha256"], f"{flavor} driver must not be the 6.12 build")
            self.assertNotIn(driver, seen_drivers, f"{flavor} driver must be distinct")
            seen_drivers.add(driver)

        # Manifest bridge records also cover the embedded cleanup module.
        tdata = TCLEAN.read_bytes()
        trec = manifest["bridges"]["a17tclean.ko"]
        self.assertEqual(len(tdata), trec["size"])
        self.assertEqual(hashlib.sha256(tdata).hexdigest(), trec["sha256"])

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

        # Multi-flavor RMGU_FLAVOR allowlist in profile.c and bridge selection in ksu_prepare_module.
        for flavor in EXPECTED_FLAVORS:
            self.assertIn(f'"{flavor}"', prof, f"profile.c must accept flavor {flavor}")
        self.assertIn('getenv("RMGU_FLAVOR")', src, "native selects bridge from RMGU_FLAVOR")
        for sym in ("bridge_kernelsu_start", "bridge_kernelsu_next_start", "bridge_resukisu_start",
                    "bridge_kowsu_start", "bridge_sukisu_start"):
            self.assertIn(sym, src, f"ksu_prepare_module must reference {sym}")
        self.assertIn('logf("KSU_CHAIN_OK\\n")', src, "native still reports KSU_CHAIN_OK")
        self.assertIn('park_forever("failed-plant zombies held; full reboot required")', src,
                      "held zombies still park forever after chain OK")

        # test8 reboot-panic fix: burst-hit plants MUST still waitpid-reap (reaping rb_erase is the
        # write primitive itself, proven in test6), while held g_held zombies are cleaned in kernel
        # by a17tclean at bridge stage and reaped only when remaining_dirty == 0.
        self.assertNotIn("holding zombie for kernel rbtree cleanup", src, "burst-hit must not hold before write")
        burst_idx = src.index("burst hit=%d")
        reap_idx = src.index("waitpid(T, &st, 0)", burst_idx)
        ok_idx = src.index("res->V = V", burst_idx)
        self.assertLess(reap_idx, ok_idx, "burst-hit waitpid rb_erase write runs before res->ok")
        self.assertGreaterEqual(src.count("hold_zombie()"), 4, "miss/non-SIGKILL zombies still held for bridge cleanup")
        self.assertIn("static int a17_reap_cleaned_zombies(void)", src)
        self.assertIn("read_tc_param_int(\"remaining_dirty\", &rd)", src)
        self.assertIn("WEXITED | WNOHANG | WNOWAIT", src, "zombie children check uses non-reaping WNOWAIT")
        self.assertIn('"/sys/module/a17tclean/parameters/%s"', src, "module clean status read from sysfs")
        self.assertIn("if (g_held)\n            a17_reap_cleaned_zombies();", src,
                      "post-bridge cleanup runs before cgroup_detach/park")
        self.assertIn("CVE_TCLEAN_MEMFD", src)
        self.assertIn('"CVE_TCLEAN_MEMFD"', src, "CVE_TCLEAN_MEMFD in child env list")
        self.assertIn("static char *ep[16];", src, "child env pointer array enlarged for tclean env")
        self.assertIn("static char buf[14][512];", src, "child env string array enlarged for tclean env")

        child_src = child
        self.assertIn("CVE_TCLEAN_MEMFD", child_src)
        self.assertIn("a17tclean finit0 ok", child_src)
        self.assertIn("a17tclean finit0 rc=%ld errno=%d finit3", child_src)

        tc_src = TCLEAN_SRC.read_text(encoding="utf-8")
        self.assertIn('MODULE_LICENSE("GPL")', tc_src)
        self.assertIn("module_exit(a17tclean_exit);", tc_src)
        self.assertIn("write_lock(&tasklist_lock)", tc_src)
        self.assertIn("#define TASK_OFF_EXIT_STATE     0x56cUL", tc_src)
        self.assertIn("#define TASK_OFF_PCT            0x738UL", tc_src)
        self.assertIn("#define TASK_OFF_TASKS          0x4d0UL", tc_src)
        self.assertIn("#define TASK_OFF_THREAD_GROUP   0x688UL", tc_src)
        self.assertIn("remaining_dirty", tc_src)
        self.assertIn("return -EIO;", tc_src, "module refuses load if any dirty zombie queue remains")

        self.assertIn("is not page-aligned", src, "slide page-alignment guard log")
        self.assertGreaterEqual(src.count("& 0xFFFULL) != 0"), 2, "slide guards in calibrate_base and run_plant")

        self.assertIn("MODULE_INIT_IGNORE_VERMAGIC", child, "bridge loader vermagic fallback")
        self.assertIn("e == ENODEV", child, "bridge ENODEV success contract")
        self.assertIn("rep.ksu_ret = 0;", child, "bridge child normalizes ENODEV success to ksu_ret=0")
        self.assertNotIn("rep.ksu_ret = (int)rc;", child, "bridge child no longer copies raw -1 ENODEV rc into ksu_ret")
        self.assertIn("_exit(ok ? 0 : 2);", child, "bridge child exits 0 on ENODEV bridge success")
        self.assertIn("rep.ksu_ret != 0", src, "parent still rejects non-zero ksu_ret reports")

        self.assertIn('"ksugrant"', main, "ksugrant refused in main")
        self.assertIn('"shell"', main, "shell refused in main")

        lc = (CVE / "lifecycle.h").read_text(encoding="utf-8")
        self.assertIn('"rmgnext-cve9826"', lc, "lifecycle tracks truncated post-exec rmgnext-cve98260 comm")

        # 5.15 mm_page_alloc gfp_flags offset fix: offsets come from BTF-verified struct layout
        self.assertIn("field_u64(b, p, fp_pa_gfp)", src, "page_alloc gfp read uses format-derived offset")
        self.assertNotIn('"/format"', src, "no tracefs format file open dependency")
        self.assertIn("fp_pa_gfp = (struct trace_field_pos){20, 4};", src, "BTF-exact 5.15 gfp offset 20 size 4")
        self.assertIn("if (trace_fields_init() != 0)", src, "trace fields initialized before parse")
        self.assertIn("if (verify_page_alloc_fields(raw, evs) != 0)", src, "live page_alloc self-check before UAF")
        self.assertLess(src.index("verify_page_alloc_fields(raw, evs)"),
                        src.index("g_base = calibrate_base(raw, evs)"), "self-check runs before calibrate_base/UAF")
        self.assertNotIn("migratetype = p + 36", src, "old hardcoded 6.12 migratetype offset removed")

        # test4 trigger: exec_update_lock contention + ESRCH-timed SIGKILL after de_thread
        self.assertNotIn("prepare_fragmented_range", src, "old VMA mprotect trigger removed")
        self.assertNotIn("static int locker_fn", src, "old mprotect locker_fn removed")
        self.assertIn("exec_update_lock", src, "DZL2 exec_update_lock trigger documented")
        self.assertIn("pread(g_reader_fds[slot], buf, sizeof(buf), 0)", src, "reader swarm uses pread")
        self.assertIn("nspawn < READER_OK_MIN || good_sum < 200", src, "reader warmup fail-closed gate")
        self.assertIn("syscall(SYS_tgkill, tgid, tid, 0)", src, "killer waits for old TID ESRCH after de_thread")
        self.assertIn("si.si_code != CLD_KILLED", src, "reap requires SIGKILL death")
        self.assertIn("burst missed; holding zombie", src, "burst miss still holds zombie without reaping")

        # Java launch returns on KSU_CHAIN_OK without killing a parked holder and passes per-flavor RMGU_FLAVOR.
        launch_kt = (ROOT / "app/src/main/java/dev/busung/s25uroot/Cve98260Launch.kt").read_text(encoding="utf-8")
        self.assertIn("if (chainOk) {", launch_kt)
        self.assertIn("RMGU_FLAVOR=$flavorId", launch_kt)
        self.assertNotIn(".destroyForcibly()", launch_kt)
        self.assertNotIn("process.destroy()", launch_kt)

        # Java entry Support Check accepts exact A17 profile
        bpol = (ROOT / "app/src/main/java/dev/busung/s25uroot/BackendRunPolicy.kt").read_text(encoding="utf-8")
        self.assertIn("Cve98260Catalog.matches(snapshot)", bpol, "initialSupportRefusal includes A17")


if __name__ == "__main__":
    unittest.main()
