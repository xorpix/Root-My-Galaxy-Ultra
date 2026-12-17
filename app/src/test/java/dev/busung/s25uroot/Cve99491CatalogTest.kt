package dev.busung.s25uroot

import java.io.File
import org.junit.Assert.*
import org.junit.Test

class Cve99491CatalogTest {
    private fun catalog() = File("src/main/assets/df/catalog.json").readBytes()

    private val releases = mapOf(
        "S948BXXS7BZL3" to "6.12.69-android16-6-p84ec37b-abogkiS948BXXS7BZL3-4k",
        "S948BXXU7ZZLC" to "6.12.69-android16-6-p79489ee-abogkiS948BXXU7ZZLC-4k",
        "S948USQS7BZL5" to "6.12.69-android16-6-p84ec37b-abogkiS948USQS7BZL5-4k",
        "S948USQU7ZZLC" to "6.12.69-android16-6-p79489ee-abogkiS948USQU7ZZLC-4k",
    )
    private val device = DeviceSnapshot(
        manufacturer = "samsung", model = "SM-S948B", device = "m3q",
        kernelRelease = "6.12.69-android16-6-test-regional-build-4k",
        kernelVersionInfo = "#1 SMP PREEMPT", machine = "aarch64",
        buildId = "test-display", fingerprint = "samsung/m3q",
        androidRelease = "17", sdk = 37, abi = "arm64-v8a", pageSize = 4096,
        incremental = "test-regional-firmware",
    )

    @Test fun betaDefaultsToCveAndStableKeepsDirtyFragWithBothAsExplicitAlternatives() {
        releases.forEach { (build, release) ->
            val snapshot = device.copy(
                model = if (build.startsWith("S948B")) "SM-S948B" else "SM-S948U",
                incremental = build,
                kernelRelease = release,
            )
            val targets = DfCatalog.forDevice(catalog(), snapshot)
            assertEquals(DfCatalog.parse(catalog()).size + KernelSuFlavor.entries.size * 2, targets.size)
            KernelSuFlavor.entries.forEach { flavor ->
                val cve = targets.single { it.matches(snapshot) && it.flavor == flavor && DfCatalog.isCve99491Payload(it) }
                val dirty = targets.single { it.matches(snapshot) && it.flavor == flavor && DfCatalog.isDirtyFragPayload(it) }
                val selected = requireNotNull(targets.resolveFor(snapshot, flavor))
                val beta = build.endsWith("ZZLC")
                assertEquals(if (beta) cve else dirty, selected)
                assertNotEquals(cve.profileId, dirty.profileId)
                assertTrue(cve.profileId.startsWith("cve-s26-"))

                assertTrue(DfCatalog.isDfPayload(cve))
                assertEquals(Cve99491Catalog.route, cve.routePolicy)
                assertEquals(Cve99491Catalog.exploitArtifact, cve.exploit)
                assertEquals(build, Cve99491Catalog.profileFor(cve)?.build)
                assertTrue(cve.displayName.contains(build))
                assertFalse(cve.displayName.contains("dirtyfrag", ignoreCase = true))
                assertFalse(cve.displayName.contains("DirtyFrag"))
                assertTrue(cve.routePolicy.prefersShellTransport)
                assertEquals(900, cve.routePolicy.attemptTimeoutSec)
                assertNull(backendRunRefusal(cve, snapshot, flavor, null, false))
                assertEquals(cve, DfCatalog.requireCurrent(catalog(), snapshot, cve))

                assertEquals(dirty.kernelSu, cve.kernelSu)
                assertEquals(dirty, targets.single {
                    DfCatalog.isDirtyFragPayload(it) && it.flavor == flavor && it.matches(snapshot) &&
                        it.kernelSu.sha256 == dirty.kernelSu.sha256
                })
                assertEquals(DfCatalog.route, dirty.routePolicy)
                assertEquals(DfCatalog.DF_NATIVE_URL, dirty.exploit.url)
                assertFalse(dirty.routePolicy.prefersShellTransport)
                assertNull(backendRunRefusal(dirty, snapshot, flavor, null, false))
                assertEquals(dirty, DfCatalog.requireCurrent(catalog(), snapshot, dirty))
            }
        }
    }

    @Test fun unprofiledAndNearMatchKernelsKeepTheExistingDirtyFragRoute() {
        val snapshots = listOf(
            device,
            device.copy(kernelRelease = releases.getValue("S948BXXU7ZZLC") + "-other"),
            device.copy(kernelRelease = releases.getValue("S948BXXU7ZZLC").replace("p79489ee", "p0000000")),
        )
        snapshots.forEach { snapshot ->
            val profile = requireNotNull(DfCatalog.forDevice(catalog(), snapshot).resolveFor(snapshot))
            assertTrue(DfCatalog.isDirtyFragPayload(profile))
            assertFalse(DfCatalog.isCve99491Payload(profile))
            assertEquals(DfCatalog.route, profile.routePolicy)
            assertEquals(DfCatalog.DF_NATIVE_URL, profile.exploit.url)
            assertFalse(profile.routePolicy.prefersShellTransport)
        }
    }

