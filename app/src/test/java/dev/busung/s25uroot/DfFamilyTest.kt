package dev.busung.s25uroot

import java.io.File
import org.junit.Assert.*
import org.junit.Test

class DfFamilyTest {
    private fun catalog() = File("src/main/assets/df/catalog.json").readBytes()
    private val regionalModels = listOf("SM-S948B", "SM-S948B/DS", "SM-S948U", "SM-S948U1", "SM-S948W",
        "SM-S948N", "SM-S9480", "SM-S9480V", "SM-S948Q", "SM-S948Z", "SM-S948C",
        "SM-S948D", "SM-S948J", "SC-53G", "SCG37")
    private val device = DeviceSnapshot(
        manufacturer = "samsung", model = "SM-S948U1", device = "m3q",
        kernelRelease = "6.12.69-android16-6-test-regional-build-4k",
        kernelVersionInfo = "#1 SMP PREEMPT", machine = "aarch64",
        buildId = "test-display", fingerprint = "samsung/m3q",
        androidRelease = "17", sdk = 37, abi = "arm64-v8a", pageSize = 4096,
        incremental = "test-regional-firmware",
    )

    @Test fun regionalAndJapaneseModelsSelectEachOfTheirOwnBundledBackends() {
        regionalModels.forEach { model ->
            val snapshot = device.copy(model = model)
            assertTrue("Family not recognized: $model", DfPort.matches(snapshot))
            assertNull(DfPort.identityRefusal(snapshot))
            val targets = DfCatalog.forDevice(catalog(), snapshot)
            val templates = DfCatalog.parse(catalog()).filter { it.firmware == DfPort.firmwares.getValue("bzig") }
            KernelSuFlavor.entries.forEach { flavor ->
                val profile = requireNotNull(targets.resolveFor(snapshot, flavor))
                assertEquals(DfPort.firmwareFor(snapshot), profile.firmware)
                assertEquals(setOf(model), profile.models)
                assertEquals(setOf(snapshot.kernelRelease), profile.kernelVersions)
                assertEquals(flavor, profile.flavor)
                assertTrue(profile.profileId.startsWith("df-s26-"))
                assertTrue(DfCatalog.isDfPayload(profile))
                assertFalse(profile.routePolicy.prefersShellTransport)
                assertEquals(templates.single { it.flavor == flavor }.kernelSu, profile.kernelSu)
                assertNull(backendRunRefusal(profile, snapshot, flavor, null, false))
                assertEquals(profile, DfCatalog.requireCurrent(catalog(), snapshot, profile))
            }
        }
    }

    @Test fun snapdragonS26AndS26PlusShareTheUltraBackendsAndCvePrebuilts() {
        val s26Us = device.copy(
            model = "SM-S942U", device = "m1q", incremental = "S942USQS7BZL5",
            kernelRelease = "6.12.69-android16-6-p84ec37b-abogkiS942USQS7BZL5-4k",
        )
        val s26PlusUs = device.copy(
            model = "SM-S947U", device = "m2q", incremental = "S947USQS7BZL5",
            kernelRelease = "6.12.69-android16-6-p84ec37b-abogkiS947USQS7BZL5-4k",
        )
        val s26PlusBetaHotfix = device.copy(
            model = "SM-S947U1", device = "m2q", incremental = "S947U1UES7ZZLF",
            kernelRelease = "6.12.69-android16-6-p79489ee-abogkiS947USQU7ZZLF-4k",
        )
        // Same-prebuilt canonical profiles carry identical offsets; staging
        // rewrites only the release line to the running kernel.
        val cases = listOf(
            s26Us to "S948BXXS7BZL3",
            s26PlusUs to "S948BXXS7BZL3",
            s26PlusBetaHotfix to "S948BXXU7ZZLC",
        )
        cases.forEach { (snapshot, canonicalBuild) ->
            assertTrue("Family not recognized: ${snapshot.model}", DfPort.matches(snapshot))
            assertNull(DfPort.identityRefusal(snapshot))
            val targets = DfCatalog.forDevice(catalog(), snapshot)
            KernelSuFlavor.entries.forEach { flavor ->
                val cve = targets.single {
                    it.matches(snapshot) && it.flavor == flavor && DfCatalog.isCve99491Payload(it)
                }
                assertEquals(cve, targets.resolveFor(snapshot, flavor))
                assertEquals(canonicalBuild, Cve99491Catalog.profileFor(cve)?.build)
                assertNull(backendRunRefusal(cve, snapshot, flavor, null, false))
                assertEquals(cve, DfCatalog.requireCurrent(catalog(), snapshot, cve))
                assertEquals(SusfsTarget.Supported, susfsTargetFor(snapshot))
            }
        }
        // Japanese Snapdragon carrier models pair with the same codenames.
        listOf("SC-51G" to "m1q", "SCG36" to "m1q", "SC-52G" to "m2q", "SCG38" to "m2q").forEach { (model, codename) ->
            val snapshot = device.copy(model = model, device = codename)
            assertTrue("Family not recognized: $model", DfPort.matches(snapshot))
            assertNotNull(DfCatalog.forDevice(catalog(), snapshot).resolveFor(snapshot))
        }
        // Mismatched model/codename pairs stay refused.
        listOf(
            device.copy(model = "SM-S942U", device = "m3q"),
            device.copy(model = "SM-S947U", device = "m1q"),
            device.copy(model = "SM-S942B", device = "m2q"),
        ).forEach { snapshot ->
            assertFalse("Unexpected DF route: $snapshot", DfPort.matches(snapshot))
            assertNull(DfPort.firmwareFor(snapshot))
        }
    }

