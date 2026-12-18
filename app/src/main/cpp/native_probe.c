#include <jni.h>

#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

JNIEXPORT jboolean JNICALL
Java_dev_busung_s25uroot_NativeProbe_isKernelSuActive(JNIEnv *env,
                                                       jobject thiz) {
  (void)env;
  (void)thiz;

  // NOTE: do NOT probe the driver with the magic reboot(2) request here.
  // That call (SYS_reboot, arm64 syscall 142) is issued in the APP process,
  // and Android's app seccomp-BPF kills any app issuing reboot() with
  // SIGSYS no matter the arguments — tombstone "Fatal signal 31 (SIGSYS),
  // code 1 (SYS_SECCOMP), syscall 142", ~2s after launch. runCatching
  // cannot catch a signal, so this function can never return through that
  // path in-app. Driver presence in-app is therefore read from /sys/module
  // and /proc/modules only (false negatives tolerated); the authoritative
  // check runs post-root through su/Shizuku, and the magic-reboot probe
  // stays in the loader/helper/shell processes where it belongs.
  //
  // Removed: syscall(SYS_reboot, 0xDEADBEEF, 0xCAFEBABE, 0, &control_fd).

  // Every bundled backend, plus the plain name some of them register.
  // Matching one name would call the others a miss after a real load.
  static const char *const names[] = {
      "kernelsu", "ksunext", "sukisu", "resukisu", "kowsu", "ksu",
  };
  char path[64];
  size_t i;

  for (i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
    if (snprintf(path, sizeof(path), "/sys/module/%s", names[i]) < (int)sizeof(path) &&
        access(path, F_OK) == 0) {
      return JNI_TRUE;
    }
  }

  int fd = open("/proc/modules", O_RDONLY | O_CLOEXEC);
  if (fd < 0) {
    return JNI_FALSE;
  }

  char modules[65536];
  ssize_t count = read(fd, modules, sizeof(modules) - 1);
  close(fd);
  if (count <= 0) {
    return JNI_FALSE;
  }
  modules[count] = '\0';

  const char *line = modules;
  while (line != NULL && *line != '\0') {
    for (i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
      size_t length = strlen(names[i]);
      if (strncmp(line, names[i], length) == 0 &&
          (line[length] == ' ' || line[length] == '\t')) {
        return JNI_TRUE;
      }
    }
    line = strchr(line, '\n');
    if (line != NULL) {
      ++line;
    }
  }
  return JNI_FALSE;
}
