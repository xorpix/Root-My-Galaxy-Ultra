package dev.busung.s25uroot.dirtyfrag

import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Test

class KoTargetTest {
    private val candidates = DfExploitRunner.KO_TARGET_CANDIDATES

    @Test fun picksTheLargestLibraryRatherThanTheFirstThatExists() {
        val chosen = DfExploitRunner.chooseLargestKoTarget(
            candidates,
            longArrayOf(102_864L, 51_632L, 237_560L),
        )
        assertEquals("/vendor/lib64/libstagefright_aidl_bufferpool2.so", chosen)
    }

    @Test fun aMissingCandidateDoesNotBeatASmallerRealLibrary() {
        val chosen = DfExploitRunner.chooseLargestKoTarget(
            candidates,
            longArrayOf(102_864L, -1L, -1L),
        )
        assertEquals("/vendor/lib64/libbinderdebug.so", chosen)
    }

    @Test fun anEmptyFileIsNotATarget() {
        assertNull(DfExploitRunner.chooseLargestKoTarget(candidates, longArrayOf(0L, -1L, 0L)))
    }

    @Test fun equalSizesKeepTheEarlierPath() {
        val chosen = DfExploitRunner.chooseLargestKoTarget(
            candidates,
            longArrayOf(200_000L, 200_000L, -1L),
        )
        assertEquals("/vendor/lib64/libbinderdebug.so", chosen)
    }
}
