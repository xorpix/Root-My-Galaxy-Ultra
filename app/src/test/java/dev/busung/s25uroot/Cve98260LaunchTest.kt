package dev.busung.s25uroot

import java.io.ByteArrayInputStream
import java.io.ByteArrayOutputStream
import java.io.File
import java.io.InputStream
import java.nio.file.Files
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.runBlocking
import org.junit.Assert.*
import org.junit.Test

class Cve98260LaunchTest {
    private class FakeProcess(
        output: String,
        private val code: Int,
        initiallyAlive: Boolean = false,
    ) : Process() {
        private val stdout = ByteArrayInputStream(output.toByteArray())
        private val stderr = ByteArrayInputStream(ByteArray(0))
        private val stdin = ByteArrayOutputStream()
        private var alive = initiallyAlive
        var destroyed = false
        var forced = false

        override fun getOutputStream() = stdin
        override fun getInputStream() = stdout
        override fun getErrorStream() = stderr
        override fun waitFor() = code
        override fun exitValue(): Int {
            check(!alive)
            return code
        }
        override fun destroy() {
            destroyed = true
            alive = false
        }
        override fun destroyForcibly(): Process {
            forced = true
            return this
        }
        override fun isAlive() = alive
    }

    private class DeadObjectException : RuntimeException("binder died")

    private class DyingProcess(private val firstLine: String) : Process() {
        private var aliveCalls = 0
        override fun getOutputStream() = ByteArrayOutputStream()
        override fun getInputStream() = ByteArrayInputStream(firstLine.toByteArray())
        override fun getErrorStream() = ByteArrayInputStream(ByteArray(0))
        override fun waitFor() = 0
        override fun exitValue() = 0
        override fun destroy() {}
        override fun isAlive(): Boolean {
            aliveCalls++
            if (aliveCalls >= 2) throw DeadObjectException()
            return true
        }
    }

    private fun payloads(
        directory: File,
        flavor: KernelSuFlavor = KernelSuFlavor.Default,
    ): VerifiedPayloads {
        val profile = Cve98260Catalog.targetProfile(flavor)
        val exploit = File(directory, "exploit").apply { writeBytes(byteArrayOf(1, 2, 3)) }
        File(directory, Cve98260Catalog.PROFILE_FILE_NAME).writeText("release=${Cve98260Catalog.firmware.kernelRelease}\n")
        val daemon = File(directory, "ksud").apply { writeBytes(byteArrayOf(4, 5, 6)) }
        return VerifiedPayloads(profile, exploit, daemon, PayloadOrigin.Bundled)
    }

    private fun tempDir(): File = Files.createTempDirectory("cve98260-test").toFile()

    private val bootId = "9f6d4c2a-1234-4abc-9def-0123456789ab"

    private fun baseShell(commands: MutableList<String>, parkedContent: String = ""): (String) -> ShizukuController.ShellResult =
        { command ->
            commands += command
            when {
                command == "id -u" -> ShizukuController.ShellResult(0, "2000")
                command.contains("boot_id") -> ShizukuController.ShellResult(0, bootId)
                command.startsWith("cat ${Cve98260Launch.REMOTE_PARKED}") -> ShizukuController.ShellResult(0, parkedContent)
                else -> ShizukuController.ShellResult(0, "")
            }
        }

    @Test fun successfulBridgeRunStagesOnceAndCleansFiles() = runBlocking {
        val dir = tempDir()
        val staged = mutableMapOf<String, ByteArray>()
        val commands = mutableListOf<String>()
        var env: Array<out String> = emptyArray()
        var uncertain = false
        val process = FakeProcess("[rmgu] bridge module load confirmed (report stage=3 ret=0)\nROOT DONE\n", 0)
        val launch = Cve98260Launch(
            ceilings = RunCeilings(10_000, 10_000, 10_000),
            log = {}, checkStop = {}, onUncertainTermination = { uncertain = true },
            clock = { 0L }, shell = baseShell(commands),
            stageFile = { path, _, input -> staged[path] = input.readBytes() },
            exec = { _, e, _ -> env = e.orEmpty(); process },
        )
        assertEquals(0, launch.run(payloads(dir)))
        assertEquals(setOf(Cve98260Launch.REMOTE_EXPLOIT, Cve98260Launch.REMOTE_PROFILE), staged.keys)
        assertTrue(env.contains("CVE_KSU_MODE=1"))
        assertTrue(env.contains("RMGU_FLAVOR=kernelsu"))
        assertTrue(env.contains("CVE98260_PROFILE=${Cve98260Launch.REMOTE_PROFILE}"))
        assertTrue(env.contains("CVE_PARKED_FILE=${Cve98260Launch.REMOTE_PARKED}"))
        assertFalse(env.any { it.startsWith("CVE_KSU_KO=") || it.startsWith("CVE_KSU_PATCHED=") || it.startsWith("CVE_KSU_SYMS=") })
        assertFalse(process.destroyed)
        assertFalse(process.forced)
        assertFalse(uncertain)
        assertTrue(commands.any { it.startsWith("rm -f ${Cve98260Launch.REMOTE_EXPLOIT}") })
    }

