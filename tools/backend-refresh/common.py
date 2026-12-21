"""Shared checks for the repeatable backend build/release pipeline."""
import ast
import hashlib
import json
from pathlib import Path
import re
import subprocess

HERE = Path(__file__).resolve().parent
PROJECT = HERE.parents[1]
REPOSITORIES = {
    'kernelsu': ('tiann/KernelSU', 'main', 30000),
    'kernelsu-next': ('KernelSU-Next/KernelSU-Next', 'dev', 30000),
    'resukisu': ('Baka-SU/BakaSU', 'main', 30700),
    'kowsu': ('KOWX712/KernelSU', 'master', 30000),
    # SukiSU Nova's Kbuild is 30000 + commit count + 996. Development continued
    # on the project's own git host after the GitHub repository stopped.
    'sukisu': ('shirkneko/SukiSU', 'main', 30996),
}
# Clone URL when the official branch is not github.com/<repository>.
SOURCE_GIT = {
    'sukisu': 'https://git.nya.shirkneko.top:20003/shirkneko/SukiSU.git',
}
# KernelSU 6 adds symbol lookup and a preinit flag. Its GET_INFO layout,
# install-fd magic and existing flag meanings are unchanged. Next also supports
# the reviewed UAPI 6 contract. BakaSU 6 keeps the same GET_INFO layout, install
# fd magic, flag set and downstream ioctl numbers; its additions mirror the
# KernelSU 6 symbol lookup command, preinit flag and shell-ADB restriction, and
# the get_feature supported byte became zero-compatible flag bits (0 still means
# unsupported). Reviewed for 1.2.24.
# KowSU 6366f25b retains the UAPI 6 GET_INFO contract, fd magic and flags.
# KernelSU 7 and KernelSU-Next 7 add UID-policy snapshot and event-fd ioctls
# (24 and 25). GET_INFO stays four __u32 fields, ioctl _IOR('K', 2), install
# magic 0xDEADBEEF/0xCAFEBABE, and the existing flag bits. Next keeps its
# downstream ioctls 98 and 99. The helper only compares the UAPI immediate,
# and 7 still fits that CMP/MOVZ encoding. Reviewed 2026-12-11.
# KowSU 4098c390 and SukiSU Nova 2fdbb653 use that same UAPI 7: ioctl 24 is the
# UID-policy snapshot and ioctl 25 is the event fd. GET_INFO, ioctl 2, the
# install magic and the existing flag bits are unchanged. Reviewed 2026-12-13.
# BakaSU 07ca95c7 moves to that same UAPI 7. GET_INFO stays four __u32 fields,
# ioctl 2 stays _IOR('K', 2), the install magic stays 0xDEADBEEF/0xCAFEBABE,
# and ioctls 24 and 25 are the UID-policy snapshot and event fd. Reviewed
# 2026-12-19.
REVIEWED_UAPIS = {'kernelsu': {5, 6, 7}, 'kernelsu-next': {5, 6, 7}, 'resukisu': {5, 6, 7}, 'kowsu': {6, 7}, 'sukisu': {6, 7}}
ASSETS = Path('app/src/main/assets')
JNI = Path('app/src/main/jniLibs/arm64-v8a')
JAVA = Path('app/src/main/java/dev/busung/s25uroot')
FLAVOR_ENUMS = {'kernelsu': 'KernelSu', 'kernelsu-next': 'KernelSuNext', 'resukisu': 'ReSukiSU', 'kowsu': 'KowSu', 'sukisu': 'SukiSu'}
BACKEND_LABELS = {'kernelsu': 'KernelSU', 'kernelsu-next': 'KernelSU-Next', 'resukisu': 'BakaSU', 'kowsu': 'KowSU', 'sukisu': 'SukiSU Nova'}


def capture(args, cwd=None):
    return subprocess.check_output(list(map(str, args)), cwd=cwd, text=True).strip()


def record(data):
    return {'size': len(data), 'sha256': hashlib.sha256(data).hexdigest()}


def write_json(path, value):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps(value, indent=2) + '\n')


def git_url(target):
    """The official git remote. GitHub stays the default; Nova's host is reviewed separately."""
    override = target.get('source_git') or ''
    if override:
        return override
    return 'https://github.com/' + target['repository'] + '.git'


