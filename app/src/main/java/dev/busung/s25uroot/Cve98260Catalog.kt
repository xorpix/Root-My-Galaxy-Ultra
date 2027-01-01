package dev.busung.s25uroot

import android.content.Context
import android.system.Os
import java.io.File
import java.security.MessageDigest

/**
 * Experimental CVE-2026-98260 candidate for issue #108.
 *
 * Scope is one exact build: SM-A176B / a17x / A176BXXS9DZL2 on its recorded
 * December 2026 kernel and SDK 37. Offsets come only from that build's boot.img
 * and are never shared by uname -r alone (the November DZK5 build reports the
 * same uname -r with different symbol addresses). Only KernelSU via diabl0w's
 * daemon (which embeds an android13-5.15 driver) is offered; the bridge is
 * RMGU's rebuilt android13-5.15 bridge embedded in the exploit. tested=0 until
 * validated on hardware.
 */
internal object Cve98260Catalog {
    const val EXPLOIT_ASSET = "asset://cve98260/exploit"
    const val EXPLOIT_SIZE = 385848L
    const val EXPLOIT_SHA256 = "6282da5e9a3a111fe57f9760416a54d8e62e6e708507590554c52a6c53473cd7"
    const val PROFILE_ASSET = "cve98260/profiles/A176BXXS9DZL2.profile"
    const val PROFILE_SHA256 = "750e1bee90a8087beee3c3e95ed4decfc8c918220c32211f4f74379423e9f14d"
    const val PROFILE_FILE_NAME = "cve98260.profile"

    val firmware = FirmwareRequirement(
        model = "SM-A176B",
        device = "a17x",
        incremental = "A176BXXS9DZL2",
        kernelRelease = "5.15.197-android13-3-34492332",
        sdk = 37,
        abi = "arm64-v8a",
        pageSize = 4096,
    )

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

    fun targetProfile(): TargetProfile = TargetProfile(
        profileId = "cve-98260-a17-dzl2-kernelsu",
        displayName = "${firmware.model} / ${firmware.incremental} / CVE-2026-98260 / KernelSU (experimental)",
        models = setOf(firmware.model),
        kernelVersions = setOf(firmware.kernelRelease),
        routePolicy = route,
        exploit = exploitArtifact,
        kernelSu = RemoteArtifact(
            DfCatalog.DF_KSUD_ASSET,
            DfCatalog.DF_KSUD_SIZE,
            sha256 = DfCatalog.DF_KSUD_SHA256,
        ),
        flavor = KernelSuFlavor.Default,
        kernelSuVersion = null,
        sourceId = DfCatalog.SOURCE,
        sourceLabel = "A17 experimental CVE-2026-98260 candidate (tested=0)",
        firmware = firmware,
    )

    fun matches(snapshot: DeviceSnapshot): Boolean =
        snapshot.machine == "aarch64" && firmware.matches(snapshot)

    /** Pure-JVM integrity check that a profile is our exact APK-owned candidate. */
    fun requireExactProfile(profile: TargetProfile) {
        val expected = targetProfile()
        require(
            profile.profileId == expected.profileId &&
                profile.models == expected.models &&
                profile.kernelVersions == expected.kernelVersions &&
                profile.firmware == expected.firmware &&
                profile.flavor == KernelSuFlavor.Default &&
                profile.exploit == expected.exploit &&
                profile.kernelSu == expected.kernelSu &&
                profile.routePolicy == expected.routePolicy &&
                profile.sourceId == DfCatalog.SOURCE &&
                DfCatalog.isCve98260Payload(profile),
        ) { "The selected profile is not the exact bundled A17 CVE-2026-98260 candidate" }
    }

    fun stage(context: Context, profile: TargetProfile, onProgress: (String) -> Unit): File {
        requireExactProfile(profile)
        val snapshot = DeviceSnapshot.current()
        require(matches(snapshot)) {
            "This A17 candidate is pinned to SM-A176B / A176BXXS9DZL2; this device does not match."
        }
        val directory = requireNotNull(context.createDeviceProtectedStorageContext().filesDir.parentFile)
        check(directory.isDirectory || directory.mkdirs())
        val exploit = stageAsset(
            context = context,
            asset = "cve98260/exploit",
            target = File(directory, "cve98260"),
            expectedSize = EXPLOIT_SIZE,
            expectedSha256 = EXPLOIT_SHA256,
            mode = 0b111101101,
        )
        require(exploit.canExecute()) { "Staged CVE-2026-98260 exploit is not executable" }
        stageAsset(
            context = context,
            asset = PROFILE_ASSET,
            target = File(directory, PROFILE_FILE_NAME),
            expectedSize = null,
            expectedSha256 = PROFILE_SHA256,
            mode = 0b110100100,
        )
        onProgress("Verified CVE-2026-98260: exploit and exact A176BXXS9DZL2 profile (unverified on hardware)")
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
        val temporary = File.createTempFile("stage-98260-", ".tmp", target.parentFile)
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
                            "Bundled CVE-2026-98260 asset exceeds its declared size"
                        }
                        digest.update(buffer, 0, count)
                        output.write(buffer, 0, count)
                    }
                    output.fd.sync()
                }
            }
            require((expectedSize == null || size == expectedSize) && digest.digest().toHex() == expectedSha256) {
                "Bundled CVE-2026-98260 asset checksum or size mismatch: $asset"
            }
            Os.chmod(temporary.absolutePath, mode)
            Os.rename(temporary.absolutePath, target.absolutePath)
            return target
        } finally {
            temporary.delete()
        }
    }
}
