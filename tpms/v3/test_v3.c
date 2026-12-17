/*
 * test_v3.c - end-to-end test of libtpms-v3 through a real LD_PRELOAD.
 *
 * test_v3_unit.c proves the protocol logic. This proves the wiring, with
 * real time and real file descriptors: that the library loads, interposes
 * on a real tty, scans, connects, walks ATT, reads notifications, writes
 * the daemon's lines to a real FIFO without ever blocking, and that the
 * process standing in for bds receives its own byte stream unchanged.
 *
 * Two processes, like the car:
 *   parent  the chip AND the box behind it. Owns the pty master, sends a
 *           scripted controller stream, answers HCI commands, advertises as
 *           a TPMS box, serves ATT, and sends tyre-pressure notifications.
 *   child   bds. Runs WITH the library preloaded, opens the pty slave by
 *           path, reads until the chip goes away, and writes everything it
 *           received to a file. That file must equal the scripted stream.
 *
 * Run it through the runner, which also drives the real daemon:
 *   sh run_tests.sh
 *
 * Copyright (c) 2026 Dang Khoa (dangkhoa116). All rights reserved.
 * SPDX-License-Identifier: LicenseRef-Proprietary
 */

#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <pty.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <termios.h>
#include <unistd.h>
#include <sys/select.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/wait.h>

#define BOX_VAL  0x0011
#define BOX_CCCD 0x0012
#define OUR_H    0x0041

static int fails, checks;
static void ck(int ok, const char *what)
{
    checks++;
    if (!ok) { fails++; printf("FAIL %s\n", what); }
    else printf("ok   %s\n", what);
}

/* ------------------------------------------------------------ the child */

/* Regression for what broke the first v3 trip: bds drives the HCI fd from
 * an event loop with O_NONBLOCK, so a read with nothing to read must come
 * straight back. The old build waited on its own timer inside read(), the
 * read took tens of seconds, and bds's start-up watchdog killed it
 * ("Service bds was not started during timeout (45000 ms)"). Nothing is
 * ever sent to this child, so every one of these reads has nothing to
 * return. */
static int run_child_nonblock(const char *uart)
{
    struct timeval t0, t1;
    unsigned char buf[256];
    long worst = 0;
    int u, i;

    u = open(uart, O_RDWR | O_NOCTTY | O_NONBLOCK);
    if (u < 0) { perror("child: open uart"); return 2; }

    for (i = 0; i < 20; i++) {
        long ms;
        ssize_t got;
        gettimeofday(&t0, NULL);
        got = read(u, buf, sizeof buf);
        gettimeofday(&t1, NULL);
        (void)got;                   /* nothing is ever sent: EAGAIN is fine */
        ms = (t1.tv_sec - t0.tv_sec) * 1000 + (t1.tv_usec - t0.tv_usec) / 1000;
        if (ms > worst) worst = ms;
        usleep(20000);
    }
    close(u);
    printf("%ld\n", worst);          /* the parent reads this back */
    return 0;
}

/* glibc's fortified read. Declared here because the test calls it on
 * purpose; LD_PRELOAD puts our library's copy in front of glibc's. */
extern ssize_t __read_chk(int fd, void *buf, size_t count, size_t buflen);

