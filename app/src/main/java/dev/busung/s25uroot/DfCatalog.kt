package dev.busung.s25uroot

import android.content.Context
import android.system.Os
import java.io.File
import java.security.MessageDigest
import org.json.JSONArray

internal data class DfStageOptions(val disableModules: Boolean, val wipeModules: Boolean, val protectImages: Boolean)

/** Closed DirtyFrag payloads, with profiles bound to eligible S26 family devices at runtime. */
internal object DfCatalog {
    const val SOURCE = "bundled-df"
    val route = ExploitRoutePolicy(attempts = 1, p0OffsetCache = false, prefersShellTransport = false)

    /**
     * diabl0w's KernelSU fork build, shipped as an asset and hash-pinned like
     * every other daemon this app stages. Size and hash must match
     * catalog.json and the file under assets/df/.
     */
    const val DF_KSUD_ASSET = "asset://df/ksud"
    const val DF_KSUD_SIZE = 6028336L
    const val DF_KSUD_SHA256 = "13c8ffddbd52b4c8f75a84773d5c534186b49883b575fffb3830bfd651ef4e6f"

    /**
     * The DirtyFrag native library ships inside this APK (built from the
     * vendored sources, see the dirtyfrag/ directory), not as an asset, so
     * the catalog marks it rather than pinning it. Presence and readability
     * are checked at runtime; the build itself is the integrity guarantee.
     */
    const val DF_NATIVE_URL = "native://libexp.so"
    const val DF_LIB_NAME = "libexp.so"

    /**
     * Pre-load wipe request, read by the kernel module before late-load.
     *
     * DirtyFrag has no pre-daemon root (no helper socket, su only exists
     * after the daemon is up), so the app cannot wipe itself: staging writes
     * this flag next to the staged daemon while the wipe setting is on, and
     * the module — already root in kernel context — clears module state
     * before running late-load, then removes the flag. Skipped while a
     * backend is already live (reboot first). Same manual-off semantics as
     * the M3Q toggle: while the setting is on, every run arms it again.
     */
    const val WIPE_FLAG_NAME = "df-wipe-requested"

    /**
     * Opt-out of pre-load image protection, read by the kernel module.
     *
     * Protection defaults on with no grant needed (the module sets the flags
     * itself in kernel context), so opting out is the state that must be
     * recorded: staging removes this flag when the setting is on and writes
     * it when off. Same manual semantics as the wipe flag.
     */
    const val NO_RO_FLAG_NAME = "df-noro"

    /**
     * Pre-load module-disable request, read by the kernel module.
     *
     * Mirrors the M3Q toggle (an empty `disable` file per module dir, which
     * is what managers themselves honor) but enforced pre-load in kernel
     * context, so it needs no grant. Same arming as the wipe flag.
     */
    const val DISABLE_FLAG_NAME = "df-disable-modules"

    /**
     * One profile per firmware and backend, each staging that backend's own daemon into
     * the native handoff, so manager pairing stays honest per flavour.
     * on purpose: pointing other flavours at one binary would be the
     * flavour mix-up the profile model exists to prevent. The vendored diabl0w
     * ksud is currently unused: the proven-good fallback if a flavour's own
     * daemon ever fails against a new kernel.
     */
    fun parse(bytes: ByteArray): List<TargetProfile> {
        val manifest = SupportManifest.parse(bytes)
        val expectedIds = DfPort.firmwares.keys.flatMap { firmwareId ->
            KernelSuFlavor.entries.map { "df-$firmwareId-${it.id}" }
        }.toSet()
        require(
            manifest.ignored.isEmpty() && manifest.targets.size == expectedIds.size &&
                manifest.targets.map { it.profileId }.toSet() == expectedIds,
        ) { "The DirtyFrag bundle must contain every registered firmware/backend exactly once" }
        return manifest.targets.map { profile ->
            val firmware = requireNotNull(DfPort.firmwares.entries.singleOrNull { it.value == profile.firmware }) {
                "Unrecognized bundled DirtyFrag firmware"
            }
            require(profile.profileId == "df-${firmware.key}-${profile.flavor.id}")
            require(profile.models == setOf(firmware.value.model))
            require(profile.kernelVersions == setOf(firmware.value.kernelRelease))
            require(profile.kernelSu.url == "asset://azhl/${profile.flavor.id}/ksud")
            require(profile.exploit.url == DF_NATIVE_URL)
            require(profile.kernelSu.sha256 != null && profile.kernelSu.size > 0)
            require(profile.kernelSuVersion == azhlReleaseVersion(profile.flavor))
            require(profile.routePolicy == route && !profile.requiresFreshP0Session)
            profile.copy(sourceId = SOURCE, sourceLabel = "${firmware.key.uppercase()} bundled payloads")
        }
    }

    /** The original in-process DirtyFrag route. */
    fun isDirtyFragPayload(profile: TargetProfile): Boolean =
        profile.exploit.url == DF_NATIVE_URL

