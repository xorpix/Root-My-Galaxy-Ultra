package dev.busung.s25uroot

import android.content.Context
import dev.busung.s25uroot.dirtyfrag.DfExploitRunner
import dev.busung.s25uroot.dirtyfrag.DfReporter
import java.io.File
import java.util.concurrent.TimeUnit
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.TimeoutCancellationException
import kotlinx.coroutines.currentCoroutineContext
import kotlinx.coroutines.delay
import kotlinx.coroutines.ensureActive
import kotlinx.coroutines.withContext
import kotlinx.coroutines.withTimeout

/**
 * DirtyFrag exploit runner (diabl0w/DFRoot family, eligible S26 Ultra kernels).
 *
 * Phase 1 only: run the exploit and prove the daemon reported success. This
 * runner never holds root, never touches Shizuku, and never executes anything
 * as root: privilege lands in the escalated shellcode's processes, never in
 * this one. Proof is the `/dev/dfm0` marker the shellcode creates, and
 * stating it is a plain stat any UID can make - which is also why app-seccomp
 * cannot kill it the way it kills a `--ksu-info` query from an app child.
 *
 * Two fail-closed marker directions: a marker already present before the run
 * means something (possibly another app's DirtyFrag run) already rooted this
 * boot, and a missing marker after a zero return means the proof never
 * landed. Both refuse rather than guess. With su attempted (boot runs), a
 * persisted grant verifies the resident daemon through plain commands no
 * seccomp filter kills; without one the run fails naming the grant.
 * Attended runs attempt su silently and never park on a dialog: denied
 * without a grant (recorded as an unverified trigger), verified with one
 * (which publishes the offline cache boot needs). Unattended boot runs fail
 * fast naming the grant instead of hanging where nobody can answer.
 */
/** Whether a DirtyFrag run proved its backend, or is recorded without proof. */
internal sealed interface DfOutcome {
    data class Verified(val report: String) : DfOutcome
    data object GrantMissing : DfOutcome
}

private class GrantMissingException(message: String) : Exception(message)

/** Alternate launch transport for the same DFRoot bridge and verification contract. */
internal fun interface DfLaunch {
    suspend fun run(payloads: VerifiedPayloads): Int
}