    @Test fun chainOkWithParkedAliveHolderReturnsZeroWithoutKillingOrWritingJavaMarker() = runBlocking {
        val commands = mutableListOf<String>()
        var uncertain = false
        val process = FakeProcess("ROOT DONE\nKSU_CHAIN_OK\n[!] failed-plant zombies held -- parking without reap\n", 1, initiallyAlive = true)
        val launch = Cve98260Launch(
            ceilings = RunCeilings(10_000, 10_000, 10_000),
            log = {}, checkStop = {}, onUncertainTermination = { uncertain = true },
            clock = { 0L }, shell = baseShell(commands),
            stageFile = { _, _, i -> i.readBytes() },
            exec = { _, _, _ -> process },
        )
        assertEquals(0, launch.run(payloads(tempDir())))
        assertTrue(process.isAlive)
        assertFalse(process.destroyed)
        assertFalse(process.forced)
        assertFalse(uncertain)
        assertFalse(commands.any { it.startsWith("printf") })
    }

    @Test fun everySupportedFlavorPassesItsOwnRmguFlavorEnvWithoutKillingHolder() = runBlocking {
        for (flavor in Cve98260Catalog.supportedFlavors) {
            val dir = tempDir()
            var env: Array<out String> = emptyArray()
            val process = FakeProcess("[rmgu] bridge module load confirmed (report stage=3 ret=0)\nROOT DONE\nKSU_CHAIN_OK\n", 0, initiallyAlive = true)
            val launch = Cve98260Launch(
                ceilings = RunCeilings(10_000, 10_000, 10_000),
                log = {}, checkStop = {}, onUncertainTermination = {},
                clock = { 0L }, shell = baseShell(mutableListOf()),
                stageFile = { _, _, i -> i.readBytes() },
                exec = { _, e, _ -> env = e.orEmpty(); process },
            )
            assertEquals(0, launch.run(payloads(dir, flavor)))
            assertTrue(env.contains("RMGU_FLAVOR=${flavor.id}"))
            assertTrue(env.contains("CVE_KSU_MODE=1"))
            assertTrue(process.isAlive)
            assertFalse(process.destroyed)
            assertFalse(process.forced)
            assertTrue(flavor.id in setOf("kernelsu", "kernelsu-next", "resukisu", "kowsu", "sukisu"))
        }
        assertTrue(runCatching { Cve98260Launch.environment(Cve98260Launch.REMOTE_PROFILE, Cve98260Launch.REMOTE_PARKED, "evil") }.isFailure)
        assertTrue(runCatching { Cve98260Launch.environment(Cve98260Launch.REMOTE_PROFILE, Cve98260Launch.REMOTE_PARKED, "kernelsu;id") }.isFailure)
    }

    @Test fun markerInconclusiveAfterConfirmedLoadReturnsZero() = runBlocking {
        val dir = tempDir()
        val lines = mutableListOf<String>()
        val launch = Cve98260Launch(
            ceilings = RunCeilings(10_000, 10_000, 10_000),
            log = { lines += it }, checkStop = {}, onUncertainTermination = {},
            clock = { 0L }, shell = baseShell(mutableListOf()),
            stageFile = { _, _, i -> i.readBytes() },
            exec = { _, _, _ -> FakeProcess("[rmgu] bridge module load confirmed (report stage=3 ret=0)\n", 2) },
        )
        assertEquals(0, launch.run(payloads(dir)))
        assertTrue(lines.any { it.contains("native markers were inconclusive") })
    }

    @Test fun exitTwoWithoutConfirmedLoadIsFailure() = runBlocking {
        val launch = Cve98260Launch(
            ceilings = RunCeilings(10_000, 10_000, 10_000),
            log = {}, checkStop = {}, onUncertainTermination = {},
            clock = { 0L }, shell = baseShell(mutableListOf()),
            stageFile = { _, _, i -> i.readBytes() },
            exec = { _, _, _ -> FakeProcess("[-] profile rejected\n", 2) },
        )
        assertEquals(2, launch.run(payloads(tempDir())))
    }

    @Test fun daemonFailureDfm1ReturnsOne() = runBlocking {
        val launch = Cve98260Launch(
            ceilings = RunCeilings(10_000, 10_000, 10_000),
            log = {}, checkStop = {}, onUncertainTermination = {},
            clock = { 0L }, shell = baseShell(mutableListOf()),
            stageFile = { _, _, i -> i.readBytes() },
            exec = { _, _, _ -> FakeProcess("[rmgu] bridge module load confirmed\n[-] RMGU daemon reported failure (dfm1)\n", 1) },
        )
        assertEquals(1, launch.run(payloads(tempDir())))
    }