    /** The exact-profile shell-domain CVE route, sharing RMGU's backend bridge. */
    fun isCve99491Payload(profile: TargetProfile): Boolean =
        profile.exploit.url == Cve99491Catalog.EXPLOIT_ASSET

    /** Whether this profile uses the bundled DFRoot bridge and staged daemon. */
    fun isDfPayload(profile: TargetProfile): Boolean =
        isDirtyFragPayload(profile) || isCve99491Payload(profile)

    /**
     * Exact S26 FE build from issue #113. DirtyFrag is patched on its December patch
     * level, and the other four daemons only embed Android 16 / 6.12 drivers. This
     * identity gets only the KernelSU CVE-2026-99491 candidate using df/ksud's
     * android15-6.6 driver and the 6.6 DFRoot bridge. Offsets are never shared with
     * sibling S26 FE builds. RMGU device validation is still pending (tested=0).
     */
    val s26FeFirmware = FirmwareRequirement(
        model = "SM-S741B",
        device = "r14s",
        incremental = "S741BXXS4AZL2",
        kernelRelease = "6.6.127-android15-8-abogkiS741BXXS4AZL2-4k",
        sdk = 37,
        abi = "arm64-v8a",
        pageSize = 4096L,
    )

    /** Regional builds share verified payload bytes, while recording their own exact identity. */
    fun forDevice(bytes: ByteArray, snapshot: DeviceSnapshot): List<TargetProfile> {
        val bundled = parse(bytes)
        if (s26FeFirmware.matches(snapshot)) {
            val template = bundled.single {
                it.firmware == DfPort.firmwares.getValue("bzig") && it.flavor == KernelSuFlavor.Default
            }
            return listOf(template.copy(
                profileId = "cve-s26fe-s741bxxs4azl2-kernelsu",
                displayName = "SM-S741B / S741BXXS4AZL2 / CVE-2026-99491 / KernelSU (experimental)",
                models = setOf(s26FeFirmware.model),
                kernelVersions = setOf(s26FeFirmware.kernelRelease),
                routePolicy = Cve99491Catalog.route,
                exploit = Cve99491Catalog.exploitArtifact,
                kernelSu = RemoteArtifact(DF_KSUD_ASSET, DF_KSUD_SIZE, sha256 = DF_KSUD_SHA256),
                kernelSuVersion = null,
                firmware = s26FeFirmware,
                sourceLabel = "S26 FE experimental CVE-2026-99491 (tested=0)",
            ))
        }
        val firmware = DfPort.firmwareFor(snapshot) ?: return bundled
        if (firmware == DfPort.fold7Firmware) {
            // Only the diabl0w daemon already has an Android 15 / 6.6 driver.
            // Do not offer the other backends' Android 16-only builds here.
            val template = bundled.single {
                it.firmware == DfPort.firmwares.getValue("bzig") && it.flavor == KernelSuFlavor.Default
            }
            val identity = JSONArray(listOf(firmware.model, firmware.device, firmware.incremental,
                firmware.kernelRelease, firmware.sdk, firmware.abi, firmware.pageSize)).toString()
            val identityHash = MessageDigest.getInstance("SHA-256")
                .digest(identity.toByteArray(Charsets.UTF_8)).toHex()
            return listOf(template.copy(
                profileId = "df-fold7-$identityHash-kernelsu",
                displayName = "${firmware.model} / ${firmware.incremental} / DirtyFrag / KernelSU (experimental)",
                models = setOf(firmware.model),
                kernelVersions = setOf(firmware.kernelRelease),
                kernelSu = RemoteArtifact(DF_KSUD_ASSET, DF_KSUD_SIZE, sha256 = DF_KSUD_SHA256),
                kernelSuVersion = null,
                firmware = firmware,
                sourceLabel = "Fold7 experimental DirtyFrag",
            ))
        }
        val expanded = if (bundled.any { it.firmware == firmware }) {
            bundled
        } else {
            val identity = JSONArray(listOf(firmware.model, firmware.device, firmware.incremental,
                firmware.kernelRelease, firmware.sdk, firmware.abi, firmware.pageSize)).toString()
            val identityHash = MessageDigest.getInstance("SHA-256")
                .digest(identity.toByteArray(Charsets.UTF_8)).toHex()
            val templates = bundled.filter { it.firmware == DfPort.firmwares.getValue("bzig") }
            bundled + templates.map { profile ->
                profile.copy(
                    profileId = "df-s26-$identityHash-${profile.flavor.id}",
                    displayName = "${firmware.model} / ${firmware.incremental} / DirtyFrag / ${profile.flavor.label}",
                    models = setOf(firmware.model),
                    kernelVersions = setOf(firmware.kernelRelease),
                    firmware = firmware,
                    sourceLabel = "S26 family bundled payloads",
                )
            }
        }
        return expanded.flatMap { profile ->
            val firmware = profile.firmware ?: return@flatMap listOf(profile)
            val runtime = Cve99491Catalog.forKernel(firmware.kernelRelease) ?: return@flatMap listOf(profile)
            val shown = firmware.incremental.ifBlank { runtime.build }
            val cve = profile.copy(
                profileId = profile.profileId.replaceFirst(Regex("^df-"), "cve-"),
                displayName = profile.displayName.replace(Regex("(?i)dirtyfrag"), "CVE-2026-99491 ($shown)"),
                routePolicy = Cve99491Catalog.route,
                exploit = Cve99491Catalog.exploitArtifact,
            )
            // DirtyFrag's page-cache patch fails on both tested prebuilts
            // (December One UI 9.0 and One UI 9.5 Beta 3). CVE is the default.
            // DirtyFrag stays selectable. A kernel with no CVE profile is unchanged.
            listOf(cve, profile)
        }
    }

