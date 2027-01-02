#!/usr/bin/env python3
"""Build the five android13-5.15 backend pairs and DFRoot bridges for the A17 candidate.

Unlike tools/build_backend.py (which builds the shared android16-6.12 bundles into
azhl/<flavor>/ksud), this script never touches shared 6.12 assets or manifests. It
builds each pinned flavor from tools/backend-refresh/targets.json plus the reviewed
tools/backend-refresh/<flavor>-compat.patch against the pinned android13-5.15 DDK,
embeds android13-5.15_kernelsu.ko in that flavor's ksud, and verifies that the exact
built .ko decompresses out of the built daemon.

Modes (Linux x86_64 runner):
  --work W --out O --provision-ddk       extract and verify only the android13-5.15 DDK
  --work W --out O --flavor NAME         build one backend flavor into O/flavors/NAME/
  --work W --out O --bridges             build all five A17 DFRoot bridges into O/bridges/
  --assemble DIR --out O                 verify downloaded per-flavor/bridge outputs and
                                         write the single combined bundle in O
"""
from __future__ import annotations

import argparse
import concurrent.futures
import hashlib
import json
import os
from pathlib import Path
import posixpath
import re
import shutil
import subprocess
import sys
import tarfile
import tempfile
import time
import urllib.request

ROOT = Path(__file__).resolve().parents[1]
REFRESH_DIR = ROOT / "tools/backend-refresh"
sys.path.insert(0, str(ROOT / "tools"))
sys.path.insert(0, str(REFRESH_DIR))

from common import REPOSITORIES, git_stall_args, git_url, load_config, record, reviewed_uapi  # noqa: E402
import patching  # noqa: E402
import build_df_lkm as df  # noqa: E402
from test_backend_bundle import extract_driver  # noqa: E402

KMI = "android13-5.15"
DDK_REPOSITORY = "ylarod/ddk-min"
DDK_TAG = "android13-5.15-20260828"
DDK_MANIFEST_SHA256 = "9e68cd9fcab748584755d31ba88ef134efc938dbde17f258c2652315f6cd81cd"
DDK_LAYERS = (
    "5801b7cc63e823b537c558facbb82e9f74997824b9a2546266cb80f7ebc1092a",
    "92710ffd9443d884efb03b8447fcc5ca50096d211530bc8816f5320883fad6e6",
)
DDK_UTS_RELEASE = "5.15.202-android13-5.15.202_r00-dirty"
DDK_ROOT = Path("/opt/ddk")
CLANG_BIN = DDK_ROOT / "clang/clang-r450784e/bin"
KDIR = DDK_ROOT / "kdir/android13-5.15"

FLAVORS = ("kernelsu", "kernelsu-next", "resukisu", "kowsu", "sukisu")
EXPECTED_KSUD_DEFAULT_PACKAGE = {
    "kernelsu": "me.weishu.kernelsu",
    "kernelsu-next": "com.rifsxd.ksunext",
    "resukisu": "org.bakasu.bakasu",
    "kowsu": "com.kowx712.supermanager",
    "sukisu": "com.sukisu.nova",
}
A17_EXTRA_PATCH_DIR = ROOT / "tools/a17-compat"
# Nova's Forgejo host serves full-history clones extremely slowly (a drip can hold one
# TCP connection for 25+ minutes). The GitHub mirror carries the exact pinned commit
# SHA; cloning it blobless and fetching only tag v3.0.1 from the official Forgejo host
# transfers identical Git objects (verified by commit SHA and commit_count), takes ~12 s,
# and still produces a non-shallow full-history checkout.
SUKISU_GIT_MIRROR = "https://github.com/SukiSU-Ultra/SukiSU-Ultra.git"
SUKISU_TAG_REFSPEC = "refs/tags/v3.0.1:refs/tags/v3.0.1"


def sha256(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def write_json(path: Path, value) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps(value, indent=2) + "\n", encoding="utf-8", newline="\n")


def run_logged(cmd, cwd=None, env=None, log_path: Path | None = None) -> None:
    label = " ".join(str(x) for x in cmd[:4])
    print(f"RUN: {' '.join(str(x) for x in cmd)}", flush=True)
    fh = None
    if log_path:
        log_path.parent.mkdir(parents=True, exist_ok=True)
        fh = log_path.open("w", encoding="utf-8", newline="\n")
        fh.write(f"$ {' '.join(str(x) for x in cmd)}\n")
        fh.flush()
    try:
        proc = subprocess.Popen(
            [str(x) for x in cmd], cwd=str(cwd) if cwd else None, env=env,
            stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True,
            encoding="utf-8", errors="replace", bufsize=1,
        )
        assert proc.stdout is not None
        for line in proc.stdout:
            if fh:
                fh.write(line)
                fh.flush()
            print(line, end="", flush=True)
        code = proc.wait()
    finally:
        if fh:
            fh.close()
    if code != 0:
        raise RuntimeError(f"Command failed (exit {code}): {label}")


def capture(cmd, cwd=None) -> str:
    return subprocess.check_output([str(x) for x in cmd], cwd=str(cwd) if cwd else None,
                                   text=True).strip()