    @Test fun exynosS26AndS26PlusUseTheirOwnCvePrebuilts() {
        // Korean/global Exynos builds share the pc8e829d/pef2bbf9 prebuilts
        // with the upstream profiles. Offsets are upstream candidates
        // (tested=0 there) pending RMGU device validation.
        val s26Korea = device.copy(
            model = "SM-S942N", device = "m1s", incremental = "S942NKSS7BZL3",
            kernelRelease = "6.12.69-android16-6-pc8e829d-abogkiS942NKSS7BZL3-4k",
        )
        val s26PlusGlobal = device.copy(
            model = "SM-S947B", device = "m2s", incremental = "S947BXXU7ZZLC",
            kernelRelease = "6.12.69-android16-6-pef2bbf9-abogkiS947BXXU7ZZLC-4k",
        )
        val cases = listOf(
            s26Korea to "S942BXXS7BZL3",
            s26PlusGlobal to "S947BXXU7ZZLC",
        )
        cases.forEach { (snapshot, canonicalBuild) ->
            assertTrue("Family not recognized: ${snapshot.model}", DfPort.matches(snapshot))
            assertNull(DfPort.identityRefusal(snapshot))
            val targets = DfCatalog.forDevice(catalog(), snapshot)
            KernelSuFlavor.entries.forEach { flavor ->
                val cve = targets.single {
                    it.matches(snapshot) && it.flavor == flavor && DfCatalog.isCve99491Payload(it)
                }
                assertEquals(cve, targets.resolveFor(snapshot, flavor))
                assertEquals(canonicalBuild, Cve99491Catalog.profileFor(cve)?.build)
                assertNull(backendRunRefusal(cve, snapshot, flavor, null, false))
                assertEquals(cve, DfCatalog.requireCurrent(catalog(), snapshot, cve))
                assertEquals(SusfsTarget.Supported, susfsTargetFor(snapshot))
            }
        }
    }

    @Test fun kernelSelectionUsesTheGkiFamilyAcrossAndroidVersionsAndFirmwareUpdates() {
        val snapshots = listOf(
            device.copy(sdk = 36, androidRelease = "16"),
            device.copy(kernelRelease = "6.12.70-android16-7-other-build-4k", incremental = "new-firmware"),
            device.copy(manufacturer = "Samsung", model = "sm-s948w"),
        )
        snapshots.forEach { snapshot ->
            assertTrue(DfPort.matches(snapshot))
            assertNotNull(DfCatalog.forDevice(catalog(), snapshot).resolveFor(snapshot))
        }
    }