    fun load(context: Context, snapshot: DeviceSnapshot = DeviceSnapshot.current()): List<TargetProfile> =
        context.assets.open("df/catalog.json").use { forDevice(it.readBytes(), snapshot) }

    /** Recheck current firmware and the entire APK-owned profile before writing the staged daemon. */
    fun requireCurrent(bytes: ByteArray, snapshot: DeviceSnapshot, profile: TargetProfile): TargetProfile =
        requireNotNull(forDevice(bytes, snapshot).singleOrNull { it == profile && it.matches(snapshot) }) {
            "The selected payload is not the current bundled profile for this device. Select a bundled backend."
        }

    fun stage(context: Context, profile: TargetProfile,
        options: DfStageOptions = DfStageOptions(AppPreferences.disableKsuModules(context),
            AppPreferences.wipeModuleState(context), AppPreferences.partitionReadOnlyMode(context)),
        onProgress: (String) -> Unit): VerifiedPayloads {
        val snapshot = DeviceSnapshot.current()
        context.assets.open("df/catalog.json").use {
            requireCurrent(it.readBytes(), snapshot, profile)
        }
        // Claim before touching the shared native handoff. A UI/boot race must not replace the
        // daemon or its flags underneath a different process's exploit.
        val method = if (isCve99491Payload(profile)) "CVE-2026-99491" else "DirtyFrag"
        DfBootAttempt.claim(context, method)
        onProgress("$method target ${snapshot.model} / ${snapshot.incremental}; kernel ${snapshot.kernelRelease}")
        val dest = File(context.createDeviceProtectedStorageContext().getFilesDir().getParentFile(), "ksud")
        val directory = requireNotNull(dest.parentFile)
        check(directory.isDirectory || directory.mkdirs())
        val daemonArtifact = profile.kernelSu
        val target = dest
        val temporary = File.createTempFile("stage-", ".tmp", directory)
        try {
            val digest = MessageDigest.getInstance("SHA-256")
            var size = 0L
            context.assets.open(daemonArtifact.url.removePrefix("asset://")).use { source ->
                temporary.outputStream().use { output ->
                    val buffer = ByteArray(65536)
                    while (true) {
                        val count = source.read(buffer)
                        if (count < 0) break
                        size += count
                        require(size <= daemonArtifact.size) { "Bundled payload exceeds its declared size" }
                        digest.update(buffer, 0, count)
                        output.write(buffer, 0, count)
                    }
                    output.fd.sync()
                }
            }
            require(size == daemonArtifact.size && digest.digest().toHex() == daemonArtifact.sha256) {
                "Bundled payload checksum or size mismatch"
            }
            Os.chmod(temporary.absolutePath, 0b111101101)
            Os.rename(temporary.absolutePath, target.absolutePath)
            require(target.canExecute()) { "Staged backend is not executable" }
            onProgress("Verified $method: ksud")
        } finally {
            temporary.delete()
        }
        val library = if (isCve99491Payload(profile)) {
            Cve99491Catalog.stage(context, profile, onProgress)
        } else {
            File(context.applicationInfo.nativeLibraryDir, DF_LIB_NAME).also {
                require(it.isFile && it.canRead()) { "DirtyFrag native library missing from this build" }
            }
        }
        if (options.wipeModules) {
            File(target.parentFile, WIPE_FLAG_NAME).writeText("1\n")
            onProgress("$method wipe armed before loading (turn the reset switch off again after)")
        } else {
            File(target.parentFile, WIPE_FLAG_NAME).delete()
        }
        if (options.protectImages) {
            File(target.parentFile, NO_RO_FLAG_NAME).delete()
            onProgress("Image protection armed pre-load (no grant needed)")
        } else if (!File(target.parentFile, NO_RO_FLAG_NAME).isFile) {
            File(target.parentFile, NO_RO_FLAG_NAME).writeText("1\n")
        }
        if (options.disableModules) {
            File(target.parentFile, DISABLE_FLAG_NAME).writeText("1\n")
            onProgress("Module disable armed before loading")
        } else {
            File(target.parentFile, DISABLE_FLAG_NAME).delete()
        }
        return VerifiedPayloads(profile, library, target, PayloadOrigin.Bundled)
    }
}
