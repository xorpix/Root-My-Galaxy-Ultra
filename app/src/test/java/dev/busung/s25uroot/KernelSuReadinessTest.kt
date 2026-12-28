package dev.busung.s25uroot

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Assume.assumeTrue
import org.junit.Test
import java.io.File
import java.nio.file.Files
import java.util.concurrent.TimeUnit

class KernelSuReadinessTest {

    private class ModuleSpec(
        val files: List<String> = listOf("etc/hosts"),
        val disable: Boolean = false,
        val remove: Boolean = false,
        val skipMount: Boolean = false,
        val emptySubdir: Boolean = false,
    )

    private fun runLocalProbe(modules: Map<String, ModuleSpec>, mountinfo: String): Pair<Int, Int> {
        val shell: String? = when {
            File("/bin/sh").canExecute() -> "/bin/sh"
            else -> System.getenv("RMGU_TEST_SHELL")?.takeIf { File(it).exists() }
        }
        assumeTrue("POSIX shell is required to execute probe shell code", shell != null && File(shell.orEmpty()).exists())
        if (shell == null) return 0 to 0
        val dir = Files.createTempDirectory("rmg-mod-probe").toFile()
        try {
            for ((id, spec) in modules) {
                val modDir = File(dir, id)
                File(modDir, "system").apply { mkdirs() }
                if (spec.emptySubdir) File(modDir, "system/etc").mkdirs()
                for (rel in spec.files) {
                    File(modDir, "system/$rel").apply {
                        parentFile.mkdirs()
                        writeText("x")
                    }
                }
                if (spec.disable) File(modDir, "disable").writeText("")
                if (spec.remove) File(modDir, "remove").writeText("")
                if (spec.skipMount) File(modDir, "skip_mount").writeText("")
            }
            val mountFile = File(dir, "mountinfo").apply { writeText(mountinfo.trimIndent().trim() + "\n") }
            val script = KernelSuReadiness.localProbeScript(
                dir.absolutePath.replace('\\', '/'),
                mountFile.absolutePath.replace('\\', '/'),
            )
            val scriptFile = File(dir, "probe.sh").apply { writeText(script) }
            val process = ProcessBuilder(shell, scriptFile.absolutePath.replace('\\', '/'))
                .redirectErrorStream(true).start()
            val output = process.inputStream.bufferedReader().readText()
            val finished = process.waitFor(30, TimeUnit.SECONDS)
            assertTrue("probe timed out: $output", finished)
            assertEquals("probe failed: $output", 0, process.exitValue())
            val line = output.lineSequence().map(String::trim).firstOrNull { it.startsWith("want=") }
                ?: error("probe did not print counts: $output")
            val parts = line.split(' ')
            return parts[0].substringAfter("want=").toInt() to parts[1].substringAfter("got=").toInt()
        } finally {
            dir.deleteRecursively()
        }
    }

    @Test
    fun `magic mount bind mounts are counted even though mountinfo lacks literal data adb modules`() {
        // Real bind mount in mountinfo: field 4 (root) is relative to the /data filesystem root, and
        // field 10 (source) is the block device. Neither contains the string /data/adb/modules.
        val mountinfo = """
            10 1 253:0 / /system ro,relatime - ext4 /dev/block/dm-0 ro,seclabel
            501 10 253:2 /adb/modules/hosts/system/etc/hosts /system/etc/hosts rw,nosuid,nodev,relatime master:3 - f2fs /dev/block/dm-2 rw,seclabel
        """
        val (want, got) = runLocalProbe(mapOf("hosts" to ModuleSpec()), mountinfo)
        assertEquals(1 to 1, want to got)
        val state = ModuleMountState("b", true, MountNamespace.Same, want, got)
        assertNull(KernelSuReadiness.refusal(state, "b"))
    }

