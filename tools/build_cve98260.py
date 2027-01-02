#!/usr/bin/env python3
"""Build and verify RMGU's CVE-2026-98260 static Android candidate payload.

Only one firmware profile is supported: the exact SM-A176B / A176BXXS9DZL2 identity.
Five backend bridge flavors (KernelSU, KernelSU-Next, BakaSU, KowSU, SukiSU Nova) are
embedded and selected by RMGU_FLAVOR. No ko_patch, OneSU module, symbol-table
fallback or release override is linked.
"""
from __future__ import annotations

import argparse
import hashlib
import json
import os
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
CVE_DIR = ROOT / "app/src/main/cpp/cve98260"
BRIDGE_DIR = CVE_DIR / "bridge"
BRIDGE_NAMES = (
    "dirtyfrag-android13-5.15-kernelsu.ko",
    "dirtyfrag-android13-5.15-kernelsu-next.ko",
    "dirtyfrag-android13-5.15-resukisu.ko",
    "dirtyfrag-android13-5.15-kowsu.ko",
    "dirtyfrag-android13-5.15-sukisu.ko",
)
BRIDGES = tuple(BRIDGE_DIR / name for name in BRIDGE_NAMES)
BRIDGE = BRIDGES[0]
TCLEAN = BRIDGE_DIR / "a17tclean.ko"
TCLEAN_SOURCE = CVE_DIR / "tclean" / "a17tclean.c"
ASSET_DIR = ROOT / "app/src/main/assets/cve98260"
OUTPUT = ASSET_DIR / "exploit"
PROVENANCE = ASSET_DIR / "provenance.json"
NDK_VERSION = "28.2.13676358"

SOURCES = (
    "cve98260.c",
    "bridge_child.c",
    "main.c",
    "profile.h",
    "profile.c",
    "vuln_precheck.h",
    "lifecycle.h",
    "trace_ids.h",
    "ksu_child.h",
    "bridge_images.S",
)

REQUIRED_PROFILE_KEYS = (
    "release", "version", "label",
    "timer_site", "timer_alloc",
    "cred_low21", "cred_req", "cred_alloc", "cred_uid_off",
    "selinux_state", "kdp_ro_cred", "defex_creds_fast_hash",
    "verified", "trace_kmem_alloc", "trace_kmalloc",
    "trace_mm_page_free", "trace_mm_page_alloc",
)


def normalized(path: Path) -> bytes:
    return path.read_bytes().replace(b"\r\n", b"\n")


def record(data: bytes) -> dict[str, object]:
    return {"size": len(data), "sha256": hashlib.sha256(data).hexdigest()}


def source_record(path: Path) -> dict[str, object]:
    return {"path": path.relative_to(ROOT).as_posix(), **record(normalized(path))}


def binary_record(path: Path) -> dict[str, object]:
    return {"path": path.relative_to(ROOT).as_posix(), **record(path.read_bytes())}


def profile_files() -> list[Path]:
    folder = ASSET_DIR / "profiles"
    return sorted(folder.glob("*.profile")) if folder.is_dir() else []


def parse_profile_bytes(data: bytes) -> dict[str, str]:
    fields: dict[str, str] = {}
    for raw in data.decode("utf-8").splitlines():
        line = raw.strip()
        if not line or line.startswith("#"):
            continue
        if "=" not in line:
            raise ValueError(f"Malformed profile line: {line!r}")
        k, v = line.split("=", 1)
        k, v = k.strip(), v.strip()
        if not k or not v or k in fields:
            raise ValueError(f"Duplicate or empty profile field: {k!r}")
        fields[k] = v
    missing = set(REQUIRED_PROFILE_KEYS) - set(fields)
    extra = set(fields) - set(REQUIRED_PROFILE_KEYS)
    if missing or extra:
        raise ValueError(f"Profile key mismatch missing={sorted(missing)} extra={sorted(extra)}")
    return fields


