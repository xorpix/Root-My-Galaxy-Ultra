package dev.busung.s25uroot

import android.content.Context
import android.system.Os
import java.io.File
import java.security.MessageDigest

/** CVE-2026-99491 profiles imported from 1Root-S26 v1.2.
 *
 * An exact uname uses that profile, whatever firmware incremental the
 * device reports (SM-S948U1 reports S948U1UES7BZL5 on the USQS7BZL5 kernel).
 * Any other S26 Ultra uname with the same GKI prebuilt id shares that
 * prebuilt's offsets. Staging rewrites only the `release=` line so the
 * native check still sees the running kernel. A different prebuilt is
 * refused rather than given these offsets. The Linux 6.6 S26 FE profile
 * (S741BXXS4AZL2) is exact-release-only and never shares offsets by uname
 * prebuilt pattern.
 */
internal object Cve99491Catalog {
    const val EXPLOIT_ASSET = "asset://cve99491/exploit"
    const val EXPLOIT_SIZE = 559504L
    const val EXPLOIT_SHA256 = "0345eee7a50e1d69042a1ef1ad72d90c1da3d64133ed6cb300a063e08bff262c"
    const val PROFILE_FILE_NAME = "cve99491.profile"

    val route = ExploitRoutePolicy(
        attempts = 1,
        attemptTimeoutSec = 900,
        p0OffsetCache = false,
        prefersShellTransport = true,
    )
    val exploitArtifact = RemoteArtifact(
        url = EXPLOIT_ASSET,
        size = EXPLOIT_SIZE,
        sha256 = EXPLOIT_SHA256,
    )

    data class RuntimeProfile(
        val build: String,
        val release: String,
        val sha256: String,
    ) {
        val asset: String get() = "cve99491/profiles/$build.profile"
    }

    private val profiles = listOf(
        RuntimeProfile(
            build = "S9480ZCU6BZL1",
            release = "6.12.69-android16-6-pbf4a183-abogkiS9480ZCU6BZL1-4k",
            sha256 = "241288432ca6531bef97114dce0a5f479b87bd413f34cc33ae1bb9dff3ee3cf4",
        ),
        RuntimeProfile(
            build = "S9480ZHS6BZL3",
            release = "6.12.69-android16-6-p89c1a0b-abogkiS9480ZHS6BZL3-4k",
            sha256 = "1140d884485e1d01b8cf346fdf8e2b9c3e4a3291f9235e1b85f83e3d53cbd6c3",
        ),
        RuntimeProfile(
            build = "S948BXXS7BZL3",
            release = "6.12.69-android16-6-p84ec37b-abogkiS948BXXS7BZL3-4k",
            sha256 = "a485cc6ffecc74e22827f9fd5fd819f67254422d745bbc8e979354c86ff00a73",
        ),
        RuntimeProfile(
            build = "S948BXXU7ZZLC",
            release = "6.12.69-android16-6-p79489ee-abogkiS948BXXU7ZZLC-4k",
            sha256 = "f1bb2a07a5af7e03739b1c2ea5f722bf9520816f916d1bdce2f132bfc64e60f0",
        ),
        RuntimeProfile(
            build = "S948USQS7BZL5",
            release = "6.12.69-android16-6-p84ec37b-abogkiS948USQS7BZL5-4k",
            sha256 = "fee22e78445ef0503e611ba69d9922cf1f58d97b4467df8f5122fbaf165953e6",
        ),
        RuntimeProfile(
            build = "S948USQU7ZZLC",
            release = "6.12.69-android16-6-p79489ee-abogkiS948USQU7ZZLC-4k",
            sha256 = "df628e361b707c4f86936bcb1df57e16f4ac67f367268f798d87b7c2cd2f37f0",
        ),
        // Exynos upstream candidates. S947BXXU7ZZLC offsets are also
        // validated on SM-S942N; the canonical S947 build remains untested.
        RuntimeProfile(
            build = "S942BXXS7BZL3",
            release = "6.12.69-android16-6-pc8e829d-abogkiS942BXXS7BZL3-4k",
            sha256 = "32b7d80bb8423cd75576ae0ffb75b39be7ff1d27dc58b146c9ff2446e0a5e986",
        ),
        RuntimeProfile(
            build = "S947BXXU7ZZLC",
            release = "6.12.69-android16-6-pef2bbf9-abogkiS947BXXU7ZZLC-4k",
            sha256 = "339fd75c62cb010ccbdd4d484581de8611720a4c01a6619e50eb23848784d340",
        ),
        // S26 FE SM-S741B (issue #113): exact build only, KernelSU-only bridge pair.
        // Unverified on RMGU (tested=0).
        RuntimeProfile(
            build = "S741BXXS4AZL2",
            release = "6.6.127-android15-8-abogkiS741BXXS4AZL2-4k",
            sha256 = "48f3d81d63465302112bb8ea13fbc8eb075d8e081092744c2c2b28fc73a5b6d8",
        ),
    )

    /** `6.12.69-android16-<n>-p<hex>-abogkiвЂ¦-4k`, capturing the GKI prebuilt id. */
    private val releaseShape = Regex("^6\\.12\\.69-android16-\\d+-p([0-9a-f]{7,16})-abogki\\S+-4k$")

    fun forKernel(release: String): RuntimeProfile? {
        profiles.singleOrNull { it.release == release }?.let { return it }
        val prebuilt = gkiPrebuilt(release) ?: return null
        return profiles.firstOrNull { gkiPrebuilt(it.release) == prebuilt }
    }

