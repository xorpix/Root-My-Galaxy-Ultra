package dev.busung.s25uroot.dirtyfrag;

/** Vendor libraries patch #2 may hold the module. No native code, so unit tests can call it. */
final class KoTarget {
    static final String[] CANDIDATES = {
        "/vendor/lib64/libbinderdebug.so",
        "/vendor/lib64/libstagefrighthw.so",
        "/vendor/lib64/libstagefright_aidl_bufferpool2.so",
    };

    private KoTarget() {}

    /** Largest candidate with a positive size. A missing file is {@code -1}. Ties keep the earlier path. */
    static String chooseLargest(String[] candidates, long[] sizes) {
        String best = null;
        long bestSize = 0L;
        for (int i = 0; i < candidates.length; i++) {
            if (sizes[i] > bestSize) {
                best = candidates[i];
                bestSize = sizes[i];
            }
        }
        return best;
    }
}