def inputs() -> dict[str, object]:
    return {
        "sources": [source_record(CVE_DIR / name) for name in SOURCES],
        "bridge": binary_record(BRIDGE),
        "bridges": [binary_record(path) for path in BRIDGES],
        "tclean": binary_record(TCLEAN),
        "tclean_source": source_record(TCLEAN_SOURCE),
        "bridge_provenance": binary_record(BRIDGE_DIR / "provenance.json"),
        "profiles": [source_record(p) for p in profile_files()],
    }


def elf_checks(data: bytes) -> None:
    if len(data) < 64 or data[:7] != b"\x7fELF\x02\x01\x01":
        raise ValueError("Output is not a little-endian 64-bit ELF")
    if struct.unpack_from("<H", data, 18)[0] != 183:
        raise ValueError("Output is not AArch64")
    phoff = struct.unpack_from("<Q", data, 32)[0]
    phentsize, phnum = struct.unpack_from("<HH", data, 54)
    if phentsize != 56 or phoff + phentsize * phnum > len(data):
        raise ValueError("Invalid ELF program headers")
    for index in range(phnum):
        p_type = struct.unpack_from("<I", data, phoff + index * phentsize)[0]
        if p_type == 3:
            raise ValueError("Output has PT_INTERP and is not static")
    for bridge_path in list(BRIDGES) + [TCLEAN]:
        bridge = bridge_path.read_bytes()
        if bridge not in data:
            raise ValueError(f"Output does not contain the unchanged module {bridge_path.name}")
    if b"ko_patch" in data or b"ko-syms" in data:
        raise ValueError("Output still references ko_patch or ko-syms")
    if b"allow_shell" in data or b"root_stage" in data:
        raise ValueError("Output still contains the OneSU bootstrap strings")
    if b"CVE98260_RELEASE" in data:
        raise ValueError("Output still contains uname release override support")
    for required in (b"CVE98260_PROFILE", b"ROOT DONE", b"late-load"):
        if required not in data:
            raise ValueError(f"Output is missing required string {required!r}")


def ndk_revision(ndk: Path) -> str:
    props = ndk / "source.properties"
    for line in props.read_text(encoding="utf-8").splitlines():
        if line.startswith("Pkg.Revision"):
            return line.split("=", 1)[1].strip()
    raise FileNotFoundError(f"{props} has no Pkg.Revision")


def find_ndk(argument: str | None) -> Path:
    candidates: list[Path] = []
    if argument:
        candidates.append(Path(argument))
    for name in ("ANDROID_NDK_HOME", "ANDROID_NDK_ROOT"):
        if os.environ.get(name):
            candidates.append(Path(os.environ[name]))
    if os.name == "nt":
        candidates.append(Path(os.environ["LOCALAPPDATA"]) / "Android/Sdk/ndk" / NDK_VERSION)
    candidates.extend((
        Path("/opt/android-ndk-r28c"),
        ROOT.parent / "android-ndk-r28c",
        Path(os.environ.get("ANDROID_SDK_ROOT", "")) / "ndk" / NDK_VERSION,
        Path(os.environ.get("ANDROID_HOME", "")) / "ndk" / NDK_VERSION,
    ))
    for candidate in candidates:
        if candidate and (candidate / "source.properties").is_file() and ndk_revision(candidate) == NDK_VERSION:
            return candidate.resolve()
    raise FileNotFoundError(f"Android NDK {NDK_VERSION} not found; pass --ndk.")


