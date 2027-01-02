/*
 * RMGU bridge loader for the exec'd 98260 child (argv[1] == "wait").
 *
 * Adapted from 1Root-S26's launcher.c ksu_wait() handshake, but instead of
 * loading a patched kernelsu.ko with allow_shell=1, this loads RMGU's
 * android13-5.15 DFRoot bridge from the pre-plant memfd. The bridge runs
 * the staged daemon's late-load command and intentionally unloads itself
 * with ENODEV; both rc == 0 and ENODEV mean the bridge ran.
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>

#include "ksu_child.h"

#ifndef MODULE_INIT_IGNORE_MODVERSIONS
#define MODULE_INIT_IGNORE_MODVERSIONS 1
#endif
#ifndef MODULE_INIT_IGNORE_VERMAGIC
#define MODULE_INIT_IGNORE_VERMAGIC 2
#endif
#ifndef SYS_finit_module
#define SYS_finit_module 273
#endif
#ifndef SYS_init_module
#define SYS_init_module 105
#endif

static int write_full(int fd, const void *buf, size_t n)
{
    const char *p = (const char *)buf;
    size_t off = 0;

    while (off < n) {
        ssize_t w = write(fd, p + off, n - off);
        if (w < 0 && errno == EINTR)
            continue;
        if (w <= 0)
            return -1;
        off += (size_t)w;
    }
    return 0;
}

static long child_clock_ms(void)
{
    struct timespec ts = {0, 0};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long)ts.tv_sec * 1000L + ts.tv_nsec / 1000000L;
}

/* Same framing as 1Root launcher.c: parent consumes '!' ... '\n' crumbs and 'R' report. */
static void ctrace(const char *fmt, ...)
{
    char b[1000], frame[1100];
    va_list ap;
    int len;

    va_start(ap, fmt);
    len = vsnprintf(b, sizeof(b), fmt, ap);
    va_end(ap);
    if (len <= 0)
        return;
    size_t blen = (size_t)len < sizeof(b) ? (size_t)len : sizeof(b) - 1;
    int n = snprintf(frame + 1, sizeof(frame) - 2, "%ldms %.*s", child_clock_ms(), (int)blen, b);
    if (n > 0 && (size_t)n + 2 <= sizeof(frame)) {
        frame[0] = '!';
        frame[(size_t)n + 1] = '\n';
        (void)write_full(4, frame, (size_t)n + 2);
    }
}

static unsigned long long status_hex(const char *key)
{
    char line[256], prefix[32];
    unsigned long long value = 0;
    FILE *f = fopen("/proc/self/status", "r");

    if (!f)
        return 0;
    snprintf(prefix, sizeof(prefix), "%s:", key);
    while (fgets(line, sizeof(line), f)) {
        if (!strncmp(line, prefix, strlen(prefix)) &&
            sscanf(line + strlen(prefix), "%llx", &value) == 1)
            break;
    }
    fclose(f);
    return value;
}

static int try_finit(int fd, unsigned int flags, long *out_rc, int *out_errno)
{
    errno = 0;
    long rc = syscall(SYS_finit_module, fd, "", flags);
    int e = errno;

    *out_rc = rc;
    *out_errno = e;
    return (rc == 0 || e == ENODEV) ? 1 : 0;
}

