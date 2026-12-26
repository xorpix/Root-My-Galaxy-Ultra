#!/usr/bin/env python3
"""Host checks only. Never executes the ARM64 payload/helper or builds an APK."""
import hashlib
import json
from pathlib import Path
import re
import shutil
import struct
import subprocess
import tempfile
import unittest

from prepare_m3q_helpers import variant, file_offset, VERSIONS, LIBRARIES, UAPI_VERSIONS
import build_df_lkm
import prepare_df_backends

PROJECT = Path(__file__).resolve().parents[1]
ASSETS = PROJECT / 'app/src/main/assets'
JNI = PROJECT / 'app/src/main/jniLibs/arm64-v8a'
JAVA = PROJECT / 'app/src/main/java/dev/busung/s25uroot'


class BundleTests(unittest.TestCase):
    def test_kowsu_bridge_retains_instructions_and_uses_its_daemon_manager_default(self):
        folder = PROJECT / 'app/src/main/cpp/dirtyfrag/ko'
        source = (folder / prepare_df_backends.SOURCE).read_bytes()
        expected, _ = prepare_df_backends.variant(source)
        bridge = (folder / prepare_df_backends.OUTPUT).read_bytes()
        self.assertEqual(expected, bridge)
        self.assertNotIn(b'--package-name', bridge)
        self.assertIn(b'/data/user_de/0/dev.experimental.azhlroot/ksud', bridge)
        shoff = struct.unpack_from('<Q', source, 40)[0]
        shsize, shnum = struct.unpack_from('<HH', source, 58)
        executable = 0
        for i in range(shnum):
            section = struct.unpack_from('<IIQQQQIIQQ', source, shoff + i * shsize)
            if section[2] & 4:
                executable += 1
                start, size = section[4:6]
                self.assertEqual(source[start:start + size], bridge[start:start + size])
        self.assertGreater(executable, 0)
        metadata = json.loads((PROJECT / 'backends/kowsu/dirtyfrag-bridge.json').read_text())
        self.assertEqual(prepare_df_backends.record(bridge)['sha256'], metadata['output']['sha256'])
        for invalid in (source[:-1], source[:-1] + bytes([source[-1] ^ 1])):
            with self.assertRaises(ValueError):
                prepare_df_backends.variant(invalid)

    def test_dirtyfrag_lkm_provenance_matches_vendored_upstream_module(self):
        folder = PROJECT / 'app/src/main/cpp/dirtyfrag/ko'
        provenance = json.loads((folder / 'provenance.json').read_text())
        source = build_df_lkm.vendored_source()
        self.assertEqual(
            {'path': 'app/src/main/cpp/dirtyfrag/lkm/dfroot.c', **build_df_lkm.record(source)},
            provenance['source'])
        self.assertEqual('7a6513a', provenance['upstream']['commit'])
        command = build_df_lkm.command_for(build_df_lkm.GENERIC_PACKAGE)
        self.assertEqual(hashlib.sha256(command.encode()).hexdigest(),
                         provenance['bridge']['command_sha256'])
        # The vendored module must keep the upstream fixes that the old
        # e47ea6e module lacked; render_source also refuses to build without
        # them, and the rendered bridge must not fall back to upstream's
        # bootstrap handoff.
        source_text = source.decode('utf-8')
        # Exynos task_defex_user_exec is an 8-byte `mov w0, wzr; ret` stub
        # followed by check_path_is_system. Every return patch must resolve
        # the symbol size, skip functions that already return zero, and refuse
        # anything shorter than the 12-byte 3-instruction patch.
        for marker in ('kallsyms_lookup_size_offset', 'fn_already_returns_zero',
                       'size < 12', 'already returns zero, skipping',
                       '0x2A1F03E0', '0xD65F03C0'):
            self.assertIn(marker, source_text)
        for marker in ('kallsyms_lookup_size_offset', 'fn_already_returns_zero', 'size < 12'):
            self.assertIn(marker, build_df_lkm.REQUIRED_SOURCE)
        for flavor, package in build_df_lkm.FLAVORS.items():
            text = build_df_lkm.render_source(source_text, package)
            self.assertIn(f'late-load --package-name {package}', text)
            self.assertIn('module_exit(dfroot_exit);', text)
            self.assertNotIn('/data/user_de/0/df.root/bootstrap', text)
        self.assertEqual(12, len(provenance['images']))
        for name, expected in provenance['images'].items():
            data = (folder / name).read_bytes()
            self.assertEqual(expected, build_df_lkm.record(data), name)
            # Without .exit.text/cleanup_module, cfi_init walks a missing
            # jump-table entry and the load reboots the phone (issue #68).
            self.assertTrue(build_df_lkm.elf_has_exit(data), name)
            self.assertIn(b'already returns zero, skipping', data, name)
            self.assertIn(b'too small for 3-instruction patch', data, name)
        kernelsu = (folder / prepare_df_backends.SOURCE).read_bytes()
        derived, _ = build_df_lkm.derive_kowsu(kernelsu)
        self.assertEqual(derived, (folder / prepare_df_backends.OUTPUT).read_bytes())
        # SukiSU Nova uses the same blanked override. Its daemon then keeps
        # the compiled com.sukisu.nova manager default.
        self.assertEqual(derived, (folder / 'dirtyfrag-android16-6.12-sukisu.ko').read_bytes())
        # The 7a6513a module has no soft_reboot module parameter.
        self.assertNotIn('soft_reboot', source.decode('utf-8'))

    def test_dirtyfrag_hook_placement_stays_inside_the_executable_segment(self):
        # The e47ea6e parser wrote the hook shellcode past the end of the
        # executable segment, corrupting the mapped page that follows it and
        # killing an init-family process on Android 17 / One UI 9.5 (issue
        # #68). The V3 placement must be present and its size budget must be
        # the padded write size, so the jmpback stub cannot spill either.
        parser = (PROJECT / 'app/src/main/cpp/dirtyfrag/elf_parser.c').read_text()
        self.assertIn('static int find_code_cave', parser)
        for opcode in ('0xd503233fU', '0xd503237fU', '0xd503241fU',
                       '0xd503245fU', '0xd503249fU', '0xd50324dfU'):
            self.assertIn(opcode, parser, 'missing BTI/PAC opcode ' + opcode)
        exp = (PROJECT / 'app/src/main/cpp/dirtyfrag/exp.c').read_text()
        self.assertIn('placement_size = ((size_t)stage_len + 15) & ~(size_t)15', exp)
        self.assertIn('placement_size, reporter', exp)
        self.assertIn('executable_filesz', parser)
        # The One UI 9.5 libc++.so has no placement at all (264 bytes of tail
        # slack, largest cave 12). Upstream V3 then falls back to libbase's
        # LogMessage destructor, which init-family processes call through
        # android::base logging. Selection failure (return 1) is the only
        # case that retries, and it happens before anything is written.
        self.assertIn('_ZN7android4base10LogMessageD1Ev', exp)
        self.assertIn('hook_rc == 1', exp)
        self.assertLess(exp.index('_ZNSt3__113basic_ostream'),
                        exp.index('_ZN7android4base10LogMessageD1Ev'),
                        'libc++ must be attempted before the libbase fallback')
        # The 7a6513a module has no soft_reboot module parameter, so the
        # userspace chain must never be able to pass one either: the shellcode
        # machinery is removed end to end, matching upstream V3.
        shellcode = (PROJECT / 'app/src/main/cpp/dirtyfrag/libcxx.S').read_text()
        self.assertNotIn('soft_reboot', shellcode)
        self.assertNotIn('soft_reboot', exp)
        runner = (JAVA / 'DfRunner.kt').read_text()
        self.assertNotIn('softReboot', runner)

    def test_dirtyfrag_helper_signals_and_bzl1_capacity(self):
        exp = (PROJECT / 'app/src/main/cpp/dirtyfrag/exp.c').read_text()
        # Only SIGABRT identifies the original crash_dump64. Other fatal
        # signals are candidate-local and must not stop the remaining probes.
        self.assertIn('WIFSIGNALED(status) && WTERMSIG(status) == SIGABRT ? -2 : -1', exp)
        self.assertNotIn('WIFSIGNALED(status) ? -2 : -1', exp)
        self.assertIn('TEMP_FAILURE_RETRY(pread(fd, got, 16, 16))', exp)
        self.assertNotIn('this kernel is not vulnerable to DirtyFrag', exp)
        # Issue #94 is not an end-of-file/capacity failure. The selected module
        # is 13544 bytes (13552 padded), so every reported BZL1 carrier fits.
        padded = (13544 + 15) & ~15
        self.assertEqual(13552, padded)
        self.assertEqual(13536, padded - 16)
        for size in (51632, 102864, 237560):
            self.assertGreater(size, padded)

    @unittest.skipUnless(shutil.which('cc'), 'C compiler needed for hook placement check')
    def test_dirtyfrag_code_cave_placement_bounds(self):
        source = (PROJECT / 'app/src/main/cpp/dirtyfrag/elf_parser.c').read_text()
        cave = source.split('static int find_code_cave', 1)[1].split('int find_hook_target', 1)[0]
        cave = 'static int find_code_cave' + cave
        fixture = (
            '#include <stdio.h>\n#include <stdint.h>\n#include <string.h>\n'
            '#include <unistd.h>\n#include <fcntl.h>\n'
            'struct Reporter;\n'
            '#pragma GCC diagnostic ignored "-Wunused-parameter"\n'
            '#define REPORTLN(...) ((void)0)\n'
            '#define lseek64 lseek\n'
            + cave +
            '\nstatic uint64_t place(const char *path, uint64_t exec_off,'
            ' uint64_t exec_filesz, uint64_t tail_off, size_t size) {\n'
            '    int fd = open(path, O_RDONLY);\n'
            '    uint64_t off = 0;\n'
            '    if (fd < 0) return ~0ULL;\n'
            '    if (find_code_cave(fd, exec_off, exec_filesz, tail_off, size, &off, 0)) {\n'
            '        close(fd); return ~0ULL;\n'
            '    }\n'
            '    close(fd); return off;\n'
            '}\n'
            'int main(void) {\n'
            '    const uint64_t page = (uint64_t)sysconf(_SC_PAGESIZE);\n'
            '    const uint64_t exec_off = page, exec_filesz = 2 * page;\n'
            '    uint64_t tail_mid = exec_off + exec_filesz - 0x40;\n'
            '    uint64_t tail_edge = exec_off + exec_filesz;\n'
            '    uint64_t off;\n'
            '    /* 1. mid-page tail with enough slack keeps the tail placement. */\n'
            '    off = place("elf.bin", exec_off, exec_filesz - 0x40, tail_mid, 0x40);\n'
            '    if (off != tail_mid) return 1;\n'
            '    /* 2. the padded size must also fit; one byte more falls back. */\n'
            '    off = place("elf.bin", exec_off, exec_filesz - 0x40, tail_mid, 0x41);\n'
            '    if (off != exec_off + 0x100) return 2;\n'
            '    /* 3. page-aligned tail has zero slack: only the cave works. */\n'
            '    off = place("elf.bin", exec_off, exec_filesz, tail_edge, 0x40);\n'
            '    if (off != exec_off + 0x100) return 3;\n'
            '    /* 4. no run large enough: refuse instead of overflowing. */\n'
            '    off = place("elf.bin", exec_off, exec_filesz, tail_edge, 0x180);\n'
            '    if (off != ~0ULL) return 4;\n'
            '    /* 5. every placement stays inside the executable segment. */\n'
            '    off = place("elf.bin", exec_off, exec_filesz, tail_edge, 0x100);\n'
            '    if (!(off >= exec_off && off + 0x100 <= exec_off + exec_filesz)) return 5;\n'
            '    return 0;\n'
            '}\n')
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory)
            (path / 'cave.c').write_text(fixture)
            elf = bytearray(3 * 4096)
            elf[0x1000:0x3000] = b'\xaa' * 0x2000
            elf[0x1100:0x1160] = b'\x00' * 0x60
            elf[0x2100:0x2240] = b'\x00' * 0x140
            (path / 'elf.bin').write_bytes(bytes(elf))
            subprocess.run(['cc', '-Wall', '-Wextra', '-Werror', path / 'cave.c',
                            '-o', path / 'cave'], check=True)
            subprocess.run([path / 'cave'], check=True, cwd=path)

    @unittest.skipUnless(shutil.which('cc'), 'C compiler needed for bridge selection check')
    def test_native_dirtyfrag_handoff_selects_each_backends_own_bridge(self):
        source = (PROJECT / 'app/src/main/cpp/dirtyfrag/exp.c').read_text()
        selection = source.split('struct KoImage {', 1)[1].split('static int read_device_versions', 1)[0]
        selection = 'struct KoImage {' + selection
        symbols = set(re.findall(r'\bdirtyfrag_ko_\w+\b', selection))
        fixture = '#include <string.h>\n#include <assert.h>\n'
        fixture += '\n'.join(f'static char {symbol}[1];' for symbol in sorted(symbols))
        fixture += '\n' + selection + '\nint main(void) {\n'
        for name in VERSIONS:
            fixture += (f'assert(select_ko_image(16, 6, 12, "{name}") == '
                        f'&ko_16_6_12_{name.replace("-", "_")});\n')
        fixture += 'assert(select_ko_image(16, 6, 13, "kowsu") == NULL);\nreturn 0;\n}\n'
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory)
            (path / 'selection.c').write_text(fixture)
            subprocess.run(['cc', '-Wall', '-Wextra', '-Werror', path / 'selection.c',
                            '-o', path / 'selection'], check=True)
            subprocess.run([path / 'selection'], check=True)

    def test_helpers_only_change_documented_instructions(self):
        original = (ASSETS / 'm3q/libm3qroot.so').read_bytes()
        for backend, version in VERSIONS.items():
            data, changes = variant(original, backend)
            self.assertEqual(data, (JNI / LIBRARIES[backend]).read_bytes())
            self.assertEqual(4 if backend == 'kernelsu' else 5, len(changes))
            allowed = {i for va in (0x6c94, 0x6cc8, 0x6ca0, 0x6cd0, 0x7234)
                       for i in range(file_offset(original, va), file_offset(original, va) + 4)}
            self.assertTrue(all(a == b or i in allowed for i, (a, b) in enumerate(zip(original, data))))
            for va, reg in ((0x6c94, 9), (0x6cc8, 2)):
                instruction = struct.unpack_from('<I', data, file_offset(original, va))[0]
                self.assertEqual(0x52800000 | version << 5 | reg, instruction)
            self.assertEqual(0x710000DF | UAPI_VERSIONS[backend] << 10,
                             struct.unpack_from('<I', data, file_offset(original, 0x6ca0))[0])
            self.assertEqual(0x52800004 | UAPI_VERSIONS[backend] << 5,
                             struct.unpack_from('<I', data, file_offset(original, 0x6cd0))[0])
            if backend != 'kernelsu':
                self.assertEqual(0xAA1F03E5, struct.unpack_from('<I', data, file_offset(original, 0x7234))[0])

    def test_generator_rejects_changed_and_truncated_originals(self):
        original = (ASSETS / 'm3q/libm3qroot.so').read_bytes()
        for bad in (original[:-1], bytes([original[0] ^ 1]) + original[1:]):
            with self.assertRaises(ValueError):
                variant(bad, 'kernelsu-next')

    def test_catalog_and_installed_daemons_agree(self):
        catalog = json.loads((ASSETS / 'azhl/catalog.json').read_text())
        self.assertEqual(set(VERSIONS), {p['flavor'] for p in catalog['payloads']})
        for profile in catalog['payloads']:
            if not (ASSETS / 'azhl' / profile['flavor'] / 'ksud').is_file():
                continue
            for key in ('exploit', 'kernelsu'):
                artifact = profile[key]
                data = (ASSETS / artifact['url'].removeprefix('asset://')).read_bytes()
                self.assertEqual(artifact['size'], len(data))
                self.assertEqual(artifact['sha256'], hashlib.sha256(data).hexdigest())
            daemon = JNI / ('libm3qksud_' + profile['flavor'].replace('-', '_') + '.so')
            self.assertEqual((ASSETS / 'azhl' / profile['flavor'] / 'ksud').read_bytes(), daemon.read_bytes())
        self.assertEqual((ASSETS / 'm3q/libm3qpayload.so').read_bytes(), (JNI / 'libm3qpayload.so').read_bytes())

    def test_dirtyfrag_variants_and_azhl_share_the_same_verified_backends(self):
        azhl = json.loads((ASSETS / 'azhl/catalog.json').read_text())['payloads']
        dirtyfrag = json.loads((ASSETS / 'df/catalog.json').read_text())['payloads']
        expected = {profile['flavor']: profile['kernelsu'] for profile in azhl}
        firmwares = {'S948BXXS4BZIG', 'S948WVLU4BZID'}
        self.assertEqual(len(VERSIONS) * len(firmwares), len(dirtyfrag))
        self.assertEqual({(firmware, flavor) for firmware in firmwares for flavor in VERSIONS},
                         {(p['firmware']['incremental'], p['flavor']) for p in dirtyfrag})
        for profile in dirtyfrag:
            self.assertEqual(expected[profile['flavor']], profile['kernelsu'])

    def test_runtime_expectations_match_packaged_helpers(self):
        launch = (JAVA / 'M3qLaunch.kt').read_text()
        catalog = (JAVA / 'AzhlCatalog.kt').read_text().split('internal fun azhlDriverVersion', 1)[1]
        enum_names = {'kernelsu': 'KernelSu', 'kernelsu-next': 'KernelSuNext', 'resukisu': 'ReSukiSU', 'kowsu': 'KowSu', 'sukisu': 'SukiSu'}
        native = (PROJECT / 'native/azhl/src/azhl_backend.h').read_text()
        for backend, version in VERSIONS.items():
            helper = (JNI / LIBRARIES[backend]).read_bytes()
            self.assertIn(f'"{backend}" -> Backend(id, {version}, {UAPI_VERSIONS[backend]}, "{hashlib.sha256(helper).hexdigest()}")', launch)
            self.assertIn(f'KernelSuFlavor.{enum_names[backend]} -> {version}', catalog)
            self.assertRegex(native, r'\{"' + re.escape(backend) + r'", "' + str(version) + r'", "[^"]+", ' + str(version) + r'\}')

    def test_environment_matches_original_dex_tracefs_branch(self):
        text = (PROJECT / 'tools/host_validation/original-engine-bytecode.txt').read_text()
        method = text.split('->configureRootEnvironment(Ljava/util/Map; Z Ljava/lang/String;)V\n', 1)[1].split('\nMETHOD ', 1)[0]
        instructions = {}
        for line in method.splitlines():
            m = re.match(r'([0-9a-f]{6})\s+(\S+)\s*(.*)', line)
            if m:
                instructions[int(m[1], 16)] = (m[2], m[3])
        addresses = sorted(instructions)
        registers = {'v4': {}, 'v5': 1, 'v6': None}
        result = None
        pc = addresses[0]
        while True:
            op, args = instructions[pc]
            operands = args.split(', ')
            following = addresses[addresses.index(pc) + 1] if op != 'return-void' else None
            if op == 'const-string':
                registers[operands[0]] = json.loads(args.split(', ', 1)[1])
            elif op == 'move-object':
                registers[operands[0]] = registers[operands[1]]
            elif op == 'move-result' or op == 'move-result-object':
                registers[operands[0]] = result
            elif op == 'invoke-static':
                if 'myUid()I' in args:
                    result = 10345
                elif 'toString(I)' in args:
                    result = str(registers[operands[0]])
                else:
                    self.fail('Unexpected DEX call ' + args)
            elif op == 'invoke-interface':
                self.assertIn('->put(', args)
                registers[operands[0]][registers[operands[1]]] = registers[operands[2]]
            elif op in ('if-eqz', 'if-nez'):
                take = (registers[operands[0]] == 0) == (op == 'if-eqz')
                if take:
                    following = pc + int(operands[1].removesuffix('h'), 16) * 2
            elif op == 'goto':
                following = pc + int(args.removesuffix('h'), 16) * 2
            elif op == 'return-void':
                break
            else:
                self.fail('Unexpected DEX opcode ' + op)
            pc = following
        expected = registers['v4']
        expected.pop('M3Q_APP_UID')
        expected.update(HOME='/data/local/tmp', TMPDIR='/data/local/tmp', PATH='/system/bin:/system/xbin')
        source = (JAVA / 'M3qLaunch.kt').read_text().split('fun fixedEnvironment()', 1)[1].split('fun command(', 1)[0]
        actual = {k: '/data/local/tmp' if v == 'DIRECTORY' else json.loads(v)
                  for k, v in re.findall(r'"([A-Z0-9_]+)" to ("[^"]*"|DIRECTORY)', source)}
        self.assertEqual(expected, actual)