    @Test
    fun `magic mount bind mounts from a tmpfs adb mount root are counted`() {
        val mountinfo = """
            501 10 0:41 /modules/hosts/system/etc/hosts /system/etc/hosts rw,nosuid,nodev,relatime master:3 - tmpfs KSU rw,seclabel
        """
        assertEquals(1 to 1, runLocalProbe(mapOf("hosts" to ModuleSpec()), mountinfo))
    }

    @Test
    fun `many bind mounts of one module cannot hide a second unmounted module`() {
        val moduleA = ModuleSpec(files = (1..5).map { "etc/file$it" })
        val lines = (1..5).joinToString("\n") {
            "50$it 10 253:2 /adb/modules/a/system/etc/file$it /system/etc/file$it rw,relatime master:3 - f2fs /dev/block/dm-2 rw"
        }
        val (want, got) = runLocalProbe(mapOf("a" to moduleA, "b" to ModuleSpec()), lines)
        assertEquals(2 to 1, want to got)
        assertTrue(ModuleMountState("b", true, MountNamespace.Same, want, got).definitelyMissingMounts)
    }

    @Test
    fun `an empty system directory is not expected to be mounted`() {
        val mountinfo = "10 1 253:0 / /system ro,relatime - ext4 /dev/block/dm-0 ro"
        assertEquals(0 to 0, runLocalProbe(mapOf("empty" to ModuleSpec(files = emptyList(), emptySubdir = true)), mountinfo))
    }

    @Test
    fun `disabled removed and skip_mount modules are not expected to be mounted`() {
        val mountinfo = "10 1 253:0 / /system ro,relatime - ext4 /dev/block/dm-0 ro"
        val modules = mapOf(
            "off" to ModuleSpec(disable = true),
            "gone" to ModuleSpec(remove = true),
            "skip" to ModuleSpec(skipMount = true),
        )
        assertEquals(0 to 0, runLocalProbe(modules, mountinfo))
    }

    @Test
    fun `overlayfs lowerdir mounts are counted and mounts on module storage itself are ignored`() {
        val overlayMountinfo = """
            60 10 0:50 / /system/etc/hosts rw,relatime master:3 - overlay overlay rw,lowerdir=/system/etc,foo/data/adb/modules/ov/system,bar/data/adb/modules/ov2/system
        """
        val two = mapOf("ov" to ModuleSpec(), "ov2" to ModuleSpec())
        assertEquals(2 to 2, runLocalProbe(two, overlayMountinfo))

        val storageOnly = """
            61 10 0:52 /ov/system /data/adb/modules/ov/system rw,relatime - tmpfs tmpfs rw
        """
        assertEquals(1 to 0, runLocalProbe(mapOf("ov" to ModuleSpec()), storageOnly))
    }

    @Test
    fun `a genuinely unmounted module is still refused by name and counts`() {
        val mountinfo = "10 1 253:0 / /system ro,relatime - ext4 /dev/block/dm-0 ro"
        val (want, got) = runLocalProbe(mapOf("present" to ModuleSpec()), mountinfo)
        assertEquals(1 to 0, want to got)
        assertEquals(
            "only 0 of 1 enabled modules are mounted, so restarting Zygote now would not load them",
            KernelSuReadiness.refusal(ModuleMountState("b", true, MountNamespace.Same, want, got), "b"),
        )
    }

    private fun report(
        boot: String = "boot-1",
        uid: String = "0",
        ns: String = "same",
        want: Int = 2,
        got: Int = 2,
    ) = "some shell noise\n${KernelSuReadiness.REPORT_PREFIX} boot=$boot uid=$uid ns=$ns want=$want got=$got\n"

    @Test
    fun `the probe command shares one definition of what should be mounted`() {
        // Both the app-side probe and the script that restarts Zygote use this fragment, so a change
        // to "what counts as a module that should be mounted" cannot reach one and miss the other.
        val variables = KernelSuReadiness.variables()
        assertTrue(KernelSuReadiness.command().contains(variables))
        assertTrue(
            RootRecovery.restartZygoteScript("boot-1", "/tmp/accepted", "/tmp/report")
                .contains(variables),
        )
    }