    @Test fun stopDuringLiveRunNeverKillsProcessAndWritesParkedMarker() = runBlocking {
        val commands = mutableListOf<String>()
        var checks = 0
        var uncertain = false
        val process = FakeProcess("running\n", 1, initiallyAlive = true)
        val launch = Cve98260Launch(
            ceilings = RunCeilings(60_000, 60_000, 60_000),
            log = {}, checkStop = {
                checks++
                if (checks >= 3) throw CancellationException("stop")
            },
            onUncertainTermination = { uncertain = true },
            clock = { 0L }, shell = baseShell(commands),
            stageFile = { _, _, i -> i.readBytes() },
            exec = { _, _, _ -> process },
        )
        val res = runCatching { launch.run(payloads(tempDir())) }
        assertTrue(res.exceptionOrNull() is CancellationException)
        assertTrue(uncertain)
        assertFalse(process.destroyed)
        assertFalse(process.forced)
        assertTrue(commands.any { it.contains(Cve98260Launch.REMOTE_PARKED) && it.startsWith("printf") })
        assertEquals(1, commands.count { it == "rm -f ${Cve98260Launch.REMOTE_EXPLOIT} ${Cve98260Launch.REMOTE_PROFILE}" })
    }

    @Test fun silenceTimeoutNeverKillsProcessAndWritesParkedMarker() = runBlocking {
        val commands = mutableListOf<String>()
        var uncertain = false
        var now = 0L
        val process = FakeProcess("started\n", 1, initiallyAlive = true)
        val launch = Cve98260Launch(
            ceilings = RunCeilings(1_000, 300, 300),
            log = {}, checkStop = {},
            onUncertainTermination = { uncertain = true },
            clock = {
                now += 250L
                now
            },
            shell = baseShell(commands),
            stageFile = { _, _, i -> i.readBytes() },
            exec = { _, _, _ -> process },
        )
        val res = runCatching { launch.run(payloads(tempDir())) }
        assertTrue(res.exceptionOrNull() is IllegalStateException)
        assertTrue(res.exceptionOrNull()?.message.orEmpty().contains("Do NOT retry in this boot"))
        assertTrue(uncertain)
        assertFalse(process.destroyed)
        assertFalse(process.forced)
        assertTrue(commands.any { it.startsWith("printf") && it.contains(bootId) })
    }

    @Test fun sameBootParkedMarkerRefusesBeforeStaging() = runBlocking {
        val commands = mutableListOf<String>()
        var execCalls = 0
        var stagedCount = 0
        val launch = Cve98260Launch(
            ceilings = RunCeilings(10_000, 10_000, 10_000),
            log = {}, checkStop = {}, onUncertainTermination = {},
            clock = { 0L }, shell = baseShell(commands, parkedContent = bootId),
            stageFile = { _, _, i -> stagedCount++; i.readBytes() },
            exec = { _, _, _ -> execCalls++; FakeProcess("", 0) },
        )
        val res = runCatching { launch.run(payloads(tempDir())) }
        assertTrue(res.exceptionOrNull() is IllegalStateException)
        assertEquals(0, execCalls)
        assertEquals(0, stagedCount)
    }

    @Test fun nonShellUidIsRefusedBeforeStaging() = runBlocking {
        var stagedCount = 0
        val launch = Cve98260Launch(
            ceilings = RunCeilings(10_000, 10_000, 10_000),
            log = {}, checkStop = {}, onUncertainTermination = {},
            clock = { 0L },
            shell = { ShizukuController.ShellResult(0, "0") },
            stageFile = { _, _, i -> stagedCount++; i.readBytes() },
            exec = { _, _, _ -> FakeProcess("", 0) },
        )
        assertTrue(runCatching { launch.run(payloads(tempDir())) }.isFailure)
        assertEquals(0, stagedCount)
    }

    @Test fun binderDeathAfterConfirmedLoadVerifiesBackend() = runBlocking {
        val lines = mutableListOf<String>()
        val launch = Cve98260Launch(
            ceilings = RunCeilings(10_000, 10_000, 10_000),
            log = { lines += it }, checkStop = {}, onUncertainTermination = {},
            clock = { 0L }, shell = baseShell(mutableListOf()),
            stageFile = { _, _, i -> i.readBytes() },
            exec = { _, _, _ -> DyingProcess("[rmgu] bridge module load confirmed (report stage=3 ret=0)\n") },
        )
        assertEquals(0, launch.run(payloads(tempDir())))
        assertTrue(lines.any { it.contains("transport dropped after the bridge load") })
    }
}