def registry_json(url: str, token: str | None = None, accept: str | None = None) -> bytes:
    headers = {}
    if token:
        headers["Authorization"] = "Bearer " + token
    if accept:
        headers["Accept"] = accept
    with urllib.request.urlopen(urllib.request.Request(url, headers=headers), timeout=180) as response:
        return response.read()


def ddk_safe(member, path):
    name = member.name.lstrip("./")
    if not name.startswith("opt/ddk/") or ".." in Path(name).parts:
        return None
    member.name = name
    if member.issym() and member.linkname.startswith("/opt/ddk/"):
        member.linkname = posixpath.relpath(member.linkname.lstrip("/"), posixpath.dirname(name))
    if member.islnk() and member.linkname.startswith("/opt/ddk/"):
        member.linkname = member.linkname.lstrip("/")
    return tarfile.data_filter(member, path)


def provision_ddk(work: Path) -> None:
    ddk_root = work / "ddk-root"
    marker = ddk_root / ".a17-ddk-complete"
    opt_link = Path("/opt/ddk")
    if marker.is_file() and opt_link.exists():
        print("DDK already provisioned at /opt/ddk", flush=True)
        return
    ddk_root.mkdir(parents=True, exist_ok=True)
    registry = f"https://ghcr.io/v2/{DDK_REPOSITORY}"
    token = json.loads(registry_json(
        f"https://ghcr.io/token?scope=repository:{DDK_REPOSITORY}:pull&service=ghcr.io"
    ))["token"]
    accept = ("application/vnd.oci.image.index.v1+json, "
              "application/vnd.oci.image.manifest.v1+json, "
              "application/vnd.docker.distribution.manifest.v2+json")
    manifest_raw = registry_json(f"{registry}/manifests/{DDK_TAG}", token, accept)
    manifest = json.loads(manifest_raw)
    if "manifests" in manifest:
        desc = next(x for x in manifest["manifests"]
                    if x.get("platform", {}).get("architecture") == "amd64"
                    and x.get("platform", {}).get("os") == "linux")
        manifest_raw = registry_json(f"{registry}/manifests/{desc['digest']}", token, accept)
        manifest = json.loads(manifest_raw)
    manifest_sha = sha256(manifest_raw)
    if manifest_sha != DDK_MANIFEST_SHA256:
        raise ValueError(f"DDK manifest sha256 mismatch: {manifest_sha}")
    layer_sizes = {x["digest"]: x["size"] for x in manifest["layers"]}
    for digest in DDK_LAYERS:
        if "sha256:" + digest not in layer_sizes:
            raise ValueError(f"Pinned DDK layer missing from manifest: {digest}")

    def download(digest: str) -> Path:
        dest = work / f"{digest}.tar.gz"
        expected_size = layer_sizes["sha256:" + digest]
        for attempt in range(3):
            if not dest.exists() or dest.stat().st_size != expected_size:
                dest.unlink(missing_ok=True)
                temp = dest.with_suffix(".partial")
                temp.unlink(missing_ok=True)
                with urllib.request.urlopen(urllib.request.Request(
                        f"{registry}/blobs/sha256:{digest}",
                        headers={"Authorization": "Bearer " + token}), timeout=600) as src, temp.open("wb") as dst:
                    shutil.copyfileobj(src, dst, 1024 * 1024)
                temp.rename(dest)
            hasher = hashlib.sha256()
            with dest.open("rb") as src:
                for chunk in iter(lambda: src.read(1024 * 1024), b""):
                    hasher.update(chunk)
            if hasher.hexdigest() == digest and dest.stat().st_size == expected_size:
                print(f"Verified DDK layer {digest} ({dest.stat().st_size} bytes)", flush=True)
                return dest
            print(f"DDK layer {digest} verification failed on attempt {attempt + 1}; redownloading", flush=True)
            dest.unlink(missing_ok=True)
        raise ValueError(f"DDK layer checksum mismatch after 3 downloads: {digest}")

    with concurrent.futures.ThreadPoolExecutor(max_workers=2) as pool:
        archives = list(pool.map(download, DDK_LAYERS))
    for archive in archives:
        print(f"Extracting opt/ddk from {archive.name}", flush=True)
        with tarfile.open(archive) as tf:
            tf.extractall(ddk_root, filter=ddk_safe)

    resolved_link = opt_link.resolve()
    expected_root = (ddk_root / "opt/ddk").resolve()
    if resolved_link != expected_root:
        raise RuntimeError(
            f"/opt/ddk resolves to {resolved_link}, expected {expected_root}; "
            "symlink /opt/ddk to <work>/ddk-root/opt/ddk before provisioning")

    clang_dir = DDK_ROOT / "clang/clang-r450784e/bin"
    for entry in clang_dir.iterdir():
        if entry.is_file():
            entry.chmod(entry.stat().st_mode | 0o111)
    uts = (KDIR / "include/generated/utsrelease.h").read_text().strip()
    if f'"{DDK_UTS_RELEASE}"' not in uts:
        raise ValueError(f"Unexpected DDK UTS_RELEASE: {uts}")
    info = {
        "repository": DDK_REPOSITORY,
        "tag": DDK_TAG,
        "manifest_sha256": manifest_sha,
        "layers": list(DDK_LAYERS),
        "uts_release": DDK_UTS_RELEASE,
        "kmi": KMI,
        "clang": "clang-r450784e",
    }
    write_json(ddk_root / "ddk-provenance.json", info)
    marker.write_text("ok\n")
    print("android13-5.15 DDK ready at /opt/ddk", flush=True)