    @Test fun substitutedCveArtifactsRoutesAndFirmwareAreRefused() {
        val snapshot = device.copy(
            incremental = "S948BXXU7ZZLC",
            kernelRelease = releases.getValue("S948BXXU7ZZLC"),
        )
        val profile = requireNotNull(DfCatalog.forDevice(catalog(), snapshot).resolveFor(snapshot))
        val replacements = listOf(
            profile.copy(exploit = profile.exploit.copy(sha256 = "a".repeat(64))),
            profile.copy(exploit = profile.exploit.copy(size = profile.exploit.size - 1)),
            profile.copy(routePolicy = DfCatalog.route),
            profile.copy(exploit = RemoteArtifact(DfCatalog.DF_NATIVE_URL, 0, verifySize = false)),
            profile.copy(firmware = profile.firmware?.copy(incremental = "other")),
        )
        replacements.forEach { replacement ->
            assertNull(Cve99491Catalog.profileFor(replacement))
            assertTrue(runCatching {
                DfCatalog.requireCurrent(catalog(), snapshot, replacement)
            }.isFailure)
        }
        assertTrue(runCatching {
            DfCatalog.requireCurrent(catalog(), device, profile)
        }.isFailure)
    }

    @Test fun cachedCveNeedsShellAndCannotEnterBeforeUnlockEarlyRoot() {
        val snapshot = device.copy(
            incremental = "S948USQU7ZZLC",
            model = "SM-S948U",
            kernelRelease = releases.getValue("S948USQU7ZZLC"),
        )
        val profile = requireNotNull(DfCatalog.forDevice(catalog(), snapshot).resolveFor(snapshot))
        val cached = CachedPayload(
            id = "fixture", profileId = profile.profileId, displayName = profile.displayName,
            models = profile.models.toList(), kernelVersions = profile.kernelVersions.toList(),
            requiresFreshP0Session = false, routePolicy = profile.routePolicy,
            exploit = profile.exploit, kernelSu = profile.kernelSu, flavor = profile.flavor,
            kernelSuVersion = profile.kernelSuVersion, sourceId = profile.sourceId,
            sourceLabel = profile.sourceLabel, firmware = profile.firmware,
            helperSha256 = Cve99491Catalog.EXPLOIT_SHA256,
            helperSize = Cve99491Catalog.EXPLOIT_SIZE,
        )
        assertTrue(bootPayloadNeedsShell(preferAttempted = false, attempted = null, cached = cached))
        assertTrue(bootPayloadNeedsShell(preferAttempted = true, attempted = cached, cached = null))
        assertNull(cacheRejectionReason(cached, Cve99491Catalog.EXPLOIT_SHA256,
            Cve99491Catalog.EXPLOIT_SIZE, snapshot, profile.profileId))
        assertNotNull(cacheRejectionReason(cached, "a".repeat(64), 1, snapshot, profile.profileId))

        val config = EarlyRootConfig(
            enabled = true, rootOnBoot = true, flavor = profile.flavor.id,
            model = snapshot.model, device = snapshot.device, incremental = snapshot.incremental,
            kernel = snapshot.kernelRelease, daemonHash = requireNotNull(profile.kernelSu.sha256),
            settleSeconds = 0, disableModules = false, wipeModules = false, protectImages = false,
        )
        assertFalse(config.matches(snapshot, profile))
        assertNull(config.afterVerifiedRun(snapshot, profile))

        val dirtySnapshot = device
        val dirty = requireNotNull(DfCatalog.forDevice(catalog(), dirtySnapshot).resolveFor(dirtySnapshot))
        val dirtyConfig = config.copy(
            flavor = dirty.flavor.id, model = dirtySnapshot.model, incremental = dirtySnapshot.incremental,
            kernel = dirtySnapshot.kernelRelease, daemonHash = requireNotNull(dirty.kernelSu.sha256),
        )
        assertTrue(dirtyConfig.matches(dirtySnapshot, dirty))
        assertNotNull(dirtyConfig.afterVerifiedRun(dirtySnapshot, dirty))
    }

    @Test fun beforeUnlockSwitchFollowsDirtyFragAndIgnoresCatalogSortOrder() {
        releases.forEach { (build, release) ->
            val snapshot = device.copy(
                model = if (build.startsWith("S948B")) "SM-S948B" else "SM-S948U",
                incremental = build,
                kernelRelease = release,
            )
            val targets = DfCatalog.forDevice(catalog(), snapshot)
            val sorted = targets.sortedBy { it.displayName }
            val beta = build.endsWith("ZZLC")
            KernelSuFlavor.entries.forEach { flavor ->
                assertEquals(!beta, showsBeforeUnlockSwitch(snapshot, targets, flavor))
                assertEquals(!beta, showsBeforeUnlockSwitch(snapshot, sorted, flavor))
            }
        }
        assertTrue(showsBeforeUnlockSwitch(device, emptyList(), KernelSuFlavor.KernelSu))
        val ghost = device.copy(
            incremental = AzhlPort.identity.incremental,
            kernelRelease = AzhlPort.identity.kernelRelease,
            sdk = AzhlPort.identity.sdk,
        )
        assertFalse(showsBeforeUnlockSwitch(ghost, emptyList(), KernelSuFlavor.KernelSu))
        assertFalse(showsBeforeUnlockSwitch(
            device.copy(manufacturer = "Google", model = "Pixel 9"),
            emptyList(),
            KernelSuFlavor.KernelSu,
        ))
    }

    @Test fun launcherEnvironmentPinsTheStagedProfileAndSelectedBackend() {
        val environment = Cve99491Launch.environment(Cve99491Launch.REMOTE_PROFILE, "kernelsu-next")
        assertTrue(environment.contains("CVE99491_PROFILE=${Cve99491Launch.REMOTE_PROFILE}"))
        assertTrue(environment.contains("RMGU_FLAVOR=kernelsu-next"))
        assertTrue(environment.contains("TMPDIR=${Cve99491Launch.REMOTE_DIRECTORY}"))
        assertTrue(runCatching {
            Cve99491Launch.environment("/data/local/tmp/other", "kernelsu")
        }.isFailure)
        assertTrue(runCatching {
            Cve99491Launch.environment(Cve99491Launch.REMOTE_PROFILE, "unknown")
        }.isFailure)
    }
}