    @Test
    fun `a report is read back into what it measured`() {
        val state = KernelSuReadiness.parse(report(ns = "entered", want = 3, got = 3))!!
        assertEquals("boot-1", state.bootToken)
        assertTrue(state.uidZero)
        assertEquals(MountNamespace.Entered, state.namespace)
        assertEquals(3, state.expected)
        assertEquals(3, state.mounted)
        assertTrue(state.mountsComplete)
    }

    @Test
    fun `a probe that never printed is not a device missing its modules`() {
        assertNull(KernelSuReadiness.parse("no such command\n"))
        assertNull(KernelSuReadiness.parse("${KernelSuReadiness.REPORT_PREFIX} boot=b uid=0 ns=sideways want=1 got=1"))
        assertNull(KernelSuReadiness.parse("${KernelSuReadiness.REPORT_PREFIX} boot=b uid=0 ns=same want=many got=1"))
    }

    @Test
    fun `a device with nothing to mount is complete`() {
        val state = KernelSuReadiness.parse(report(want = 0, got = 0))!!
        assertTrue(state.mountsComplete)
        assertFalse(state.definitelyMissingMounts)
    }

    @Test
    fun `a module that is enabled but unmounted is found missing`() {
        val state = KernelSuReadiness.parse(report(want = 3, got = 1))!!
        assertFalse(state.mountsComplete)
        assertTrue(state.definitelyMissingMounts)
        assertEquals(
            "only 1 of 3 enabled modules are mounted, so restarting Zygote now would not load them",
            KernelSuReadiness.refusal(state, "boot-1"),
        )
    }

    @Test
    fun `an unreadable namespace is reported, not treated as missing mounts`() {
        // Refusing when a check could not be made would make the action unusable on every device
        // without nsenter, which is a worse outcome than a restart that turns out to be unnecessary.
        val state = KernelSuReadiness.parse(report(ns = "unavailable", want = 2, got = -1))!!
        assertFalse(state.mountsComplete)
        assertFalse(state.definitelyMissingMounts)
        assertNull(KernelSuReadiness.refusal(state, "boot-1"))
    }

    @Test
    fun `the boot changing under the probe refuses the restart`() {
        val state = KernelSuReadiness.parse(report(boot = "boot-2"))!!
        assertEquals(
            "the device rebooted while the module mounts were being read",
            KernelSuReadiness.refusal(state, "boot-1"),
        )
    }

    @Test
    fun `mounts read without root refuse the restart`() {
        val state = KernelSuReadiness.parse(report(uid = "2000", want = 0, got = 0))!!
        assertEquals(
            "the module mounts could not be read as root",
            KernelSuReadiness.refusal(state, "boot-1"),
        )
    }

    @Test
    fun `full namespace probe script parses cleanly in POSIX shell`() {
        val shell: String? = if (File("/bin/sh").canExecute()) "/bin/sh" else System.getenv("RMGU_TEST_SHELL")
        assumeTrue("POSIX shell is required for syntax check", shell != null && File(shell).exists())
        if (shell == null) return
        val dir = Files.createTempDirectory("rmg-vars-syntax").toFile()
        try {
            val scriptFile = File(dir, "vars.sh").apply { writeText(KernelSuReadiness.variables()) }
            val process = ProcessBuilder(shell, "-n", scriptFile.absolutePath.replace('\\', '/'))
                .redirectErrorStream(true).start()
            val output = process.inputStream.bufferedReader().readText()
            assertTrue("syntax check timed out", process.waitFor(15, TimeUnit.SECONDS))
            assertEquals("variables() shell syntax failed: $output", 0, process.exitValue())
        } finally {
            dir.deleteRecursively()
        }
    }

    @Test
    fun `a missing probe does not refuse anything`() {
        assertNull(KernelSuReadiness.refusal(null, "boot-1"))
    }
}