    @Test fun bzjaCandidateSelectsAllBackendsAndRejectsThePreUpdateProfile() {
        // Kernel identity extracted offline from the official EUX BZJA boot image.
        // Android properties describe the intended test phone, not a live inventory.
        val bzja = device.copy(
            model = "SM-S948B", incremental = "S948BXXU5BZJA",
            kernelRelease = "6.12.69-android16-6-pa4ef354-abogkiS948BXXU5BZJA-4k",
        )
        val bzig = snapshot(DfPort.firmwares.getValue("bzig"))
        val before = DfCatalog.forDevice(catalog(), bzig)
        val after = DfCatalog.forDevice(catalog(), bzja)
        assertTrue(DfPort.matches(bzja))
        KernelSuFlavor.entries.forEach { flavor ->
            val old = requireNotNull(before.resolveFor(bzig, flavor))
            val current = requireNotNull(after.resolveFor(bzja, flavor))
            assertEquals("S948BXXU5BZJA", current.firmware?.incremental)
            assertEquals(setOf(bzja.kernelRelease), current.kernelVersions)
            assertEquals(old.kernelSu, current.kernelSu)
            assertEquals(current, DfCatalog.requireCurrent(catalog(), bzja, current))
            assertNotNull(backendRunRefusal(old, bzja, flavor, null, false))
            assertTrue(runCatching { DfCatalog.requireCurrent(catalog(), bzja, old) }.isFailure)
        }
    }

    @Test fun novemberFirmwareSelectsEveryBackendAndInvalidatesThePreviousFirmwareProfile() {
        regionalModels.forEachIndexed { index, model ->
            // The Korean identity was extracted from its official November boot image.
            // Other identities are synthetic fixtures for the regional family rule.
            val november = device.copy(model = model,
                incremental = if (model == "SM-S948N") "S948NKSS6BZK1" else "november-fixture-$index",
                kernelRelease = if (model == "SM-S948N")
                    "6.12.69-android16-6-p342046c-abogkiS948NKSS6BZK1-4k"
                else "6.12.69-android16-6-november-fixture-$index-4k")
            val previous = november.copy(incremental = "previous-fixture-$index",
                kernelRelease = "6.12.69-android16-6-previous-fixture-$index-4k")
            val before = DfCatalog.forDevice(catalog(), previous)
            val after = DfCatalog.forDevice(catalog(), november)
            assertTrue(model, DfPort.matches(november))
            KernelSuFlavor.entries.forEach { flavor ->
                val old = requireNotNull(before.resolveFor(previous, flavor))
                val current = requireNotNull(after.resolveFor(november, flavor))
                assertEquals(DfPort.firmwareFor(november), current.firmware)
                assertEquals(old.kernelSu, current.kernelSu)
                assertNotEquals(old.profileId, current.profileId)
                assertNull(backendRunRefusal(current, november, flavor, null, false))
                assertNotNull(backendRunRefusal(old, november, flavor, null, false))
                assertEquals(current, DfCatalog.requireCurrent(catalog(), november, current))
                assertTrue(runCatching { DfCatalog.requireCurrent(catalog(), november, old) }.isFailure)
            }
        }
    }

    @Test fun fold7CandidateUsesOnlyTheDiabloKernelSuDriver() {
        val fold7 = device.copy(
            model = "SM-F966B", device = "q7q", incremental = "F966BXXSECZK2",
            kernelRelease = "6.6.127-android15-8-p372788d-abogkiF966BXXSECZK2-4k",
        )
        assertTrue(DfPort.matches(fold7))
        assertEquals(DfPort.fold7Firmware, DfPort.firmwareFor(fold7))
        assertTrue(DfPort.supports(DfPort.fold7Firmware))
        val targets = DfCatalog.forDevice(catalog(), fold7)
        assertEquals(1, targets.size)
        val profile = targets.single()
        assertEquals(KernelSuFlavor.Default, profile.flavor)
        assertTrue(profile.profileId.startsWith("df-fold7-"))
        assertEquals(DfCatalog.DF_KSUD_ASSET, profile.kernelSu.url)
        assertEquals(DfCatalog.DF_KSUD_SIZE, profile.kernelSu.size)
        assertEquals(DfCatalog.DF_KSUD_SHA256, profile.kernelSu.sha256)
        assertNull(profile.kernelSuVersion)
        assertNull(backendRunRefusal(profile, fold7, KernelSuFlavor.Default, null, false))
        assertEquals(profile, DfCatalog.requireCurrent(catalog(), fold7, profile))
        assertTrue(susfsTargetFor(fold7) is SusfsTarget.Unsupported)
        assertFalse(showsBeforeUnlockSwitch(fold7, targets, KernelSuFlavor.Default))
        KernelSuFlavor.entries.filter { it != KernelSuFlavor.Default }.forEach { flavor ->
            assertNull("Fold 7 must not offer ${flavor.label}'s Android 16 driver", targets.resolveFor(fold7, flavor))
        }
    }

