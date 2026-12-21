package dev.busung.s25uroot

import java.io.ByteArrayInputStream
import java.io.ByteArrayOutputStream
import java.io.File
import java.io.InputStream
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.runBlocking
import org.junit.Assert.*
import org.junit.Test

class Cve99491LaunchTest {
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
        override fun isAlive() = alive
    }

    private fun payloads(directory: File): VerifiedPayloads {
        val snapshot = DeviceSnapshot(
            manufacturer = "samsung", model = "SM-S948B", device = "m3q",
            kernelRelease = "6.12.69-android16-6-p79489ee-abogkiS948BXXU7ZZLC-4k",
            kernelVersionInfo = "#1 SMP PREEMPT", machine = "aarch64",
            buildId = "S948BXXU7ZZLC", fingerprint = "samsung/m3q",
            androidRelease = "17", sdk = 37, abi = "arm64-v8a", pageSize = 4096,
            incremental = "S948BXXU7ZZLC",
        )
        val catalog = File("src/main/assets/df/catalog.json").readBytes()
        val profile = requireNotNull(DfCatalog.forDevice(catalog, snapshot).resolveFor(snapshot))
        val exploit = File(directory, "cve99491").apply { writeBytes(byteArrayOf(1, 2, 3)) }
        File(directory, Cve99491Catalog.PROFILE_FILE_NAME).writeText("release=${snapshot.kernelRelease}\n")
        val daemon = File(directory, "ksud").apply { writeBytes(byteArrayOf(4, 5, 6)) }
        return VerifiedPayloads(profile, exploit, daemon, PayloadOrigin.Bundled)
    }

    private fun shell(command: String): ShizukuController.ShellResult = when (command) {
        "id -u" -> ShizukuController.ShellResult(0, "2000")
        else -> ShizukuController.ShellResult(0, "")
    }

    @Test fun successfulLaunchStagesOnceAndCleansRemoteFiles() = runBlocking {
        val directory = kotlin.io.path.createTempDirectory("cve-launch-success").toFile()
        val staged = mutableMapOf<String, ByteArray>()
        val commands = mutableListOf<String>()
        var environment: Array<out String> = emptyArray()
        var uncertain = false
        val process = FakeProcess("[rmgu] ok\n", 0)
        val launch = Cve99491Launch(
            ceilings = RunCeilings(1_000, 1_000, 1_000),
            log = {},
            checkStop = {},
            onUncertainTermination = { uncertain = true },
            clock = { 0L },
            shell = { command -> commands += command; shell(command) },
            stageFile = { path, _, input -> staged[path] = input.readBytes() },
            exec = { _, env, _ -> environment = env.orEmpty(); process },
        )
        assertEquals(0, launch.run(payloads(directory)))
        assertEquals(2, staged.size)
        assertTrue(staged.containsKey(Cve99491Launch.REMOTE_EXPLOIT))
        assertTrue(staged.containsKey(Cve99491Launch.REMOTE_PROFILE))
        assertTrue(environment.contains("RMGU_FLAVOR=kernelsu"))
        assertTrue(commands.any { it.startsWith("rm -f ${Cve99491Launch.REMOTE_EXPLOIT}") })
        assertFalse(uncertain)
        assertFalse(process.destroyed)
    }

    @Test fun nativeExitCodeIsReturnedWithoutClaimingSuccess() = runBlocking {
        val directory = kotlin.io.path.createTempDirectory("cve-launch-exit").toFile()
        val launch = Cve99491Launch(
            ceilings = RunCeilings(1_000, 1_000, 1_000),
            log = {}, checkStop = {}, onUncertainTermination = {},
            clock = { 0L },
            shell = ::shell,
            stageFile = { _, _, input -> input.readBytes() },
            exec = { _, _, _ -> FakeProcess("ROOT FAIL\n", 2) },
        )
        assertEquals(2, launch.run(payloads(directory)))
    }

    @Test fun stoppedLiveProcessIsUncertainAndItsFilesArePreserved() = runBlocking {
        val directory = kotlin.io.path.createTempDirectory("cve-launch-stop").toFile()
        val commands = mutableListOf<String>()
        var checks = 0
        var uncertain = false
        val process = FakeProcess("", 1, initiallyAlive = true)
        val launch = Cve99491Launch(
            ceilings = RunCeilings(1_000, 1_000, 1_000),
            log = {},
            checkStop = {
                checks++
                if (checks == 2) throw CancellationException("stop")
            },
            onUncertainTermination = { uncertain = true },
            clock = { 0L },
            shell = { command -> commands += command; shell(command) },
            stageFile = { _, _, input -> input.readBytes() },
            exec = { _, _, _ -> process },
        )
        val stopped = runCatching { launch.run(payloads(directory)) }
        assertTrue(stopped.exceptionOrNull() is CancellationException)
        assertTrue(uncertain)
        assertTrue(process.destroyed)
        assertFalse(commands.any { it.startsWith("rm -f ${Cve99491Launch.REMOTE_EXPLOIT}") })
    }

    @Test fun markerTimeoutAfterConfirmedLoadIsSuccess() = runBlocking {
        val directory = kotlin.io.path.createTempDirectory("cve-launch-marker").toFile()
        val lines = mutableListOf<String>()
        val process = FakeProcess(
            "[capcheck] module load rc=0\n[rmgu] no bridge markers after the short check; app verification continues\n",
            code = 2,
        )
        val launch = Cve99491Launch(
            ceilings = RunCeilings(1_000, 1_000, 1_000),
            log = { lines += it },
            checkStop = {},
            onUncertainTermination = {},
            clock = { 0L },
            shell = ::shell,
            stageFile = { _, _, input -> input.readBytes() },
            exec = { _, _, _ -> process },
        )
        assertEquals(0, launch.run(payloads(directory)))
        assertTrue(lines.any { it.contains("native markers were inconclusive") })
        assertFalse(lines.any { it.contains("ROOT FAIL") })
    }

    @Test fun markerTimeoutBeforeTheLoadStaysAFailure() = runBlocking {
        val directory = kotlin.io.path.createTempDirectory("cve-launch-marker-fail").toFile()
        val process = FakeProcess("[rmgu] no bridge markers after the short check; app verification continues\n", code = 2)
        val launch = Cve99491Launch(
            ceilings = RunCeilings(1_000, 1_000, 1_000),
            log = {},
            checkStop = {},
            onUncertainTermination = {},
            clock = { 0L },
            shell = ::shell,
            stageFile = { _, _, input -> input.readBytes() },
            exec = { _, _, _ -> process },
        )
        assertEquals(2, launch.run(payloads(directory)))
    }

    @Test fun daemonFailureAfterTheLoadStaysAFailure() = runBlocking {
        val directory = kotlin.io.path.createTempDirectory("cve-launch-dfm1").toFile()
        val process = FakeProcess(
            "[capcheck] module load rc=0\n[-] the selected RMGU daemon reported failure (dfm1)\n",
            code = 1,
        )
        val launch = Cve99491Launch(
            ceilings = RunCeilings(1_000, 1_000, 1_000),
            log = {},
            checkStop = {},
            onUncertainTermination = {},
            clock = { 0L },
            shell = ::shell,
            stageFile = { _, _, input -> input.readBytes() },
            exec = { _, _, _ -> process },
        )
        assertEquals(1, launch.run(payloads(directory)))
    }

    @Test fun binderDeathAfterAnyBackendLoadIsSuccess() = runBlocking {
        val directory = kotlin.io.path.createTempDirectory("cve-launch-binder").toFile()
        val commands = mutableListOf<String>()
        var uncertain = false
        val lines = mutableListOf<String>()
        val process = DyingProcess("[capcheck] module load rc=0\n")
        val launch = Cve99491Launch(
            ceilings = RunCeilings(1_000, 1_000, 1_000),
            log = { lines += it },
            checkStop = {},
            onUncertainTermination = { uncertain = true },
            clock = { 0L },
            shell = { command -> commands += command; shell(command) },
            stageFile = { _, _, input -> input.readBytes() },
            exec = { _, _, _ -> process },
        )
        assertEquals(0, launch.run(payloads(directory)))
        assertFalse(uncertain)
        assertFalse(process.destroyed)
        assertTrue(lines.any { it.contains("verifying the backend anyway") })
        assertTrue(commands.any { it.startsWith("rm -f ${Cve99491Launch.REMOTE_EXPLOIT}") })
    }

    @Test fun binderDeathBeforeTheLoadStaysAFailure() = runBlocking {
        val directory = kotlin.io.path.createTempDirectory("cve-launch-early-death").toFile()
        var uncertain = false
        val process = DyingProcess("[ch] try 0 cand 0\n")
        val launch = Cve99491Launch(
            ceilings = RunCeilings(1_000, 1_000, 1_000),
            log = {},
            checkStop = {},
            onUncertainTermination = { uncertain = true },
            clock = { 0L },
            shell = ::shell,
            stageFile = { _, _, input -> input.readBytes() },
            exec = { _, _, _ -> process },
        )
        val failed = runCatching { launch.run(payloads(directory)) }
        assertTrue(failed.exceptionOrNull() is DeadObjectException)
        assertTrue(uncertain)
        assertTrue(process.destroyed)
    }
}

/** Same simple name as the binder exception, which the unit tests do not have on the classpath. */
private class DeadObjectException : RuntimeException()

private class DyingProcess(output: String) : Process() {
    private val stdout = ByteArrayInputStream(output.toByteArray())
    private val stderr = ByteArrayInputStream(ByteArray(0))
    private val stdin = ByteArrayOutputStream()
    var destroyed = false

    override fun getOutputStream() = stdin
    override fun getInputStream() = stdout
    override fun getErrorStream() = stderr
    override fun waitFor() = 0
    override fun exitValue() = 0
    override fun destroy() {
        destroyed = true
    }
    override fun isAlive(): Boolean {
        if (stdout.available() > 0) return true
        throw DeadObjectException()
    }
}