def git_stall_args(url):
    """Drop a non-GitHub transfer that stays under 1 KiB/s for a minute.

    GitHub clones fail on their own. Nova's host can accept the TCP connection
    and then send nothing, and a hung ``git clone`` never reaches the retry.
    """
    if str(url).startswith('https://github.com/'):
        return []
    return ['-c', 'http.lowSpeedLimit=1024', '-c', 'http.lowSpeedTime=60']


def web_url(target):
    override = target.get('source_git') or ''
    if override.endswith('.git'):
        return override[:-4]
    return 'https://github.com/' + target['repository']


def commit_url(target, sha):
    return web_url(target) + '/commit/' + sha


def load_config(path=HERE / 'targets.json'):
    config = json.loads(path.read_text())
    if config.get('schema') != 3 or 'uapi' in config:
        raise ValueError('Expected reviewed per-backend UAPI configuration')
    if set(config['backends']) != set(REPOSITORIES):
        raise ValueError('Unexpected backend list')
    for name, target in config['backends'].items():
        if target.get('uapi') not in REVIEWED_UAPIS[name]:
            raise ValueError(f'Unreviewed UAPI: {name}')
        expected = REPOSITORIES[name]
        if (target['repository'], target['branch'], target['version_offset']) != expected:
            raise ValueError(f'Unreviewed source/version rules: {name}')
        if target.get('source_git', '') != SOURCE_GIT.get(name, ''):
            raise ValueError(f'Unreviewed source URL: {name}')
        if not re.fullmatch(r'[0-9a-f]{40}', target['commit']):
            raise ValueError(f'Expected full upstream commit: {name}')
        if not 0 < target['version'] <= 65535:
            raise ValueError(f'Version exceeds the existing helper encoding: {name}')
        if target['version'] != target['commit_count'] + target['version_offset']:
            raise ValueError(f'Version/count mismatch: {name}')
        if not re.fullmatch(r'(?:\d+\.\d+\.\d+|nightly-\d{4}-\d{2}-\d{2})', target['rust']):
            raise ValueError('Rust toolchain must be explicitly pinned')
    return config


def reviewed_uapi(header, name):
    """Check the control contract before accepting a reviewed upstream API number."""
    versions = re.findall(r'KERNEL_SU_UAPI_VERSION\s*=\s*(\d+)\s*;', header)
    if len(versions) != 1 or int(versions[0]) not in REVIEWED_UAPIS[name]:
        raise ValueError(f'{name}: new UAPI requires a reviewed helper/control-channel update')
    clean = re.sub(r'/\*.*?\*/|//[^\n]*', '', header, flags=re.S)
    match = re.search(r'struct ksu_get_info_cmd\s*\{([^}]+)\};', clean)
    expected = '__u32 version; __u32 flags; __u32 features; __u32 uapi_version;'
    if not match or ' '.join(match[1].split()) != expected:
        raise ValueError(f'{name}: GET_INFO control layout requires review')
    if not re.search(r"KSU_IOCTL_GET_INFO\s*(?:=|,)\s*_IOR\(\s*'K'\s*,\s*2\s*,\s*struct ksu_get_info_cmd\s*\)", clean):
        raise ValueError(f'{name}: GET_INFO ioctl requires review')
    return int(versions[0])


def daemon_release(target):
    version = re.sub(r'-\d+-g[0-9a-f]+$', '', target['daemon_version'])
    if re.fullmatch(r'manager-ci(?:-\d+)?', version):
        # SukiSU Nova's current tag is manager-ci, not a semver release.
        return version
    if re.fullmatch(r'g?[0-9a-f]{7,40}', version):
        # git describe --always with no reachable tag returns a bare commit hash.
        # SukiSU Nova uses a private Gitea server whose tags may not survive a
        # shallow clone; pass the raw hash through rather than failing the build.
        return target['daemon_version']
    if not re.fullmatch(r'\d+\.\d+\.\d+(?:-[0-9A-Za-z]+(?:[.-][0-9A-Za-z]+)*)?', version):
        raise ValueError('Unrecognized daemon release name')
    return version


