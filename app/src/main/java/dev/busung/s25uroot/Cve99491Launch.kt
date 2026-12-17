package dev.busung.s25uroot

import android.os.SystemClock
import java.io.File
import java.io.InputStream
import kotlinx.coroutines.NonCancellable
import kotlinx.coroutines.currentCoroutineContext
import kotlinx.coroutines.delay
import kotlinx.coroutines.ensureActive
import kotlinx.coroutines.withContext

/** Executes the exact-profile CVE payload in Shizuku's shell domain. */
internal class Cve99491Launch(
    private val ceilings: RunCeilings,
    private val log: (String) -> Unit,
    private val checkStop: () -> Unit,
    private val onUncertainTermination: () -> Unit,
    private val clock: () -> Long = SystemClock::elapsedRealtime,
    private val shell: (String) -> ShizukuController.ShellResult = ShizukuController::shell,
    private val stageFile: (String, String, InputStream) -> Unit = ShizukuController::writeFile,
    private val exec: (Array<String>, Array<String>?, String?) -> Process = { command, environment, directory ->
        ShizukuController.exec(command, environment, directory)
    },
) : DfLaunch {
    override suspend fun run(payloads: VerifiedPayloads): Int {
        val startedAt = clock()
        val deadline = startedAt + ceilings.totalMillis
        checkStop()
        val identity = shell("id -u")
        check(identity.exitCode == 0 && identity.output.trim() == "2000") {
            "CVE-2026-99491 requires Shizuku started as shell UID 2000 through wireless debugging"
        }
        val profile = File(payloads.exploit.parentFile, Cve99491Catalog.PROFILE_FILE_NAME)
        require(payloads.exploit.isFile && payloads.exploit.canRead()) { "The bundled CVE exploit is unavailable" }
        require(profile.isFile && profile.canRead()) { "The bundled CVE runtime profile is unavailable" }
        check(DfCatalog.isCve99491Payload(payloads.profile)) { "The selected profile is not CVE-2026-99491" }

        val prepared = shell(
            "mkdir -p $REMOTE_DIRECTORY && rm -f $REMOTE_EXPLOIT $REMOTE_PROFILE $REMOTE_HOLD_MARKS",
        )
        check(prepared.exitCode == 0) { "Could not prepare the CVE staging directory: ${prepared.output}" }
        stageFile(REMOTE_EXPLOIT, "755", payloads.exploit.inputStream())
        stageFile(REMOTE_PROFILE, "644", profile.inputStream())
        log("[*] CVE-2026-99491 staged through Shizuku; backend ${payloads.profile.flavor.label}")

        val process = exec(
            arrayOf(REMOTE_EXPLOIT),
            environment(REMOTE_PROFILE, payloads.profile.flavor.id),
            REMOTE_DIRECTORY,
        )
        var uncertain = false
        val pending = StringBuilder()
        var lastOutput = clock()

        fun drain(stream: InputStream) {
            val bytes = ByteArray(8192)
            while (stream.available() > 0) {
                val count = stream.read(bytes, 0, minOf(bytes.size, stream.available()))
                if (count <= 0) break
                pending.append(bytes.copyOf(count).toString(Charsets.UTF_8))
                lastOutput = clock()
                var newline = pending.indexOf("\n")
                while (newline >= 0) {
                    log(pending.substring(0, newline).trimEnd('\r'))
                    pending.delete(0, newline + 1)
                    newline = pending.indexOf("\n")
                }
                if (pending.length > 8192) {
                    log(pending.toString())
                    pending.setLength(0)
                }
                if (clock() >= deadline) break
            }
        }

        try {
            while (true) {
                currentCoroutineContext().ensureActive()
                checkStop()
                drain(process.inputStream)
                drain(process.errorStream)
                if (!process.isAlive) {
                    drain(process.inputStream)
                    drain(process.errorStream)
                    break
                }
                val now = clock()
                check(now < deadline) { "CVE-2026-99491 timed out. Fully reboot before another attempt." }
                check(now - lastOutput < ceilings.stallMillis) {
                    "CVE-2026-99491 exceeded the silence limit. Fully reboot before another attempt."
                }
                delay(200)
            }
            if (pending.isNotEmpty()) log(pending.toString())
            return process.exitValue()
        } finally {
            if (runCatching { process.isAlive }.getOrDefault(true)) {
                uncertain = true
                onUncertainTermination()
                withContext(NonCancellable) {
                    runCatching { process.destroy() }
                    repeat(10) {
                        if (runCatching { process.isAlive }.getOrDefault(false)) delay(100)
                    }
                    if (runCatching { process.isAlive }.getOrDefault(true)) {
                        runCatching { process.destroyForcibly() }
                    }
                }
            }
            runCatching { process.inputStream.close() }
            runCatching { process.errorStream.close() }
            runCatching { process.outputStream.close() }
            if (!uncertain) {
                runCatching {
                    shell("rm -f $REMOTE_EXPLOIT $REMOTE_PROFILE $REMOTE_HOLD_MARKS")
                }
            }
        }
    }

    companion object {
        const val REMOTE_DIRECTORY = "/data/local/tmp"
        const val REMOTE_EXPLOIT = "$REMOTE_DIRECTORY/rmgnext-cve99491-exploit"
        const val REMOTE_PROFILE = "$REMOTE_DIRECTORY/rmgnext-cve99491.profile"
        const val REMOTE_HOLD_MARKS = "$REMOTE_DIRECTORY/rmgnext-cve99491-hold.marks"

        fun environment(profilePath: String, flavorId: String): Array<String> {
            require(profilePath == REMOTE_PROFILE)
            require(KernelSuFlavor.fromId(flavorId) != null)
            return arrayOf(
                "CVE99491_PROFILE=$profilePath",
                "RMGU_FLAVOR=$flavorId",
                "HOME=$REMOTE_DIRECTORY",
                "TMPDIR=$REMOTE_DIRECTORY",
                "PATH=/system/bin:/system/xbin",
            )
        }
    }
}