int rmgu_bridge_wait(void)
{
    struct child_report rep;
    const char *mf_env = getenv("CVE_KSU_MEMFD");
    struct stat stb;
    void *mbuf = NULL;
    unsigned long long msize = 0;
    int mfd = -1, ok = 0, last_err = 0;
    char ch;

    (void)signal(SIGPIPE, SIG_IGN);

    int hello = CHILD_HELLO;
    if (write_full(4, &hello, sizeof(hello)) != 0)
        _exit(130);
    if (read(3, &ch, 1) != 1)
        _exit(131);
    close(3);

    memset(&rep, 0, sizeof(rep));
    rep.magic = CHILD_MAGIC;
    rep.ksu_ret = -1;
    rep.init_ret = -1;
    rep.ko_fd = -1;
    rep.ko_memfd = -1;

    ctrace("bridge child enter pid=%d uid=%d euid=%d", (int)getpid(), (int)getuid(), (int)geteuid());

    if (mf_env && *mf_env) {
        int x = atoi(mf_env);
        if (x >= 0) {
            if (fstat(x, &stb) == 0 && S_ISREG(stb.st_mode) &&
                stb.st_size >= 4096 && stb.st_size < (8 << 20)) {
                void *p = mmap(NULL, (size_t)stb.st_size, PROT_READ, MAP_PRIVATE, x, 0);
                if (p != MAP_FAILED) {
                    mbuf = p;
                    msize = (unsigned long long)stb.st_size;
                    mfd = x;
                    rep.ko_memfd = mfd;
                    rep.ko_memfd_size = msize;
                } else {
                    ctrace("bridge memfd mmap failed errno=%d", errno);
                    last_err = errno;
                }
            } else {
                ctrace("bridge memfd fstat/size invalid size=%lld errno=%d",
                       (long long)stb.st_size, errno);
                last_err = errno ? errno : EINVAL;
            }
        }
    }

    if (mbuf) {
        errno = 0;
        long prev_fsuid = syscall(SYS_setfsuid, 0);
        int fs_e = errno;
        errno = 0;
        long prev_fsgid = syscall(SYS_setfsgid, 0);
        int fg_e = errno;
        ctrace("setfsuid/setfsgid prev=%ld/%ld errno=%d/%d", prev_fsuid, prev_fsgid, fs_e, fg_e);

        long rc = -1;
        int e = 0;

        /* 1. Plain finit_module on the pre-plant memfd descriptor. */
        if (try_finit(mfd, 0, &rc, &e)) {
            ok = 1;
            rep.stage = CHILD_STAGE_FINIT;
            /* dfroot_init intentionally returns ENODEV after launching UMH
             * so the bridge unloads immediately. rc == -1 and e == ENODEV
             * is bridge success, not a loader failure: report ksu_ret = 0
             * to the parent and keep raw errno in ksu_errno for logs. */
            rep.ksu_ret = 0;
            rep.ksu_errno = (rc == 0) ? 0 : e;
            ctrace("bridge finit_module(flags=0) rc=%ld errno=%d (ok)", rc, e);
        } else {
            ctrace("bridge finit_module(flags=0) rc=%ld errno=%d", rc, e);
            last_err = e;
            /* 2. Retry ignoring vermagic/CRC (Samsung build-number drift). */
            if (try_finit(mfd, MODULE_INIT_IGNORE_MODVERSIONS | MODULE_INIT_IGNORE_VERMAGIC, &rc, &e)) {
                ok = 1;
                rep.stage = CHILD_STAGE_FINIT;
                rep.ksu_ret = 0;
                rep.ksu_errno = (rc == 0) ? 0 : e;
                ctrace("bridge finit_module(flags=3) rc=%ld errno=%d (ok)", rc, e);
            } else {
                ctrace("bridge finit_module(flags=3) rc=%ld errno=%d", rc, e);
                last_err = e;
            }
        }

        /* 3. In-memory init_module fallback if finit_module was blocked. */
        if (!ok) {
            errno = 0;
            rc = syscall(SYS_init_module, mbuf, (unsigned long)msize, "");
            e = errno;
            rep.init_ret = (int)rc;
            rep.init_errno = e;
            if (rc == 0 || e == ENODEV) {
                ok = 1;
                rep.stage = CHILD_STAGE_INIT;
                rep.ksu_ret = 0;
                rep.ksu_errno = (rc == 0) ? 0 : e;
                ctrace("bridge init_module rc=%ld errno=%d (ok)", rc, e);
            } else {
                last_err = e;
                ctrace("bridge init_module rc=%ld errno=%d", rc, e);
            }
        }
    }

    /* After the bridge spawned its late-load command, load the small kernel-only
     * a17tclean module (returns 0 and stays loaded) to clear leftover zombie CPU
     * timerqueue rbtree heads before the parent can reap any dirty zombie or reboot.
     * Never alters bridge ksu_ret; the parent verifies /sys/module/a17tclean state. */
    if (ok) {
        const char *tc_env = getenv("CVE_TCLEAN_MEMFD");
        int tfd = (tc_env && *tc_env) ? atoi(tc_env) : -1;
        struct stat tst;

        if (tfd >= 5 && fstat(tfd, &tst) == 0 && S_ISREG(tst.st_mode) &&
            tst.st_size >= 4096 && tst.st_size < (4 << 20)) {
            long trc;
            int te;

            errno = 0;
            trc = syscall(SYS_finit_module, tfd, "", 0);
            te = errno;
            if (trc == 0) {
                ctrace("a17tclean finit0 ok rc=%ld errno=%d", trc, te);
            } else {
                long trc3;
                int te3;

                errno = 0;
                trc3 = syscall(SYS_finit_module, tfd, "",
                               MODULE_INIT_IGNORE_MODVERSIONS | MODULE_INIT_IGNORE_VERMAGIC);
                te3 = errno;
                ctrace("a17tclean finit0 rc=%ld errno=%d finit3 rc=%ld errno=%d",
                       trc, te, trc3, te3);
            }
        } else {
            ctrace("a17tclean memfd invalid tfd=%d env=%s", tfd, tc_env ? tc_env : "(null)");
        }
    }

    rep.uid = (int)syscall(SYS_getuid);
    rep.euid = (int)syscall(SYS_geteuid);
    rep.cap_effective = status_hex("CapEff");
    if (!ok) {
        rep.ksu_ret = -1;
        rep.ksu_errno = last_err;
    }

    ctrace("bridge loader done ok=%d uid=%d euid=%d CapEff=%#llx ksu_ret=%d ksu_errno=%d",
           ok, rep.uid, rep.euid, rep.cap_effective, rep.ksu_ret, rep.ksu_errno);

    (void)write_full(4, "R", 1);
    (void)write_full(4, &rep, sizeof(rep));
    close(4);
    if (mbuf)
        munmap(mbuf, (size_t)msize);
    _exit(ok ? 0 : 2);
}