    @Test fun fold7CandidateRejectsOtherFirmwareAndKernelBuilds() {
        val fold7 = device.copy(
            model = "SM-F966B", device = "q7q", incremental = "F966BXXSECZK2",
            kernelRelease = "6.6.127-android15-8-p372788d-abogkiF966BXXSECZK2-4k",
        )
        val bundledCount = DfCatalog.parse(catalog()).size
        listOf(
            fold7.copy(model = "SM-F966U"),
            fold7.copy(device = "m3q"),
            fold7.copy(incremental = "F966BXXSECZK3"),
            fold7.copy(kernelRelease = "6.6.127-android15-8-other-abogkiF966BXXSECZK2-4k"),
            fold7.copy(pageSize = 16384),
            fold7.copy(sdk = 35),
        ).forEach { changed ->
            assertFalse("Unexpected Fold 7 route: $changed", DfPort.matches(changed))
            assertNull(DfPort.firmwareFor(changed))
            assertNotNull(DfPort.identityRefusal(changed))
            assertEquals(bundledCount, DfCatalog.forDevice(catalog(), changed).size)
        }
    }

    @Test fun unrelatedHardwareAndUnsupportedKernelFamiliesHaveNoAutomaticProfile() {
        val wrong = listOf(
            device.copy(model = "SM-S947B"), device.copy(model = "SM-S942B"),
            device.copy(model = "SM-S938B"), device.copy(model = "SCG38"),
            device.copy(model = "SC-52G"), device.copy(model = "SM-S948BZVGEUB"),
            device.copy(model = "SM-S948"), device.copy(manufacturer = "other"),
            device.copy(device = "other"), device.copy(machine = "x86_64"),
            device.copy(abi = "armeabi-v7a"), device.copy(pageSize = 16384),
            device.copy(sdk = 35), device.copy(incremental = ""),
            device.copy(kernelRelease = "6.12.69"),
            device.copy(kernelRelease = "6.12.69-android15-6-test-4k"),
            device.copy(kernelRelease = "6.18.5-android17-0-test-4k"),
            device.copy(kernelRelease = "6.1.120-android14-0-test-4k"),
        )
        val bundledCount = DfCatalog.parse(catalog()).size
        wrong.forEach { snapshot ->
            assertFalse("Unexpected DF route: $snapshot", DfPort.matches(snapshot))
            assertNull(DfPort.firmwareFor(snapshot))
            assertNotNull(DfPort.identityRefusal(snapshot))
            val profiles = DfCatalog.forDevice(catalog(), snapshot)
            assertEquals(bundledCount, profiles.size)
            KernelSuFlavor.entries.forEach { assertNull(profiles.resolveFor(snapshot, it)) }
        }
    }

    @Test fun azhlKeepsItsGhostLockRouteAndRecordedDfProfilesKeepTheirIds() {
        val snapshots = DfPort.firmwares.values.map(::snapshot) + snapshot(AzhlPort.identity)
        snapshots.forEach { snapshot ->
            val df = DfCatalog.forDevice(catalog(), snapshot)
            assertEquals(DfCatalog.parse(catalog()), df)
            val all = AzhlCatalog.parse(File("src/main/assets/azhl/catalog.json").readBytes()) + df
            KernelSuFlavor.entries.forEach { flavor ->
                val profile = requireNotNull(all.resolveFor(snapshot, flavor))
                if (snapshot.incremental == AzhlPort.identity.incremental) {
                    assertFalse(DfPort.matches(snapshot))
                    assertTrue(AzhlCatalog.isM3qPayload(profile))
                    assertFalse(DfCatalog.isDfPayload(profile))
                } else {
                    assertTrue(DfCatalog.isDfPayload(profile))
                    assertFalse(profile.profileId.startsWith("df-s26-"))
                }
            }
        }
    }

