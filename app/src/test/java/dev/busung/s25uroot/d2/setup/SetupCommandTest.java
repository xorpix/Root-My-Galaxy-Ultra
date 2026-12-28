package dev.busung.s25uroot.d2.setup;

import org.junit.Test;
import static org.junit.Assert.*;

public class SetupCommandTest {
    private static final String KEY = "ab".repeat(600);
    private static final String APK = "/data/app/~~abc123==/dev.experimental.azhlroot-xyz==/base.apk";

    @Test public void buildsFixedAppProcessCommandForPrepareAndRemove() {
        for (String mode : new String[]{"prepare", "remove"}) {
            String command = SetupCommand.command(APK, mode, KEY);
            assertEquals("CLASSPATH='" + APK + "' /system/bin/app_process /system/bin --nice-name=rmgu_d2_setup "
                    + "dev.busung.s25uroot.d2.setup.D2SetupMain " + mode + " " + KEY, command);
        }
    }

    @Test public void escapesSingleQuotesInApkPathWithoutBreakingShellQuoting() {
        String command = SetupCommand.command("/data/app/a'b/base.apk", "prepare", KEY);
        assertTrue(command.startsWith("CLASSPATH='/data/app/a'\\''b/base.apk' "));
    }

    @Test public void rejectsUnlistedModesIncludingShellInjectionAttempts() {
        for (String mode : new String[]{"reboot", "verify", "prepare;reboot", "prepare; setprop sys.powerctl reboot,shell",
                "prepare && id", "Prepare", "", "prepare\n"}) {
            try {
                SetupCommand.command(APK, mode, KEY);
                fail("Mode must be refused: " + mode);
            } catch (IllegalArgumentException expected) {}
        }
    }

    @Test public void rejectsUnsafeApkPathAndMalformedKey() {
        for (String badPath : new String[]{"/system/app/x.apk", "relative/base.apk", "/data/app/line\nbreak.apk", "/data/app/nul\0.apk"}) {
            try {
                SetupCommand.command(badPath, "prepare", KEY);
                fail("APK path must be refused: " + badPath);
            } catch (IllegalArgumentException expected) {}
        }
        for (String badKey : new String[]{"", "ab", "ab".repeat(99), "zz".repeat(600), "ab".repeat(600) + "a"}) {
            try {
                SetupCommand.command(APK, "prepare", badKey);
                fail("Key must be refused: length=" + badKey.length());
            } catch (IllegalArgumentException expected) {}
        }
    }
}