    fun profileFor(profile: TargetProfile): RuntimeProfile? {
        val firmware = profile.firmware ?: return null
        val runtime = forKernel(firmware.kernelRelease) ?: return null
        if (profile.routePolicy != route || profile.exploit != exploitArtifact) return null
        // The uname release is authoritative for these offsets. A device that
        // shares the canonical kernel image can report a different firmware
        // incremental: SM-S948U1 / S948U1UES7BZL5 runs the
        // abogkiS948USQS7BZL5 kernel (issue #97). Require only a non-blank
        // incremental plus the same GKI prebuilt here; DfCatalog.requireCurrent
        // binds the exact observed device identity before staging.
        val prebuilt = gkiPrebuilt(firmware.kernelRelease)
        return runtime.takeIf {
            firmware.incremental.isNotBlank() &&
                (firmware.kernelRelease == runtime.release ||
                    (prebuilt != null && prebuilt == gkiPrebuilt(runtime.release)))
        }
    }

    /**
     * Copy a canonical profile for a sibling uname on the same GKI prebuilt.
     * Every line except `release=` stays byte-for-byte, including offsets.
     */
    fun profileTextForDevice(canonicalText: String, canonicalRelease: String, deviceRelease: String): String {
        require(deviceRelease.length in 1..255) { "Kernel release does not fit the CVE profile" }
        require(deviceRelease.none { it == '\n' || it == '\r' || it == '=' || it.isWhitespace() }) {
            "Kernel release is not a single uname token"
        }
        val canonicalPrebuilt = gkiPrebuilt(canonicalRelease)
        val devicePrebuilt = gkiPrebuilt(deviceRelease)
        require(canonicalPrebuilt != null && canonicalPrebuilt == devicePrebuilt) {
            "Refusing to reuse CVE offsets on a different GKI prebuilt"
        }
        var replaced = 0
        val updated = canonicalText.split('\n').map { line ->
            val normalized = line.removeSuffix("\r")
            if (normalized == "release=$canonicalRelease") {
                replaced += 1
                "release=$deviceRelease"
            } else {
                line
            }
        }
        require(replaced == 1) { "CVE profile must contain exactly one release line" }
        return updated.joinToString("\n")
    }

    private fun gkiPrebuilt(release: String): String? = releaseShape.matchEntire(release)?.groupValues?.get(1)

    /** Stage both immutable inputs beside DfCatalog's selected daemon. */
    fun stage(context: Context, profile: TargetProfile, onProgress: (String) -> Unit): File {
        val runtime = requireNotNull(profileFor(profile)) {
            "The selected CVE-2026-99491 profile does not match this kernel"
        }
        val liveRelease = requireNotNull(profile.firmware?.kernelRelease)
        val directory = requireNotNull(context.createDeviceProtectedStorageContext().filesDir.parentFile)
        check(directory.isDirectory || directory.mkdirs())
        val exploit = stageAsset(
            context = context,
            asset = "cve99491/exploit",
            target = File(directory, "cve99491"),
            expectedSize = EXPLOIT_SIZE,
            expectedSha256 = EXPLOIT_SHA256,
            mode = 0b111101101,
        )
        require(exploit.canExecute()) { "Staged CVE-2026-99491 exploit is not executable" }
        stageAsset(
            context = context,
            asset = runtime.asset,
            target = File(directory, PROFILE_FILE_NAME),
            expectedSize = null,
            expectedSha256 = runtime.sha256,
            mode = 0b110100100,
            afterVerified = if (liveRelease == runtime.release) null else { temporary ->
                temporary.writeText(profileTextForDevice(temporary.readText(), runtime.release, liveRelease))
            },
        )
        onProgress(
            if (liveRelease == runtime.release) "Verified CVE-2026-99491: exploit and ${runtime.build} profile"
            else "Verified CVE-2026-99491: exploit and ${runtime.build} offsets for $liveRelease",
        )
        return exploit
    }

    private fun stageAsset(
        context: Context,
        asset: String,
        target: File,
        expectedSize: Long?,
        expectedSha256: String,
        mode: Int,
        afterVerified: ((File) -> Unit)? = null,
    ): File {
        val temporary = File.createTempFile("stage-99491-", ".tmp", target.parentFile)
        try {
            val digest = MessageDigest.getInstance("SHA-256")
            var size = 0L
            context.assets.open(asset).use { source ->
                temporary.outputStream().use { output ->
                    val buffer = ByteArray(65536)
                    while (true) {
                        val count = source.read(buffer)
                        if (count < 0) break
                        size += count
                        if (expectedSize != null) require(size <= expectedSize) {
                            "Bundled CVE-2026-99491 asset exceeds its declared size"
                        }
                        digest.update(buffer, 0, count)
                        output.write(buffer, 0, count)
                    }
                    output.fd.sync()
                }
            }
            require((expectedSize == null || size == expectedSize) && digest.digest().toHex() == expectedSha256) {
                "Bundled CVE-2026-99491 asset checksum or size mismatch: $asset"
            }
            afterVerified?.invoke(temporary)
            if (afterVerified != null) {
                java.io.FileOutputStream(temporary, true).use { it.fd.sync() }
            }
            Os.chmod(temporary.absolutePath, mode)
            Os.rename(temporary.absolutePath, target.absolutePath)
            return target
        } finally {
            temporary.delete()
        }
    }
}
