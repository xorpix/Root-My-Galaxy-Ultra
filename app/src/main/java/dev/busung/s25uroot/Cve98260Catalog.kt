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
 * same uname -r with different symbol addresses). All five RMGU backend flavors
 * (KernelSU, KernelSU-Next, BakaSU, KowSU, SukiSU Nova) are offered, each with its
 * own RMGU android13-5.15 ksud (embedding its exact android13-5.15 driver), its own
 * rebuilt DFRoot bridge embedded in the exploit, and a pinned UAPI 7 manager that
 * matches that driver's UAPI and signer. tested=0 until validated on hardware.
 */
internal object Cve98260Catalog {
    const val EXPLOIT_ASSET = "asset://cve98260/exploit"
    const val EXPLOIT_SIZE = 444536L
    const val EXPLOIT_SHA256 = "01e3610d862a9663e93595d7fd258828eade518fa0ede17c00a0c59b4a2b981b"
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

    /** Exact official manager build paired with one A17 driver (UAPI and signer both verified). */
    data class ManagerPin(
        val versionCode: Long,
        val versionName: String,
        val apkPackage: String,
        val apkName: String,
        val apkSha256: String,
        /** Direct download: verified nightly.link ZIP for CI builds, direct APK for Nova. */
        val downloadUrl: String,
        /** Official upstream build or release page, used as a human fallback. */
        val officialBuildUrl: String,
        val archiveZip: Boolean,
    ) {
        init {
            require(versionCode > 0L && versionName.isNotBlank() && apkPackage.isNotBlank())
            require(apkName.endsWith(".apk") && isSha256(apkSha256))
            require(downloadUrl.startsWith("https://") && officialBuildUrl.startsWith("https://"))
        }
    }

    /** One A17 backend flavor: bundled android13-5.15 daemon, embedded driver and matching manager. */
    data class BackendSpec(
        val flavor: KernelSuFlavor,
        /** Path under app/src/main/assets (without asset:// prefix). */
        val ksudAssetPath: String,
        val ksudSize: Long,
        val ksudSha256: String,
        val driverVersion: Int,
        val uapi: Int,
        val manager: ManagerPin,
    ) {
        init {
            require(ksudAssetPath.startsWith("cve98260/ksud/"))
            require(ksudSize > 0L && isSha256(ksudSha256))
            require(driverVersion > 0 && uapi == 7)
        }

        val kernelSuVersion: String get() = azhlReleaseVersion(flavor)
        val ksudUrl: String get() = "asset://$ksudAssetPath"
        val ksudRemote: RemoteArtifact
            get() = RemoteArtifact(url = ksudUrl, size = ksudSize, sha256 = ksudSha256)
    }