def driver_versions_edit(text, filename, previous, current):
    """Change each backend's own version, even when two version numbers coincide."""
    if set(previous) != set(current) or set(current) != set(FLAVOR_ENUMS):
        raise ValueError('Unexpected backend version mapping')
    if filename == 'prepare_m3q_helpers.py':
        matches = re.findall(r'^VERSIONS = (.+)$', text, re.M)
        if len(matches) != 1 or ast.literal_eval(matches[0]) != previous:
            raise ValueError('Unexpected helper version declaration')
        return re.sub(r'^VERSIONS = .+$', lambda _: 'VERSIONS = ' + repr(current), text, flags=re.M)
    if filename == 'AzhlCatalog.kt':
        for name, old in previous.items():
            before = f'KernelSuFlavor.{FLAVOR_ENUMS[name]} -> {old}'
            if text.count(before) != 1:
                raise ValueError(f'Expected one driver version declaration: {name}')
            text = text.replace(before, f'KernelSuFlavor.{FLAVOR_ENUMS[name]} -> {current[name]}')
        return text
    if filename == 'azhl_backend.h':
        for name, old in previous.items():
            pattern = r'(\{"' + re.escape(name) + r'", ")' + str(old)
            pattern += r'(", "[^"]+", )' + str(old) + r'(\})'
            text, count = re.subn(pattern, lambda m: m[1] + str(current[name])
                                 + m[2] + str(current[name]) + m[3], text)
            if count != 1:
                raise ValueError(f'Expected one native version declaration: {name}')
        return text
    if filename == 'README.md':
        for name, old in previous.items():
            pattern = r'^(\| ' + re.escape(BACKEND_LABELS[name]) + r' \| `)' + str(old)
            pattern += r'( / \d+` \| [^\n]+ \|)$'
            text, count = re.subn(pattern, lambda m: m[1] + str(current[name]) + m[2], text, flags=re.M)
            if count != 1:
                raise ValueError(f'Expected one manager table version: {name}')
        return text
    raise ValueError(f'Unexpected driver version source: {filename}')


def catalog_releases(project):
    versions = {}
    for family in ('azhl', 'df'):
        profiles = json.loads((project / ASSETS / family / 'catalog.json').read_text())['payloads']
        for profile in profiles:
            name, version = profile['flavor'], profile['kernelsu']['version']
            if name in versions and versions[name] != version:
                raise ValueError('Bundled catalogs disagree on the backend release')
            versions[name] = version
    if set(versions) != set(REPOSITORIES):
        raise ValueError('Missing backend release metadata')
    return versions


def release_label_edit(text, previous, targets):
    for name, target in targets.items():
        before = f'KernelSuFlavor.{FLAVOR_ENUMS[name]} -> "{previous[name]}"'
        if text.count(before) != 1:
            raise ValueError(f'Expected one backend release label: {name}')
        text = text.replace(before, f'KernelSuFlavor.{FLAVOR_ENUMS[name]} -> "{daemon_release(target)}"')
    return text


def sync_release_labels(project, targets):
    """Update version labels together without touching payload hashes or firmware identities."""
    previous = catalog_releases(project)
    source = project / JAVA / 'AzhlCatalog.kt'
    source.write_text(release_label_edit(source.read_text(), previous, targets))
    for family in ('azhl', 'df'):
        path = project / ASSETS / family / 'catalog.json'
        catalog = json.loads(path.read_text())
        for profile in catalog['payloads']:
            profile['kernelsu']['version'] = daemon_release(targets[profile['flavor']])
        write_json(path, catalog)