def build(ndk: Path) -> bytes:
    host = "windows-x86_64" if os.name == "nt" else "linux-x86_64"
    llvm = ndk / "toolchains/llvm/prebuilt" / host
    clang = llvm / "bin" / ("clang.exe" if os.name == "nt" else "clang")
    if not clang.is_file():
        raise FileNotFoundError(clang)
    common = [
        str(clang),
        "--target=aarch64-linux-android30",
        f"--sysroot={llvm / 'sysroot'}",
        "-O2",
        "-static",
        "-Wall",
        "-Wextra",
        "-Werror",
        "-Wno-unused-parameter",
        "-Wno-unused-function",
        "-Wno-unused-variable",
        "-fno-stack-protector",
        "-ffunction-sections",
        "-fdata-sections",
        f"-ffile-prefix-map={CVE_DIR}=.",
    ]
    with tempfile.TemporaryDirectory(prefix="rmgu-98260-") as temporary:
        work = Path(temporary)
        objects = []
        for source in ("cve98260.c", "bridge_child.c", "main.c", "profile.c"):
            output = work / f"{Path(source).stem}.o"
            subprocess.run(
                common + ["-c", source, "-o", str(output)],
                cwd=CVE_DIR,
                check=True,
            )
            objects.append(output)
        assembly = work / "bridge_images.o"
        subprocess.run(
            common + ["-c", "bridge_images.S", "-o", str(assembly)],
            cwd=CVE_DIR,
            check=True,
        )
        objects.append(assembly)
        linked = work / "exploit"
        subprocess.run(
            common + ["-s", "-Wl,--gc-sections", "-Wl,--build-id=none", "-Wl,-z,max-page-size=4096"]
            + [str(item) for item in objects] + ["-o", str(linked)],
            cwd=work,
            check=True,
        )
        data = linked.read_bytes()
    elf_checks(data)
    return data


def write_provenance(data: bytes) -> None:
    document = {
        "schema": 1,
        "upstream": {
            "repo": "https://github.com/jonrazta89/1Root-S26",
            "commit": "48e8339fd00a1d495394460e17792092e0a82035",
            "path": "app/native/cve98260.c",
            "license": "MIT",
        },
        "inputs": inputs(),
        "output": record(data),
    }
    PROVENANCE.write_text(json.dumps(document, indent=2) + "\n", encoding="utf-8", newline="\n")


def verify_checked_in(data: bytes) -> None:
    if not PROVENANCE.is_file() or not OUTPUT.is_file():
        raise SystemExit("CVE-2026-98260 output or provenance is missing; run the build first")
    recorded = json.loads(PROVENANCE.read_text(encoding="utf-8"))
    if recorded.get("inputs") != inputs():
        raise SystemExit("CVE-2026-98260 inputs changed without rebuilding provenance")
    if recorded.get("output") != record(data):
        raise SystemExit("CVE-2026-98260 executable does not match provenance")
    if OUTPUT.read_bytes() != data:
        raise SystemExit("Checked-in CVE-2026-98260 exploit differs from fresh build")


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--ndk", help="Android NDK path (28.2.13676358)")
    parser.add_argument("--check", action="store_true",
                        help="Verify recorded hashes without NDK; with --ndk also rebuild and compare")
    parser.add_argument("--check-record", action="store_true", help=argparse.SUPPRESS)
    args = parser.parse_args()

    for p in profile_files():
        fields = parse_profile_bytes(p.read_bytes())
        if fields["release"] != "5.15.197-android13-3-34492332":
            raise SystemExit(f"Unexpected profile release in {p}: {fields['release']}")

    if args.check:
        if not PROVENANCE.is_file():
            raise SystemExit("CVE-2026-98260 provenance is missing; run the build first")
        recorded = json.loads(PROVENANCE.read_text(encoding="utf-8"))
        if recorded.get("inputs") != inputs():
            raise SystemExit("CVE-2026-98260 inputs do not match provenance")
        if not OUTPUT.is_file() or recorded.get("output") != record(OUTPUT.read_bytes()):
            raise SystemExit("CVE-2026-98260 checked-in exploit does not match provenance")
        if args.ndk:
            verify_checked_in(build(find_ndk(args.ndk)))
        print("CVE-2026-98260 provenance verified")
        return 0

    ndk = find_ndk(args.ndk)
    data = build(ndk)
    OUTPUT.parent.mkdir(parents=True, exist_ok=True)
    OUTPUT.write_bytes(data)
    write_provenance(data)
    print(f"Wrote {OUTPUT.relative_to(ROOT)} ({len(data)} bytes, sha256={record(data)['sha256']})")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