    @Test fun stagingRefusesSubstitutedPayloadsAndProfilesFromAnotherFirmware() {
        val profile = requireNotNull(DfCatalog.forDevice(catalog(), device).resolveFor(device))
        val replacements = listOf(
            profile.copy(firmware = null),
            profile.copy(kernelSu = profile.kernelSu.copy(url = "asset://df/ksud")),
            profile.copy(kernelSu = profile.kernelSu.copy(sha256 = "a".repeat(64))),
            profile.copy(kernelSuVersion = "9.9.9"),
            profile.copy(routePolicy = profile.routePolicy.copy(attempts = 2)),
            profile.copy(flavor = KernelSuFlavor.KernelSuNext),
            profile.copy(exploit = profile.exploit.copy(url = "https://example.invalid/exploit")),
        )
        replacements.forEach { replacement ->
            assertTrue(runCatching { DfCatalog.requireCurrent(catalog(), device, replacement) }.isFailure)
        }
        assertFalse(replacements.first().matches(device))
        assertFalse(replacements.last().matches(device))
        val updated = device.copy(incremental = "updated-firmware")
        val newProfile = requireNotNull(DfCatalog.forDevice(catalog(), updated).resolveFor(updated))
        assertNotEquals(profile.profileId, newProfile.profileId)
        assertNotNull(backendRunRefusal(profile, updated, profile.flavor, null, false))
        assertTrue(runCatching { DfCatalog.requireCurrent(catalog(), updated, profile) }.isFailure)
        assertTrue(runCatching { DfCatalog.requireCurrent(catalog(), device.copy(model = "SM-S948W"), profile) }.isFailure)
        assertEquals(newProfile, DfCatalog.requireCurrent(catalog(), updated, newProfile))
    }

    @Test fun generatedProfilesAndCachesAreStableAndKeepTheExactFirmware() {
        val profiles = DfCatalog.forDevice(catalog(), device)
        assertEquals(profiles, DfCatalog.forDevice(catalog(), device.copy(
            kernelVersionInfo = "different display text", buildId = "different display", fingerprint = "other")))
        val profile = requireNotNull(profiles.resolveFor(device, KernelSuFlavor.ReSukiSU))
        val cached = CachedPayload(
            id = "fixture", profileId = profile.profileId, displayName = profile.displayName,
            models = profile.models.toList(), kernelVersions = profile.kernelVersions.toList(),
            requiresFreshP0Session = profile.requiresFreshP0Session, routePolicy = profile.routePolicy,
            exploit = profile.exploit, kernelSu = profile.kernelSu, flavor = profile.flavor,
            kernelSuVersion = profile.kernelSuVersion, sourceId = profile.sourceId,
            sourceLabel = profile.sourceLabel, firmware = profile.firmware,
            helperSha256 = "a".repeat(64), helperSize = 1,
        )
        val restored = CachedPayload.parse(cached.toJson())
        assertEquals(profile, restored.profile())
        listOf(" — hardware testing required", " — kernel family matched, hardware testing required").forEach { suffix ->
            val legacy = cached.copy(sourceLabel = cached.sourceLabel + suffix)
            val upgraded = CachedPayload.parse(legacy.toJson())
            assertEquals(profile, DfCatalog.requireCurrent(catalog(), device, upgraded.profile()))
            val tampered = legacy.copy(kernelSu = legacy.kernelSu.copy(sha256 = "b".repeat(64)))
            assertTrue(runCatching {
                DfCatalog.requireCurrent(catalog(), device, CachedPayload.parse(tampered.toJson()).profile())
            }.isFailure)
            val external = legacy.copy(sourceId = "external-source")
            assertEquals(external.sourceLabel, CachedPayload.parse(external.toJson()).sourceLabel)
        }
        assertNull(cacheRejectionReason(restored, cached.helperSha256, cached.helperSize, device, profile.profileId))
        assertNotNull(cacheRejectionReason(restored, cached.helperSha256, cached.helperSize,
            device.copy(incremental = "updated"), profile.profileId))
        assertFalse(bootPayloadNeedsShell(preferAttempted = false, attempted = null, cached = restored))
        assertFalse(bootPayloadNeedsShell(preferAttempted = true, attempted = restored, cached = null))
    }

    private fun snapshot(firmware: FirmwareRequirement) = device.copy(
        model = firmware.model, device = firmware.device, incremental = firmware.incremental,
        kernelRelease = firmware.kernelRelease, sdk = firmware.sdk,
        abi = firmware.abi, pageSize = firmware.pageSize,
    )
}