def provision_toolchains(work: Path, config: dict) -> None:
    logs = work / "logs"
    logs.mkdir(parents=True, exist_ok=True)
    run_logged([sys.executable, ROOT / "tools/provision_android.py", work, "--ndk-only"],
               log_path=logs / "ndk.log")

    rustup = work / "rustup-init"
    url = "https://static.rust-lang.org/rustup/dist/x86_64-unknown-linux-gnu/rustup-init"
    with urllib.request.urlopen(url, timeout=180) as response:
        data = response.read()
    with urllib.request.urlopen(url + ".sha256", timeout=60) as response:
        expected = response.read().decode().split()[0]
    if sha256(data) != expected:
        raise ValueError("rustup-init checksum mismatch")
    rustup.write_bytes(data)
    rustup.chmod(0o755)
    env = os.environ.copy()
    env.update(CARGO_HOME=str(work / "cargo"), RUSTUP_HOME=str(work / "rustup"))
    env["PATH"] = str(work / "cargo/bin") + os.pathsep + env["PATH"]
    run_logged([rustup, "-y", "--no-modify-path", "--profile", "minimal", "--default-toolchain", "none"],
               env=env, log_path=logs / "rustup.log")
    toolchains = {"1.98.1"} | {t["rust"] for t in config["backends"].values()}
    for toolchain in sorted(toolchains):
        run_logged([work / "cargo/bin/rustup", "toolchain", "install", toolchain, "--profile", "minimal",
                    "--component", "clippy,rustfmt", "--target", "aarch64-linux-android"],
                   env=env, log_path=logs / f"rust-{toolchain}.log")
    run_logged([work / "cargo/bin/cargo", "+1.98.1", "install", "cargo-ndk",
                "--version", "4.1.2", "--locked"],
               env=env, log_path=logs / "cargo-ndk.log")


def restore_pinned_version_tags(repo: Path, expected: str, log: Path) -> None:
    current = capture(["git", "describe", "--tags", "--always"], repo).removeprefix("v")
    if current == expected:
        return
    match = re.fullmatch(r"(.+)-\d+-g([0-9a-f]{7,40})", expected)
    tag_name = match[1] if match else expected
    tags = capture(["git", "tag", "--list"], repo).splitlines()
    git = ["git"] + (["-c", f"core.abbrev={len(match[2])}"] if match else [])
    selected = None
    for tag in ("v" + tag_name, tag_name):
        if tag not in tags:
            continue
        described = capture(git + ["describe", "--tags", "--always", "--match", tag], repo)
        if described.removeprefix("v") == expected:
            selected = tag
            break
    if selected is None:
        raise ValueError(f"Cannot reproduce pinned daemon version {expected}; found {current}")
    removed = [tag for tag in tags if tag != selected]
    if removed:
        capture(["git", "tag", "-d", *removed], repo)
    if match:
        capture(["git", "config", "core.abbrev", str(len(match[2]))], repo)
    log.parent.mkdir(parents=True, exist_ok=True)
    with log.open("a", encoding="utf-8") as output:
        output.write(f"Pinned version: {expected}; found: {current}; kept tag: {selected}\n")
    if capture(["git", "describe", "--tags", "--always"], repo).removeprefix("v") != expected:
        raise ValueError("Pinned daemon version could not be restored")


def load_backend_manifest(flavor: str, target: dict) -> dict:
    manifest = json.loads((ROOT / "backends" / flavor / "build-manifest.json").read_text(encoding="utf-8"))
    if (manifest["upstream_commit"] != target["commit"] or
            manifest["driver_version"] != target["version"] or
            manifest["uapi_version"] != target["uapi"]):
        raise ValueError(f"{flavor} build-manifest.json pins differ from targets.json")
    patch = ROOT / "backends" / flavor / manifest["rebased_patch"]["path"]
    data = patch.read_bytes()
    rec = record(data)
    if rec["size"] != manifest["rebased_patch"]["size"] or rec["sha256"] != manifest["rebased_patch"]["sha256"]:
        raise ValueError(f"{flavor} rebased_patch sha256/size does not match build-manifest.json")
    manifest["_patch_path"] = patch
    return manifest


def patched_source_hashes(repo: Path, original_patch: bytes) -> dict[str, str]:
    """Exact stage.py source_patch scope file hashes (includes cargo fmt edits)."""
    paths = re.findall(rb"^\+\+\+ b/(.+)$", original_patch, re.M)
    decoded = [p.decode("utf-8").strip() for p in paths]
    subprocess.run(["git", "-C", str(repo), "add", "-N", "--", *decoded], check=True)
    scope = ["kernel", "userspace", "Cargo.toml", "Cargo.lock", ":(exclude)userspace/ksud/bin/**"]
    patch_diff = capture(["git", "-C", str(repo), "diff", "HEAD", "--binary", "--full-index", "--", *scope])
    if "diff --git a/uapi/" in patch_diff:
        raise ValueError("Unexpected UAPI override in patched source diff")
    changed = capture(["git", "-C", str(repo), "diff", "HEAD", "--name-only", "--", *scope]).splitlines()
    return {name: record((repo / name).read_bytes())["sha256"] for name in changed if name}