def baseline(project, config=None, clean=True):
    config = config or load_config(project / 'tools/backend-refresh/targets.json')
    if clean and capture(['git', 'status', '--porcelain'], project):
        raise ValueError('Commit source/build-kit changes first; a clean checkout is required')
    helper_path = project / ASSETS / 'm3q/helper-variants.json'
    helpers = json.loads(helper_path.read_text())['variants']
    generator = (project / 'tools/prepare_m3q_helpers.py').read_text()
    versions = ast.literal_eval(re.search(r'^VERSIONS = (.+)$', generator, re.M)[1])
    if versions != {n: t['version'] for n, t in config['backends'].items()}:
        raise ValueError('Helper generator is not aligned with the bundled targets')
    uapis = ast.literal_eval(re.search(r'^UAPI_VERSIONS = (.+)$', generator, re.M)[1])
    if uapis != {n: t['uapi'] for n, t in config['backends'].items()}:
        raise ValueError('Helper UAPI requirements differ from bundled targets')
    manifests = {}
    for name, target in config['backends'].items():
        patch = (project / 'tools/backend-refresh' / f'{name}-compat.patch').read_bytes()
        if record(patch)['sha256'] != target['compat_sha256']:
            raise ValueError(f'Compatibility patch checksum mismatch: {name}')
        if target.get('awaiting_build'):
            # The first native pair is produced by the weekly build. Until that
            # daemon exists, keep the version records aligned and do not invent one.
            helper = project / JNI / ('libm3qroot_' + name.replace('-', '_') + '.so')
            helper_record = record(helper.read_bytes()) if helper.is_file() else {'size': 0, 'sha256': '0' * 64}
            manifests[name] = {
                'driver_version': target['version'],
                'uapi_version': target['uapi'],
                'upstream_commit': target['commit'],
                'rebased_patch': {'path': f'samsung-compat-{target["version"]}.patch',
                                  'size': len(patch), 'sha256': record(patch)['sha256']},
                'outputs': {'helper': helper_record,
                            'ksud': {'size': 0, 'sha256': '0' * 64},
                            'kernelsu.ko': {'size': 0, 'sha256': '0' * 64}},
                'toolchains': {'daemon_rust': target['rust']},
            }
            continue
        if b'diff --git a/uapi/' in patch:
            raise ValueError('A header-only UAPI override is not permitted')
        folder = project / 'backends' / name
        manifest = json.loads((folder / 'build-manifest.json').read_text())
        for key, value in [('upstream_commit', target['commit']),
                           ('upstream_commit_count', target['commit_count']),
                           ('driver_version', target['version']), ('uapi_version', target['uapi']),
                           ('manager_required_uapi', target['uapi']),
                           ('daemon_version', target['daemon_version'])]:
            if manifest[key] != value:
                raise ValueError(f'Baseline manifest/target mismatch: {name}/{key}')
        provenance = manifest['rebased_patch']
        if Path(provenance['path']).name != provenance['path']:
            raise ValueError('Invalid provenance patch path')
        if record((folder / provenance['path']).read_bytes()) != {
                k: provenance[k] for k in ('size', 'sha256')}:
            raise ValueError(f'Baseline patch hash mismatch: {name}')
        daemon = (project / ASSETS / 'azhl' / name / 'ksud').read_bytes()
        if record(daemon) != manifest['outputs']['ksud']:
            raise ValueError(f'Bundled daemon differs from build records: {name}')
        helper = helpers[name]
        if (helper['driverVersion'], helper['uapiVersion']) != (target['version'], target['uapi']):
            raise ValueError(f'Helper version mismatch: {name}')
        if record((project / JNI / helper['library']).read_bytes()) != manifest['outputs']['helper']:
            raise ValueError(f'Helper hash mismatch: {name}')
        if (project / JNI / ('libm3qksud_' + name.replace('-', '_') + '.so')).read_bytes() != daemon:
            raise ValueError(f'JNI/asset daemon mismatch: {name}')
        for family in ('azhl', 'df'):
            profiles = json.loads((project / ASSETS / family / 'catalog.json').read_text())['payloads']
            matches = [p for p in profiles if p['flavor'] == name]
            if not matches or any({k: p['kernelsu'][k] for k in ('size', 'sha256')} != record(daemon)
                                  for p in matches):
                raise ValueError(f'Catalog hash mismatch: {family}/{name}')
        manifests[name] = manifest
    return manifests


def app_version(project):
    matches = re.findall(r'^val appVersionBase = "(\d+\.\d+\.\d+)"$',
                         (project / 'app/build.gradle.kts').read_text(), re.M)
    if len(matches) != 1:
        raise ValueError('Expected one plain semantic appVersionBase')
    return matches[0]


def next_version(value, tags):
    major, minor, patch = map(int, value.split('.'))
    latest_tagged_patch = -1
    # Never republish or move an existing release tag, including manually made tags.
    for tag in tags:
        match = re.fullmatch(r'v?(\d+)\.(\d+)\.(\d+)', tag)
        if match and tuple(map(int, match.groups()[:2])) == (major, minor):
            latest_tagged_patch = max(latest_tagged_patch, int(match[3]))
    # An untagged app version is already pending. Keep it so a backend refresh
    # joins that release and uses its existing curated notes.
    return f'{major}.{minor}.{max(patch, latest_tagged_patch + 1)}'