static int run_child(const char *uart, const char *outfile)
{
    unsigned char buf[4096];
    int u, out, turn;
    struct termios t;

    u = open(uart, O_RDWR | O_NOCTTY);
    if (u < 0) { perror("child: open uart"); return 2; }
    if (tcgetattr(u, &t) == 0) { cfmakeraw(&t); tcsetattr(u, TCSANOW, &t); }
    out = open(outfile, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (out < 0) { perror("child: open outfile"); return 2; }

    {   /* a command of "bds's" own, so the tx side is exercised for real */
        static const unsigned char cmd[] = { 0x01, 0x1a, 0x0c, 0x01, 0x02 };
        if (write(u, cmd, sizeof cmd) < 0) perror("child: write");
    }

    /* Alternate the two entry points. A toolchain with _FORTIFY_SOURCE
     * turns read() calls with a provable bound into __read_chk, so the
     * library must filter both identically - the golden-stream check
     * below then covers each of them. */
    for (turn = 0;; turn++) {
        ssize_t n = (turn & 1) ? __read_chk(u, buf, sizeof buf, sizeof buf)
                               : read(u, buf, sizeof buf);
        if (n > 0) {
            if (write(out, buf, (size_t)n) < 0) break;
        } else if (n == 0) break;
        else if (errno == EINTR) continue;
        else break;
    }
    close(out);
    close(u);
    return 0;
}

/* bds as it really reads the radio, copied from libjcibaseband.so (read off
 * the binary, 10 Oct 2026). run_child above reads in a plain loop, and that
 * loop hid the fault behind trips 7, 9, 10 and 12 for a week:
 *
 *   bds_hcidriver_Transport_DataReadyNotify_Thread
 *       loop: if pending, usleep(2 ms) and look again;
 *             else select(uart, 500 ms): ready -> pending = 1, call BlueGo
 *   bds_hcidriver_Transport_Read          (what BlueGo calls back)
 *       n = bds_hcidriver_read(); n < 0 -> 0; n > 0 -> pending = 0
 *   bds_hcidriver_read
 *       mode 1: select(uart, 0) == 1 ? read() : 0       mode 0: read()
 *
 * pending is cleared ONLY by a read that returns bytes. If select says the
 * uart is readable and the bytes turn out to be all the library's own, the
 * read returns nothing, pending stays 1, select is never called again and
 * bds never reads the radio again. Here that is reported, not waited out:
 * a stuck reader exits with status 3. */
static int jci_fd, jci_mode1;
static volatile int jci_pending, jci_running = 1;
static volatile unsigned long jci_rival_rounds;
static pthread_mutex_t jci_mx = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t jci_cv = PTHREAD_COND_INITIALIZER;

static void *jci_notify_thread(void *arg)
{
    (void)arg;
    while (jci_running) {
        fd_set r;
        struct timeval tv;
        int rc;
        if (jci_pending) { usleep(2000); continue; }
        FD_ZERO(&r);
        FD_SET(jci_fd, &r);
        tv.tv_sec = 0; tv.tv_usec = 500000;
        rc = select(jci_fd + 1, &r, NULL, NULL, &tv);
        if (rc == 0) { usleep(2000); continue; }     /* ETIMEDOUT */
        if (rc < 0) continue;                        /* logged, loop again */
        pthread_mutex_lock(&jci_mx);
        jci_pending = 1;                             /* then BlueGo's callback */
        pthread_cond_signal(&jci_cv);
        pthread_mutex_unlock(&jci_mx);
    }
    return NULL;
}

/* Trip 14b (10 Oct 2026): on the second boot bds stood still for 86 s at
 * the end of its radio init - no hook entered, sm's 45 s start timeout -
 * which is the pending flag stuck again. Another of bds's threads touching
 * the uart is enough: our receive lock is only TRIED, so the BlueGo read
 * that loses it to that thread's select/poll used to say EAGAIN with bytes
 * waiting, and a select(0) that lost it said "nothing". Stock bds can never
 * see either. This rival asks the uart non-stop, the way a second thread's
 * zero-timeout checks would. It never reads. */
static void *jci_rival_thread(void *arg)
{
    (void)arg;
    while (jci_running) {
        fd_set r;
        struct timeval tv;
        struct pollfd pf;
        FD_ZERO(&r);
        FD_SET(jci_fd, &r);
        tv.tv_sec = 0; tv.tv_usec = 0;
        (void)select(jci_fd + 1, &r, NULL, NULL, &tv);
        pf.fd = jci_fd; pf.events = POLLIN; pf.revents = 0;
        (void)poll(&pf, 1, 0);
        jci_rival_rounds++;
    }
    return NULL;
}

/* returns what bds_hcidriver_Transport_Read would, and -2 for "the radio
 * has gone away" (the pty closed), which ends the test child cleanly */
static int jci_transport_read(unsigned char *buf, unsigned len)
{
    ssize_t n;
    if (jci_mode1) {
        fd_set r;
        struct timeval tv;
        FD_ZERO(&r);
        FD_SET(jci_fd, &r);
        tv.tv_sec = 0; tv.tv_usec = 0;
        if (select(jci_fd + 1, &r, NULL, NULL, &tv) != 1) return 0;
    }
    do {
        n = read(jci_fd, buf, len);
    } while (n < 0 && errno == EINTR);
    if (n < 0 && errno != EAGAIN && errno != EWOULDBLOCK) return -2;
    if (n == 0) return -2;
    if (n < 0) return 0;
    jci_pending = 0;
    return (int)n;
}

static int run_child_jci(const char *uart, const char *outfile)
{
    unsigned char buf[4096];
    pthread_t th, rv;
    int out, stuck = 0, gone = 0, rival = 0;
    struct termios t;
    const char *m = getenv("TPMS_TEST_JCIMODE");
    const char *rv_env = getenv("TPMS_TEST_JCIRIVAL");

    jci_mode1 = (m && m[0] == '1');
    jci_fd = open(uart, O_RDWR | O_NOCTTY | O_NONBLOCK);  /* as on the car */
    if (jci_fd < 0) { perror("jci: open uart"); return 2; }
    if (tcgetattr(jci_fd, &t) == 0) { cfmakeraw(&t); tcsetattr(jci_fd, TCSANOW, &t); }
    out = open(outfile, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (out < 0) { perror("jci: open outfile"); return 2; }
    {
        static const unsigned char cmd[] = { 0x01, 0x1a, 0x0c, 0x01, 0x02 };
        if (write(jci_fd, cmd, sizeof cmd) < 0) perror("jci: write");
    }
    if (pthread_create(&th, NULL, jci_notify_thread, NULL) != 0) return 2;
    if (rv_env && rv_env[0] == '1') {
        if (pthread_create(&rv, NULL, jci_rival_thread, NULL) != 0) return 2;
        rival = 1;
    }

    while (!stuck && !gone) {
        int n, got = 0;
        struct timespec ts;
        pthread_mutex_lock(&jci_mx);
        while (!jci_pending) {
            clock_gettime(CLOCK_REALTIME, &ts);
            ts.tv_nsec += 200000000L;
            if (ts.tv_nsec >= 1000000000L) { ts.tv_sec++; ts.tv_nsec -= 1000000000L; }
            pthread_cond_timedwait(&jci_cv, &jci_mx, &ts);
        }
        pthread_mutex_unlock(&jci_mx);
        /* BlueGo's job: drain what Transport_Read gives it */
        while ((n = jci_transport_read(buf, sizeof buf)) > 0) {
            got = 1;
            if (write(out, buf, (size_t)n) < 0) { gone = 1; break; }
        }
        if (n == -2) gone = 1;
        else if (!got && jci_pending) stuck = 1;   /* nobody will clear it now */
    }
    jci_running = 0;
    pthread_join(th, NULL);
    if (rival) {
        pthread_join(rv, NULL);
        fprintf(stderr, "jci: rival asked the uart %lu times\n", jci_rival_rounds);
    }
    close(out);
    close(jci_fd);
    if (stuck) {
        fprintf(stderr, "jci: READER STUCK - pending set, the read returned nothing\n");
        return 3;
    }
    return 0;
}

/* --------------------------------------------- the chip, and the box */

static unsigned char expect[16384];
static unsigned expect_len;
static int chip_fd;

static void chip_send(const unsigned char *p, unsigned n, int for_bds)
{
    if (write(chip_fd, p, n) != (ssize_t)n) printf("chip: short write\n");
    if (for_bds && expect_len + n <= sizeof expect) {
        memcpy(expect + expect_len, p, n);
        expect_len += n;
    }
}

/* packets that are bds's, not answers to the library */
static unsigned theirs_build(unsigned char *s)
{
    unsigned n = 0, i, k;
    for (k = 0; k < 24; k++) {
        if (k % 4 == 3) {                           /* an ACL of bds's */
            unsigned len = 10 + k, h = 0x002a | 0x2000;
            s[n++] = 0x02;
            s[n++] = (unsigned char)(h & 0xff); s[n++] = (unsigned char)(h >> 8);
            s[n++] = (unsigned char)len; s[n++] = 0x00;
            for (i = 0; i < len; i++) s[n++] = (unsigned char)(k * 7 + i);
        } else {
            unsigned plen = 2 + (k % 9);
            s[n++] = 0x04;
            s[n++] = (unsigned char)(0x20 + (k % 5));   /* never 05/0e/0f/13/3e */
            s[n++] = (unsigned char)plen;
            for (i = 0; i < plen; i++) s[n++] = (unsigned char)(k + i);
        }
    }
    return n;
}

static unsigned cc_build(unsigned char *p, unsigned op, unsigned extra)
{
    unsigned i;
    p[0] = 0x04; p[1] = 0x0E; p[2] = (unsigned char)(4 + extra); p[3] = 0x01;
    p[4] = (unsigned char)(op & 0xff); p[5] = (unsigned char)(op >> 8);
    p[6] = 0x00;
    for (i = 0; i < extra; i++) p[7 + i] = (unsigned char)(0x40 + i);
    return 7 + extra;
}

/* A Command Complete carrying an explicit status byte. cc_build's third
 * argument is extra PAYLOAD length, not a status, so refusals need this. */
static unsigned cc_status(unsigned char *p, unsigned op, unsigned char status)
{
    p[0] = 0x04; p[1] = 0x0E; p[2] = 0x04; p[3] = 0x01;
    p[4] = (unsigned char)(op & 0xff); p[5] = (unsigned char)(op >> 8);
    p[6] = status;
    return 7;
}

/* Read Local Extended Features, page 1: the host feature bits. Bit 1 of
 * the first octet is LE Supported (Host) - the bit trip 6 found clear. */
static unsigned extfeat_build(unsigned char *p, unsigned page, int le_host)
{
    unsigned i;
    p[0] = 0x04; p[1] = 0x0E; p[2] = 0x0E; p[3] = 0x01;
    p[4] = 0x04; p[5] = 0x10; p[6] = 0x00;
    p[7] = (unsigned char)page;
    p[8] = 0x01;                                    /* highest page */
    for (i = 0; i < 8; i++) p[9 + i] = 0x00;
    if (page == 1) p[9] = (unsigned char)(0x01 | (le_host ? 0x02 : 0x00));
    return 17;
}

/* Read Local Supported Commands: 64 octets, of which 24-27 are the LE ones */
static unsigned localcmds_build(unsigned char *p)
{
    unsigned i;
    p[0] = 0x04; p[1] = 0x0E; p[2] = 0x44; p[3] = 0x01;
    p[4] = 0x02; p[5] = 0x10; p[6] = 0x00;
    for (i = 0; i < 64; i++) p[7 + i] = 0x00;
    p[7 + 24] = 0xFF; p[7 + 25] = 0xFF;
    p[7 + 26] = 0xFF; p[7 + 27] = 0xFF;
    return 71;
}

/* the refusal itself: Command Disallowed */
static unsigned refuse_build(unsigned char *p, unsigned op)
{
    if (op == 0x200D) {                             /* answers with 0x0F */
        p[0] = 0x04; p[1] = 0x0F; p[2] = 0x04; p[3] = 0x0C;
        p[4] = 0x01; p[5] = (unsigned char)(op & 0xff);
        p[6] = (unsigned char)(op >> 8);
        return 7;
    }
    p[0] = 0x04; p[1] = 0x0E; p[2] = 0x04; p[3] = 0x01;
    p[4] = (unsigned char)(op & 0xff); p[5] = (unsigned char)(op >> 8);
    p[6] = 0x0C;
    return 7;
}

static unsigned cs_build(unsigned char *p, unsigned op)
{
    p[0] = 0x04; p[1] = 0x0F; p[2] = 0x04; p[3] = 0x00; p[4] = 0x01;
    p[5] = (unsigned char)(op & 0xff); p[6] = (unsigned char)(op >> 8);
    return 7;
}

/* the box's name; a TW50 is matched by its name alone, so it has no FFE0 */
static const char *adv_name = "CX5-TEST";

static unsigned adv_build(unsigned char *p)
{
    const char *name = adv_name;
    unsigned char ad[40];
    unsigned a = 0, n = 0, i, nl = (unsigned)strlen(name);
    int tw50 = name[0] == 'V';

    ad[a++] = 0x02; ad[a++] = 0x01; ad[a++] = 0x06;
    if (!tw50) { ad[a++] = 0x03; ad[a++] = 0x03; ad[a++] = 0xE0; ad[a++] = 0xFF; }
    ad[a++] = (unsigned char)(1 + nl); ad[a++] = 0x09;
    memcpy(ad + a, name, nl); a += nl;

    p[n++] = 0x04; p[n++] = 0x3E;
    p[n++] = (unsigned char)(2 + 9 + a + 1);
    p[n++] = 0x02; p[n++] = 0x01;
    p[n++] = 0x00;                                  /* connectable */
    p[n++] = 0x00;                                  /* public address */
    for (i = 0; i < 6; i++) p[n++] = (unsigned char)(0xb0 + i);
    p[n++] = (unsigned char)a;
    memcpy(p + n, ad, a); n += a;
    p[n++] = 0xc6;                                  /* rssi -58 */
    return n;
}

static unsigned conn_complete_build(unsigned char *p)
{
    unsigned i;
    p[0] = 0x04; p[1] = 0x3E; p[2] = 0x13; p[3] = 0x01;
    p[4] = 0x00;                                    /* status ok */
    p[5] = (unsigned char)(OUR_H & 0xff); p[6] = (unsigned char)(OUR_H >> 8);
    p[7] = 0x00; p[8] = 0x00;
    for (i = 0; i < 6; i++) p[9 + i] = (unsigned char)(0xb0 + i);
    p[15] = 0x50; p[16] = 0x00; p[17] = 0x00; p[18] = 0x00;
    p[19] = 0xf4; p[20] = 0x01; p[21] = 0x00;
    return 22;
}

/* an ATT PDU from the box, wrapped in L2CAP and ACL */
static void box_att(const unsigned char *pdu, unsigned n)
{
    unsigned char b[64];
    unsigned h = OUR_H | 0x2000, i;
    b[0] = 0x02;
    b[1] = (unsigned char)(h & 0xff); b[2] = (unsigned char)(h >> 8);
    b[3] = (unsigned char)((n + 4) & 0xff); b[4] = (unsigned char)((n + 4) >> 8);
    b[5] = (unsigned char)(n & 0xff); b[6] = (unsigned char)(n >> 8);
    b[7] = 0x04; b[8] = 0x00;
    for (i = 0; i < n; i++) b[9 + i] = pdu[i];
    chip_send(b, n + 9, 0);                         /* ours, never bds's */
}

/* Where POLL_CAP earns its keep. On a BLOCKING fd the hook may wait inside
 * read(), because bds's own read would have waited too - but only briefly,
 * or our state machine stops being ticked and our own timeouts never fire.
 * Here the chip answers the boot, lets us arm and send our first command,
 * and then goes completely silent. The CC timeout (3 s) must still abort us
 * and hand the stream back. Raise the cap to our full deadline and this
 * check fails: nothing ticks, so nothing aborts. */
static void test_quiet_blocking(const char *so, const char *child_exe,
                                const unsigned char *boot, unsigned bootlen)
{
    int mfd = -1, sfd = -1, found = 0;
    char sname[128], logp[] = "/tmp/v3-quiet.log", outp[] = "/tmp/v3-quiet.bin";
    pid_t pid;
    int i;

    unlink(logp);
    if (openpty(&mfd, &sfd, sname, NULL, NULL) != 0) {
        ck(0, "a quiet radio still lets our own timeout fire (no pty)");
        return;
    }
    {
        struct termios t;
        if (tcgetattr(sfd, &t) == 0) { cfmakeraw(&t); tcsetattr(sfd, TCSANOW, &t); }
        if (tcgetattr(mfd, &t) == 0) { cfmakeraw(&t); tcsetattr(mfd, TCSANOW, &t); }
    }
    pid = fork();
    if (pid == 0) {
        close(mfd);
        setenv("LD_PRELOAD", so, 1);
        setenv("TPMS_UART", sname, 1);
        setenv("TPMS_LOG", logp, 1);
        setenv("TPMS_V3_ARMMS", "400", 1);
        setenv("TPMS_V3_QUIETMS", "120", 1);
        setenv("TPMS_V3_STOP", "query", 1);
        /* its own fifo path: this child is killed, and the shared fifo
         * would lose its last writer, so the reader draining it for the
         * main test below would see EOF and give up */
        setenv("TPMS_FIFO", "/tmp/v3-quiet.fifo", 1);
        execl(child_exe, child_exe, "child", outp, (char *)NULL);
        _exit(2);
    }
    close(sfd);
    /* bds boot traffic, then the reply to bds own command: we deliberately
     * stay silent while bds is waiting for one (inj_armed checks
     * bds_outstanding), so without this we would never even arm. */
    if (write(mfd, boot, bootlen) < 0) { /* best effort */ }
    {
        unsigned char cc[16];
        unsigned n = cc_build(cc, 0x0c1a, 0);
        usleep(50000);
        if (write(mfd, cc, n) < 0) { /* best effort */ }
    }                                   /* and now: complete silence */

    /* 6 s is twice the CC timeout: long enough to be sure, short enough that
     * a 60 s wait inside read() cannot sneak past it */
    for (i = 0; i < 120 && !found; i++) {
        struct pollfd pf;
        char buf[512];
        int fd;
        pf.fd = mfd; pf.events = POLLIN; pf.revents = 0;
        if (poll(&pf, 1, 50) > 0 && (pf.revents & POLLIN)) {
            if (read(mfd, buf, sizeof buf) <= 0) break;  /* drained, never answered */
        }
        fd = open(logp, O_RDONLY);
        if (fd >= 0) {                  /* the whole log: ABORT is at its end */
            static char all[65536];
            size_t got = 0;
            ssize_t n;
            while (got < sizeof all - 1
                   && (n = read(fd, all + got, sizeof all - 1 - got)) > 0)
                got += (size_t)n;
            close(fd);
            all[got] = 0;
            if (strstr(all, "ABORT")) found = 1;
        }
    }
    kill(pid, SIGKILL);
    waitpid(pid, NULL, 0);
    close(mfd);
    ck(found, "a quiet radio still lets our own timeout fire on a blocking fd");
    if (!found)
        printf("     (no ABORT within 6 s: the hook stopped being ticked)\n");
}

/* The runaway-read guard. If the stream were endlessly ours and never
 * bds's, a read on a BLOCKING fd would never come back - the hook would
 * keep swallowing and looping for ever. The guard gives up after
 * swallow_max such reads, stops filtering and hands bds the stream.
 * Driving 2000 all-ours reads from outside would mean 2000 trickled
 * writes, so TPMS_V3_SWALLOW lowers the limit for this test. The chip
 * here answers every command and then trickles advertising reports -
 * all of them ours - one small write at a time, for ever. */
static void test_runaway_reads(const char *so, const char *child_exe,
                               const unsigned char *boot, unsigned bootlen)
{
    int mfd = -1, sfd = -1, found = 0;
    char sname[128];
    const char *logp = "/tmp/v3-runaway.log";
    const char *outp = "/tmp/v3-runaway.bin";
    unsigned char rx[1024];
    unsigned rxn = 0;
    pid_t pid;
    int i, scanning = 0;

    unlink(logp);
    if (openpty(&mfd, &sfd, sname, NULL, NULL) != 0) {
        ck(0, "the runaway-read guard hands the stream back (no pty)");
        return;
    }
    {
        struct termios t;
        if (tcgetattr(sfd, &t) == 0) { cfmakeraw(&t); tcsetattr(sfd, TCSANOW, &t); }
        if (tcgetattr(mfd, &t) == 0) { cfmakeraw(&t); tcsetattr(mfd, TCSANOW, &t); }
    }
    pid = fork();
    if (pid == 0) {
        close(mfd);
        setenv("LD_PRELOAD", so, 1);
        setenv("TPMS_UART", sname, 1);
        setenv("TPMS_LOG", logp, 1);
        setenv("TPMS_V3_ARMMS", "300", 1);
        setenv("TPMS_V3_QUIETMS", "100", 1);
        setenv("TPMS_V3_SCANMS", "60000", 1);      /* stay in the scan */
        setenv("TPMS_V3_STOP", "scan", 1);
        setenv("TPMS_V3_SWALLOW", "20", 1);        /* reachable from here */
        setenv("TPMS_FIFO", "/tmp/v3-runaway.fifo", 1);
        execl(child_exe, child_exe, "child", outp, (char *)NULL);
        _exit(2);
    }
    close(sfd);
    if (write(mfd, boot, bootlen) < 0) { /* best effort */ }

    for (i = 0; i < 1200 && !found; i++) {
        struct pollfd pf;
        unsigned char adv[64];
        char all[65536];
        int fd;

        /* answer anything the library asks, so it gets as far as scanning */
        pf.fd = mfd; pf.events = POLLIN; pf.revents = 0;
        if (poll(&pf, 1, 5) > 0 && (pf.revents & POLLIN)) {
            ssize_t n = read(mfd, rx + rxn, sizeof rx - rxn);
            if (n > 0) rxn += (unsigned)n;
            while (rxn >= 4 && rx[0] == 0x01 && rxn >= 4u + rx[3]) {
                unsigned flen = 4u + rx[3];
                unsigned op = (unsigned)rx[1] | ((unsigned)rx[2] << 8);
                unsigned char cc[72];
                unsigned cl;
                if (op == 0x1004) cl = extfeat_build(cc, 1, 1);
                else if (op == 0x1002) cl = localcmds_build(cc);
                else cl = cc_build(cc, op, op == 0x2002 ? 3 : (op == 0x2003 ? 8 : 0));
                if (write(mfd, cc, cl) < 0) { /* best effort */ }
                /* reports only count as ours once the scan is on, and the
                 * scan can only start while bds is quiet - so stay silent
                 * until we have seen it switched on */
                if (op == 0x200C && flen >= 6 && rx[4] == 0x01) scanning = 1;
                rxn -= flen;
                memmove(rx, rx + flen, rxn);
            }
        }
        /* then trickle reports that are ours and match nothing */
        if (scanning) {
            unsigned al = adv_build(adv);
            adv[12] = 0xa0 + (unsigned char)(i & 0x0f);   /* a different address */
            if (write(mfd, adv, al) < 0) { /* best effort */ }
        }
        usleep(5000);

        fd = open(logp, O_RDONLY);
        if (fd >= 0) {
            size_t got = 0;
            ssize_t n;
            while (got < sizeof all - 1
                   && (n = read(fd, all + got, sizeof all - 1 - got)) > 0)
                got += (size_t)n;
            close(fd);
            all[got] = 0;
            if (strstr(all, "ran away")) found = 1;
        }
    }
    kill(pid, SIGKILL);
    waitpid(pid, NULL, 0);
    close(mfd);
    ck(found, "an endlessly-ours stream makes the hook give up, not hang");
    if (!found)
        printf("     (no give-up in 3 s of all-ours reads: the read may never return)\n");
}

/* Trip 6, on this PC. The chip refuses every LE command with 0x0C because
 * the host has never switched LE on, and TPMS_V3_LEHOST=0 says we must not
 * switch it on either. The library has to stop at the first refusal and the
 * log has to say what it was and what would fix it - that is the whole value
 * of a read-only trip. */
static void test_le_refused(const char *so, const char *child_exe,
                            const unsigned char *boot, unsigned bootlen)
{
    int mfd = -1, sfd = -1, saw_abort = 0, saw_bit = 0, saw_knob = 0, wrote = 0;
    char sname[128];
    const char *logp = "/tmp/v3-lerefuse.log";
    unsigned char rx[2048];
    unsigned rxn = 0;
    pid_t pid;
    int i;

    unlink(logp);
    if (openpty(&mfd, &sfd, sname, NULL, NULL) != 0) {
        ck(0, "a refused LE command is explained in the log (no pty)");
        return;
    }
    {
        struct termios t;
        if (tcgetattr(sfd, &t) == 0) { cfmakeraw(&t); tcsetattr(sfd, TCSANOW, &t); }
        if (tcgetattr(mfd, &t) == 0) { cfmakeraw(&t); tcsetattr(mfd, TCSANOW, &t); }
    }
    pid = fork();
    if (pid == 0) {
        close(mfd);
        setenv("LD_PRELOAD", so, 1);
        setenv("TPMS_UART", sname, 1);
        setenv("TPMS_LOG", logp, 1);
        setenv("TPMS_V3_ARMMS", "400", 1);
        setenv("TPMS_V3_QUIETMS", "120", 1);
        setenv("TPMS_V3_STOP", "query", 1);
        setenv("TPMS_V3_LEHOST", "0", 1);          /* hands off the chip */
        setenv("TPMS_FIFO", "/tmp/v3-lerefuse.fifo", 1);
        execl(child_exe, child_exe, "child", "/tmp/v3-lerefuse.bin",
              (char *)NULL);
        _exit(2);
    }
    close(sfd);
    if (write(mfd, boot, bootlen) < 0) { /* best effort */ }

    for (i = 0; i < 1200 && !saw_abort; i++) {
        struct pollfd pf;
        char all[65536];
        int fd;

        pf.fd = mfd; pf.events = POLLIN; pf.revents = 0;
        if (poll(&pf, 1, 5) > 0 && (pf.revents & POLLIN)) {
            ssize_t n = read(mfd, rx + rxn, sizeof rx - rxn);
            if (n > 0) rxn += (unsigned)n;
            while (rxn >= 4 && rx[0] == 0x01 && rxn >= 4u + rx[3]) {
                unsigned flen = 4u + rx[3];
                unsigned op = (unsigned)rx[1] | ((unsigned)rx[2] << 8);
                unsigned char cc[72];
                unsigned cl;
                if (op == 0x1004) cl = extfeat_build(cc, rx[3] ? rx[4] : 0, 0);
                else if (op == 0x1002) cl = localcmds_build(cc);
                else if (op == 0x0c6d) { wrote = 1; cl = cc_build(cc, op, 0); }
                else if ((op & 0xfc00) == 0x2000) cl = refuse_build(cc, op);
                else cl = cc_build(cc, op, 0);     /* bds's own, answered */
                if (write(mfd, cc, cl) < 0) { /* best effort */ }
                rxn -= flen;
                memmove(rx, rx + flen, rxn);
            }
        }

        fd = open(logp, O_RDONLY);
        if (fd >= 0) {
            size_t got = 0;
            ssize_t n;
            while (got < sizeof all - 1
                   && (n = read(fd, all + got, sizeof all - 1 - got)) > 0)
                got += (size_t)n;
            close(fd);
            all[got] = 0;
            if (strstr(all, "LE host support bit: 0")) saw_bit = 1;
            if (strstr(all, "leaving LE host support alone")) saw_knob = 1;
            if (strstr(all, "ABORT")) saw_abort = 1;
        }
    }
    kill(pid, SIGKILL);
    waitpid(pid, NULL, 0);
    close(mfd);

    ck(saw_bit, "a read-only run reads the chip's LE host support bit");
    ck(!wrote, "a read-only run never writes LE host support");
    ck(saw_abort, "a refused LE command stops the run");
    ck(saw_knob, "the log says it left the chip's LE setting alone");
}

/* The trips' own shape, against the bds reader above: the library asks its
 * questions, and afterwards bds must still be reading the radio. Trip 13
 * (10 Oct 2026, on-btsone) is why: the chip said yes at 88 s, and five
 * minutes later the phone tried to connect, bds's commands went
 * unanswered, and bds aborted on "HCI Failure Event". */
static int jci_test_rival;

static void test_jci_reader(const char *so, const char *child_exe,
                            const unsigned char *boot, unsigned bootlen,
                            int mode1, int oneshot, const char *what)
{
    int mfd = -1, sfd = -1, done = 0, after_sent = 0, quiet = 0, status = 0;
    int le_host = 0, asked = 0;
    char sname[128];
    const char *logp = "/tmp/v3-jci.log", *outp = "/tmp/v3-jci.bin";
    unsigned char rx[2048], want[8192];
    unsigned rxn = 0, wantn = 0;
    pid_t pid;
    int i;
    char label[200];

    unlink(logp);
    unlink(outp);
    if (openpty(&mfd, &sfd, sname, NULL, NULL) != 0) {
        ck(0, "jci reader: no pty");
        return;
    }
    {
        struct termios t;
        if (tcgetattr(sfd, &t) == 0) { cfmakeraw(&t); tcsetattr(sfd, TCSANOW, &t); }
        if (tcgetattr(mfd, &t) == 0) { cfmakeraw(&t); tcsetattr(mfd, TCSANOW, &t); }
    }
    pid = fork();
    if (pid == 0) {
        close(mfd);
        setenv("LD_PRELOAD", so, 1);
        setenv("TPMS_UART", sname, 1);
        setenv("TPMS_LOG", logp, 1);
        setenv("TPMS_V3_ARMMS", "400", 1);
        setenv("TPMS_V3_QUIETMS", "120", 1);
        setenv("TPMS_V3_STOP", "query", 1);
        if (oneshot) {
            setenv("TPMS_V3_LEFIRST", "1", 1);
            setenv("TPMS_V3_ONESHOT", "1", 1);
        }
        setenv("TPMS_TEST_JCIMODE", mode1 ? "1" : "0", 1);
        setenv("TPMS_TEST_JCIRIVAL", jci_test_rival ? "1" : "0", 1);
        setenv("TPMS_FIFO", "/tmp/v3-jci.fifo", 1);
        execl(child_exe, child_exe, "jci", outp, (char *)NULL);
        _exit(2);
    }
    close(sfd);
    if (write(mfd, boot, bootlen) < 0) { /* best effort */ }
    memcpy(want, boot, bootlen);
    wantn = bootlen;

    for (i = 0; i < 1500 && quiet < 60; i++) {
        struct pollfd pf;
        if (after_sent) quiet++;
        pf.fd = mfd; pf.events = POLLIN; pf.revents = 0;
        if (poll(&pf, 1, 5) > 0 && (pf.revents & POLLIN)) {
            ssize_t n = read(mfd, rx + rxn, sizeof rx - rxn);
            if (n > 0) rxn += (unsigned)n;
            while (rxn >= 4 && rx[0] == 0x01 && rxn >= 4u + rx[3]) {
                unsigned flen = 4u + rx[3];
                unsigned op = (unsigned)rx[1] | ((unsigned)rx[2] << 8);
                unsigned char cc[72];
                unsigned cl;
                int bds = 0;
                if (op == 0x1004) { asked++; cl = extfeat_build(cc, rx[3] ? rx[4] : 0, le_host); }
                else if (op == 0x1002) { asked++; cl = localcmds_build(cc); }
                else if (op == 0x0c6d) { asked++; le_host = rx[4] ? 1 : 0; cl = cc_build(cc, op, 0); }
                else if ((op & 0xfc00) == 0x2000) {
                    asked++;
                    cl = cc_build(cc, op, op == 0x2002 ? 3 : (op == 0x2003 ? 8 : 0));
                }
                else { bds = 1; cl = cc_build(cc, op, 0); }  /* bds's own */
                if (write(mfd, cc, cl) < 0) { /* best effort */ }
                if (bds && wantn + cl <= sizeof want) {
                    memcpy(want + wantn, cc, cl);
                    wantn += cl;
                }
                rxn -= flen;
                memmove(rx, rx + flen, rxn);
            }
        }
        if (!done && (i % 10) == 0) {
            char all[65536];
            int fd = open(logp, O_RDONLY);
            if (fd >= 0) {
                size_t got = 0;
                ssize_t n;
                while (got < sizeof all - 1
                       && (n = read(fd, all + got, sizeof all - 1 - got)) > 0)
                    got += (size_t)n;
                close(fd);
                all[got] = 0;
                if (strstr(all, "TPMS V3 RESULT") || strstr(all, "ABORT")) done = 1;
            }
        }
        /* the library is finished: now the radio talks to bds again, the
         * way the phone's connection attempt did on trip 13 */
        if (done && !after_sent) {
            usleep(100000);
            if (write(mfd, boot, bootlen) < 0) { /* best effort */ }
            if (wantn + bootlen <= sizeof want) {
                memcpy(want + wantn, boot, bootlen);
                wantn += bootlen;
            }
            after_sent = 1;
        }
    }
    close(mfd);
    for (i = 0; i < 300; i++) {                  /* up to 3 s to wind down */
        if (waitpid(pid, &status, WNOHANG) == pid) break;
        usleep(10000);
    }
    if (i == 300) { kill(pid, SIGKILL); waitpid(pid, &status, 0); status = -1; }

    snprintf(label, sizeof label, "%s: the library finished its questions (%d asked)",
             what, asked);
    ck(done && asked >= (oneshot ? 1 : 5), label);
    snprintf(label, sizeof label, "%s: bds's reader never got stuck", what);
    ck(status != -1 && WIFEXITED(status) && WEXITSTATUS(status) == 0, label);
    {
        unsigned char got[8192];
        int fd = open(outp, O_RDONLY);
        ssize_t n = fd >= 0 ? read(fd, got, sizeof got) : -1;
        if (fd >= 0) close(fd);
        snprintf(label, sizeof label,
                 "%s: bds received everything, before and after", what);
        ck(n == (ssize_t)wantn && memcmp(got, want, wantn) == 0, label);
        if (n != (ssize_t)wantn)
            printf("     (expected %u bytes, got %ld)\n", wantn, (long)n);
    }
}

/* ------------------------------------------- the BLE service-pack swap
 *
 * bds reads its radio init script from the path in BdsConfiguration.xml.
 * Mazda's has no BLE firmware in it; the spliced one does. The library
 * hands bds the spliced file from inside open(), so nothing on the
 * read-only rootfs changes. Three things have to hold:
 *
 *   - with the swap armed, bds really reads OUR bytes
 *   - if our file cannot be opened, bds reads MAZDA'S - stock, not nothing
 *   - opening the wideband-speech add-on stands us down, because that
 *     download overwrites the RAM the BLE core lives in
 */
static int run_child_bts(void)
{
    const char *patch = getenv("TPMS_V3_PATCH");
    const char *wbs   = getenv("TPMS_V3_WBS");
    const char *out   = getenv("TPMS_V3_OUT");
    const char *via   = getenv("TPMS_V3_VIA");
    int use_fopen = !via || strcmp(via, "fopen") == 0;
    char buf[512];
    ssize_t n = -1;
    int o;

    if (!patch || !wbs || !out) return 2;

    /* The car reads the service pack with fopen() - libjcibds.so, which
     * holds patchFile=, imports fopen and fclose and nothing else. The
     * open() variant is kept so both doors stay covered. */
    if (use_fopen) {
        FILE *f = fopen(patch, "rb");
        if (!f) return 3;
        n = (ssize_t)fread(buf, 1, sizeof buf, f);
        fclose(f);
    } else {
        int fd = open(patch, O_RDONLY);
        if (fd < 0) return 3;
        n = read(fd, buf, sizeof buf);
        close(fd);
    }

    o = open(out, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (o < 0) return 4;
    if (n > 0 && write(o, buf, (size_t)n) < 0) { /* best effort */ }
    close(o);

    if (use_fopen) {                 /* the stand-down trigger */
        FILE *f = fopen(wbs, "rb");
        if (f) fclose(f);
    } else {
        int fd = open(wbs, O_RDONLY);
        if (fd >= 0) close(fd);
    }
    return 0;
}

static void put_file(const char *path, const char *text)
{
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) return;
    if (write(fd, text, strlen(text)) < 0) { /* best effort */ }
    close(fd);
}

static int file_has(const char *path, const char *needle)
{
    char buf[65536];
    size_t got = 0;
    ssize_t n;
    int fd = open(path, O_RDONLY);
    if (fd < 0) return 0;
    while (got < sizeof buf - 1
           && (n = read(fd, buf + got, sizeof buf - 1 - got)) > 0)
        got += (size_t)n;
    close(fd);
    buf[got] = 0;
    return strstr(buf, needle) != NULL;
}

static void bts_run(const char *so, const char *child_exe, const char *splice,
                    const char *via)
{
    pid_t pid = fork();
    if (pid == 0) {
        setenv("TPMS_V3_VIA", via, 1);
        setenv("LD_PRELOAD", so, 1);
        setenv("TPMS_UART", "/tmp/v3-bts-nouart", 1);
        setenv("TPMS_LOG", "/tmp/v3-bts.log", 1);
        setenv("TPMS_FIFO", "/tmp/v3-bts.fifo", 1);
        setenv("TPMS_V3_PATCH", "/tmp/v3-bts-stock.bts", 1);
        setenv("TPMS_V3_WBS", "/tmp/v3-bts-wbs.bts", 1);
        setenv("TPMS_V3_OUT", "/tmp/v3-bts-got.bin", 1);
        if (splice) setenv("TPMS_V3_BTS", splice, 1);
        else unsetenv("TPMS_V3_BTS");
        execl(child_exe, child_exe, "btschild", (char *)NULL);
        _exit(2);
    }
    waitpid(pid, NULL, 0);
}

static void bts_one_door(const char *so, const char *child_exe,
                         const char *via)
{
    const char *log = "/tmp/v3-bts.log";
    const char *got = "/tmp/v3-bts-got.bin";
    char what[96];

    /* 1. armed, and our file is there */
    unlink(log); unlink(got);
    bts_run(so, child_exe, "/tmp/v3-bts-spliced.bts", via);
    snprintf(what, sizeof what,
             "via %s: bds reads the spliced service pack", via);
    ck(file_has(got, "SPLICED-WITH-BLE-ADDON"), what);
    snprintf(what, sizeof what, "via %s: the log names the file bds got", via);
    ck(file_has(log, "bts swap: bds is reading"), what);

    /* 2. armed, but our file is gone: stock, not nothing */
    unlink(log); unlink(got);
    bts_run(so, child_exe, "/tmp/v3-bts-missing.bts", via);
    snprintf(what, sizeof what,
             "via %s: an unreadable splice falls through to stock", via);
    ck(file_has(got, "MAZDA-STOCK-SERVICE-PACK"), what);
    snprintf(what, sizeof what, "via %s: the log says the swap failed", via);
    ck(file_has(log, "bts swap FAILED, serving stock"), what);

    /* 3. not armed at all */
    unlink(log); unlink(got);
    bts_run(so, child_exe, NULL, via);
    snprintf(what, sizeof what,
             "via %s: with the swap off, bds reads the car's own pack", via);
    ck(file_has(got, "MAZDA-STOCK-SERVICE-PACK"), what);

    /* 4. the wideband-speech add-on stands us down, either way in */
    snprintf(what, sizeof what,
             "via %s: the wideband-speech add-on stands us down", via);
    ck(file_has(log, "wbs patch opened")
       && file_has(log, "standing down before the download"), what);
}

static void test_bts_swap(const char *so, const char *child_exe)
{
    const char *log = "/tmp/v3-bts.log";

    put_file("/tmp/v3-bts-stock.bts", "MAZDA-STOCK-SERVICE-PACK");
    put_file("/tmp/v3-bts-spliced.bts", "SPLICED-WITH-BLE-ADDON");
    put_file("/tmp/v3-bts-wbs.bts", "AVPR-WIDEBAND-SPEECH");

    /* fopen is the door the car actually uses; open is covered too, because
     * a path filtered one way and not the other is how a trip comes back
     * unable to say what it tested. */
    bts_one_door(so, child_exe, "fopen");
    bts_one_door(so, child_exe, "open");

    ck(file_has(log, "bts swap: off"), "the banner says when the swap is off");
    unlink(log);
    bts_run(so, child_exe, "/tmp/v3-bts-spliced.bts", "fopen");
    ck(file_has(log, "bts swap armed"), "the banner says when it is armed");
}

/* The two refusals of TI's LE Enable mean opposite things, and the report
 * sends the owner home on one and on to the next experiment on the other.
 * 0x01 is "this ROM has never heard of the command"; 0x0C is "not in this
 * state", which is expected, because TI's script sends it during init and
 * we send it afterwards. Getting these the wrong way round would either
 * waste a drive or end the project early. */
static void test_vsle_refusals(const char *so, const char *child_exe,
                               const unsigned char *boot, unsigned bootlen,
                               unsigned char status, const char *want,
                               const char *what)
{
    int mfd = -1, sfd = -1, saw = 0, done = 0;
    char sname[128];
    const char *logp = "/tmp/v3-vsle.log";
    unsigned char rx[2048];
    unsigned rxn = 0;
    pid_t pid;
    int i;

    unlink(logp);
    if (openpty(&mfd, &sfd, sname, NULL, NULL) != 0) { ck(0, what); return; }
    {
        struct termios t;
        if (tcgetattr(sfd, &t) == 0) { cfmakeraw(&t); tcsetattr(sfd, TCSANOW, &t); }
        if (tcgetattr(mfd, &t) == 0) { cfmakeraw(&t); tcsetattr(mfd, TCSANOW, &t); }
    }
    pid = fork();
    if (pid == 0) {
        close(mfd);
        setenv("LD_PRELOAD", so, 1);
        setenv("TPMS_UART", sname, 1);
        setenv("TPMS_LOG", logp, 1);
        setenv("TPMS_V3_ARMMS", "400", 1);
        setenv("TPMS_V3_QUIETMS", "120", 1);
        setenv("TPMS_V3_STOP", "query", 1);
        setenv("TPMS_V3_VSLE", "1", 1);
        setenv("TPMS_FIFO", "/tmp/v3-vsle.fifo", 1);
        execl(child_exe, child_exe, "child", "/tmp/v3-vsle.bin", (char *)NULL);
        _exit(2);
    }
    close(sfd);
    if (write(mfd, boot, bootlen) < 0) { /* best effort */ }

    for (i = 0; i < 1200 && !done; i++) {
        struct pollfd pf;
        char all[65536];
        int fd;
        pf.fd = mfd; pf.events = POLLIN; pf.revents = 0;
        if (poll(&pf, 1, 5) > 0 && (pf.revents & POLLIN)) {
            ssize_t n = read(mfd, rx + rxn, sizeof rx - rxn);
            if (n > 0) rxn += (unsigned)n;
            while (rxn >= 4 && rx[0] == 0x01 && rxn >= 4u + rx[3]) {
                unsigned flen = 4u + rx[3];
                unsigned op = (unsigned)rx[1] | ((unsigned)rx[2] << 8);
                unsigned char cc[72];
                unsigned cl;
                if (op == 0x1004) cl = extfeat_build(cc, rx[3] ? rx[4] : 0, 0);
                else if (op == 0x1002) cl = localcmds_build(cc);
                else if (op == 0xfd5b) cl = cc_status(cc, op, status);
                else cl = cc_build(cc, op, 0);
                if (write(mfd, cc, cl) < 0) { /* best effort */ }
                rxn -= flen;
                memmove(rx, rx + flen, rxn);
            }
        }
        fd = open(logp, O_RDONLY);
        if (fd >= 0) {
            size_t got = 0;
            ssize_t n;
            while (got < sizeof all - 1
                   && (n = read(fd, all + got, sizeof all - 1 - got)) > 0)
                got += (size_t)n;
            close(fd);
            all[got] = 0;
            if (strstr(all, want)) saw = 1;
            if (strstr(all, "ABORT")) done = 1;
        }
    }
    kill(pid, SIGKILL);
    waitpid(pid, NULL, 0);
    close(mfd);
    ck(saw, what);
}


/* ===================== a whole service-pack download ======================
 *
 * The one thing the interposer has never seen is what an on-bts boot really
 * does: bds reads a 54 kB script and pushes ~267 commands and ~34 kB at the
 * chip in one burst, every reply coming back, all of it through our read and
 * write hooks. Buffers, framing and the "is this ours?" decision all meet
 * traffic they have never met.
 *
 * So: a fake bds that downloads a real-shaped script (the same command count
 * and the same 255-byte maximum payload as the car's own), a fake chip that
 * checks every byte it receives against what the script says, and the
 * library in between doing the swap.
 */
#define DL_CMDS 267

/* A script shaped like the spliced one: 267 commands, mostly large patch
 * writes, a scatter of tiny ones, and a 0xFD5B among them. */
static unsigned bts_make(const char *path, const char *marker)
{
    static unsigned char buf[90000];
    unsigned o, i;
    memcpy(buf, "BTSB", 4);
    buf[4] = 1; buf[5] = buf[6] = buf[7] = 0;
    memset(buf + 8, 0, 24);
    o = 32;
    {
        unsigned n = (unsigned)strlen(marker) + 1;
        buf[o] = 6; buf[o+1] = 0;
        buf[o+2] = (unsigned char)n; buf[o+3] = 0;
        memcpy(buf + o + 4, marker, n);
        o += 4 + n;
    }
    for (i = 0; i < DL_CMDS; i++) {
        unsigned plen = (i % 17 == 0) ? 5 : 251;
        unsigned op = (i == 1) ? 0xfd5b : 0xff05;
        unsigned n = 4 + plen, j;
        buf[o] = 1; buf[o+1] = 0;
        buf[o+2] = (unsigned char)(n & 0xff);
        buf[o+3] = (unsigned char)(n >> 8);
        buf[o+4] = 0x01;
        buf[o+5] = (unsigned char)(op & 0xff);
        buf[o+6] = (unsigned char)(op >> 8);
        buf[o+7] = (unsigned char)plen;
        for (j = 0; j < plen; j++) buf[o+8+j] = (unsigned char)(i * 7 + j);
        o += 4 + n;
        buf[o] = 2; buf[o+1] = 0; buf[o+2] = 8; buf[o+3] = 0;
        memset(buf + o + 4, 0, 8);
        o += 12;
    }
    {
        int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (fd >= 0) {
            if (write(fd, buf, o) < 0) { /* best effort */ }
            close(fd);
        }
    }
    return o;
}

/* the fake bds: fopen the script (ours, if the swap works), then push every
 * command at the chip and wait for each reply, as a downloader does */
static int run_child_btsdl(void)
{
    const char *patch = getenv("TPMS_V3_PATCH");
    const char *uart = getenv("TPMS_UART");
    const char *out = getenv("TPMS_V3_OUT");
    unsigned char *img;
    long sz;
    int u, o, sent = 0;
    unsigned off;
    FILE *f;
    struct termios t;
    const char *dls = getenv("TPMS_TEST_DLSELECT");
    int sel = dls && dls[0] == '1';

    if (!patch || !uart || !out) return 2;
    f = fopen(patch, "rb");
    if (!f) return 3;
    fseek(f, 0, SEEK_END); sz = ftell(f); fseek(f, 0, SEEK_SET);
    img = malloc((size_t)sz);
    if (!img || fread(img, 1, (size_t)sz, f) != (size_t)sz) { fclose(f); return 4; }
    fclose(f);

    u = open(uart, O_RDWR | O_NOCTTY | (sel ? O_NONBLOCK : 0));
    if (u < 0) { free(img); return 5; }
    if (tcgetattr(u, &t) == 0) { cfmakeraw(&t); tcsetattr(u, TCSANOW, &t); }

    off = 32;
    while (off + 4 <= (unsigned)sz) {
        unsigned ty = (unsigned)img[off] | ((unsigned)img[off+1] << 8);
        unsigned n  = (unsigned)img[off+2] | ((unsigned)img[off+3] << 8);
        const unsigned char *d = img + off + 4;
        off += 4 + n;
        if (ty != 1) continue;
        if (write(u, d, n) < 0) break;
        sent++;
        if (sel) {
            /* bds's own way (libjcibaseband, read off the binary): wait
             * for the uart in select() - 100 ms, BDS_Transport_WaitHciEvent's
             * timeout - then read_hci_event: one byte of packet type, the
             * two header bytes, then the payload, each read required to
             * return something. A select() that says "readable" when the
             * next read has nothing fails the download right here. */
            unsigned char r[300];
            unsigned g = 0, plen;
            fd_set rs;
            struct timeval tv;
            ssize_t k;
            FD_ZERO(&rs);
            FD_SET(u, &rs);
            tv.tv_sec = 0; tv.tv_usec = 100000;
            if (select(u + 1, &rs, NULL, NULL, &tv) != 1) break;
            if (read(u, r, 1) != 1 || r[0] != 0x04) break;
            g = 1;
            while (g < 3) {
                k = read(u, r + g, 3 - g);
                if (k <= 0) break;
                g += (unsigned)k;
            }
            if (g < 3) break;
            plen = r[2];
            while (g < 3 + plen) {
                k = read(u, r + g, 3 + plen - g);
                if (k <= 0) break;
                g += (unsigned)k;
            }
            if (g < 3 + plen || plen < 4) break;
            continue;
        }
        {
            unsigned char r[300];
            unsigned g = 0;
            int spins = 0;
            while (g < 7 && spins++ < 400) {
                struct pollfd pf;
                pf.fd = u; pf.events = POLLIN; pf.revents = 0;
                if (poll(&pf, 1, 10) > 0 && (pf.revents & POLLIN)) {
                    ssize_t k = read(u, r + g, sizeof r - g);
                    if (k > 0) g += (unsigned)k;
                }
            }
            if (g < 7) break;
        }
    }
    free(img);
    close(u);
    o = open(out, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (o >= 0) {
        char line[64];
        int ln = snprintf(line, sizeof line, "sent=%d size=%ld\n", sent, sz);
        if (write(o, line, (size_t)ln) < 0) { /* best effort */ }
        close(o);
    }
    return 0;
}

static void test_bts_download(const char *so, const char *child_exe, int sel)
{
    const char *stock = "/tmp/v3-dl-stock.bts";
    const char *spliced = "/tmp/v3-dl-spliced.bts";
    const char *got = "/tmp/v3-dl-got.txt";
    static unsigned char want[90000];
    unsigned wantlen, woff;
    int mfd = -1, sfd = -1;
    char sname[128];
    pid_t pid;
    int i, seen = 0, mismatch = 0, badlen = 0, biggest = 0;
    unsigned char rx[4096];
    unsigned rxn = 0;

    bts_make(stock, "# STOCK");
    wantlen = bts_make(spliced, "# SPLICED");
    {
        int fd = open(spliced, O_RDONLY);
        if (fd < 0 || read(fd, want, wantlen) != (ssize_t)wantlen) {
            ck(0, "a service pack downloads through the interposer (setup)");
            return;
        }
        close(fd);
    }

    unlink(got);
    unlink("/tmp/v3-dl.log");
    if (openpty(&mfd, &sfd, sname, NULL, NULL) != 0) {
        ck(0, "a service pack downloads through the interposer (no pty)");
        return;
    }
    {
        struct termios t;
        if (tcgetattr(sfd, &t) == 0) { cfmakeraw(&t); tcsetattr(sfd, TCSANOW, &t); }
        if (tcgetattr(mfd, &t) == 0) { cfmakeraw(&t); tcsetattr(mfd, TCSANOW, &t); }
    }
    pid = fork();
    if (pid == 0) {
        close(mfd);
        setenv("LD_PRELOAD", so, 1);
        setenv("TPMS_TEST_DLSELECT", sel ? "1" : "0", 1);
        setenv("TPMS_UART", sname, 1);
        setenv("TPMS_LOG", "/tmp/v3-dl.log", 1);
        setenv("TPMS_FIFO", "/tmp/v3-dl.fifo", 1);
        setenv("TPMS_V3_PATCH", stock, 1);
        setenv("TPMS_V3_WBS", "/tmp/v3-dl-wbs.bts", 1);
        setenv("TPMS_V3_BTS", spliced, 1);
        setenv("TPMS_V3_OUT", got, 1);
        setenv("TPMS_V3_ARMMS", "600000", 1);
        execl(child_exe, child_exe, "btsdl", (char *)NULL);
        _exit(2);
    }
    close(sfd);

    woff = 32;
    for (i = 0; i < 40000 && seen < DL_CMDS; i++) {
        struct pollfd pf;
        pf.fd = mfd; pf.events = POLLIN; pf.revents = 0;
        if (poll(&pf, 1, 5) > 0 && (pf.revents & POLLIN)) {
            ssize_t n = read(mfd, rx + rxn, sizeof rx - rxn);
            if (n > 0) rxn += (unsigned)n;
        }
        while (rxn >= 4 && rxn >= 4u + rx[3]) {
            unsigned flen = 4u + rx[3];
            unsigned op = (unsigned)rx[1] | ((unsigned)rx[2] << 8);
            unsigned char cc[8];
            while (woff + 4 <= wantlen) {
                unsigned ty = (unsigned)want[woff] | ((unsigned)want[woff+1] << 8);
                unsigned wn = (unsigned)want[woff+2] | ((unsigned)want[woff+3] << 8);
                if (ty == 1) {
                    if (wn != flen) badlen++;
                    else if (memcmp(want + woff + 4, rx, flen) != 0) mismatch++;
                    woff += 4 + wn;
                    break;
                }
                woff += 4 + wn;
            }
            if ((int)flen > biggest) biggest = (int)flen;
            seen++;
            cc[0] = 0x04; cc[1] = 0x0E; cc[2] = 0x04; cc[3] = 0x01;
            cc[4] = (unsigned char)(op & 0xff);
            cc[5] = (unsigned char)(op >> 8);
            cc[6] = 0x00;
            if (write(mfd, cc, 7) < 0) { /* best effort */ }
            rxn -= flen;
            memmove(rx, rx + flen, rxn);
        }
    }
    /* the last reply is written but not yet read: let the downloader finish
     * and record its own count before taking it away */
    for (i = 0; i < 200; i++) {
        if (waitpid(pid, NULL, WNOHANG) == pid) { pid = -1; break; }
        usleep(10000);
    }
    if (pid > 0) { kill(pid, SIGKILL); waitpid(pid, NULL, 0); }
    close(mfd);

    ck(seen == DL_CMDS, "every command of the service pack reached the chip");
    ck(mismatch == 0, "every command arrived byte for byte as the script has it");
    ck(badlen == 0, "no command changed length on the way through");
    ck(biggest >= 255, "the 255-byte patch writes went through whole");
    ck(file_has(got, "sent=267"), "the downloader sent all 267 and saw every reply");
    ck(file_has("/tmp/v3-dl.log", "bts swap: bds is reading"),
       "the download really used the spliced script, not the stock one");
}

/* The whole chain - scan, connect, ATT, frames - against one kind of bds:
 * "child" reads in a plain loop, "jci" reads the way libjcibaseband does.
 * box: 0 THACO, 1 ICAR (FFE4), 2 VIETMAP TW50 (FFE1 write, FFE2 notify). */
static void chain_run(const char *so, const char *child_exe, const char *logf,
                      const char *kind, const char *what,
                      const unsigned char *theirs, unsigned theirs_len, int box)
{
    int pin = box == 3, icar = box == 1 || box == 3, tw50 = box == 2;
    int pinned_fd = -1;
    char pinned_fifo[350];
    unsigned val = tw50 ? 0x0014 : BOX_VAL, cccd = tw50 ? 0x0015 : BOX_CCCD;
    int saw_other_write = 0;
    unsigned char tx[4096], pkt[128];
    unsigned tx_len = 0;
    int mfd, sfd;
    char sname[256], outfile[256];
    pid_t pid;
    int status = 0, notify_on = 0, frames_sent = 0, disconnected = 0;
    int saw_connect = 0, saw_cccd = 0, saw_ble = 0, saw_scan_off = 0;
    int chip_le_host = 0, saw_le_host_write = 0, saw_vsle = 0;
    int chip_scanning = 0, saw_idle_off = 0;
    int credit_sent = 0;

    expect_len = 0;
    adv_name = tw50 ? "Vietmap TPMS" : "CX5-TEST";
    if (pin) {
        snprintf(pinned_fifo, sizeof pinned_fifo, "%s.fifo", logf);
        unlink(pinned_fifo);
        if (mkfifo(pinned_fifo,0600) ||
            (pinned_fd=open(pinned_fifo,O_RDWR|O_NONBLOCK|O_CLOEXEC))<0) {
            ck(0,"pinned FIFO setup"); return;
        }
    }
    unlink(logf);
    snprintf(outfile, sizeof outfile, "/tmp/v3-bds-received-%s.bin", kind);
    if (openpty(&mfd, &sfd, sname, NULL, NULL) != 0) { ck(0, "chain: no pty"); return; }
    {
        struct termios t;
        if (tcgetattr(sfd, &t) == 0) { cfmakeraw(&t); tcsetattr(sfd, TCSANOW, &t); }
        if (tcgetattr(mfd, &t) == 0) { cfmakeraw(&t); tcsetattr(mfd, TCSANOW, &t); }
    }
    pid = fork();
    if (pid < 0) { perror("fork"); ck(0, "chain: fork"); return; }
    if (pid == 0) {
        close(mfd);
        setenv("LD_PRELOAD", so, 1);
        setenv("TPMS_UART", sname, 1);
        setenv("TPMS_LOG", logf, 1);
        setenv("TPMS_TEST_JCIMODE", "0", 1);
        setenv("TPMS_V3_ARMMS", "400", 1);
        setenv("TPMS_V3_QUIETMS", "120", 1);
        setenv("TPMS_V3_SCANMS", "400", 1);
        setenv("TPMS_V3_GAPMS", "300", 1);
        setenv("TPMS_V3_ROUNDS", "3", 1);
        setenv("TPMS_V3_RUNMS", "1500", 1);
        setenv("TPMS_V3_STOP", "all", 1);
        setenv("TPMS_V3_VSLE", "1", 1);   /* exercise the whole chain */
        setenv("TPMS_V3_TAG", "integration", 1);
        if (pin) {
            setenv("TPMS_V3_PIN", "0ib5b4b3b2b1b0", 1);
            setenv("TPMS_FIFO", pinned_fifo, 1);
        }
        execl(child_exe, child_exe, kind, outfile, (char *)NULL);
        perror("execl");
        _exit(2);
    }
    close(sfd);
    chip_fd = mfd;

    chip_send(theirs, theirs_len, 1);

    {
        int spins = 0;
        while (spins++ < 4000) {
            struct pollfd pf;
            /* Sending the last status is not proof that the reader has
             * consumed it. Wait for its final result before closing the tty;
             * the existing loop bound still fails a stalled child. */
            if (disconnected) {
                char line[1024];
                int done = 0;
                FILE *f = fopen(logf, "r");
                while (f && fgets(line, sizeof line, f))
                    if (strstr(line, "TPMS V3 RESULT:")) done = 1;
                if (f) fclose(f);
                if (done) break;
            }
            pf.fd = mfd; pf.events = POLLIN; pf.revents = 0;
            if (poll(&pf, 1, 10) > 0 && (pf.revents & POLLIN)) {
                unsigned char b[512];
                ssize_t n = read(mfd, b, sizeof b);
                if (n <= 0) break;
                if (tx_len + (unsigned)n <= sizeof tx) {
                    memcpy(tx + tx_len, b, (size_t)n); tx_len += (unsigned)n;
                }
            }

            /* HCI commands from the library */
            while (tx_len >= 4 && tx[0] == 0x01 && tx_len >= 4u + tx[3]) {
                unsigned op = (unsigned)(tx[1] | (tx[2] << 8));
                unsigned plen = tx[3], clen;
                unsigned char pay[8];
                memcpy(pay, tx + 4, plen > 8 ? 8 : plen);
                if (op==0x200D && pin)
                    ck(plen==25 && !tx[9] && !memcmp(tx+10,"\xb0\xb1\xb2\xb3\xb4\xb5",6),
                       "only the saved address and type reach Create Connection");
                memmove(tx, tx + 4 + plen, tx_len - 4 - plen);
                tx_len -= 4 + plen;

                if (op == 0x200D && !chip_le_host) {
                    clen = refuse_build(pkt, op); chip_send(pkt, clen, 0);
                } else if (op == 0x200D) {          /* create connection */
                    saw_connect = 1;
                    clen = cs_build(pkt, op); chip_send(pkt, clen, 0);
                    clen = conn_complete_build(pkt); chip_send(pkt, clen, 0);
                } else if (op == 0x0406) {          /* disconnect */
                    clen = cs_build(pkt, op); chip_send(pkt, clen, 0);
                    pkt[0] = 0x04; pkt[1] = 0x05; pkt[2] = 0x04; pkt[3] = 0x00;
                    pkt[4] = (unsigned char)(OUR_H & 0xff);
                    pkt[5] = (unsigned char)(OUR_H >> 8);
                    pkt[6] = 0x16;
                    chip_send(pkt, 7, 0);
                    disconnected = 1;
                } else {
                    /* a reply to an LE command is the library's own; a reply
                     * to anything else answers bds and belongs to bds. The
                     * three questions the library asks before it speaks LE
                     * are opcodes bds also uses, but in this test only the
                     * library ever sends them, so they are the library's. */
                    int mine = (op & 0xfc00) == 0x2000 ||
                               op == 0x1004 || op == 0x1002 || op == 0x0c6d ||
                               op == 0xfd5b;
                    if (op == 0xfd5b) {             /* TI's LE Enable */
                        saw_vsle = 1;
                        clen = cc_build(pkt, op, 0);
                        chip_send(pkt, clen, 0);
                        continue;
                    }
                    if (op == 0x200C && plen >= 1 && pay[0] == 0x00) saw_scan_off = 1;
                    if (op == 0x0c6d) {             /* Write LE Host Support */
                        chip_le_host = (plen >= 1 && pay[0]) ? 1 : 0;
                        saw_le_host_write = 1;
                        clen = cc_build(pkt, op, 0);
                        chip_send(pkt, clen, 0);
                        continue;
                    }
                    if (op == 0x1004) {
                        clen = extfeat_build(pkt, plen >= 1 ? pay[0] : 0,
                                             chip_le_host);
                        chip_send(pkt, clen, 0);
                        continue;
                    }
                    if (op == 0x1002) {
                        clen = localcmds_build(pkt);
                        chip_send(pkt, clen, 0);
                        continue;
                    }
                    /* the controller trip 6 met: no LE until the host asks */
                    if (!chip_le_host && (op & 0xfc00) == 0x2000) {
                        clen = refuse_build(pkt, op);
                        chip_send(pkt, clen, 0);
                        continue;
                    }
                    /* trip 14 (10 Oct): the WL1283 answers 0x0C, Command
                     * Disallowed, to LE Set Scan Enable "off" while nothing
                     * is scanning. The library's safety "off" before its
                     * first scan meets exactly that. */
                    if (op == 0x200C && plen >= 1) {
                        if (pay[0] == 0x00 && !chip_scanning) {
                            saw_idle_off = 1;
                            clen = refuse_build(pkt, op);
                            chip_send(pkt, clen, 0);
                            continue;
                        }
                        chip_scanning = pay[0] ? 1 : 0;
                    }
                    clen = cc_build(pkt, op, op == 0x2002 ? 3 : (op == 0x2003 ? 8 : 0));
                    chip_send(pkt, clen, mine ? 0 : 1);
                    if (op == 0x200C && plen >= 1 && pay[0] == 0x01) {
                        unsigned a = adv_build(pkt);  /* the box is nearby */
                        if (pin) {
                            pkt[7]++; pkt[a-1]=0xe0; /* a stronger THACO first */
                            chip_send(pkt,a,0);
                            a=adv_build(pkt);
                            pkt[2]-=4; pkt[13]-=4;
                            memmove(pkt+17,pkt+21,a-21); /* target omits FFE0 */
                            a-=4;
                            memcpy(pkt+19,"OTHERBOX",8);
                        }
                        chip_send(pkt, a, 0);
                    }
                }
            }

            /* ATT requests from the library, over our connection */
            while (tx_len >= 9 && tx[0] == 0x02) {
                unsigned dlen = (unsigned)(tx[3] | (tx[4] << 8));
                unsigned alen = (unsigned)(tx[5] | (tx[6] << 8));
                const unsigned char *a = tx + 9;
                unsigned char r[32];
                if (tx_len < 5 + dlen) break;
                if (alen >= 1) {
                    if (pin && a[0]==0x10 && alen==7) {
                        static const unsigned char service[]={0x11,6,0x0f,0,0x12,0,0xe0,0xff};
                        static const unsigned char done[]={1,0x10,0x13,0,0x0a};
                        if (a[1]==1) box_att(service,sizeof service);
                        else box_att(done,sizeof done);
                    } else if (a[0] == 0x08 && tw50) {     /* FFE1, then FFE2 */
                        unsigned from = alen >= 3 ? (unsigned)(a[1] | (a[2] << 8)) : 0;
                        r[0] = 0x09; r[1] = 0x07;
                        if (from <= 0x10) {
                            r[2] = 0x10; r[3] = 0x00; r[4] = 0x08;   /* write */
                            r[5] = 0x11; r[6] = 0x00; r[7] = 0xE1; r[8] = 0xFF;
                            box_att(r, 9);
                        } else if (from <= 0x13) {
                            r[2] = 0x13; r[3] = 0x00; r[4] = 0x10;   /* notify */
                            r[5] = (unsigned char)(val & 0xff);
                            r[6] = (unsigned char)(val >> 8);
                            r[7] = 0xE2; r[8] = 0xFF;
                            box_att(r, 9);
                        } else {
                            r[0] = 1; r[1] = 8; r[2] = a[1]; r[3] = a[2]; r[4] = 0x0a;
                            box_att(r, 5);
                        }
                    } else if (a[0] == 0x08) {      /* Read By Type */
                        r[0] = 0x09; r[1] = 0x07;
                        r[2] = 0x10; r[3] = 0x00; r[4] = 0x10;
                        r[5] = (unsigned char)(BOX_VAL & 0xff);
                        r[6] = (unsigned char)(BOX_VAL >> 8);
                        r[7] = icar ? 0xE4 : 0xE1; r[8] = 0xFF;
                        if (icar && alen >= 3 && (a[1] | (a[2] << 8)) > 0x10) {
                            r[0] = 1; r[1] = 8; r[2] = a[1]; r[3] = a[2]; r[4] = 0x0a;
                            box_att(r, 5);
                        } else box_att(r, 9);
                    } else if (a[0] == 0x04) {      /* Find Information */
                        r[0] = 0x05; r[1] = 0x01;
                        r[2] = (unsigned char)(cccd & 0xff);
                        r[3] = (unsigned char)(cccd >> 8);
                        r[4] = 0x02; r[5] = 0x29;
                        box_att(r, 6);
                    } else if (a[0] == 0x12 && alen >= 5) {   /* Write Request */
                        unsigned h = (unsigned)(a[1] | (a[2] << 8));
                        if (h == cccd && a[3] == 0x01 && a[4] == 0x00) {
                            notify_on = 1; saw_cccd = 1;
                        } else saw_other_write = 1;
                        r[0] = 0x13;
                        box_att(r, 1);
                    } else if (a[0] == 0x52) {      /* Write Command "BLE" */
                        if (alen >= 6 && a[3] == 'B' && a[4] == 'L' && a[5] == 'E')
                            saw_ble = 1;
                        else saw_other_write = 1;
                    }
                }
                memmove(tx, tx + 5 + dlen, tx_len - 5 - dlen);
                tx_len -= 5 + dlen;
            }

            /* once streaming, send tyre data like the box does */
            if (notify_on && (icar || tw50 || saw_ble) && frames_sent < 4) {
                unsigned char r[16];
                r[0] = 0x1B;
                r[1] = (unsigned char)(val & 0xff);
                r[2] = (unsigned char)(val >> 8);
                r[3] = 0x55; r[4] = 0xAA;
                if (frames_sent == 1) {             /* temperatures */
                    r[5] = 0x77; r[6] = 0x88;
                    r[7] = 0x1E; r[8] = 0x1F; r[9] = 0x1D; r[10] = 0x1E;
                } else {                            /* pressures */
                    r[5] = 0x00; r[6] = 0x11;
                    r[7] = 0x17; r[8] = 0x17; r[9] = 0x16; r[10] = 0x17;
                }
                if (icar) {
                    unsigned j, sum = 0;
                    r[3] = 0xfc; r[4] = 8; r[5] = 0;
                    r[6] = (unsigned char)(frames_sent + 1); r[7] = 0;
                    r[8] = (unsigned char)(23 + frames_sent); r[9] = 30;
                    r[10] = r[11] = 0;
                    for (j = 3; j < 12; j++) sum ^= r[j];
                    r[12] = (unsigned char)sum;
                    box_att(r, 13);
                } else if (tw50) {                  /* TW50.md: 230 kPa, 25 C */
                    static const unsigned char w[11] = {
                        0x80, 0x81, 0xE6, 0x00, 0x19, 0x32, 0, 0, 0, 0, 0
                    };
                    memcpy(r + 3, w, 11);
                    r[4] = (unsigned char)(0x81 + frames_sent);
                    box_att(r, 14);
                } else box_att(r, 11);
                frames_sent++;
            }

            /* a credit event that mentions our link beside bds's: the
             * library must hand bds only bds's part of it */
            if (frames_sent == 2 && !credit_sent) {
                unsigned char e[12];
                e[0] = 0x04; e[1] = 0x13; e[2] = 0x09; e[3] = 0x02;
                e[4] = 0x2a; e[5] = 0x00; e[6] = 0x05; e[7] = 0x00;
                e[8] = (unsigned char)(OUR_H & 0xff);
                e[9] = (unsigned char)(OUR_H >> 8);
                e[10] = 0x01; e[11] = 0x00;
                if (write(chip_fd, e, 12) != 12) printf("chip: short write\n");
                {   /* only bds's entry should reach it */
                    unsigned char w[8];
                    w[0] = 0x04; w[1] = 0x13; w[2] = 0x05; w[3] = 0x01;
                    w[4] = 0x2a; w[5] = 0x00; w[6] = 0x05; w[7] = 0x00;
                    memcpy(expect + expect_len, w, 8);
                    expect_len += 8;
                }
                credit_sent = 1;
            }
        }
    }

    close(mfd);
    waitpid(pid, &status, 0);

    printf("\nthe whole chain, %s\n", what);
    ck(WIFEXITED(status) && WEXITSTATUS(status) == 0, "the bds stand-in exited cleanly");
    ck(saw_le_host_write == 1, "the library switched LE host support on");
    ck(saw_vsle == 1,
       "the library asked the chip for TI's LE Enable first");
    ck(chip_le_host == 1, "the chip's LE host bit was left set");
    ck(saw_scan_off == 1, "the scan was turned off before connecting");
    ck(saw_idle_off == 1, "the chip refused an idle scan-off, as the car's does");
    ck(saw_connect == 1, "the library asked to connect to the box");
    ck(saw_cccd == 1, "notifications were switched on at the CCCD");
    ck(icar ? saw_ble == 0 : tw50 ? saw_ble == 0 && saw_other_write == 0 :
       saw_ble == 1,
       icar ? "ICAR enabled notifications without writing THACO BLE" :
       tw50 ? "TW50: nothing written but its CCCD" :
       "the box was asked to start streaming with BLE");
    ck(disconnected == 1, "the link was dropped again at the end");

    {
        unsigned char got[16384];
        int fd = open(outfile, O_RDONLY);
        ssize_t n = fd >= 0 ? read(fd, got, sizeof got) : -1;
        if (fd >= 0) close(fd);
        ck(n == (ssize_t)expect_len && memcmp(got, expect, expect_len) == 0,
           "bds received its own byte stream, complete and unchanged");
        if (n != (ssize_t)expect_len)
            printf("     (expected %u bytes, got %ld)\n", expect_len, (long)n);
    }

    {
        char line[1024];
        FILE *f = fopen(logf, "r");
        int res = 0, match = 0, inv = 0, bad = 0, rew = 0, frames = 0;
        int alive = 0, tw50_val = 0;
        while (f && fgets(line, sizeof line, f)) {
            if (strstr(line, "TPMS V3 RESULT: TYRE DATA READ")) res = 1;
            if (strstr(line, "D MATCH") && strstr(line, adv_name)) match = 1;
            if (strstr(line, "byte invariant holds")) inv = 1;
            if (strstr(line, "credit event rewritten")) rew = 1;
            if (strstr(line, icar ? "N fc 08" : tw50 ? "N 80 8" : "N 55 aa")) frames++;
            if (tw50 && strstr(line, "TW50 FFE2 value handle 20")) tw50_val = 1;
            if (strstr(line, "alive, state")) alive++;
            if (strstr(line, "ABORT") || strstr(line, "FILTER STOPPED") ||
                strstr(line, "BROKEN")) bad = 1;
        }
        if (f) fclose(f);
        if (pin) {
            char buf[2048];
            ssize_t n=read(pinned_fd,buf,sizeof buf-1);
            buf[n>0 ? n : 0]=0;
            ck(strstr(buf,"K 1 icar H up") && strstr(buf,"K 1 C fc08000100171e")
               && strstr(buf,"K 1 C fc080004001a1e"), "pinned ICAR live epoch and wheel events on FIFO");
            ck(!frames && !match && !saw_other_write, "no pinned payload or BLE name logged, no extra write");
            close(pinned_fd); unlink(pinned_fifo);
        } else ck(match == 1, "the box was recognised by name and service");
        if (tw50) ck(tw50_val == 1, "TW50: FFE2 picked, not its write-only FFE1");
        ck(res == 1, "the log reports tyre data was read");
        if (!pin) ck(frames >= 2, "the notifications were decoded as frames");
        ck(rew == 1, "the shared credit event was rewritten, not swallowed");
        ck(inv == 1, "the log confirms the byte invariant");
        ck(bad == 0, "nothing aborted and no filter stopped");
        /* the car-side watchdog reads these: no proof of life and it
         * would take the preload away from a perfectly healthy bds */
        ck(alive >= 1, "the log carries proof of life for the watchdog");
    }
    adv_name = "CX5-TEST";
}

/* Stay mode (TPMS_V3_RUNMS=0), what the installed add-on runs. The box
 * here does everything a drive can throw at a run that never ends:
 *   link 1  streams, then the box drops it         -> look again
 *   try 2   the connection fails (status 0x3E)     -> look again
 *   link 3  streams, then goes silent              -> we drop it, look again
 *   link 4  streams                                -> the test ends
 * The same two frames are sent every time, so the log must hold each once. */
static void chain_stay(const char *so, const char *child_exe, const char *logf,
                       const unsigned char *theirs, unsigned theirs_len)
{
    unsigned char tx[4096], pkt[128];
    unsigned tx_len = 0;
    int mfd, sfd;
    char sname[256], outfile[256];
    pid_t pid;
    int status = 0, notify_on = 0, saw_ble = 0, frames_this = 0;
    int tries = 0, cccds = 0, bles = 0, our_drops = 0, frames_total = 0;
    int chip_le_host = 0, chip_scanning = 0, done = 0, linked = 0;

    expect_len = 0;
    unlink(logf);
    snprintf(outfile, sizeof outfile, "/tmp/v3-bds-received-stay.bin");
    if (openpty(&mfd, &sfd, sname, NULL, NULL) != 0) { ck(0, "stay: no pty"); return; }
    {
        struct termios t;
        if (tcgetattr(sfd, &t) == 0) { cfmakeraw(&t); tcsetattr(sfd, TCSANOW, &t); }
        if (tcgetattr(mfd, &t) == 0) { cfmakeraw(&t); tcsetattr(mfd, TCSANOW, &t); }
    }
    pid = fork();
    if (pid < 0) { perror("fork"); ck(0, "stay: fork"); return; }
    if (pid == 0) {
        close(mfd);
        setenv("LD_PRELOAD", so, 1);
        setenv("TPMS_UART", sname, 1);
        setenv("TPMS_LOG", logf, 1);
        setenv("TPMS_V3_ARMMS", "400", 1);
        setenv("TPMS_V3_QUIETMS", "120", 1);
        setenv("TPMS_V3_SCANMS", "400", 1);
        setenv("TPMS_V3_GAPMS", "300", 1);
        setenv("TPMS_V3_ROUNDS", "0", 1);
        setenv("TPMS_V3_RUNMS", "0", 1);
        setenv("TPMS_V3_STALLMS", "800", 1);
        setenv("TPMS_V3_RELINKMS", "200", 1);
        setenv("TPMS_V3_STOP", "all", 1);
        setenv("TPMS_V3_TAG", "stay", 1);
        execl(child_exe, child_exe, "child", outfile, (char *)NULL);
        perror("execl");
        _exit(2);
    }
    close(sfd);
    chip_fd = mfd;

    chip_send(theirs, theirs_len, 1);

    {
        int spins = 0, grace = 60;
        while (spins++ < 6000) {
            struct pollfd pf;
            if (done && --grace <= 0) break;
            pf.fd = mfd; pf.events = POLLIN; pf.revents = 0;
            if (poll(&pf, 1, 10) > 0 && (pf.revents & POLLIN)) {
                unsigned char b[512];
                ssize_t n = read(mfd, b, sizeof b);
                if (n <= 0) break;
                if (tx_len + (unsigned)n <= sizeof tx) {
                    memcpy(tx + tx_len, b, (size_t)n); tx_len += (unsigned)n;
                }
            }

            while (tx_len >= 4 && tx[0] == 0x01 && tx_len >= 4u + tx[3]) {
                unsigned op = (unsigned)(tx[1] | (tx[2] << 8));
                unsigned plen = tx[3], clen;
                unsigned char pay[8];
                int mine;
                memcpy(pay, tx + 4, plen > 8 ? 8 : plen);
                memmove(tx, tx + 4 + plen, tx_len - 4 - plen);
                tx_len -= 4 + plen;

                if (op == 0x200D) {                  /* create connection */
                    tries++;
                    clen = cs_build(pkt, op); chip_send(pkt, clen, 0);
                    clen = conn_complete_build(pkt);
                    if (tries == 2) pkt[4] = 0x3E;   /* failed to establish */
                    chip_send(pkt, clen, 0);
                    notify_on = saw_ble = frames_this = 0;
                    linked = (tries != 2);
                    continue;
                }
                if (op == 0x0406) {                  /* our own disconnect */
                    our_drops++;
                    clen = cs_build(pkt, op); chip_send(pkt, clen, 0);
                    pkt[0] = 0x04; pkt[1] = 0x05; pkt[2] = 0x04; pkt[3] = 0x00;
                    pkt[4] = (unsigned char)(OUR_H & 0xff);
                    pkt[5] = (unsigned char)(OUR_H >> 8);
                    pkt[6] = 0x16;
                    chip_send(pkt, 7, 0);
                    linked = 0;
                    continue;
                }
                mine = (op & 0xfc00) == 0x2000 || op == 0x1004 ||
                       op == 0x1002 || op == 0x0c6d;
                if (op == 0x0c6d) {
                    chip_le_host = (plen >= 1 && pay[0]) ? 1 : 0;
                    clen = cc_build(pkt, op, 0); chip_send(pkt, clen, 0);
                    continue;
                }
                if (op == 0x1004) {
                    clen = extfeat_build(pkt, plen >= 1 ? pay[0] : 0, chip_le_host);
                    chip_send(pkt, clen, 0);
                    continue;
                }
                if (op == 0x1002) {
                    clen = localcmds_build(pkt); chip_send(pkt, clen, 0);
                    continue;
                }
                if (op == 0x200C && plen >= 1) {
                    if (pay[0] == 0x00 && !chip_scanning) {
                        clen = refuse_build(pkt, op); chip_send(pkt, clen, 0);
                        continue;
                    }
                    chip_scanning = pay[0] ? 1 : 0;
                }
                clen = cc_build(pkt, op, op == 0x2002 ? 3 : (op == 0x2003 ? 8 : 0));
                chip_send(pkt, clen, mine ? 0 : 1);
                if (op == 0x200C && plen >= 1 && pay[0] == 0x01) {
                    unsigned a = adv_build(pkt);
                    chip_send(pkt, a, 0);
                }
            }

            while (tx_len >= 9 && tx[0] == 0x02) {
                unsigned dlen = (unsigned)(tx[3] | (tx[4] << 8));
                unsigned alen = (unsigned)(tx[5] | (tx[6] << 8));
                const unsigned char *a = tx + 9;
                unsigned char r[32];
                if (tx_len < 5 + dlen) break;
                if (alen >= 1 && linked) {
                    if (a[0] == 0x08) {
                        r[0] = 0x09; r[1] = 0x07;
                        r[2] = 0x10; r[3] = 0x00; r[4] = 0x10;
                        r[5] = (unsigned char)(BOX_VAL & 0xff);
                        r[6] = (unsigned char)(BOX_VAL >> 8);
                        r[7] = 0xE1; r[8] = 0xFF;
                        box_att(r, 9);
                    } else if (a[0] == 0x04) {
                        r[0] = 0x05; r[1] = 0x01;
                        r[2] = (unsigned char)(BOX_CCCD & 0xff);
                        r[3] = (unsigned char)(BOX_CCCD >> 8);
                        r[4] = 0x02; r[5] = 0x29;
                        box_att(r, 6);
                    } else if (a[0] == 0x12 && alen >= 5) {
                        notify_on = 1; cccds++;
                        r[0] = 0x13;
                        box_att(r, 1);
                    } else if (a[0] == 0x52 && alen >= 6 &&
                               a[3] == 'B' && a[4] == 'L' && a[5] == 'E') {
                        saw_ble = 1; bles++;
                    }
                }
                memmove(tx, tx + 5 + dlen, tx_len - 5 - dlen);
                tx_len -= 5 + dlen;
            }

            if (linked && notify_on && saw_ble && frames_this < 4) {
                unsigned char r[16];
                r[0] = 0x1B;
                r[1] = (unsigned char)(BOX_VAL & 0xff);
                r[2] = (unsigned char)(BOX_VAL >> 8);
                r[3] = 0x55; r[4] = 0xAA;
                if (frames_this & 1) {
                    r[5] = 0x77; r[6] = 0x88;
                    r[7] = 0x1E; r[8] = 0x1F; r[9] = 0x1D; r[10] = 0x1E;
                    r[11] = 0x8f;
                } else {
                    r[5] = 0x00; r[6] = 0x11;
                    r[7] = 0x17; r[8] = 0x17; r[9] = 0x16; r[10] = 0x17;
                    r[11] = 0xa5;
                }
                box_att(r, 12);
                frames_this++;
                frames_total++;
                if (frames_this == 4 && tries == 1) {   /* the box drops link 1 */
                    pkt[0] = 0x04; pkt[1] = 0x05; pkt[2] = 0x04; pkt[3] = 0x00;
                    pkt[4] = (unsigned char)(OUR_H & 0xff);
                    pkt[5] = (unsigned char)(OUR_H >> 8);
                    pkt[6] = 0x08;                      /* supervision timeout */
                    chip_send(pkt, 7, 0);
                    linked = 0;
                }
                if (frames_this == 4 && tries == 4) done = 1;
                /* link 3 just stops: the library has to notice */
            }
        }
    }

    close(mfd);
    waitpid(pid, &status, 0);

    printf("\nstay mode: drops, a failed connect and a silent box\n");
    ck(WIFEXITED(status) && WEXITSTATUS(status) == 0, "the bds stand-in exited cleanly");
    ck(tries == 4, "the library connected again after every loss (4 tries)");
    if (tries != 4) printf("     (%d tries)\n", tries);
    ck(our_drops == 1, "the silent link was dropped by the library itself, once");
    ck(cccds == 3 && bles == 3, "every new link was set up again (CCCD and BLE)");
    ck(done == 1, "frames flowed again on the last link");

    {
        unsigned char got[16384];
        int fd = open(outfile, O_RDONLY);
        ssize_t n = fd >= 0 ? read(fd, got, sizeof got) : -1;
        if (fd >= 0) close(fd);
        ck(n == (ssize_t)expect_len && memcmp(got, expect, expect_len) == 0,
           "bds received its own byte stream, complete and unchanged");
        if (n != (ssize_t)expect_len)
            printf("     (expected %u bytes, got %ld)\n", expect_len, (long)n);
    }

    {
        char line[1024];
        FILE *f = fopen(logf, "r");
        int again = 0, nlines = 0, attn = 0, bad = 0, result = 0, stayl = 0;
        int quiet = 0;
        while (f && fgets(line, sizeof line, f)) {
            if (strstr(line, "looking for the box again")) again++;
            if (strstr(line, " N 55 aa")) nlines++;
            if (strstr(line, "A att 1b")) attn++;
            if (strstr(line, "stay connected for good (frames logged on change): 1")) stayl = 1;
            if (strstr(line, "no frame from the box for a while")) quiet = 1;
            if (strstr(line, "TPMS V3 RESULT")) result = 1;
            /* the one abort allowed: the test ends by closing the uart under
             * a live link, which a run that stays is always on */
            if ((strstr(line, "ABORT") && !strstr(line, "ABORT uart closing")) ||
                strstr(line, "FILTER STOPPED") || strstr(line, "BROKEN")) bad = 1;
        }
        if (f) fclose(f);
        ck(stayl == 1, "the log says the run stays connected for good");
        ck(again == 3, "the log shows three fresh looks for the box");
        ck(quiet == 1, "the log says why the silent link was dropped");
        ck(nlines == 2, "12 identical frames went into the log as 2 lines");
        if (nlines != 2) printf("     (%d frame lines, %d frames sent)\n", nlines, frames_total);
        ck(attn == 0, "no raw copy of every notification in the log");
        ck(result == 0, "a run that stays never reports itself finished");
        ck(bad == 0, "nothing aborted and no filter stopped");
    }
}

/* One advertising report from any advertiser: address given most
 * significant byte first, as a phone shows it. */
static unsigned adv_any(unsigned char *p, const unsigned char *addr_msb,
                        unsigned char evtype, const unsigned char *ad, unsigned alen,
                        signed char rssi)
{
    unsigned n = 0, i;
    p[n++] = 0x04; p[n++] = 0x3E;
    p[n++] = (unsigned char)(2 + 9 + alen + 1);
    p[n++] = 0x02; p[n++] = 0x01;
    p[n++] = evtype;
    p[n++] = 0x00;
    for (i = 0; i < 6; i++) p[n++] = addr_msb[5 - i];
    p[n++] = (unsigned char)alen;
    memcpy(p + n, ad, alen); n += alen;
    p[n++] = (unsigned char)rssi;
    return n;
}

static void fifo_drain(int ffd, char *lines, unsigned *len, unsigned cap)
{
    while (ffd >= 0 && *len + 512 < cap) {
        ssize_t n = read(ffd, lines + *len, 512);
        if (n <= 0) break;
        *len += (unsigned)n;
    }
}

/* Sensors that broadcast their own readings, no box anywhere: their
 * advertising data must reach the daemon as A lines, nobody else's may,
 * nothing is connected to, and stay mode keeps the daemon fed with H scan
 * lines meanwhile. */
static void chain_sensors(const char *so, const char *child_exe, const char *logf,
                          const unsigned char *theirs, unsigned theirs_len, int live)
{
    const char *control="/tmp/v3-sensors-control";
    int active_windows=0;
    if (live) unlink(control);
    /* ZEEPIN / TP630: 00 01, sensor 1, id, 230000 Pa, 27.90 C, 91 %, no alarm */
    static const unsigned char z_addr[6] = { 0x80, 0xEA, 0xCA, 0x10, 0x8A, 0x78 };
    static const unsigned char z_ad[] = { 0x02, 0x01, 0x06,
        0x13, 0xFF, 0x00, 0x01, 0x80, 0xEA, 0xCA, 0x10, 0x8A, 0x78,
        0x70, 0x82, 0x03, 0x00, 0xE6, 0x0A, 0x00, 0x00, 0x5B, 0x00 };
    /* "BR", service 0x27A5, status/battery/temp/pressure/check */
    static const unsigned char b_addr[6] = { 0x11, 0x22, 0x33, 0x44, 0x55, 0x66 };
    static const unsigned char b_ad[] = { 0x03, 0x03, 0xA5, 0x27, 0x03, 0x08, 0x42, 0x52,
        0x08, 0xFF, 0x28, 0x1D, 0x13, 0x01, 0x05, 0xA3, 0x76 };
    /* Synthetic APK-derived 70mai receiver, not a real radio capture. */
    static const unsigned char mai_addr[6] = { 0xA1, 0xB2, 0xC3, 0xD4, 0xE5, 0xF6 };
    static const unsigned char mai_ad[] = { 0x19, 0xff, 0x34, 0x12,
        0xf6, 0xe5, 0xd4, 0xc3, 0xb2, 0xa1,
        0x17, 0x1e, 0, 0, 0x18, 0xfb, 4, 1, 0x19, 0x20, 2, 2, 0x1a, 0x21, 8, 3 };
    /* VIETMAP BT10 (Malide iBeacon, APK-derived): id 1A2B, 230 kPa, 30 C */
    static const unsigned char v_addr[6] = { 0xC1, 0xC2, 0xC3, 0xC4, 0xC5, 0xC6 };
    static const unsigned char v_ad[] = { 0x02, 0x01, 0x06,
        0x1A, 0xFF, 0x4C, 0x00, 0x02, 0x15,
        0x85, 0x8C, 0x89, 0x86, 0xEB, 0x10, 0x41, 0xB2,
        0xB3, 0x9E, 0x81, 0xBF, 0x77, 0x34, 0xB6, 0xEB,
        0x1A, 0x2B, 0x5C, 0xC6, 0xC5 };
    /* somebody's iBeacon: the same layout, another UUID */
    static const unsigned char i_addr[6] = { 0xAA, 0xBB, 0xCC, 0xDD, 0xEE, 0x02 };
    static const unsigned char i_ad[] = { 0x02, 0x01, 0x06,
        0x1A, 0xFF, 0x4C, 0x00, 0x02, 0x15,
        0x85, 0x8C, 0x89, 0x86, 0xEB, 0x10, 0x41, 0xB2,
        0xB3, 0x9E, 0x81, 0xBF, 0x77, 0x34, 0xB6, 0xEC,
        0x1A, 0x2B, 0x5C, 0xC6, 0xC5 };
    /* somebody's phone */
    static const unsigned char p_addr[6] = { 0xAA, 0xBB, 0xCC, 0xDD, 0xEE, 0x01 };
    static const unsigned char p_ad[] = { 0x02, 0x01, 0x1A,
        0x0A, 0xFF, 0x4C, 0x00, 0x10, 0x05, 0x01, 0x18, 0x2A, 0x3B, 0x4C };
    const char *fifo = "/tmp/v3-sensors.fifo";
    unsigned char tx[4096], pkt[128];
    unsigned tx_len = 0;
    char lines[16384];
    unsigned lines_len = 0;
    int mfd, sfd, ffd;
    char sname[256], outfile[256];
    pid_t pid;
    int status = 0, chip_le_host = 0, chip_scanning = 0, scans = 0, connects = 0;

    expect_len = 0;
    unlink(logf);
    unlink(fifo);
    if (mkfifo(fifo, 0600) != 0) { ck(0, "sensors: no fifo"); return; }
    ffd = open(fifo, O_RDONLY | O_NONBLOCK);
    snprintf(outfile, sizeof outfile, "/tmp/v3-bds-received-sensors.bin");
    if (openpty(&mfd, &sfd, sname, NULL, NULL) != 0) { ck(0, "sensors: no pty"); return; }
    {
        struct termios t;
        if (tcgetattr(sfd, &t) == 0) { cfmakeraw(&t); tcsetattr(sfd, TCSANOW, &t); }
        if (tcgetattr(mfd, &t) == 0) { cfmakeraw(&t); tcsetattr(mfd, TCSANOW, &t); }
    }
    pid = fork();
    if (pid < 0) { perror("fork"); ck(0, "sensors: fork"); return; }
    if (pid == 0) {
        close(mfd);
        if (ffd >= 0) close(ffd);
        setenv("LD_PRELOAD", so, 1);
        setenv("TPMS_UART", sname, 1);
        setenv("TPMS_LOG", logf, 1);
        setenv("TPMS_FIFO", fifo, 1);
        setenv("TPMS_V3_ARMMS", "400", 1);
        setenv("TPMS_V3_QUIETMS", "120", 1);
        setenv("TPMS_V3_SCANMS", "400", 1);
        setenv("TPMS_V3_GAPMS", "2500", 1);   /* a long gap: the heartbeats in it */
        setenv("TPMS_V3_ROUNDS", "0", 1);
        setenv("TPMS_V3_RUNMS", "0", 1);
        setenv("TPMS_V3_STOP", "all", 1);
        setenv("TPMS_V3_TAG", "sensors", 1);
        if (live) setenv("TPMS_V3_CONTROL",control,1);
        execl(child_exe, child_exe, "child", outfile, (char *)NULL);
        perror("execl");
        _exit(2);
    }
    close(sfd);
    chip_fd = mfd;

    chip_send(theirs, theirs_len, 1);

    {
        int spins = 0;
        while (spins++ < 900 && scans < (live ? 3 : 2)) {
            struct pollfd pf;
            pf.fd = mfd; pf.events = POLLIN; pf.revents = 0;
            if (poll(&pf, 1, 10) > 0 && (pf.revents & POLLIN)) {
                unsigned char b[512];
                ssize_t n = read(mfd, b, sizeof b);
                if (n <= 0) break;
                if (tx_len + (unsigned)n <= sizeof tx) {
                    memcpy(tx + tx_len, b, (size_t)n); tx_len += (unsigned)n;
                }
            }
            fifo_drain(ffd, lines, &lines_len, sizeof lines - 1);
            while (tx_len >= 4 && tx[0] == 0x01 && tx_len >= 4u + tx[3]) {
                unsigned op = (unsigned)(tx[1] | (tx[2] << 8));
                unsigned plen = tx[3], clen;
                unsigned char pay[8];
                int mine;
                memcpy(pay, tx + 4, plen > 8 ? 8 : plen);
                memmove(tx, tx + 4 + plen, tx_len - 4 - plen);
                tx_len -= 4 + plen;
                if (op == 0x200D) { connects++; continue; }
                if (op == 0x200B && plen && pay[0]==1) active_windows++;
                mine = (op & 0xfc00) == 0x2000 || op == 0x1004 ||
                       op == 0x1002 || op == 0x0c6d;
                if (op == 0x0c6d) {
                    chip_le_host = (plen >= 1 && pay[0]) ? 1 : 0;
                    clen = cc_build(pkt, op, 0); chip_send(pkt, clen, 0);
                    continue;
                }
                if (op == 0x1004) {
                    clen = extfeat_build(pkt, plen >= 1 ? pay[0] : 0, chip_le_host);
                    chip_send(pkt, clen, 0);
                    continue;
                }
                if (op == 0x1002) {
                    clen = localcmds_build(pkt); chip_send(pkt, clen, 0);
                    continue;
                }
                if (op == 0x200C && plen >= 1) {
                    if (pay[0] == 0x00 && !chip_scanning) {
                        clen = refuse_build(pkt, op); chip_send(pkt, clen, 0);
                        continue;
                    }
                    chip_scanning = pay[0] ? 1 : 0;
                }
                clen = cc_build(pkt, op, op == 0x2002 ? 3 : (op == 0x2003 ? 8 : 0));
                chip_send(pkt, clen, mine ? 0 : 1);
                if (op == 0x200C && plen >= 1 && pay[0] == 0x01) {
                    scans++;
                    clen = adv_any(pkt, p_addr, 0x00, p_ad, sizeof p_ad, -60);
                    chip_send(pkt, clen, 0);
                    clen = adv_any(pkt, z_addr, 0x03, z_ad, sizeof z_ad, -71);
                    chip_send(pkt, clen, 0);
                    clen = adv_any(pkt, b_addr, 0x03, b_ad, sizeof b_ad, -66);
                    chip_send(pkt, clen, 0);
                    clen = adv_any(pkt, mai_addr, 0x03, mai_ad, sizeof mai_ad, -65);
                    chip_send(pkt, clen, 0);
                    clen = adv_any(pkt, v_addr, 0x03, v_ad, sizeof v_ad, -70);
                    chip_send(pkt, clen, 0);
                    clen = adv_any(pkt, i_addr, 0x03, i_ad, sizeof i_ad, -61);
                    chip_send(pkt, clen, 0);
                    if (live && scans<3) {
                        FILE *f=fopen("/tmp/v3-sensors-control.new","w");
                        if (f) {
                            fputs(scans==1 ? "1111111111111111 da\n" : "2222222222222222 s\n",f);
                            fclose(f);
                            rename("/tmp/v3-sensors-control.new",control);
                        }
                    }
                }
            }
        }
        /* a little longer: the heartbeats while the next window is closed */
        for (spins = 0; spins < 50; spins++) {
            struct pollfd pf;
            pf.fd = mfd; pf.events = POLLIN; pf.revents = 0;
            if (poll(&pf, 1, 10) > 0 && (pf.revents & POLLIN)) {
                unsigned char b[512];
                if (read(mfd, b, sizeof b) <= 0) break;
            }
            fifo_drain(ffd, lines, &lines_len, sizeof lines - 1);
        }
    }

    close(mfd);
    waitpid(pid, &status, 0);
    fifo_drain(ffd, lines, &lines_len, sizeof lines - 1);
    if (ffd >= 0) close(ffd);
    lines[lines_len] = 0;
    unlink(fifo);

    printf("\nsensors that broadcast, and no box\n");
    ck(WIFEXITED(status) && WEXITSTATUS(status) == 0, "the bds stand-in exited cleanly");
    ck(scans >= 2, "the library kept scanning, round after round");
    ck(connects == 0, "nothing was connected to");
    ck(strstr(lines, "A 80eaca108a78 -71 02010613ff000180eaca108a7870820300e60a00005b00\n") != 0,
       "the TP630 sensor's advertising data reached the daemon unchanged");
    ck(strstr(lines, "A 112233445566 -66 0303a5270308425208ff281d130105a376\n") != 0,
       "the BR sensor's advertising data reached the daemon unchanged");
    if (live) {
        ck(scans==3 && active_windows==2 && strstr(lines,"R 1111111111111111 live\n") &&
           strstr(lines,"X 1111111111111111 live D ") && strstr(lines,"R 2222222222222222 live\n") &&
           strstr(lines,"X 2222222222222222 live A 80eaca108a78"),
           "live preload: auto -> temporary discovery -> individual sensors, same bds");
        unlink(control);
    } else ck(strstr(lines, "aabbccddee01") == 0, "the phone never reached the daemon");
    ck(strstr(lines, "A c1c2c3c4c5c6 -70 0201061aff4c000215858c8986eb1041b2b39e81bf7734b6eb1a2b5cc6c5\n") != 0,
       "the VIETMAP iBeacon sensor's advertising data reached the daemon unchanged");
    if (!live) ck(strstr(lines, "aabbccddee02") == 0, "another iBeacon never reached the daemon");
    ck(strstr(lines, "B a1b2c3d4e5f6 -65 19ff3412f6e5d4c3b2a1171e000018fb0401192002021a210803\n") != 0,
       "70mai receiver advertising reached the daemon as a B line");
    {
        int hs = 0;
        const char *q = lines;
        while ((q = strstr(q, "H scan ")) != 0) { hs++; q++; }
        ck(hs >= 4, "H scan heartbeats kept the daemon fed between the windows");
        if (hs < 4) printf("     (%d heartbeats)\n", hs);
    }
    ck(strstr(lines, "F ") == 0, "no frame lines without a box");

    {
        unsigned char got[16384];
        int fd = open(outfile, O_RDONLY);
        ssize_t n = fd >= 0 ? read(fd, got, sizeof got) : -1;
        if (fd >= 0) close(fd);
        ck(n == (ssize_t)expect_len && memcmp(got, expect, expect_len) == 0,
           "bds received its own byte stream, complete and unchanged");
    }
    {
        char line[1024];
        FILE *f = fopen(logf, "r");
        int tpmsl = 0, addr = 0, bad = 0;
        while (f && fgets(line, sizeof line, f)) {
            if (strstr(line, " D h=") && strstr(line, " tpms")) tpmsl++;
            if (strstr(line, "80eaca108a78") || strstr(line, "112233445566") ||
                strstr(line, "aabbccddee01") || strstr(line, "788a10caea80") ||
                strstr(line, "a1b2c3d4e5f6") || strstr(line, "f6e5d4c3b2a1") ||
                strstr(line, "c1c2c3c4c5c6") || strstr(line, "c6c5c4c3c2c1")) addr = 1;
            if ((strstr(line, "ABORT") && !strstr(line, "ABORT uart closing")) ||
                strstr(line, "FILTER STOPPED") || strstr(line, "BROKEN")) bad = 1;
        }
        if (f) fclose(f);
        ck(tpmsl >= 2, "the log marks the sensors' sightings as tpms");
        ck(addr == 0, "no full address in the log, the sensors' included");
        ck(bad == 0, "nothing aborted and no filter stopped");
    }
}

int main(int argc, char **argv)
{
    unsigned char theirs[4096];
    unsigned theirs_len;
    int mfd, sfd;
    char sname[256], child_exe[512];
    const char *so = getenv("TPMS_V3_SO");
    const char *logf = getenv("TPMS_V3_LOGFILE");
    const char *fifo = getenv("TPMS_FIFO");

    if (argc >= 3 && strcmp(argv[1], "child") == 0)
        return run_child(getenv("TPMS_UART"), argv[2]);
    if (argc >= 3 && strcmp(argv[1], "jci") == 0)
        return run_child_jci(getenv("TPMS_UART"), argv[2]);
    if (argc >= 2 && strcmp(argv[1], "nonblock") == 0)
        return run_child_nonblock(getenv("TPMS_UART"));
    if (argc >= 2 && strcmp(argv[1], "btschild") == 0)
        return run_child_bts();
    if (argc >= 2 && strcmp(argv[1], "btsdl") == 0)
        return run_child_btsdl();

    if (!so || !logf || !fifo) {
        printf("set TPMS_V3_SO, TPMS_V3_LOGFILE and TPMS_FIFO (use run_tests.sh)\n");
        return 2;
    }
    snprintf(child_exe, sizeof child_exe, "%s", argv[0]);

    if (openpty(&mfd, &sfd, sname, NULL, NULL) != 0) { perror("openpty"); return 2; }
    {
        struct termios t;
        if (tcgetattr(sfd, &t) == 0) { cfmakeraw(&t); tcsetattr(sfd, TCSANOW, &t); }
        if (tcgetattr(mfd, &t) == 0) { cfmakeraw(&t); tcsetattr(mfd, TCSANOW, &t); }
    }

    theirs_len = theirs_build(theirs);

    /* ---- the non-blocking regression, before anything else ---- */
    {
        int pfd[2], ok = 0;
        long worst = -1;
        if (pipe(pfd) == 0) {
            pid_t np = fork();
            if (np == 0) {
                close(pfd[0]);
                dup2(pfd[1], 1);
                close(pfd[1]);
                setenv("LD_PRELOAD", so, 1);
                setenv("TPMS_UART", sname, 1);
                setenv("TPMS_LOG", "/tmp/v3-nonblock.log", 1);
                setenv("TPMS_V3_ARMMS", "60000", 1);   /* a long timer of ours */
                setenv("TPMS_V3_STOP", "all", 1);
                execl(child_exe, child_exe, "nonblock", (char *)NULL);
                _exit(2);
            }
            close(pfd[1]);
            {
                char b[64];
                ssize_t n = read(pfd[0], b, sizeof b - 1);
                if (n > 0) { b[n] = 0; worst = atol(b); ok = 1; }
            }
            close(pfd[0]);
            waitpid(np, NULL, 0);
        }
        ck(ok && worst >= 0 && worst < 300,
           "a read on a non-blocking fd comes straight back");
        if (worst >= 300)
            printf("     (slowest read took %ld ms; bds gives up at 45000)\n", worst);
    }

    test_quiet_blocking(so, child_exe, theirs, theirs_len);
    test_runaway_reads(so, child_exe, theirs, theirs_len);
    test_le_refused(so, child_exe, theirs, theirs_len);
    test_jci_reader(so, child_exe, theirs, theirs_len, 0, 1,
                    "bds reader, one question (on-btsone)");
    test_jci_reader(so, child_exe, theirs, theirs_len, 0, 0,
                    "bds reader, every question");
    test_jci_reader(so, child_exe, theirs, theirs_len, 1, 0,
                    "bds reader in select-then-read mode");
    jci_test_rival = 1;
    test_jci_reader(so, child_exe, theirs, theirs_len, 0, 0,
                    "bds reader, with a second thread asking the uart");
    test_jci_reader(so, child_exe, theirs, theirs_len, 1, 0,
                    "select-then-read, with a second thread asking the uart");
    jci_test_rival = 0;
    test_bts_swap(so, child_exe);
    test_bts_download(so, child_exe, 0);
    printf("\nthe same download, read the way bds reads it (select, then in pieces)\n");
    test_bts_download(so, child_exe, 1);
    test_vsle_refusals(so, child_exe, theirs, theirs_len, 0x01,
                       "STOP HERE",
                       "0x01 on LE Enable says stop: the ROM lacks it");
    test_vsle_refusals(so, child_exe, theirs, theirs_len, 0x0C,
                       "still worth running",
                       "0x0C on LE Enable is reported as inconclusive");

    chain_run(so, child_exe, logf, "child", "bds reading in a plain loop",
              theirs, theirs_len, 0);
    {
        char jlog[300];
        snprintf(jlog, sizeof jlog, "%s.jci", logf);
        chain_run(so, child_exe, jlog, "jci", "bds reading the way libjcibaseband does",
                  theirs, theirs_len, 0);
    }
    {
        char ilog[300];
        snprintf(ilog, sizeof ilog, "%s.icar", logf);
        chain_run(so, child_exe, ilog, "jci", "ICAR synthetic FFE4 receiver",
                  theirs, theirs_len, 1);
    }
    {
        char vlog[300];
        snprintf(vlog, sizeof vlog, "%s.pin", logf);
        chain_run(so, child_exe, vlog, "jci", "pinned ICAR without advertised FFE0",
                  theirs, theirs_len, 3);
        snprintf(vlog, sizeof vlog, "%s.tw50", logf);
        chain_run(so, child_exe, vlog, "jci", "VIETMAP TW50 synthetic receiver",
                  theirs, theirs_len, 2);
    }
    {
        char slog[300];
        snprintf(slog, sizeof slog, "%s.stay", logf);
        chain_stay(so, child_exe, slog, theirs, theirs_len);
    }
    {
        char slog[300];
        snprintf(slog, sizeof slog, "%s.sensors", logf);
        chain_sensors(so, child_exe, slog, theirs, theirs_len, 0);
        snprintf(slog, sizeof slog, "%s.live", logf);
        chain_sensors(so, child_exe, slog, theirs, theirs_len, 1);
    }

    printf("%d checks, %d failures\n", checks, fails);
    printf(fails ? "RESULT: FAIL\n" : "RESULT: PASS\n");
    return fails ? 1 : 0;
}