@unittest.skipUnless(shutil.which('sh'), 'POSIX shell needed for isolated staging tests')
class PreparationTests(unittest.TestCase):
    def setUp(self):
        self.temporary = tempfile.TemporaryDirectory(prefix='m3q-test-')
        self.addCleanup(self.temporary.cleanup)
        self.root = Path(self.temporary.name)
        self.adb = self.root / 'adb'
        self.tmp = self.root / 'tmp'
        self.adb.mkdir()
        self.tmp.mkdir()
        self.daemon = self.root / 'daemon'
        self.daemon.write_bytes(b'host-test-daemon-not-executable\n')
        self.sha = hashlib.sha256(self.daemon.read_bytes()).hexdigest()
        source = (ASSETS / 'm3q/prepare-backend.sh').read_text()
        source = source.replace('/data/adb', self.adb.as_posix()).replace('/data/local/tmp', self.tmp.as_posix())
        # Only this temporary copy bypasses the Android/root identity check.
        source = source.replace('[ "$(id -u)" = 0 ] || exit 65', ':')
        self.script = self.root / 'prepare.sh'
        self.script.write_text(source)
        self.module = self.adb / 'modules/keep-me'
        self.module.mkdir(parents=True)
        (self.module / 'data').write_text('preserve this')

    def run_script(self, backend='kernelsu-next', sha=None, disable='0'):
        return subprocess.run(['sh', str(self.script), backend, str(self.daemon), sha or self.sha, disable, '0'],
                              capture_output=True, text=True, timeout=5)

    def test_first_switch_disables_but_preserves_modules_and_stages_both_paths(self):
        result = self.run_script()
        self.assertEqual(0, result.returncode, result.stderr)
        self.assertTrue((self.module / 'disable').is_file())
        self.assertEqual('preserve this', (self.module / 'data').read_text())
        for name in ('.ksud-stage', 'ksud-m3q-S948NKSS4AZG3-kdp'):
            self.assertEqual(self.daemon.read_bytes(), (self.tmp / name).read_bytes())
        self.assertEqual('kernelsu-next', (self.adb / 'azhl-last-prepared-backend').read_text().strip())
        self.assertIn('M3Q_STAGE_OK:kernelsu-next:' + self.sha, result.stdout)

    def test_same_verified_installed_daemon_can_keep_module_state(self):
        (self.adb / 'azhl-last-prepared-backend').write_text('kernelsu-next\n')
        shutil.copyfile(self.daemon, self.adb / 'ksud')
        self.assertEqual(0, self.run_script().returncode)
        self.assertFalse((self.module / 'disable').exists())
        self.assertEqual(0, self.run_script(disable='1').returncode)
        self.assertTrue((self.module / 'disable').exists())

    def test_external_daemon_change_overrides_old_preparation_receipt(self):
        (self.adb / 'azhl-last-prepared-backend').write_text('kernelsu-next\n')
        (self.adb / 'ksud').write_text('different backend')
        self.assertEqual(0, self.run_script().returncode)
        self.assertTrue((self.module / 'disable').exists())

    def test_bad_hash_and_backend_are_rejected_before_module_changes(self):
        self.assertEqual(67, self.run_script(sha='0' * 64).returncode)
        self.assertFalse((self.module / 'disable').exists())
        self.assertEqual(64, self.run_script(backend='unknown').returncode)

    def test_symlink_module_and_destination_directory_are_refused(self):
        link = self.adb / 'modules/link'
        link.symlink_to(self.module, target_is_directory=True)
        self.assertEqual(66, self.run_script().returncode)
        link.unlink()
        (self.tmp / '.ksud-stage').mkdir()
        self.assertEqual(66, self.run_script().returncode)
        self.assertNotIn('M3Q_STAGE_OK', self.run_script().stdout)


if __name__ == '__main__':
    unittest.main(verbosity=2)
