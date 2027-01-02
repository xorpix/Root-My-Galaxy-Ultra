package dev.busung.s25uroot

import java.io.File
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

class RunPlanCatalogLoadTest {
    private fun source(relativeToApp: String): String = listOf(
        File(relativeToApp),
        File("app/$relativeToApp"),
    ).firstOrNull(File::isFile)?.readText()?.replace("\r\n", "\n")
        ?: throw AssertionError("$relativeToApp was not found from ${File(".").absolutePath}")

    @Test
    fun `SM-S948U1 on USQS7BZL5 kernel resolves its CVE profile through the shared Run plan path`() {
        // Issue #97: S948U1UES7BZL5 runs the exact abogkiS948USQS7BZL5 GKI prebuilt.
        val snapshot = DeviceSnapshot(
            manufacturer = "samsung",
            model = "SM-S948U1",
            device = "m3q",
            kernelRelease = "6.12.69-android16-6-p84ec37b-abogkiS948USQS7BZL5-4k",
            kernelVersionInfo = "#1 SMP PREEMPT",
            machine = "aarch64",
            buildId = "CP2A.260605.016.S948U1UES7BZL5",
            fingerprint = "samsung/m3q/m3q:17/CP2A.260605.016/S948U1UES7BZL5:user/release-keys",
            androidRelease = "17",
            sdk = 37,
            abi = "arm64-v8a",
            pageSize = 4096,
            incremental = "S948U1UES7BZL5",
        )
        val bytes = source("src/main/assets/df/catalog.json").toByteArray()
        val targets = DfCatalog.forDevice(bytes, snapshot)
        for (flavor in KernelSuFlavor.entries) {
            val resolved = targets.resolveFor(snapshot, flavor)
            assertNotNull("flavor $flavor must resolve a target", resolved)
            assertTrue(DfCatalog.isCve99491Payload(resolved!!))
            assertTrue(resolved.matches(snapshot))
            assertEquals("S948USQS7BZL5", Cve99491Catalog.profileFor(resolved)?.build)
            assertEquals(resolved, DfCatalog.requireCurrent(bytes, snapshot, resolved))
            assertNull(backendRunRefusal(resolved, snapshot, flavor, null, false))
        }
    }

    @Test
    fun `target catalog loads on ViewModel start and never publishes a false idle empty state`() {
        val viewModel = source("src/main/java/dev/busung/s25uroot/InstallViewModel.kt")

        assertTrue(
            "Run plan reads targetCatalog before the picker opens, so the catalog must load at startup",
            viewModel.contains("init {\n        refresh()\n        loadTargetCatalog()\n    }"),
        )
        assertTrue(
            "an idle empty initial state makes Run plan say no profile matches before loading",
            viewModel.contains("MutableStateFlow(TargetCatalogUiState(loading = true))"),
        )
        val body = viewModel.substringAfter("fun loadTargetCatalog() {").substringBefore("\n    /**")
        val jobGuard = body.indexOf("if (targetCatalogJob?.isActive == true) return")
        val syncLoading = body.indexOf("mutableTargetCatalog.value = mutableTargetCatalog.value.copy(loading = true, error = null)")
        val launch = body.indexOf("viewModelScope.launch(Dispatchers.IO)")
        assertTrue(jobGuard in 0 until syncLoading && syncLoading in 0 until launch)
    }
}