def kernel_args(kernel: Path, flavor: str) -> list[str]:
    args = ["make", "-C", str(KDIR), "M=" + str(kernel), "src=" + str(kernel),
            "ARCH=arm64", "CROSS_COMPILE=aarch64-linux-gnu-", "LLVM=1", "LLVM_IAS=1",
            "CONFIG_KSU=m", "CONFIG_KSU_SAMSUNG_KDP=y", "CONFIG_KSU_SAMSUNG_RKP=y",
            "CONFIG_KSU_SAMSUNG_DEFEX=y", "CONFIG_DEBUG_INFO_BTF_MODULES="]
    if flavor == "resukisu":
        args += ["CONFIG_KSU_TRACEPOINT_HOOK=y", "CONFIG_KSU_MULTI_MANAGER_SUPPORT=y"]
    return args


def kernel_config_dict(flavor: str) -> dict[str, str]:
    cfg = {
        "CONFIG_KSU": "m",
        "CONFIG_KSU_SAMSUNG_KDP": "y",
        "CONFIG_KSU_SAMSUNG_RKP": "y",
        "CONFIG_KSU_SAMSUNG_DEFEX": "y",
        "CONFIG_DEBUG_INFO_BTF_MODULES": "",
    }
    if flavor == "resukisu":
        cfg["CONFIG_KSU_TRACEPOINT_HOOK"] = "y"
        cfg["CONFIG_KSU_MULTI_MANAGER_SUPPORT"] = "y"
    return cfg


def check_ko(data: bytes) -> None:
    import struct
    if data[:7] != b"\x7fELF\x02\x01\x01" or struct.unpack_from("<HH", data, 16) != (1, 183):
        raise ValueError("Expected little-endian AArch64 relocatable kernel module ELF")
    if f"vermagic={DDK_UTS_RELEASE.split('-')[0]}".encode() not in data:
        raise ValueError("Module vermagic is not from the android13-5.15 DDK")