    val backends: List<BackendSpec> = listOf(
        BackendSpec(
            flavor = KernelSuFlavor.KernelSu,
            ksudAssetPath = "cve98260/ksud/kernelsu",
            ksudSize = 5566792L,
            ksudSha256 = "f586eb1e9025d9a0773a997748059e6f0cba7ae0c2a24752262e09ae6f1f0cd9",
            driverVersion = 32778,
            uapi = 7,
            manager = ManagerPin(
                versionCode = 32778,
                versionName = "v3.3.2-11-g28e7f5ed",
                apkPackage = "me.weishu.kernelsu",
                apkName = "KernelSU_v3.3.2-11-g28e7f5ed_32778-release.apk",
                apkSha256 = "869d9e24aee84ba46a1f2d3822b722400d34f15cbf27a0c753d36c64dfd77a9e",
                downloadUrl = "https://nightly.link/tiann/KernelSU/actions/runs/51957293983/manager.zip",
                officialBuildUrl = "https://github.com/tiann/KernelSU/actions/runs/51957293983",
                archiveZip = true,
            ),
        ),
        BackendSpec(
            flavor = KernelSuFlavor.KernelSuNext,
            ksudAssetPath = "cve98260/ksud/kernelsu-next",
            ksudSize = 4399600L,
            ksudSha256 = "0c9c13dee76183e3370b6bc944f5001303a9cbe908c9bea9aaefe66e21db96a5",
            driverVersion = 33769,
            uapi = 7,
            manager = ManagerPin(
                versionCode = 33769,
                versionName = "v3.4.2-414-g020e3080",
                apkPackage = "com.rifsxd.ksunext",
                apkName = "KernelSU_Next_v3.4.2-414-g020e3080_33769-release.apk",
                apkSha256 = "d3bb96339f0be9f4528862c90c3e057eac4744d070fbb0795808e20598513688",
                downloadUrl = "https://nightly.link/KernelSU-Next/KernelSU-Next/actions/runs/51958879144/manager.zip",
                officialBuildUrl = "https://github.com/KernelSU-Next/KernelSU-Next/actions/runs/51958879144",
                archiveZip = true,
            ),
        ),
        BackendSpec(
            flavor = KernelSuFlavor.ReSukiSU,
            ksudAssetPath = "cve98260/ksud/resukisu",
            ksudSize = 4609104L,
            ksudSha256 = "f3d89b582004ab04c3b6dbadbfc9d9f8b2578004e9370d64c88cf1b628057b65",
            driverVersion = 35353,
            uapi = 7,
            manager = ManagerPin(
                versionCode = 35353,
                versionName = "v1.0.0",
                apkPackage = "com.resukisu.resukisu",
                apkName = "BakaSU_v1.0.0_35353-arm64-v8a-release.apk",
                apkSha256 = "8ce12e8b723688d621de829dce4236a96caa9381f4e3d615ee94799da4cd7be7",
                downloadUrl = "https://nightly.link/Baka-SU/BakaSU/actions/runs/51916724429/Manager-release.zip",
                officialBuildUrl = "https://github.com/Baka-SU/BakaSU/actions/runs/51916724429",
                archiveZip = true,
            ),
        ),
        BackendSpec(
            flavor = KernelSuFlavor.KowSu,
            ksudAssetPath = "cve98260/ksud/kowsu",
            ksudSize = 5584472L,
            ksudSha256 = "2d7741a4d7905798ad704570354000395f5165f0eb76802351dd451bfa62a99f",
            driverVersion = 32805,
            uapi = 7,
            manager = ManagerPin(
                versionCode = 32803,
                versionName = "v3.3.2-36-gdf4de3f2",
                apkPackage = "com.kowx712.supermanager",
                apkName = "KowSU_v3.3.2-36-gdf4de3f2_32803-release.apk",
                apkSha256 = "4b48f6bf0e0aa42d75ebde8bc28aaaa858da766bdb0058f09419fab7d83d0a66",
                downloadUrl = "https://nightly.link/KOWX712/KernelSU/actions/runs/50653182071/manager.zip",
                officialBuildUrl = "https://github.com/KOWX712/KernelSU/actions/runs/50653182071",
                archiveZip = true,
            ),
        ),
        BackendSpec(
            flavor = KernelSuFlavor.SukiSu,
            ksudAssetPath = "cve98260/ksud/sukisu",
            ksudSize = 6681920L,
            ksudSha256 = "ad568d7e9e7a4750ecef9e5fdb02e82873d7e09dabefc4a326a75067d69158aa",
            driverVersion = 35204,
            uapi = 7,
            manager = ManagerPin(
                versionCode = 35219,
                versionName = "v3.0.1",
                apkPackage = "com.sukisu.nova",
                apkName = "SukiSU_Nova_v3.0.1_35219-arm64-v8a-release.apk",
                apkSha256 = "26f5188c76f80dad0a34cd70dd1d5f5cfafa3b3e7da34bf137ad10e3ef26bd86",
                downloadUrl = "https://git.nya.shirkneko.top:20003/shirkneko/SukiSU/releases/download/manager-ci/SukiSU_Nova_v3.0.1_35219-arm64-v8a-release.apk",
                officialBuildUrl = "https://git.nya.shirkneko.top:20003/shirkneko/SukiSU/releases/tag/manager-ci",
                archiveZip = false,
            ),
        ),
    )

    val supportedFlavors: List<KernelSuFlavor> get() = backends.map { it.flavor }

    fun supportsFlavor(flavor: KernelSuFlavor): Boolean = backends.any { it.flavor == flavor }

    fun specFor(flavor: KernelSuFlavor): BackendSpec =
        backends.firstOrNull { it.flavor == flavor }
            ?: throw IllegalArgumentException("Unsupported A17 backend flavor: ${flavor.id}")

    /** Non-null only on the exact A17 identity, for manager download offer overrides. */
    fun specForCurrentDevice(flavor: KernelSuFlavor): BackendSpec? =
        if (matches(DeviceSnapshot.current())) backends.firstOrNull { it.flavor == flavor } else null

    fun targetProfile(flavor: KernelSuFlavor = KernelSuFlavor.Default): TargetProfile {
        val spec = specFor(flavor)
        return TargetProfile(
            profileId = "cve-98260-a17-dzl2-${flavor.id}",
            displayName = "${firmware.model} / ${firmware.incremental} / CVE-2026-98260 / ${flavor.label} (experimental)",
            models = setOf(firmware.model),
            kernelVersions = setOf(firmware.kernelRelease),
            routePolicy = route,
            exploit = exploitArtifact,
            kernelSu = spec.ksudRemote,
            flavor = flavor,
            kernelSuVersion = spec.kernelSuVersion,
            sourceId = DfCatalog.SOURCE,
            sourceLabel = "A17 experimental CVE-2026-98260 ${flavor.label} candidate (tested=0)",
            firmware = firmware,
        )
    }

    fun targetProfiles(): List<TargetProfile> = backends.map { targetProfile(it.flavor) }

    fun matches(snapshot: DeviceSnapshot): Boolean =
        snapshot.machine == "aarch64" && firmware.matches(snapshot)

    /** Pure-JVM integrity check that a profile is one of our exact APK-owned A17 candidates. */
    fun requireExactProfile(profile: TargetProfile) {
        val expected = runCatching { targetProfile(profile.flavor) }.getOrNull()
            ?: throw IllegalArgumentException("Unsupported A17 flavor: ${profile.flavor.id}")
        require(profile == expected && DfCatalog.isCve98260Payload(profile)) {
            "The selected profile is not an exact bundled A17 CVE-2026-98260 candidate"
        }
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
        onProgress(
            "Verified CVE-2026-98260: exploit and exact A176BXXS9DZL2 profile for ${profile.flavor.label} " +
                "(android13-5.15, UAPI ${specFor(profile.flavor).uapi}, unverified on hardware)",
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