internal class DfRunner(
    private val context: Context,
    private val log: (String) -> Unit,
    private val stage: (RunStage) -> Unit,
    private val checkStop: () -> Unit,
    private val adaptiveWait: Boolean = false,
    private val methodName: String = "DirtyFrag",
    private val runTimeoutMillis: Long = DF_RUN_TIMEOUT_MS,
    private val launch: DfLaunch? = null,
) {
    companion object {
        /** Patch loop plus sleeps plus the marker poll, with headroom. */
        const val DF_RUN_TIMEOUT_MS = 5 * 60 * 1000L
        private const val SUCCESS_MARKER = "/dev/dfm0"
        private const val RO_PRELOAD_MARKER = "/dev/dfro"
        private const val SU_TIMEOUT_MS = 30_000L
    }

    /** Whether the module's pre-load image protection landed this run. */
    var roPreloadProtected = false
        private set

    suspend fun execute(payloads: VerifiedPayloads, expectRoPreload: Boolean = false): DfOutcome {
        currentCoroutineContext().ensureActive()
        checkStop()
        val flavor = payloads.profile.flavor
        val library = payloads.exploit
        check(library.isFile && library.canRead()) {
            "$methodName native payload missing from this build. Reinstall the app."
        }
        check(!File(SUCCESS_MARKER).exists()) {
            "A DFRoot success marker from earlier this boot is still present. Fully reboot before another attempt."
        }
        // Never reboot from inside the native flow: this app owns reboot timing
        // and reboots only after the result is persisted. The module chain has
        // no soft-reboot parameter, so nothing native can trigger one either.
        stage(RunStage.Exploit)
        log("[*] $methodName single exploit launch; backend ${flavor.label}")
        val reporter = object : DfReporter {
            override fun report(text: String) { log(text.trim()) }
            override fun rootReady(timeoutMillis: Long): Boolean =
                adaptiveWait && RootReadyProbe.check(timeoutMillis) { File(SUCCESS_MARKER).exists() }
        }
        val rc = try {
            withTimeout(runTimeoutMillis) {
                launch?.run(payloads) ?: withContext(Dispatchers.IO) {
                    DfExploitRunner.runPrestaged(context, reporter, payloads.profile.flavor.id)
                }
            }
        } catch (timeout: TimeoutCancellationException) {
            error("$methodName timed out after ${runTimeoutMillis / 60000L} minutes. Fully reboot before another attempt.")
        }
        check(rc == 0 || (launch == null && rc == 2)) { dirtyFragFailure(rc) }
        stage(RunStage.Verify)
        // Pre-load image protection lands in kernel context before late-load,
        // so it is already done (or skipped by opt-out) when native returns.
        // Bounded silent poll: the marker appears within seconds when enforced.
        roPreloadProtected = false
        if (expectRoPreload) {
            for (i in 0 until 20) {
                currentCoroutineContext().ensureActive()
                if (File(RO_PRELOAD_MARKER).exists()) break
                delay(500L)
            }
            if (File(RO_PRELOAD_MARKER).exists()) {
                roPreloadProtected = true
                log("[+] Image partitions protected before loading")
            }
        }
        if (rc == 0 && File(SUCCESS_MARKER).exists()) {
            log("[+] $methodName daemon reported success (dfm0)")
            return DfOutcome.Verified("$methodName root verified (dfm0)")
        }
        // Grant-free fallback: the KO may have started ksud (Termux su works,
        // managers report Working) without touching dfm0 in time. The native
        // sysfs/modules reading needs no su grant and is seccomp-safe.
        if (runCatching { NativeProbe.isKernelSuActive() }.getOrDefault(false)) {
            log("[+] $methodName daemon active via native probe (no su grant needed)")
            return DfOutcome.Verified("$methodName root verified (native probe: kernelsu active)")
        }
        // Silent su attempt (never a dialog): with a persisted grant this
        // verifies and the run publishes the offline cache boot needs;
        // without one it denies quietly and the caller records the trigger.
        log("[*] No marker file; verifying through su (needs a previous grant)")
        return verifyGrant(payloads)
    }

    /** su verification that reports a missing grant instead of failing it. */
    fun verifyGrant(payloads: VerifiedPayloads): DfOutcome {
        return try {
            DfOutcome.Verified(doVerifyGrant(payloads))
        } catch (missing: GrantMissingException) {
            DfOutcome.GrantMissing
        }
    }

    private data class SuResult(val code: Int, val output: String)

    private fun su(command: String): SuResult {
        val process = try {
            ProcessBuilder("su", "-c", command).redirectErrorStream(true).start()
        } catch (error: Exception) {
            return SuResult(127, "")
        }
        if (!process.waitFor(SU_TIMEOUT_MS, TimeUnit.MILLISECONDS)) {
            process.destroyForcibly()
            return SuResult(124, "")
        }
        val output = runCatching { process.inputStream.bufferedReader().readText() }.getOrDefault("")
        return SuResult(process.exitValue(), output)
    }

    private fun doVerifyGrant(payloads: VerifiedPayloads): String {
        val id = su("id")
        if (id.code != 0 || !id.output.contains("uid=0")) {
            throw GrantMissingException("This app has no su grant yet")
        }
        val staged = payloads.kernelSu.absolutePath
        val version = su("${shellQuote(staged)} --version")
        val reported = version.output.lineSequence().map { it.trim() }.firstOrNull { it.isNotEmpty() }
        if (version.code != 0 || reported == null) {
            throw GrantMissingException("Root is up but the backend did not report a version")
        }
        log("[+] Root verified through su; backend reports $reported")
        return "$methodName root verified through su (pre-authorized grant)"
    }

    private fun dirtyFragFailure(rc: Int): String = when (rc) {
        1 -> "$methodName ksud failed to start (dfm1). Fully reboot before another attempt."
        2 -> "$methodName trigger timed out without daemon markers. Fully reboot before another attempt."
        3 -> if (methodName == "DirtyFrag") {
            "DirtyFrag page-cache patching failed. Fully reboot before another attempt."
        } else {
            "$methodName native exploit failed. Fully reboot before another attempt."
        }
        else -> "$methodName finished with result $rc. Fully reboot before another attempt."
    }
}