def build_flavor(work: Path, out: Path, flavor: str) -> None:
    if flavor not in REPOSITORIES:
        raise ValueError(f"Unknown flavor {flavor}")
    provision_ddk(work)
    config = load_config(REFRESH_DIR / "targets.json")
    target = config["backends"][flavor]
    provision_toolchains(work, config)

    logs = out / "flavors" / flavor / "logs"
    logs.mkdir(parents=True, exist_ok=True)
    manifest = load_backend_manifest(flavor, target)
    repo = work / flavor
    official_url = git_url(target)
    url = SUKISU_GIT_MIRROR if flavor == "sukisu" else official_url
    source_transport = "official_forgejo" if flavor == "sukisu" else "official_origin"
    if flavor == "sukisu":
        source_transport = f"github_mirror_blobless({SUKISU_GIT_MIRROR})+official_tag({official_url})"
    attempts = 4
    stall = [] if flavor == "sukisu" else git_stall_args(url)
    for attempt in range(attempts):
        if repo.exists():
            shutil.rmtree(repo, ignore_errors=True)
        try:
            clone_cmd = (["git", *stall, "clone", "--filter=blob:none", url, repo] if flavor == "sukisu"
                         else ["git", *stall, "clone", url, repo])
            run_logged(clone_cmd, log_path=logs / f"{flavor}-clone.log")
            if stall:
                capture(["git", "config", "http.lowSpeedLimit", "1024"], repo)
                capture(["git", "config", "http.lowSpeedTime", "60"], repo)
            if flavor == "sukisu":
                run_logged(
                    ["git", "-c", "http.lowSpeedLimit=1024", "-c", "http.lowSpeedTime=45",
                     "-C", repo, "fetch", "--no-tags", official_url, SUKISU_TAG_REFSPEC],
                    log_path=logs / f"{flavor}-official-tag-fetch.log")
            # Explicitly fetch the pinned commit and verify its tree object is present.
            subprocess.run(["git", "-C", str(repo), "fetch", "--no-tags", "origin", target["commit"]],
                           stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
            capture(["git", "cat-file", "-e", target["commit"] + "^{commit}"], repo)
            if subprocess.run(["git", "cat-file", "-e", target["commit"] + "^{tree}"],
                              cwd=repo, stderr=subprocess.DEVNULL).returncode != 0:
                run_logged(["git", "fetch", "--refetch", "--no-tags", "origin", target["commit"]],
                           cwd=repo, log_path=logs / f"{flavor}-refetch.log")
            capture(["git", "cat-file", "-e", target["commit"] + "^{tree}"], repo)
            run_logged(["git", "checkout", "--detach", target["commit"]], cwd=repo,
                       log_path=logs / f"{flavor}-checkout.log")
            break
        except Exception as exc:
            print(f"{flavor}: clone/checkout attempt {attempt + 1} failed: {exc}", flush=True)
            if attempt + 1 == attempts:
                raise
            time.sleep(5)
    restore_pinned_version_tags(repo, target["daemon_version"], logs / f"{flavor}-tags.log")

    if capture(["git", "rev-parse", "--is-shallow-repository"], repo) != "false":
        raise ValueError("Shallow clone is not allowed")
    if capture(["git", "rev-parse", "HEAD"], repo) != target["commit"]:
        raise ValueError("Checkout commit mismatch")
    count = int(capture(["git", "rev-list", "--count", "HEAD"], repo))
    if count != target["commit_count"] or target["version_offset"] + count != target["version"]:
        raise ValueError("Commit count / driver version mismatch")
    if reviewed_uapi((repo / "uapi/supercall.h").read_text(), flavor) != target["uapi"]:
        raise ValueError("UAPI mismatch before patching")

    compat_patch = manifest["_patch_path"]
    method = patching.apply(repo, compat_patch, logs / f"{flavor}-patch.log")
    extra_patch = A17_EXTRA_PATCH_DIR / f"{flavor}.patch"
    extra_sha = None
    if extra_patch.is_file():
        extra_sha = record(extra_patch.read_bytes())["sha256"]
        patching.apply(repo, extra_patch, logs / f"{flavor}-a17-extra-patch.log")
    if capture(["git", "diff", "HEAD", "--", "uapi"], repo):
        raise ValueError("UAPI headers were modified by patches")

    env = os.environ.copy()
    env["PATH"] = str(CLANG_BIN) + os.pathsep + env["PATH"]
    kernel = repo / "kernel"
    jobs = str(min(8, os.cpu_count() or 4))
    run_logged(kernel_args(kernel, flavor) + ["modules", f"-j{jobs}"], env=env,
               log_path=logs / f"{flavor}-kernel.log")
    module = kernel / "kernelsu.ko"
    if not module.is_file():
        raise FileNotFoundError(module)
    run_logged([CLANG_BIN / "llvm-strip", "-d", module], env=env,
               log_path=logs / f"{flavor}-strip.log")
    module_bytes = module.read_bytes()
    check_ko(module_bytes)

    ksud_bin_dir = repo / "userspace/ksud/bin/aarch64"
    existing_ko = list(ksud_bin_dir.glob("*_kernelsu.ko"))
    if existing_ko:
        raise ValueError(f"Unexpected pre-existing embedded drivers: {existing_ko}")
    embedded_target = ksud_bin_dir / f"{KMI}_kernelsu.ko"
    shutil.copy2(module, embedded_target)

    for name in capture(["git", "ls-files", "*Cargo.toml", "*Cargo.lock"], repo).splitlines():
        if name.startswith("manager/"):
            continue
        p = repo / name
        p.write_text(p.read_text().replace("github.com/Kernel-SU/", "github.com/KernelSU2/"))

    ndk = work / "android-ndk-r28c/toolchains/llvm/prebuilt/linux-x86_64"
    config_toml = repo / ".cargo/config.toml"
    config_toml.parent.mkdir(exist_ok=True)
    config_toml.write_text(
        "[target.aarch64-linux-android]\nlinker = " + json.dumps(str(ndk / "bin/aarch64-linux-android26-clang"))
        + "\n\n[env]\n" + "\n".join(k + " = " + json.dumps(v) for k, v in {
            "CC_aarch64_linux_android": str(ndk / "bin/aarch64-linux-android26-clang"),
            "CXX_aarch64_linux_android": str(ndk / "bin/aarch64-linux-android26-clang++"),
            "AR_aarch64_linux_android": str(ndk / "bin/llvm-ar"),
            "BINDGEN_EXTRA_CLANG_ARGS_aarch64_linux_android":
                "--sysroot=" + str(ndk / "sysroot") + " -I" + str(ndk / "sysroot/usr/include/aarch64-linux-android"),
        }.items()) + "\n"
    )
    env.update(CARGO_HOME=str(work / "cargo"), RUSTUP_HOME=str(work / "rustup"),
               CARGO_BUILD_JOBS=str(min(8, os.cpu_count() or 4)), LIBCLANG_PATH=str(ndk / "lib"),
               ANDROID_NDK_HOME=str(work / "android-ndk-r28c"))
    env["PATH"] = str(ndk / "bin") + os.pathsep + str(work / "cargo/bin") + os.pathsep + env["PATH"]
    cargo = [str(work / "cargo/bin/cargo"), "+" + target["rust"]]
    ksud_dir = repo / "userspace/ksud"
    if flavor in ("kernelsu", "kowsu"):
        for step in ("check", "clippy"):
            extra = ["--", "-D", "warnings"] if step == "clippy" else []
            run_logged(cargo + ["ndk", "-t", "arm64-v8a", "--platform", "26", step, "--locked"] + extra,
                       cwd=ksud_dir, env=env, log_path=logs / f"{flavor}-cargo-{step}.log")
        run_logged(cargo + ["fmt"], cwd=ksud_dir, env=env, log_path=logs / f"{flavor}-cargo-fmt.log")
    source_hashes = patched_source_hashes(repo, compat_patch.read_bytes())
    expected_hashes = manifest.get("patched_source_sha256", {})
    if expected_hashes and source_hashes != expected_hashes:
        diffs = sorted(k for k in set(source_hashes) | set(expected_hashes)
                       if source_hashes.get(k) != expected_hashes.get(k))
        raise ValueError(f"{flavor} patched source files differ from build-manifest.json pins: {diffs}")
    run_logged(cargo + ["build", "--release", "--locked", "--target", "aarch64-linux-android",
                        "--manifest-path", "userspace/ksud/Cargo.toml"],
               cwd=repo, env=env, log_path=logs / f"{flavor}-ksud.log")
    metadata_raw = subprocess.check_output(
        [str(x) for x in cargo + ["metadata", "--no-deps", "--format-version=1",
                                  "--manifest-path", "userspace/ksud/Cargo.toml"]],
        cwd=str(repo), env=env, text=True)
    metadata = json.loads(metadata_raw)
    daemon = Path(metadata["target_directory"]) / "aarch64-linux-android/release/ksud"
    if not daemon.is_file():
        raise FileNotFoundError(daemon)
    daemon_bytes = daemon.read_bytes()

    # Verify the exact built android13-5.15 driver is embedded in the daemon.
    recovered = extract_driver(daemon_bytes, record(module_bytes))
    if recovered != module_bytes:
        raise ValueError("Daemon does not embed the exact built kernelsu.ko bytes")
    default_pkg = EXPECTED_KSUD_DEFAULT_PACKAGE[flavor].encode()
    if default_pkg not in daemon_bytes or b".ksud-stage" not in daemon_bytes:
        raise ValueError("Daemon lacks expected default package or patched .ksud-stage late-load")
    if target["daemon_version"].encode() not in daemon_bytes:
        raise ValueError("Daemon version string does not match pinned daemon_version")

    dest_dir = out / "flavors" / flavor
    shutil.copy2(module, dest_dir / "kernelsu.ko")
    shutil.copy2(daemon, dest_dir / "ksud")
    receipt = {
        "kmi": KMI,
        "flavor": flavor,
        "commit": target["commit"],
        "commit_count": target["commit_count"],
        "version": target["version"],
        "daemon_version": target["daemon_version"],
        "rust": target["rust"],
        "uapi": target["uapi"],
        "kernel_config": kernel_config_dict(flavor),
        "patch_method": method,
        "compat_patch_path": compat_patch.relative_to(ROOT).as_posix(),
        "compat_patch_sha256": record(compat_patch.read_bytes())["sha256"],
        "patched_source_sha256_verified": bool(expected_hashes),
        "patched_source_sha256": source_hashes,
        "a17_extra_patch_sha256": extra_sha,
        "ddk": json.loads((work / "ddk-root/ddk-provenance.json").read_text()),
        "ksud": record(daemon_bytes),
        "kernelsu.ko": record(module_bytes),
        "embedded_driver_verified": True,
        "expected_ksud_default_package": EXPECTED_KSUD_DEFAULT_PACKAGE[flavor],
        "source_transport": source_transport,
        "official_source_git": official_url,
    }
    write_json(dest_dir / "receipt.json", receipt)
    print(f"BUILT {flavor} {KMI}: driver {receipt['kernelsu.ko']} ksud {receipt['ksud']}", flush=True)


def build_bridges(work: Path, out: Path) -> None:
    provision_ddk(work)
    bdir = out / "bridges"
    bdir.mkdir(parents=True, exist_ok=True)
    source = df.vendored_source()
    images: dict[str, bytes] = {}
    packages: dict[str, str] = {}

    def compile_one(tag: str, package: str) -> bytes:
        w = work / f"bridge-{tag}"
        w.mkdir(parents=True, exist_ok=True)
        (w / "dfroot.c").write_text(
            df.render_source(source.decode("utf-8"), package), encoding="utf-8", newline="\n")
        shutil.copy2(df.LKM_DIR / "Makefile", w / "Makefile")
        env = os.environ.copy()
        env["PATH"] = str(CLANG_BIN) + os.pathsep + env["PATH"]
        run_logged(["make", "KDIR=" + str(KDIR), "OBJCOPY=" + str(CLANG_BIN / "llvm-objcopy"),
                    "CONFIG_DEBUG_INFO_BTF_MODULES="],
                   cwd=w, env=env, log_path=bdir / f"bridge-{tag}.log")
        data = (w / "dfroot.ko").read_bytes()
        check_ko(data)
        if not df.elf_has_exit(data):
            raise ValueError(f"Bridge {tag} has no CFI exit entry")
        for marker in (b"/dev/dfm0", b"/dev/dfm1", b"late-load", b"name=dfroot"):
            if marker not in data:
                raise ValueError(f"Bridge {tag} missing marker {marker!r}")
        for forbidden in (b"allow_shell", b"root_stage", b"ko-syms"):
            if forbidden in data:
                raise ValueError(f"Bridge {tag} contains forbidden string {forbidden!r}")
        return data

    selected = dict(df.FLAVORS)
    for flavor, package in selected.items():
        name = f"dirtyfrag-{KMI}-{flavor}.ko"
        images[name] = compile_one(flavor, package)
        packages[name] = package
    kernelsu_name = f"dirtyfrag-{KMI}-kernelsu.ko"
    for flavor in ("kowsu", "sukisu"):
        derived, _offset = df.derive_kowsu(images[kernelsu_name])
        name = f"dirtyfrag-{KMI}-{flavor}.ko"
        images[name] = derived
        packages[name] = f"(default {EXPECTED_KSUD_DEFAULT_PACKAGE[flavor]})"
        if not df.elf_has_exit(derived) or b"allow_shell" in derived:
            raise ValueError(f"Derived bridge {flavor} failed ELF/safety checks")

    entries = {}
    for name in sorted(images):
        data = images[name]
        (bdir / name).write_bytes(data)
        pkg = packages[name]
        entries[name] = {"size": len(data), "sha256": sha256(data), "package": pkg}
    # Record exact effective late-load command hash per flavor.
    # Build the A17-only zombie CPU timerqueue cleanup module (pure pointer stores, no patch_text).
    tclean_src_dir = ROOT / "app/src/main/cpp/cve98260/tclean"
    tc_work = work / "a17tclean-build"
    tc_work.mkdir(parents=True, exist_ok=True)
    for fname in ("a17tclean.c", "Makefile"):
        shutil.copy2(tclean_src_dir / fname, tc_work / fname)
    tc_env = os.environ.copy()
    tc_env["PATH"] = str(CLANG_BIN) + os.pathsep + tc_env["PATH"]
    run_logged(["make", "KDIR=" + str(KDIR), "OBJCOPY=" + str(CLANG_BIN / "llvm-objcopy")],
               cwd=tc_work, env=tc_env, log_path=bdir / "a17tclean-build.log")
    tc_data = (tc_work / "a17tclean.ko").read_bytes()
    check_ko(tc_data)
    if not df.elf_has_exit(tc_data):
        raise ValueError("a17tclean.ko has no .exit.text/cleanup_module CFI entry")
    for marker in (b"name=a17tclean", b"remaining_dirty", b"cleaned_bases", b"init_task", b"tasklist_lock"):
        if marker not in tc_data:
            raise ValueError(f"a17tclean.ko missing expected marker {marker!r}")
    if b"allow_shell" in tc_data:
        raise ValueError("a17tclean.ko contains forbidden allow_shell string")
    (bdir / "a17tclean.ko").write_bytes(tc_data)
    entries["a17tclean.ko"] = {"size": len(tc_data), "sha256": sha256(tc_data), "package": "(kernel-only cleanup)"}
    packages["a17tclean.ko"] = ""

    for name in entries:
        if name == "a17tclean.ko":
            continue
        flavor_id = name[len(f"dirtyfrag-{KMI}-"):-3]
        if flavor_id in ("kowsu", "sukisu"):
            raw_cmd = df.command_for(df.GENERIC_PACKAGE)
            effective = raw_cmd.replace(df.KOWSU_OVERRIDE.decode(), " " * len(df.KOWSU_OVERRIDE))
        else:
            effective = df.command_for(packages[name])
        entries[name]["command_sha256"] = sha256(effective.encode())

    provenance = {
        "schema": 1,
        "kmi": KMI,
        "ddk": {
            "repository": DDK_REPOSITORY,
            "tag": DDK_TAG,
            "manifest_sha256": DDK_MANIFEST_SHA256,
            "uts_release": DDK_UTS_RELEASE,
        },
        "upstream": {
            "repo": df.UPSTREAM_REPO,
            "commit": df.UPSTREAM_COMMIT,
            "path": "lkm/dfroot.c",
            "license": "GPL-2.0",
        },
        "source": {"path": "app/src/main/cpp/dirtyfrag/lkm/dfroot.c", **record(source)},
        "staged": df.STAGED,
        "images": entries,
        "tclean_source": {
            "path": "app/src/main/cpp/cve98260/tclean/a17tclean.c",
            **record((tclean_src_dir / "a17tclean.c").read_bytes().replace(b"\r\n", b"\n")),
        },
    }
    write_json(bdir / "provenance.json", provenance)
    print(f"Wrote {len(images)} android13-5.15 bridges", flush=True)


def verify_bundle(directory: Path) -> dict:
    """Verify a final combined bundle directory before it is zipped into assets."""
    manifest_path = directory / "manifest.json"
    manifest = json.loads(manifest_path.read_text(encoding="utf-8"))
    if manifest.get("kmi") != KMI or set(manifest.get("flavors", {})) != set(FLAVORS):
        raise ValueError("Bundle manifest flavor list or KMI mismatch")
    config = load_config(REFRESH_DIR / "targets.json")
    for flavor, info in manifest["flavors"].items():
        ksud = (directory / "ksud" / flavor).read_bytes()
        if record(ksud) != info["ksud"]:
            raise ValueError(f"{flavor} ksud record mismatch")
        ko_record = info["kernelsu.ko"]
        recovered = extract_driver(ksud, ko_record)
        if record(recovered) != ko_record:
            raise ValueError(f"{flavor} embedded kernelsu.ko does not match recorded driver hash")
        target = config["backends"][flavor]
        if info["version"] != target["version"] or info["uapi"] != target["uapi"] or info["commit"] != target["commit"]:
            raise ValueError(f"{flavor} upstream pin mismatch")
    for name, rec in manifest["bridges"].items():
        data = (directory / "bridge" / name).read_bytes()
        if record(data) != {"size": rec["size"], "sha256": rec["sha256"]}:
            raise ValueError(f"Bridge {name} hash mismatch")
    return manifest


def assemble(download_root: Path, out: Path) -> None:
    out.mkdir(parents=True, exist_ok=True)
    (out / "ksud").mkdir(parents=True, exist_ok=True)
    (out / "bridge").mkdir(parents=True, exist_ok=True)
    config = load_config(REFRESH_DIR / "targets.json")

    receipts = {}
    for flavor in FLAVORS:
        candidates = list(download_root.rglob("receipt.json"))
        matched = [p for p in candidates if json.loads(p.read_text()).get("flavor") == flavor]
        if len(matched) != 1:
            raise ValueError(f"Expected exactly one receipt for {flavor}, found {len(matched)}")
        receipt_path = matched[0]
        src_dir = receipt_path.parent
        receipt = json.loads(receipt_path.read_text())
        ksud = (src_dir / "ksud").read_bytes()
        ko = (src_dir / "kernelsu.ko").read_bytes()
        if record(ksud) != receipt["ksud"] or record(ko) != receipt["kernelsu.ko"]:
            raise ValueError(f"{flavor} downloaded file hashes differ from receipt")
        if extract_driver(ksud, receipt["kernelsu.ko"]) != ko:
            raise ValueError(f"{flavor} daemon does not embed its exact recorded driver")
        shutil.copy2(src_dir / "ksud", out / "ksud" / flavor)
        receipts[flavor] = receipt
        logs_src = src_dir / "logs"
        if logs_src.is_dir():
            shutil.copytree(logs_src, out / "logs" / flavor, dirs_exist_ok=True)

    bridge_jsons = [p for p in download_root.rglob("provenance.json")
                    if json.loads(p.read_text()).get("kmi") == KMI and "images" in json.loads(p.read_text())]
    if len(bridge_jsons) != 1:
        raise ValueError(f"Expected one bridge provenance.json, found {len(bridge_jsons)}")
    bridge_prov = json.loads(bridge_jsons[0].read_text())
    bridge_dir = bridge_jsons[0].parent
    expected_bridge_names = [f"dirtyfrag-{KMI}-{f}.ko" for f in FLAVORS] + ["a17tclean.ko"]
    bridges_out = {}
    for name in expected_bridge_names:
        src = bridge_dir / name
        data = src.read_bytes()
        rec = bridge_prov["images"][name]
        if len(data) != rec["size"] or sha256(data) != rec["sha256"]:
            raise ValueError(f"Bridge {name} differs from bridge provenance")
        shutil.copy2(src, out / "bridge" / name)
        bridges_out[name] = rec
    shutil.copy2(bridge_jsons[0], out / "bridge/provenance.json")

    flavors_manifest = {}
    for flavor in FLAVORS:
        r = receipts[flavor]
        target = config["backends"][flavor]
        flavors_manifest[flavor] = {
            "ksudAsset": f"cve98260/ksud/{flavor}",
            "ksud": r["ksud"],
            "kernelsu.ko": r["kernelsu.ko"],
            "commit": r["commit"],
            "commit_count": r["commit_count"],
            "version": r["version"],
            "daemon_version": r["daemon_version"],
            "uapi": r["uapi"],
            "rust": r["rust"],
            "kernel_config": r["kernel_config"],
            "compat_patch_sha256": r["compat_patch_sha256"],
            "a17_extra_patch_sha256": r["a17_extra_patch_sha256"],
            "expected_ksud_default_package": r["expected_ksud_default_package"],
            "upstream_repository": target["repository"],
        }

    manifest = {
        "schema": 1,
        "kmi": KMI,
        "ddk": {
            "repository": DDK_REPOSITORY,
            "tag": DDK_TAG,
            "manifest_sha256": DDK_MANIFEST_SHA256,
            "uts_release": DDK_UTS_RELEASE,
        },
        "flavors": flavors_manifest,
        "bridges": bridges_out,
        "bridge_source": bridge_prov["source"],
        "tclean_source": bridge_prov.get("tclean_source"),
        "bridge_upstream": bridge_prov["upstream"],
    }
    write_json(out / "manifest.json", manifest)
    verify_bundle(out)
    print("Assembled and verified complete A17 android13-5.15 multi-backend bundle", flush=True)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--work", type=Path)
    parser.add_argument("--out", required=True, type=Path)
    parser.add_argument("--provision-ddk", action="store_true")
    parser.add_argument("--flavor", choices=FLAVORS)
    parser.add_argument("--bridges", action="store_true")
    parser.add_argument("--assemble", type=Path, metavar="DOWNLOAD_DIR")
    parser.add_argument("--verify-bundle", type=Path, metavar="BUNDLE_DIR")
    args = parser.parse_args()

    out = args.out.resolve()
    out.mkdir(parents=True, exist_ok=True)
    if args.verify_bundle:
        verify_bundle(args.verify_bundle.resolve())
        print("Bundle verification passed", flush=True)
        return 0
    if args.assemble:
        assemble(args.assemble.resolve(), out)
        return 0
    if not args.work:
        parser.error("--work is required for build modes")
    work = args.work.resolve()
    work.mkdir(parents=True, exist_ok=True)
    if args.provision_ddk:
        provision_ddk(work)
    if args.flavor:
        build_flavor(work, out, args.flavor)
    if args.bridges:
        build_bridges(work, out)
    if not (args.provision_ddk or args.flavor or args.bridges):
        parser.error("Select an action")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
