#!/usr/bin/env python3
"""Build and verify RMGU's CVE-2026-99491 static Android payload.

The exploit and profiles come from 1Root-S26 v1.2. The endgame is RMGU's own
small adapter around the five existing DFRoot bridges; no OneSU module,
ko_patch, manager installer or reboot path is linked into the output.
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
CVE_DIR = ROOT / "app/src/main/cpp/cve99491"
DF_DIR = ROOT / "app/src/main/cpp/dirtyfrag"
ASSET_DIR = ROOT / "app/src/main/assets/cve99491"
OUTPUT = ASSET_DIR / "exploit"
PROVENANCE = ASSET_DIR / "provenance.json"
NDK_VERSION = "28.2.13676358"

SOURCES = (
    "exp.c",
    "hold.c",
    "s26u_constants.h",
    "s26u_profile.h",
    "s26u_runtime.h",
    "rmgu_endgame.c",
    "ko_images.S",
)
PROFILES = (
    "S942BXXS7BZL3.profile",
    "S947BXXU7ZZLC.profile",
    "S9480ZCU6BZL1.profile",
    "S9480ZHS6BZL3.profile",
    "S948BXXS7BZL3.profile",
    "S948BXXU7ZZLC.profile",
    "S948USQS7BZL5.profile",
    "S948USQU7ZZLC.profile",
    "S741BXXS4AZL2.profile",
)
FLAVORS = ("kernelsu", "kernelsu-next", "resukisu", "kowsu", "sukisu")


def normalized(path: Path) -> bytes:
    return path.read_bytes().replace(b"\r\n", b"\n")


def record(data: bytes) -> dict[str, object]:
    return {"size": len(data), "sha256": hashlib.sha256(data).hexdigest()}


def source_record(path: Path) -> dict[str, object]:
    return {"path": path.relative_to(ROOT).as_posix(), **record(normalized(path))}


def binary_record(path: Path) -> dict[str, object]:
    return {"path": path.relative_to(ROOT).as_posix(), **record(path.read_bytes())}


def inputs() -> dict[str, object]:
    return {
        "sources": [source_record(CVE_DIR / name) for name in SOURCES],
        "profiles": [source_record(ASSET_DIR / "profiles" / name) for name in PROFILES],
        "bridges": [
            *(binary_record(DF_DIR / "ko" / f"dirtyfrag-android16-6.12-{flavor}.ko")
              for flavor in FLAVORS),
            binary_record(DF_DIR / "ko" / "dirtyfrag-android15-6.6-kernelsu.ko"),
        ],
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
    for flavor in FLAVORS:
        bridge = (DF_DIR / "ko" / f"dirtyfrag-android16-6.12-{flavor}.ko").read_bytes()
        if bridge not in data:
            raise ValueError(f"Output does not contain the unchanged {flavor} bridge")
    bridge_66 = (DF_DIR / "ko" / "dirtyfrag-android15-6.6-kernelsu.ko").read_bytes()
    if bridge_66 not in data:
        raise ValueError("Output does not contain the unchanged android15-6.6 kernelsu bridge")


def ndk_revision(ndk: Path) -> str:
    props = ndk / "source.properties"
    for line in props.read_text(encoding="utf-8").splitlines():
        if line.startswith("Pkg.Revision"):
            return line.split("=", 1)[1].strip()
    raise FileNotFoundError(f"{props} has no Pkg.Revision")


def find_ndk(argument: str | None) -> Path:
    candidates = []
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
        if (candidate / "source.properties").is_file() and ndk_revision(candidate) == NDK_VERSION:
            return candidate.resolve()
    raise FileNotFoundError(
        f"Android NDK {NDK_VERSION} not found; pass --ndk. "
        "Another compiler that still calls itself r28c does not reproduce this payload."
    )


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
        "-fno-stack-protector",
    ]
    with tempfile.TemporaryDirectory(prefix="rmgu-99491-") as temporary:
        work = Path(temporary)
        objects = []
        for source in ("exp.c", "hold.c", "rmgu_endgame.c"):
            output = work / f"{Path(source).stem}.o"
            subprocess.run(
                common + [f"-I{CVE_DIR}", "-c", str(CVE_DIR / source), "-o", str(output)],
                cwd=work,
                check=True,
            )
            objects.append(output)
        assembly = work / "ko_images.o"
        subprocess.run(
            common + [f"-I{DF_DIR}", "-c", str(CVE_DIR / "ko_images.S"), "-o", str(assembly)],
            cwd=work,
            check=True,
        )
        objects.append(assembly)
        linked = work / "exploit"
        subprocess.run(
            common + ["-s", "-Wl,--build-id=none", "-Wl,-z,max-page-size=4096"]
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
            "repository": "https://github.com/jonrazta89/1Root-S26",
            "commit": "a569e377eaa0f7a361e12bfc75b4311d35ae624f",
            "release": "v1.2",
            "license": "MIT",
        },
        "additional_profiles": {
            "S9480ZCU6BZL1": {
                "source": "FROOT 1.1 assets/cve99491/payload.sh, issue #94",
                "apk_sha256": "e835964eded7b371808eaf1e8cc80f846e82fa846001e45f3608e301c5fc1136",
                "tested_by_upstream": False,
            },
            "S9480ZHS6BZL3": {
                "source": "Samsung FUS boot.img; offsets derived from the S9480ZHS6BZL3 kernel",
                "boot_sha256": "ada3e9e610c32ecfbda6b5b0659eab6808ea6f26c19562bfd7cea64afd060248",
                "tested_by_upstream": False,
                "rmgu_validated": "SM-S9480, issue #98, ci-1.5.6-199",
            },
            "S741BXXS4AZL2": {
                "source": "Samsung FUS SM-S741B EUX boot.img; offsets and BTF layouts verified on the exact kernel",
                "boot_sha256": "2c5418778c1da0b76b5efaee80f32053ac0b53bb9d5c46fd431dbfd1486f72e7",
                "tested_by_upstream": False,
            },
        },
        "toolchain": {
            "ndk": NDK_VERSION,
            "target": "aarch64-linux-android30",
            "link": "static, stripped, no build id, 4096-byte maximum page size",
        },
        **inputs(),
        "output": {"path": OUTPUT.relative_to(ROOT).as_posix(), **record(data)},
    }
    PROVENANCE.write_text(json.dumps(document, indent=2) + "\n", encoding="utf-8", newline="\n")


def check() -> None:
    if not PROVENANCE.is_file() or not OUTPUT.is_file():
        raise SystemExit("CVE-2026-99491 output or provenance is missing; run the build first")
    document = json.loads(PROVENANCE.read_text(encoding="utf-8"))
    expected = inputs()
    for key, value in expected.items():
        if document.get(key) != value:
            raise SystemExit(f"CVE-2026-99491 {key} changed; rebuild the payload")
    data = OUTPUT.read_bytes()
    if document.get("output") != {"path": OUTPUT.relative_to(ROOT).as_posix(), **record(data)}:
        raise SystemExit("CVE-2026-99491 executable does not match provenance")
    try:
        elf_checks(data)
    except ValueError as error:
        raise SystemExit(str(error)) from error
    print(f"verified CVE-2026-99491 payload, {len(PROFILES)} profiles and {len(FLAVORS) + 1} bridges")


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--ndk", help="Android NDK r28c directory")
    parser.add_argument("--check", action="store_true", help="verify pinned inputs and output only")
    args = parser.parse_args()
    if args.check:
        check()
        return 0
    ndk = find_ndk(args.ndk)
    data = build(ndk)
    ASSET_DIR.mkdir(parents=True, exist_ok=True)
    OUTPUT.write_bytes(data)
    write_provenance(data)
    print(f"wrote {OUTPUT.relative_to(ROOT)}: {len(data)} bytes {hashlib.sha256(data).hexdigest()}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
