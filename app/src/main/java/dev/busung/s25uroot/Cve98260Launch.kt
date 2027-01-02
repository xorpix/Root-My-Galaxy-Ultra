package dev.busung.s25uroot

import android.os.SystemClock
import java.io.File
import java.io.InputStream
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.currentCoroutineContext
import kotlinx.coroutines.delay
import kotlinx.coroutines.ensureActive

/**
 * Runs RMGU's single static CVE-2026-98260 candidate in Shizuku's shell domain.
 *
 * Unlike Cve99491Launch, a timeout, stop or transport drop here never calls
 * Process.destroy()/destroyForcibly(): a failed timer plant leaves zombies
 * whose reaping can panic the kernel, and killing a parent can hand them to
 * init. On uncertainty we leave the remote processes asleep, write a boot-ID
 * PARKED marker for the native preflight, and hand control to the user with an
 * explicit full-reboot requirement.
 */
internal class Cve98260Launch(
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
            "CVE-2026-98260 requires Shizuku started as shell UID 2000 through wireless debugging"
        }
        Cve98260Catalog.requireExactProfile(payloads.profile)
        check(DfCatalog.isCve98260Payload(payloads.profile)) { "The selected profile is not CVE-2026-98260" }
        check(Cve98260Catalog.supportsFlavor(payloads.profile.flavor)) {
            "A17 candidate does not support ${payloads.profile.flavor.label}"
        }
        val profile = File(payloads.exploit.parentFile, Cve98260Catalog.PROFILE_FILE_NAME)
        require(payloads.exploit.isFile && payloads.exploit.canRead()) { "The bundled A17 exploit is unavailable" }
        require(profile.isFile && profile.canRead()) { "The bundled A17 profile is unavailable" }

        val bootResult = shell("cat /proc/sys/kernel/random/boot_id")
        val bootId = bootResult.output.trim()
        check(bootResult.exitCode == 0 && BOOT_ID_PATTERN.matches(bootId)) {
            "Could not read kernel boot ID before starting CVE-2026-98260"
        }
        val markerCheck = shell("cat $REMOTE_PARKED 2>/dev/null || true")
        check(markerCheck.output.trim() != bootId) {
            "An earlier CVE-2026-98260 attempt in this boot held zombie state. Fully reboot before another attempt."
        }

        val prepared = shell("rm -f $REMOTE_EXPLOIT $REMOTE_PROFILE")
        check(prepared.exitCode == 0) { "Could not prepare the A17 staging directory: ${prepared.output}" }
        stageFile(REMOTE_EXPLOIT, "755", payloads.exploit.inputStream())
        stageFile(REMOTE_PROFILE, "644", profile.inputStream())
        log(
            "[*] CVE-2026-98260 staged through Shizuku for ${Cve98260Catalog.firmware.incremental}; " +
                "${payloads.profile.flavor.label} android13-5.15 candidate",
        )

        val process = exec(
            arrayOf(REMOTE_EXPLOIT),
            environment(REMOTE_PROFILE, REMOTE_PARKED, payloads.profile.flavor.id),
            REMOTE_DIRECTORY,
        )
        var uncertain = false
        var finished = false
        var loadConfirmed = false
        var chainOk = false
        val pending = StringBuilder()
        var lastOutput = clock()

        fun note(line: String) {
            val text = line.trimEnd('\r')
            if (text.isNotEmpty()) log(text)
            if (text.contains("[rmgu] bridge module load confirmed")) loadConfirmed = true
            if (text.trim() == "KSU_CHAIN_OK") chainOk = true
        }

        fun drain(stream: InputStream) {
            val bytes = ByteArray(8192)
            while (stream.available() > 0) {
                val count = stream.read(bytes, 0, minOf(bytes.size, stream.available()))
                if (count <= 0) break
                pending.append(bytes.copyOf(count).toString(Charsets.UTF_8))
                lastOutput = clock()
                var newline = pending.indexOf("\n")
                while (newline >= 0) {
                    note(pending.substring(0, newline))
                    pending.delete(0, newline + 1)
                    newline = pending.indexOf("\n")
                }
                if (pending.length > 8192) {
                    note(pending.toString())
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
                if (chainOk) {
                    finished = true
                    break
                }
                if (!process.isAlive) {
                    drain(process.inputStream)
                    drain(process.errorStream)
                    finished = true
                    break
                }
                val now = clock()
                check(now < deadline) { "CVE-2026-98260 exceeded its total time limit" }
                check(now - lastOutput < ceilings.stallMillis) { "CVE-2026-98260 exceeded its silence limit" }
                delay(200)
            }
            if (pending.isNotEmpty()) note(pending.toString())
            if (chainOk) {
                // Native printed ROOT DONE / KSU_CHAIN_OK and then parks forever when earlier
                // failed plants left held zombies (g_held > 0). That park is intentional zombie
                // protection; waiting for process exit here only spins the UI until the silence
                // deadline. Leave the holder alive and hand off to DfRunner verification.
                log("[*] Native backend chain reported KSU_CHAIN_OK; holder left alive, verifying the backend")
                return 0
            }
            val code = process.exitValue()
            if (loadConfirmed && code == 2) {
                log("[*] Bridge load was confirmed; native markers were inconclusive, verifying the backend")
                return 0
            }
            return code
        } catch (error: Throwable) {
            if (!finished && loadConfirmed && error !is CancellationException && transportDropped(error)) {
                log("[*] Shell transport dropped after the bridge load; verifying the backend anyway")
                return 0
            }
            if (!finished) {
                uncertain = true
                onUncertainTermination()
                // Leave remote processes alive; mark this boot as parked so neither the
                // Java catalog nor the native preflight allows another attempt until reboot.
                runCatching { shell("printf '%s' '$bootId' > $REMOTE_PARKED") }
                if (error is IllegalStateException && error.message?.startsWith("CVE-2026-98260 exceeded") == true) {
                    throw IllegalStateException(
                        "CVE-2026-98260 did not finish in time. Do NOT retry in this boot; fully reboot the phone before trying again.",
                        error,
                    )
                }
            }
            throw error
        } finally {
            runCatching { process.inputStream.close() }
            runCatching { process.errorStream.close() }
            runCatching { process.outputStream.close() }
            if (!uncertain) {
                runCatching { shell("rm -f $REMOTE_EXPLOIT $REMOTE_PROFILE") }
            }
        }
    }

    companion object {
        const val REMOTE_DIRECTORY = "/data/local/tmp"
        const val REMOTE_EXPLOIT = "$REMOTE_DIRECTORY/rmgnext-cve98260"
        const val REMOTE_PROFILE = "$REMOTE_DIRECTORY/rmgnext-cve98260.profile"
        const val REMOTE_PARKED = "$REMOTE_DIRECTORY/.rmgnext-cve98260-parked"
        private val BOOT_ID_PATTERN = Regex("[A-Za-z0-9-]{8,64}")
        private val SUPPORTED_FLAVOR_IDS = setOf(
            "kernelsu", "kernelsu-next", "resukisu", "kowsu", "sukisu",
        )

        fun environment(
            profilePath: String,
            parkedPath: String,
            flavorId: String = KernelSuFlavor.Default.id,
        ): Array<String> {
            require(profilePath == REMOTE_PROFILE)
            require(parkedPath == REMOTE_PARKED)
            require(flavorId in SUPPORTED_FLAVOR_IDS) { "Unsupported A17 flavor id: $flavorId" }
            return arrayOf(
                "CVE98260_PROFILE=$REMOTE_PROFILE",
                "RMGU_FLAVOR=$flavorId",
                "CVE_KSU_MODE=1",
                "CVE_PARKED_FILE=$REMOTE_PARKED",
                "HOME=$REMOTE_DIRECTORY",
                "TMPDIR=$REMOTE_DIRECTORY",
                "PATH=/system/bin:/system/xbin",
            )
        }
    }
}
