package dev.busung.s25uroot

import android.content.Context
import android.system.Os
import java.io.File
import java.security.MessageDigest

/** Exact-kernel CVE-2026-99491 profiles imported from 1Root-S26 v1.2. */
internal object Cve99491Catalog {
    const val EXPLOIT_ASSET = "asset://cve99491/exploit"
    const val EXPLOIT_SIZE = 540176L
    const val EXPLOIT_SHA256 = "ffe444f58a0aa6f26d4f26ac5ec197b35b53c5d68eab6a415886eb793ff11342"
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
    )

    fun forKernel(release: String): RuntimeProfile? = profiles.singleOrNull { it.release == release }

    fun profileFor(profile: TargetProfile): RuntimeProfile? {
        val runtime = forKernel(profile.firmware?.kernelRelease ?: return null) ?: return null
        return runtime.takeIf {
            profile.firmware.incremental == runtime.build &&
                profile.routePolicy == route && profile.exploit == exploitArtifact
        }
    }

    /** Stage both immutable inputs beside DfCatalog's selected daemon. */
    fun stage(context: Context, profile: TargetProfile, onProgress: (String) -> Unit): File {
        val runtime = requireNotNull(profileFor(profile)) {
            "The selected CVE-2026-99491 profile is not an exact bundled match for this kernel"
        }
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
        )
        onProgress("Verified CVE-2026-99491: exploit and ${runtime.build} profile")
        return exploit
    }

    private fun stageAsset(
        context: Context,
        asset: String,
        target: File,
        expectedSize: Long?,
        expectedSha256: String,
        mode: Int,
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
            Os.chmod(temporary.absolutePath, mode)
            Os.rename(temporary.absolutePath, target.absolutePath)
            return target
        } finally {
            temporary.delete()
        }
    }
}
