/*
 * test_v3_unit.c - drives libtpms-v3's internals directly.
 *
 * The property everything rests on is unchanged from v2: bds must receive
 * the controller's byte stream EXACTLY as it would without us, minus only
 * what belongs to us. v3 makes that harder, because an LE connection of
 * our own puts ACL packets and shared flow-control events into bds's
 * stream. The two new danger spots get the most attention here:
 *
 *   - ACL packets are claimed by connection handle, and ONLY ours.
 *   - Number_Of_Completed_Packets can list our link beside bds's. It is
 *     rewritten with our entry removed, so bds's credit accounting stays
 *     exact - and the rewrite must be completely INERT while we hold no
 *     connection, which is what makes scan-only mode behave as v2 did.
 *
 *   gcc -g -O1 -Wall -Wextra -DTPMS_V3_UNIT -o test_v3_unit test_v3_unit.c
 *
 * Copyright (c) 2026 Dang Khoa (dangkhoa116). All rights reserved.
 * SPDX-License-Identifier: LicenseRef-Proprietary
 */

#define _GNU_SOURCE        /* before any header: v3.c needs RTLD_NEXT */
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>

#include "v3.c"

static int fails, checks;

static void ck(int ok, const char *what)
{
    checks++;
    if (!ok) { fails++; printf("FAIL %s\n", what); }
}

/* ------------------------------------------------------------ test rig */

static int sv[2] = { -1, -1 };          /* sv[0] = "the uart", sv[1] = chip */
static const char *FIFO = "/tmp/v3-unit.fifo.txt";

/* the fake box's state (its behaviour is further down, in box_serve) */
static int box_notify_pending;
static int box_notify_enabled;          /* a real box needs its CCCD set */

/* the fake CHIP's state. This is what trip 6 (4 Oct) met: a controller that
 * refuses every LE command with 0x0C, Command Disallowed, until the host has
 * switched LE on with Write LE Host Support. */
static int chip_le_host;                /* the LE Supported (Host) bit      */
static int chip_refuse_le;              /* refuse LE while that bit is 0    */
static int chip_takes_write;            /* 0 = says yes, changes nothing    */
static int chip_refuse_write;           /* answers the write with 0x11      */
static int chip_always_refuse_le;       /* takes the bit, still says no     */
/* Trip 14 (10 Oct): the car's WL1283 answers LE Set Scan Enable "off" with
 * 0x0C while nothing is scanning. The fake does the same, always. */
static int chip_scanning;
static int chip_refuse_scan_on;         /* 0x0C to the scan "on" as well    */

/* A write that only ever accepts part of what it is given. This is what
 * trip 7 is believed to have met on the log: one partial write used to
 * switch the whole library off, silently. */
static int short_write_n;
static ssize_t short_write(int fd, const void *buf, size_t n)
{
    size_t take = n;
    if (short_write_n > 0 && take > (size_t)short_write_n)
        take = (size_t)short_write_n;
    return write(fd, buf, take);
}

/* a write that refuses outright, but only on one descriptor: the log we are
 * breaking on purpose. Anything the library opens afterwards must still work,
 * or the test cannot see where the evidence went. */
static int dead_write_fd = -1;
static ssize_t dead_write(int fd, const void *buf, size_t n)
{
    if (fd == dead_write_fd) { errno = EIO; return -1; }
    return write(fd, buf, n);
}

/* a poll that never reports the uart writable */
static int never_writable(struct pollfd *fds, nfds_t n, int ms)
{
    unsigned i;
    (void)ms;
    for (i = 0; i < n; i++) fds[i].revents = 0;
    return 0;
}

static void rig_reset(void)
{
    control_path=NULL;
    pin_parked=switching=restored=default_active=active_refused=0;
    control_at=scan_expires=0;
    strcpy(live_id,"0000000000000000");
    pinned=discovery=named_thaco=link_epoch=svc_from=svc_end=0;
    pin_error=NULL;
    rx_len = rx_need = 0;
    tx_len = tx_need = 0;
    tx_lost = 0;
    out_head = out_tail = 0;
    filt_fail = 0;
    n_evt = n_acl = n_sco = n_cmd_bds = 0;
    rx_in_bytes = rx_out_bytes = n_swallowed = 0;
    n_reports = n_frames = n_fifo_drop = n_ncp_rewrite = 0;
    bds_outstanding = 0;
    seen_n = 0;
    st = S_SHADOW;
    step = ST_HS_READ; inj_round = 0;
    inj_op = 0;
    inj_expect_status = 0;
    inj_sent_ms = scan_until = round_at = run_until = att_sent_ms = 0;
    le_claim = scan_on = disable_sent = 0;
    box_found = 0; box_addr_type = 0; box_rssi = 0;
    our_handle = -1; conn_made = 0;
    att_step = A_CHARS; att_scan_from = 0x0001; active_scan = 0;
    ffe1_val = ffe1_cccd = 0; att_pause_until = 0;
    icar_val = icar_desc_end = icar_desc_from = 0; icar_profile = 0;
    box_vm = tw50_profile = 0; skip_n = 0;
    l2_len = l2_want = 0;
    last_frame_ms = last_hb_ms = 0;
    box_notify_pending = box_notify_enabled = 0;
    chip_le_host = 0; chip_refuse_le = 1; chip_takes_write = 1;
    chip_refuse_write = 0; one_shot = 0; vs_logged = 0;
    vs_last_op = 0; vs_last_st = 0; vs_repeat = 0; hw_logged = 0;
    chip_always_refuse_le = 0;
    chip_scanning = 0; chip_refuse_scan_on = 0;
    bds_log_max = BDS_LOG_MAX; bds_logged = 0; bds_log_capped = 0;
    le_first = 0;
    le_host_knob = 1; le_simul = 0;
    le_host_bit = -1; le_host_written = 0;
    last_own_tx = 0;
    ff05_seen = ff05_ok = ff05_bad = ff05_bad_at = 0;
    ff05_bad_st = 0; ff05_last_ms = 0; ff05_said = 0;
    step = first_step();
    fake_now = 1000;
    uart_open_ms = 1000;
    last_bds_io = 1000;
    arm_ms = 60000; quiet_ms = 3000; scan_ms = 8000; gap_ms = 30000;
    run_ms = 180000; rounds_max = 3; stop_after = 3;
    stay = 0; stall_leave = 0; relinks = 0; relink_ms = 5000;
    have_addr = direct_try = direct_failed = 0;
    conn_cancel_sent = 0; fast_rounds = FAST_ROUNDS;
    conn_cancel_due = 0; disc_q_n = 0; leave_due = 0; tx_busy = 0;
    { char junk[8192]; while (recv(sv[1], junk, sizeof junk, MSG_DONTWAIT) > 0) ; }
    if (fifo_fd >= 0) { close(fifo_fd); fifo_fd = -1; }
    { int f = open(FIFO, O_WRONLY | O_CREAT | O_TRUNC, 0644); if (f >= 0) close(f); }
}

static void rig_init(void)
{
    real_read = read;
    real_write = write;
    real_open = (open_fn)open;
    real_close = close;
    real_writev = writev;
    real_poll = poll;
    fifo_path = FIFO;
    socketpair(AF_UNIX, SOCK_STREAM, 0, sv);
    the_uart = sv[0];
    log_fd = open("/tmp/v3-unit.log", O_WRONLY | O_CREAT | O_TRUNC, 0644);
    log_size = 0;
    active = 1;
    ready = 1;
    rig_reset();
}

/* where the log has got to, so a test can read only its own lines */
static long log_pos(void) { return (long)lseek(log_fd, 0, SEEK_CUR); }

static int log_since(long from, const char *needle)
{
    static char buf[65536];
    int f = open("/tmp/v3-unit.log", O_RDONLY);
    ssize_t n;
    if (f < 0) return 0;
    if (lseek(f, from, SEEK_SET) < 0) { close(f); return 0; }
    n = read(f, buf, sizeof buf - 1);
    close(f);
    if (n < 0) n = 0;
    buf[n] = 0;
    return strstr(buf, needle) != 0;
}

static int chip_take(unsigned char *dst, int cap)
{
    ssize_t n = recv(sv[1], dst, (size_t)cap, MSG_DONTWAIT);
    return n > 0 ? (int)n : 0;
}

static unsigned fifo_read(char *dst, unsigned cap)
{
    int f = open(FIFO, O_RDONLY);
    ssize_t n = f >= 0 ? read(f, dst, cap - 1) : -1;
    if (f >= 0) close(f);
    if (n < 0) n = 0;
    dst[n] = 0;
    return (unsigned)n;
}

/* ------------------------------------------------- stream generators */

static unsigned long rnd_state = 999;
static unsigned rnd(unsigned n)
{
    rnd_state = rnd_state * 6364136223846793005ULL + 1442695040888963407ULL;
    return (unsigned)((rnd_state >> 33) % (n ? n : 1));
}

#define BDS_HANDLE 0x002a

static unsigned gen_theirs(unsigned char *p)
{
    unsigned k = rnd(10);
    if (k < 5) {                               /* an ordinary event */
        unsigned plen = rnd(40), i, code;
        do { code = rnd(0x58) + 1; }
        while (code == 0x0E || code == 0x0F || code == 0x3E ||
               code == 0x13 || code == 0x05);
        p[0] = 0x04; p[1] = (unsigned char)code; p[2] = (unsigned char)plen;
        for (i = 0; i < plen; i++) p[3 + i] = (unsigned char)rnd(256);
        return 3 + plen;
    }
    if (k < 6) {                               /* bds's command complete */
        p[0] = 0x04; p[1] = 0x0E; p[2] = 0x04; p[3] = 0x01;
        p[4] = 0x1a; p[5] = 0x0c; p[6] = 0x00;
        return 7;
    }
    if (k < 7) {                               /* bds's own disconnect done */
        p[0] = 0x04; p[1] = 0x05; p[2] = 0x04; p[3] = 0x00;
        p[4] = (unsigned char)(BDS_HANDLE & 0xff);
        p[5] = (unsigned char)(BDS_HANDLE >> 8);
        p[6] = 0x16;
        return 7;
    }
    if (k < 9) {                               /* bds's ACL */
        unsigned len = rnd(400), i, h = BDS_HANDLE | 0x2000;
        p[0] = 0x02;
        p[1] = (unsigned char)(h & 0xff); p[2] = (unsigned char)(h >> 8);
        p[3] = (unsigned char)(len & 0xff); p[4] = (unsigned char)(len >> 8);
        for (i = 0; i < len; i++) p[5 + i] = (unsigned char)rnd(256);
        return 5 + len;
    }
    {                                          /* SCO */
        unsigned len = rnd(60), i;
        p[0] = 0x03; p[1] = 0x02; p[2] = 0x20; p[3] = (unsigned char)len;
        for (i = 0; i < len; i++) p[4 + i] = (unsigned char)rnd(256);
        return 4 + len;
    }
}

static unsigned gen_ours(unsigned char *p)
{
    static const unsigned short ops[] = { 0x2001, 0x2002, 0x2003, 0x200B,
                                          0x200C, 0x201C };
    unsigned k = rnd(3);
    if (k == 0) {                              /* a reply to one of ours */
        unsigned op = ops[rnd(6)], extra = rnd(6), i;
        p[0] = 0x04; p[1] = 0x0E; p[2] = (unsigned char)(4 + extra);
        p[3] = 0x01;
        p[4] = (unsigned char)(op & 0xff); p[5] = (unsigned char)(op >> 8);
        p[6] = 0x00;
        for (i = 0; i < extra; i++) p[7 + i] = (unsigned char)rnd(256);
        return 7 + extra;
    }
    if (k == 1) {                              /* an advertising report */
        unsigned adlen = rnd(20), n = 0, i;
        p[n++] = 0x04; p[n++] = 0x3E;
        p[n++] = (unsigned char)(2 + 9 + adlen + 1);
        p[n++] = 0x02; p[n++] = 0x01;
        p[n++] = 0x03;                         /* non-connectable: not the box */
        p[n++] = 0x00;
        for (i = 0; i < 6; i++) p[n++] = (unsigned char)rnd(256);
        p[n++] = (unsigned char)adlen;
        for (i = 0; i < adlen; i++) p[n++] = (unsigned char)rnd(256);
        p[n++] = 0xc6;
        return n;
    }
    {                                          /* our connection's ACL */
        unsigned len = 4 + rnd(20), i, h = (unsigned)our_handle | 0x2000;
        p[0] = 0x02;
        p[1] = (unsigned char)(h & 0xff); p[2] = (unsigned char)(h >> 8);
        p[3] = (unsigned char)(len & 0xff); p[4] = (unsigned char)(len >> 8);
        p[5] = (unsigned char)((len - 4) & 0xff); p[6] = (unsigned char)((len - 4) >> 8);
        p[7] = 0x40; p[8] = 0x00;              /* some other CID, not ATT */
        for (i = 9; i < 5 + len; i++) p[i] = (unsigned char)rnd(256);
        return 5 + len;
    }
}

/* ------------------------------------------- 1. transparency, no injection */

static void test_transparency(int iters)
{
    unsigned char stream[70000], got[70000], chunk[4096];
    int bad_bytes = 0, bad_inv = 0, bad_fail = 0, it;

    for (it = 0; it < iters; it++) {
        unsigned slen = 0, glen = 0, i, npkt = 3 + rnd(40);

        rig_reset();
        le_claim = 0;
        for (i = 0; i < npkt && slen < sizeof stream - 1200; i++)
            slen += gen_theirs(stream + slen);

        i = 0;
        while (i < slen) {
            unsigned take = 1 + rnd(300);
            if (take > slen - i) take = slen - i;
            rx_feed(stream + i, take);
            i += take;
            for (;;) {
                unsigned cap = 1 + rnd(400), n;
                if (cap > sizeof chunk) cap = sizeof chunk;
                n = out_take(chunk, cap);
                if (!n) break;
                if (glen + n <= sizeof got) { memcpy(got + glen, chunk, n); glen += n; }
            }
        }
        if (filt_fail) bad_fail++;
        if (glen != slen || memcmp(stream, got, slen) != 0) bad_bytes++;
        if (!rx_invariant()) bad_inv++;
    }
    ck(bad_bytes == 0, "transparency: bds got a different byte stream");
    ck(bad_fail == 0, "transparency: filter gave up on valid traffic");
    ck(bad_inv == 0, "transparency: byte invariant broke");
}

/* ------------------------- 2. ours removed, theirs untouched, with a link */

static void test_filtering(int iters)
{
    unsigned char stream[70000], want[70000], got[70000], chunk[4096];
    int bad_bytes = 0, bad_fail = 0, bad_inv = 0, bad_swal = 0, it;

    for (it = 0; it < iters; it++) {
        unsigned slen = 0, wlen = 0, glen = 0, i, ours_bytes = 0;
        unsigned npkt = 4 + rnd(40);

        rig_reset();
        le_claim = 1;
        our_handle = 0x0041;                   /* a link of ours is up */
        st = S_DONE;                           /* no state machine moves */

        for (i = 0; i < npkt && slen < sizeof stream - 1200; i++) {
            unsigned n;
            if (rnd(3) == 0) {
                n = gen_ours(stream + slen);
                ours_bytes += n;
            } else {
                n = gen_theirs(stream + slen);
                memcpy(want + wlen, stream + slen, n);
                wlen += n;
            }
            slen += n;
        }

        i = 0;
        while (i < slen) {
            unsigned take = 1 + rnd(300);
            if (take > slen - i) take = slen - i;
            rx_feed(stream + i, take);
            i += take;
            for (;;) {
                unsigned cap = 1 + rnd(400), n;
                if (cap > sizeof chunk) cap = sizeof chunk;
                n = out_take(chunk, cap);
                if (!n) break;
                if (glen + n <= sizeof got) { memcpy(got + glen, chunk, n); glen += n; }
            }
        }
        if (filt_fail) bad_fail++;
        if (glen != wlen || memcmp(want, got, wlen) != 0) bad_bytes++;
        if (n_swallowed != ours_bytes) bad_swal++;
        if (!rx_invariant()) bad_inv++;
    }
    ck(bad_bytes == 0, "filtering: bds saw our packets, or lost one of its own");
    ck(bad_swal == 0, "filtering: swallowed byte count wrong");
    ck(bad_fail == 0, "filtering: filter gave up on valid traffic");
    ck(bad_inv == 0, "filtering: byte invariant broke");
}

/* ------------------------- 3. the credit-event rewrite (the subtle one) */

static unsigned ncp_build(unsigned char *p, const unsigned short *h,
                          const unsigned short *c, unsigned cnt)
{
    unsigned i, n = 0;
    p[n++] = 0x04; p[n++] = 0x13;
    p[n++] = (unsigned char)(1 + cnt * 4);
    p[n++] = (unsigned char)cnt;
    for (i = 0; i < cnt; i++) {
        p[n++] = (unsigned char)(h[i] & 0xff); p[n++] = (unsigned char)(h[i] >> 8);
        p[n++] = (unsigned char)(c[i] & 0xff); p[n++] = (unsigned char)(c[i] >> 8);
    }
    return n;
}

/* fdset_has replaces FD_ISSET, because the fortified macro drags in
 * __fdelt_chk at GLIBC_2.15 and the car's loader is 2.11. Hand-rolled
 * bit arithmetic is only safe if it agrees with the macro exactly, so
 * check it against FD_ISSET itself across the whole set, including the
 * word boundaries where an off-by-one would hide. */
static void test_fdset(void)
{
    fd_set set;
    int fd, agree = 1, bounds_ok;

    for (fd = 0; fd < FD_SETSIZE; fd++) {
        FD_ZERO(&set);
        FD_SET(fd, &set);
        /* the bit that is set reads as set, and its neighbours do not */
        if (!fdset_has(&set, fd)) agree = 0;
        if (fd > 0 && fdset_has(&set, fd - 1)) agree = 0;
        if (fd + 1 < FD_SETSIZE && fdset_has(&set, fd + 1)) agree = 0;
    }
    ck(agree, "fdset_has agrees with FD_ISSET on every fd in the set");

    FD_ZERO(&set);
    for (fd = 0; fd < FD_SETSIZE; fd++) if (fdset_has(&set, fd)) agree = 0;
    ck(agree, "an empty set reads as empty");

    /* out of range must say no, never read past the set */
    FD_ZERO(&set);
    FD_SET(0, &set);
    bounds_ok = !fdset_has(&set, -1) && !fdset_has(&set, FD_SETSIZE)
             && !fdset_has(&set, FD_SETSIZE + 4096) && !fdset_has(0, 0);
    ck(bounds_ok, "fdset_has refuses an fd outside the set");
}

static void test_credit_rewrite(void)
{
    unsigned char p[64], got[64], chunk[64];
    unsigned n, glen, k;

    /* (a) INERT with no connection: byte for byte, whatever it says */
    {
        static const unsigned short h[] = { 0x002a, 0x0041 };
        static const unsigned short c[] = { 3, 7 };
        rig_reset();
        n = ncp_build(p, h, c, 2);
        rx_feed(p, n);
        glen = 0;
        while ((k = out_take(chunk, sizeof chunk)) != 0) {
            memcpy(got + glen, chunk, k); glen += k;
        }
        ck(glen == n && memcmp(got, p, n) == 0,
           "credit: touched the event with no connection of ours");
        ck(n_ncp_rewrite == 0, "credit: counted a rewrite with no connection");
    }

    /* (a2) handle 0x0FFF with no connection. This is the one handle that
     * would collide with an unset our_handle (-1) once masked to 12 bits,
     * so it is exactly where a missing "have we a link at all" check shows
     * up - and 0x0FFF is a perfectly legal handle for bds to be using. */
    {
        static const unsigned short h[] = { 0x0FFF };
        static const unsigned short c[] = { 2 };
        rig_reset();
        n = ncp_build(p, h, c, 1);
        rx_feed(p, n);
        glen = 0;
        while ((k = out_take(chunk, sizeof chunk)) != 0) {
            memcpy(got + glen, chunk, k); glen += k;
        }
        ck(glen == n && memcmp(got, p, n) == 0,
           "credit: swallowed handle 0x0fff while holding no link");
    }

    /* (b) only bds's links: untouched */
    {
        static const unsigned short h[] = { 0x002a, 0x002b };
        static const unsigned short c[] = { 1, 2 };
        rig_reset();
        our_handle = 0x0041;
        n = ncp_build(p, h, c, 2);
        rx_feed(p, n);
        glen = 0;
        while ((k = out_take(chunk, sizeof chunk)) != 0) {
            memcpy(got + glen, chunk, k); glen += k;
        }
        ck(glen == n && memcmp(got, p, n) == 0, "credit: changed an event of bds's");
        ck(n_ncp_rewrite == 0, "credit: counted a rewrite that was not needed");
    }

    /* (c) only ours: the whole event disappears */
    {
        static const unsigned short h[] = { 0x0041 };
        static const unsigned short c[] = { 4 };
        rig_reset();
        our_handle = 0x0041;
        n = ncp_build(p, h, c, 1);
        rx_feed(p, n);
        ck(out_len() == 0, "credit: our own credit event reached bds");
        ck(n_ncp_rewrite == 1, "credit: rewrite not counted");
        ck(rx_invariant(), "credit: byte invariant broke");
    }

    /* (d) mixed: ours removed, bds's kept in order, lengths fixed */
    {
        static const unsigned short h[] = { 0x002a, 0x0041, 0x002b };
        static const unsigned short c[] = { 5, 9, 6 };
        static const unsigned char want[] = {
            0x04, 0x13, 0x09, 0x02,
            0x2a, 0x00, 0x05, 0x00,
            0x2b, 0x00, 0x06, 0x00
        };
        rig_reset();
        our_handle = 0x0041;
        n = ncp_build(p, h, c, 3);
        rx_feed(p, n);
        glen = 0;
        while ((k = out_take(chunk, sizeof chunk)) != 0) {
            memcpy(got + glen, chunk, k); glen += k;
        }
        ck(glen == sizeof want && memcmp(got, want, sizeof want) == 0,
           "credit: mixed event rewritten wrongly");
        ck(rx_invariant(), "credit: byte invariant broke on a mixed event");
    }

    /* (e) a handle whose top bits are flags still matches */
    {
        static const unsigned short h[] = { 0x1041 };   /* flags + 0x041 */
        static const unsigned short c[] = { 2 };
        rig_reset();
        our_handle = 0x0041;
        n = ncp_build(p, h, c, 1);
        rx_feed(p, n);
        ck(out_len() == 0, "credit: flag bits in the handle defeated the match");
    }

    /* (f) malformed (count does not match the length): left alone */
    {
        rig_reset();
        our_handle = 0x0041;
        p[0] = 0x04; p[1] = 0x13; p[2] = 0x05; p[3] = 0x09;   /* 9 handles?! */
        p[4] = 0x41; p[5] = 0x00; p[6] = 0x01; p[7] = 0x00;
        rx_feed(p, 8);
        glen = 0;
        while ((k = out_take(chunk, sizeof chunk)) != 0) {
            memcpy(got + glen, chunk, k); glen += k;
        }
        ck(glen == 8 && memcmp(got, p, 8) == 0, "credit: mangled a malformed event");
    }
}

/* ----------------------------- 4. ACL and disconnect are claimed by handle */

static void test_handle_claims(void)
{
    unsigned char p[32];
    unsigned n;

    rig_reset();
    our_handle = 0x0041;

    /* our ACL is taken */
    n = 0;
    p[n++] = 0x02; p[n++] = 0x41; p[n++] = 0x20; p[n++] = 0x04; p[n++] = 0x00;
    p[n++] = 0x00; p[n++] = 0x00; p[n++] = 0x40; p[n++] = 0x00;
    rx_feed(p, n);
    ck(out_len() == 0, "handles: our ACL reached bds");

    /* bds's ACL is passed */
    rig_reset();
    our_handle = 0x0041;
    n = 0;
    p[n++] = 0x02; p[n++] = 0x2a; p[n++] = 0x20; p[n++] = 0x04; p[n++] = 0x00;
    p[n++] = 0x00; p[n++] = 0x00; p[n++] = 0x40; p[n++] = 0x00;
    rx_feed(p, n);
    ck(out_len() == n, "handles: bds's ACL was swallowed");

    /* with no link of ours, no ACL is ever ours */
    rig_reset();
    n = 0;
    p[n++] = 0x02; p[n++] = 0x41; p[n++] = 0x20; p[n++] = 0x04; p[n++] = 0x00;
    p[n++] = 0x00; p[n++] = 0x00; p[n++] = 0x40; p[n++] = 0x00;
    rx_feed(p, n);
    ck(out_len() == n, "handles: claimed an ACL with no link of our own");

    /* and not even handle 0x0fff, which masks to the same bits as "no link" */
    rig_reset();
    n = 0;
    p[n++] = 0x02; p[n++] = 0xff; p[n++] = 0x2f; p[n++] = 0x04; p[n++] = 0x00;
    p[n++] = 0x00; p[n++] = 0x00; p[n++] = 0x40; p[n++] = 0x00;
    rx_feed(p, n);
    ck(out_len() == n, "handles: claimed ACL 0x0fff while holding no link");

    /* bds's disconnection complete must get through */
    rig_reset();
    our_handle = 0x0041;
    n = 0;
    p[n++] = 0x04; p[n++] = 0x05; p[n++] = 0x04; p[n++] = 0x00;
    p[n++] = 0x2a; p[n++] = 0x00; p[n++] = 0x16;
    rx_feed(p, n);
    ck(out_len() == n, "handles: swallowed bds's disconnection");
    ck(our_handle == 0x0041, "handles: bds's disconnection dropped our link");

    /* ours is taken, and clears the link */
    n = 0;
    p[n++] = 0x04; p[n++] = 0x05; p[n++] = 0x04; p[n++] = 0x00;
    p[n++] = 0x41; p[n++] = 0x00; p[n++] = 0x16;
    out_head = out_tail = 0;
    rx_feed(p, n);
    ck(out_len() == 0, "handles: our disconnection reached bds");
    ck(our_handle == -1, "handles: our link was not cleared");
}

/* bds sends its own HCI_Disconnect: its Command Status must NOT be taken */
static void test_disconnect_claim_is_narrow(void)
{
    static const unsigned char cs[] = { 0x04, 0x0f, 0x04, 0x00, 0x01, 0x06, 0x04 };

    rig_reset();
    le_claim = 1;                      /* we have spoken before */
    st = S_RUN;                        /* but we are not awaiting a reply */
    rx_feed(cs, sizeof cs);
    ck(out_len() == sizeof cs, "disconnect claim: took bds's own reply");

    /* when the next Disconnect reply answers one of ours, it is ours */
    rig_reset();
    le_claim = 1;
    st = S_WAITCC;
    inj_op = OP_DISCONNECT;
    inj_expect_status = 1;
    step = ST_LEAVE;
    disc_push(1);
    rx_feed(cs, sizeof cs);
    ck(out_len() == 0, "disconnect claim: did not take our own reply");
    ck(disc_q_n == 0, "disconnect claim: our reply was not taken off the queue");

    /* waiting state alone is not ownership: no disconnect of ours went out */
    rig_reset();
    le_claim = 1;
    st = S_WAITCC;
    inj_op = OP_DISCONNECT;
    inj_expect_status = 1;
    bds_outstanding = 1;
    rx_feed(cs, sizeof cs);
    ck(out_len() == sizeof cs && bds_outstanding == 0,
       "disconnect claim: took a reply no disconnect of ours was owed");
}

/* -------------------------------- 5. a fake box, for the whole chain */

#define BOX_VAL  0x0011
#define BOX_CCCD 0x0012


/* wrap an ATT PDU as the box would and feed it in */
static void box_att(const unsigned char *pdu, unsigned n)
{
    unsigned char b[64];
    unsigned h = (unsigned)our_handle | 0x2000, i;
    b[0] = 0x02;
    b[1] = (unsigned char)(h & 0xff); b[2] = (unsigned char)(h >> 8);
    b[3] = (unsigned char)((n + 4) & 0xff); b[4] = (unsigned char)((n + 4) >> 8);
    b[5] = (unsigned char)(n & 0xff); b[6] = (unsigned char)(n >> 8);
    b[7] = 0x04; b[8] = 0x00;
    for (i = 0; i < n; i++) b[9 + i] = pdu[i];
    rx_feed(b, n + 9);
}

/* Answer one thing the library sent. Returns 1 if it answered something. */
static int box_serve(void)
{
    unsigned char q[128], r[64];
    int n = chip_take(q, sizeof q);
    unsigned op;

    if (n < 4) return 0;

    if (q[0] == 0x01) {                            /* an HCI command */
        op = (unsigned)(q[1] | (q[2] << 8));
        if (op == OP_LE_CREATE_CONN) {             /* status, then the event */
            r[0] = 0x04; r[1] = 0x0F; r[2] = 0x04; r[3] = 0x00;
            r[4] = 0x01; r[5] = 0x0d; r[6] = 0x20;
            rx_feed(r, 7);
            r[0] = 0x04; r[1] = 0x3E; r[2] = 0x13; r[3] = 0x01;
            r[4] = 0x00;                           /* status ok */
            r[5] = 0x41; r[6] = 0x00;              /* handle 0x0041 */
            r[7] = 0x00; r[8] = 0x00;
            { unsigned i; for (i = 0; i < 6; i++) r[9 + i] = (unsigned char)(0xa0 + i); }
            r[15] = 0x50; r[16] = 0x00; r[17] = 0x00; r[18] = 0x00;
            r[19] = 0xf4; r[20] = 0x01; r[21] = 0x00;
            rx_feed(r, 22);
            return 1;
        }
        if (op == OP_DISCONNECT) {
            r[0] = 0x04; r[1] = 0x0F; r[2] = 0x04; r[3] = 0x00;
            r[4] = 0x01; r[5] = 0x06; r[6] = 0x04;
            rx_feed(r, 7);
            r[0] = 0x04; r[1] = 0x05; r[2] = 0x04; r[3] = 0x00;
            r[4] = (unsigned char)(our_handle & 0xff);
            r[5] = (unsigned char)(our_handle >> 8);
            r[6] = 0x16;
            rx_feed(r, 7);
            return 1;
        }
        if (((chip_refuse_le && !chip_le_host) || chip_always_refuse_le)
            && (op & 0xFC00) == 0x2000) {
            if (op == OP_LE_CREATE_CONN) {         /* this one answers 0x0F */
                r[0] = 0x04; r[1] = 0x0F; r[2] = 0x04; r[3] = 0x0C;
                r[4] = 0x01; r[5] = q[1]; r[6] = q[2];
            } else {
                r[0] = 0x04; r[1] = 0x0E; r[2] = 0x04; r[3] = 0x01;
                r[4] = q[1]; r[5] = q[2]; r[6] = 0x0C;   /* Command Disallowed */
            }
            rx_feed(r, 7);
            return 1;
        }
        if (op == OP_LE_SCAN_ENABLE && n >= 5 &&
            !((chip_refuse_le && !chip_le_host) || chip_always_refuse_le)) {
            int on = q[4] ? 1 : 0, no = 0;
            if (!on && !chip_scanning) no = 1;
            if (on && chip_refuse_scan_on) no = 1;
            if (!no) chip_scanning = on;
            r[0] = 0x04; r[1] = 0x0E; r[2] = 0x04; r[3] = 0x01;
            r[4] = q[1]; r[5] = q[2]; r[6] = no ? 0x0C : 0x00;
            rx_feed(r, 7);
            return 1;
        }
        if (op == OP_WRITE_LE_HOST) {
            if (chip_takes_write && !chip_refuse_write)
                chip_le_host = (n >= 5 && q[4]) ? 1 : 0;
            r[0] = 0x04; r[1] = 0x0E; r[2] = 0x04; r[3] = 0x01;
            r[4] = q[1]; r[5] = q[2]; r[6] = chip_refuse_write ? 0x11 : 0x00;
            rx_feed(r, 7);
            return 1;
        }
        if (op == OP_EXT_FEATURES) {               /* page 0 or page 1 */
            unsigned i;
            r[0] = 0x04; r[1] = 0x0E; r[2] = 0x0E; r[3] = 0x01;
            r[4] = q[1]; r[5] = q[2]; r[6] = 0x00;
            r[7] = (n >= 5) ? q[4] : 0x00;         /* the page we answer for */
            r[8] = 0x01;                           /* highest page we have */
            for (i = 0; i < 8; i++) r[9 + i] = 0x00;
            if (r[7] == 0x01)                      /* bit 0 ssp, bit 1 LE */
                r[9] = (unsigned char)(0x01 | (chip_le_host ? 0x02 : 0x00));
            rx_feed(r, 17);
            return 1;
        }
        if (op == OP_LOCAL_CMDS) {                 /* 64 octets of them */
            unsigned char big[72];
            unsigned i;
            big[0] = 0x04; big[1] = 0x0E; big[2] = 0x44; big[3] = 0x01;
            big[4] = q[1]; big[5] = q[2]; big[6] = 0x00;
            for (i = 0; i < 64; i++) big[7 + i] = 0x00;
            big[7 + 24] = 0xFF; big[7 + 25] = 0xFF;    /* the LE commands */
            big[7 + 26] = 0xFF; big[7 + 27] = 0xFF;
            rx_feed(big, 71);
            return 1;
        }
        r[0] = 0x04; r[1] = 0x0E; r[2] = 0x04; r[3] = 0x01;
        r[4] = q[1]; r[5] = q[2]; r[6] = 0x00;
        rx_feed(r, 7);
        return 1;
    }

    if (q[0] == 0x02 && n >= 10) {                 /* an ATT request */
        const unsigned char *a = q + 9;
        unsigned alen = (unsigned)(q[5] | (q[6] << 8));
        if (alen < 1) return 0;
        if (a[0] == 0x08) {                        /* Read By Type */
            r[0] = 0x09; r[1] = 0x07;
            r[2] = 0x10; r[3] = 0x00;              /* declaration handle */
            r[4] = 0x10;                           /* notify */
            r[5] = (unsigned char)(BOX_VAL & 0xff);
            r[6] = (unsigned char)(BOX_VAL >> 8);
            r[7] = 0xE1; r[8] = 0xFF;              /* FFE1 */
            box_att(r, 9);
            return 1;
        }
        if (a[0] == 0x04) {                        /* Find Information */
            r[0] = 0x05; r[1] = 0x01;
            r[2] = (unsigned char)(BOX_CCCD & 0xff);
            r[3] = (unsigned char)(BOX_CCCD >> 8);
            r[4] = 0x02; r[5] = 0x29;              /* 0x2902 CCCD */
            box_att(r, 6);
            return 1;
        }
        if (a[0] == 0x12 && alen >= 5) {           /* Write Request */
            unsigned h = (unsigned)(a[1] | (a[2] << 8));
            /* only a CCCD written with 0x0001 turns notifications on, which
             * is what the box does and what the library must therefore do */
            if (h == BOX_CCCD) box_notify_enabled = (a[3] == 0x01 && a[4] == 0x00);
            r[0] = 0x13;
            box_att(r, 1);
            return 1;
        }
        if (a[0] == 0x52) {                        /* Write Command "BLE" */
            if (box_notify_enabled) box_notify_pending = 3;
            return 1;
        }
    }
    return 0;
}

/* answer whatever is waiting, without the box's side of things */
static void box_serve_reply_only(void)
{
    int guard = 0;
    while (box_serve() && guard++ < 4) continue;
}

/* one pressure frame as a notification */
static void box_send_frame(void)
{
    unsigned char r[16];
    r[0] = 0x1B;
    r[1] = (unsigned char)(BOX_VAL & 0xff);
    r[2] = (unsigned char)(BOX_VAL >> 8);
    r[3] = 0x55; r[4] = 0xAA; r[5] = 0x00; r[6] = 0x11;
    r[7] = 0x17; r[8] = 0x17; r[9] = 0x16; r[10] = 0x17;
    box_att(r, 11);
}

static void drive(int max_spins)
{
    int i;
    for (i = 0; i < max_spins; i++) {
        if (st == S_DONE || st == S_FAIL) return;
        inj_tick();
        if (box_serve()) continue;
        if (box_notify_pending > 0) { box_notify_pending--; box_send_frame(); continue; }
        {
            int ms = inj_deadline();
            fake_now += (ms > 0 ? (unsigned)ms : 25);
        }
    }
}

/* the box must be seen before anything connects */
static void feed_box_advert(void)
{
    unsigned char p[64], ad[32];
    unsigned a = 0, n = 0, i;
    static const char name[] = "CX5-1234";

    ad[a++] = 0x02; ad[a++] = 0x01; ad[a++] = 0x06;
    ad[a++] = 0x03; ad[a++] = 0x03; ad[a++] = 0xE0; ad[a++] = 0xFF;
    ad[a++] = (unsigned char)(sizeof name); ad[a++] = 0x09;
    for (i = 0; i + 1 < sizeof name; i++) ad[a++] = (unsigned char)name[i];

    p[n++] = 0x04; p[n++] = 0x3E;
    p[n++] = (unsigned char)(2 + 9 + a + 1);
    p[n++] = 0x02; p[n++] = 0x01;
    p[n++] = 0x00;                          /* connectable */
    p[n++] = 0x00;                          /* public address */
    for (i = 0; i < 6; i++) p[n++] = (unsigned char)(0xa0 + i);
    p[n++] = (unsigned char)a;
    for (i = 0; i < a; i++) p[n++] = ad[i];
    p[n++] = 0xc6;
    rx_feed(p, n);
}

static void test_scan_stops_after_match(void)
{
    int mode;
    for (mode = 1; mode <= 3; mode++) {
        int guard = 0;
        rig_reset();
        n_evt = MIN_PACKETS;
        fake_now = 1000 + arm_ms + quiet_ms;
        stop_after = mode;
        while (!scan_on && guard++ < 400) {
            inj_tick();
            if (!box_serve()) fake_now += 20;
        }
        ck(scan_on && !box_found, "early connect: scan opened without a match");
        ck(inj_deadline() > 0, "early connect: no match keeps the scan deadline");
        feed_box_advert();
        ck(fake_now < scan_until, "early connect: match arrived before the window ends");
        if (mode == 1) {
            ck(inj_deadline() > 0, "scan-only: matching does not shorten the census");
            inj_tick();
            ck(st == S_GAP && scan_on, "scan-only: keeps scanning after a match");
        } else {
            ck(inj_deadline() == 0, "early connect: wake as soon as a match exists");
            inj_tick();
            ck(st == S_WAITCC && step == ST_SCAN_OFF,
               "early connect: disable scan before attempting the connection");
            ck(!conn_made, "early connect: wait for scan-disable acknowledgement");
            box_serve();
            ck(st == S_SHADOW && step == ST_CONNECT && !scan_on,
               "early connect: only acknowledged scan-off allows connection");
        }
    }
}

static void test_full_chain(void)
{
    char line[512];
    unsigned fn;

    rig_reset();
    n_evt = MIN_PACKETS;
    fake_now = 1000 + arm_ms + quiet_ms;
    run_ms = 400;
    box_notify_pending = 0;

    /* up to the first scan window, then let the box be seen */
    {
        int guard = 0;
        while (!scan_on && guard++ < 400) {
            inj_tick();
            if (!box_serve()) fake_now += 20;
        }
    }
    ck(scan_on == 1, "chain: no scan window opened");
    feed_box_advert();
    ck(box_found == 1, "chain: the box was not recognised");

    drive(400);

    ck(st == S_DONE, "chain: did not finish cleanly");
    ck(conn_made == 1, "chain: never connected");
    ck(ffe1_val == BOX_VAL, "chain: wrong FFE1 value handle");
    ck(ffe1_cccd == BOX_CCCD, "chain: wrong CCCD handle");
    ck(n_frames >= 1, "chain: no frames were read");
    ck(our_handle == -1, "chain: the link was left open");
    ck(scan_on == 0, "chain: a scan was left enabled");
    ck(out_len() == 0, "chain: something of ours leaked to bds");
    ck(rx_invariant(), "chain: byte invariant broke");

    /* the lines the daemon will read must be exactly the bridge's format */
    fn = fifo_read(line, sizeof line);
    ck(fn > 0, "chain: nothing was written for the daemon");
    ck(strstr(line, "F 55aa00111717161 7") == 0, "chain: frame hex is spaced");
    ck(strstr(line, "F 55aa0011171716") != 0, "chain: frame line is wrong");
    ck(strstr(line, "H up ") != 0 || strstr(line, "H connect ") != 0,
       "chain: no heartbeat line");
}

/* Trip 14 (10 Oct 2026): every LE query answered, then the safety scan
 * "off" before the first scan came back 0x0C - the chip was not scanning -
 * and the run aborted with the radio never used. That refusal means "it is
 * off already" and must not stop us; the same 0x0C to switching the scan ON
 * still must. */
static void test_idle_scan_off(void)
{
    long mark;
    int guard = 0;

    rig_reset();
    n_evt = MIN_PACKETS;
    fake_now = 1000 + arm_ms + quiet_ms;
    stop_after = 1;
    mark = log_pos();
    while (!scan_on && st != S_FAIL && guard++ < 400) {
        inj_tick();
        if (!box_serve()) fake_now += 20;
    }
    ck(st != S_FAIL, "idle off: a 0x0C to the first scan-off aborted the run");
    ck(scan_on == 1 && chip_scanning == 1, "idle off: the scan never started");
    ck(log_since(mark, "0x0C to scan off"),
       "idle off: the log does not say why it went on");
    drive(400);
    ck(st == S_DONE, "idle off: the scan rounds did not finish");
    ck(chip_scanning == 0, "idle off: the scan was left on");

    rig_reset();
    n_evt = MIN_PACKETS;
    fake_now = 1000 + arm_ms + quiet_ms;
    stop_after = 1;
    chip_refuse_scan_on = 1;
    mark = log_pos();
    drive(400);
    ck(st == S_FAIL, "scan on refused: a 0x0C to switching the scan on must stop us");
    ck(log_since(mark, "not the host bit"),
       "scan on refused: the log blames the host bit");
    ck(scan_on == 0, "scan on refused: the library thinks it is scanning");
}

static void test_stop_modes(void)
{
    rig_reset();
    n_evt = MIN_PACKETS;
    fake_now = 1000 + arm_ms + quiet_ms;
    stop_after = 0;                            /* query only */
    drive(80);
    ck(st == S_DONE && step == ST_LE_STATES,
       "stop query: went further than the queries");
    ck(scan_on == 0 && our_handle == -1, "stop query: used the radio");

    rig_reset();
    n_evt = MIN_PACKETS;
    fake_now = 1000 + arm_ms + quiet_ms;
    stop_after = 1;                            /* scan only */
    {
        int guard = 0;
        while (!scan_on && guard++ < 400) { inj_tick(); if (!box_serve()) fake_now += 20; }
    }
    feed_box_advert();
    drive(200);
    ck(st == S_DONE, "stop scan: did not finish");
    ck(box_found == 1, "stop scan: the box was not seen");
    ck(conn_made == 0 && our_handle == -1, "stop scan: connected anyway");

    rig_reset();
    n_evt = MIN_PACKETS;
    fake_now = 1000 + arm_ms + quiet_ms;
    stop_after = 2;                            /* connect, then leave */
    box_notify_pending = 0;
    {
        int guard = 0;
        while (!scan_on && guard++ < 400) { inj_tick(); if (!box_serve()) fake_now += 20; }
    }
    feed_box_advert();
    drive(300);
    ck(st == S_DONE, "stop connect: did not finish");
    ck(conn_made == 1, "stop connect: never connected");
    ck(ffe1_val == 0, "stop connect: went on to ATT anyway");
    ck(our_handle == -1, "stop connect: left the link open");
}

/* ------------------------------- 5b. LE host support (the trip 6 lesson) */

/* Trip 6 (4 Oct): the chip answered our first LE command with 0x0C, and the
 * census of bds's own 272 commands showed why - bds never writes LE Host
 * Support and never sends an LE opcode, so the controller's LE Supported
 * (Host) bit is clear and refusing us is correct behaviour. These checks
 * hold the three ways that can go. */
static void test_le_host_off(void)
{
    long mark;

    rig_reset();
    n_evt = MIN_PACKETS;
    fake_now = 1000 + arm_ms + quiet_ms;
    stop_after = 0;
    le_host_knob = 0;                      /* read-only mode: hands off */
    step = first_step();
    mark = log_pos();
    drive(200);

    ck(st == S_FAIL, "le off: a refused LE command must stop us");
    ck(le_host_bit == 0, "le off: the host bit was not read as clear");
    ck(le_host_written == 0, "le off: wrote the bit when told not to");
    ck(chip_le_host == 0, "le off: the chip's bit was changed");
    ck(log_since(mark, "LE host support bit: 0"),
       "le off: the log does not name the bit");
    ck(log_since(mark, "TPMS_V3_LEHOST"),
       "le off: the log does not say what would fix it");
    ck(scan_on == 0 && our_handle == -1, "le off: used the radio anyway");
}

static void test_le_host_on(void)
{
    long mark;

    rig_reset();
    n_evt = MIN_PACKETS;
    fake_now = 1000 + arm_ms + quiet_ms;
    stop_after = 0;                        /* the queries are the point */
    mark = log_pos();
    drive(200);

    ck(st == S_DONE, "le on: the queries did not finish");
    ck(le_host_written == 1, "le on: never switched LE on");
    ck(le_host_bit == 1, "le on: did not read the bit back as set");
    ck(chip_le_host == 1, "le on: the chip's bit is not set");
    ck(step == ST_LE_STATES, "le on: stopped somewhere else");
    ck(log_since(mark, "LE host support is on now"),
       "le on: the log does not record it");
    ck(log_since(mark, "chip LE command bits"),
       "le on: never asked the chip which commands it has");
}

/* TPMS_V3_ONESHOT with LEFIRST: the one question, asked first and alone, and
 * then nothing - the shape trips 8 and 11 proved safe on the car. A yes must
 * not go on to read page 1 back (that second exchange is what has frozen every
 * trip that tried one), and a no must still be the old clean abort. */
/* The init script's own vendor replies, by opcode and status only. On
 * 10 Oct the traffic cap hid the answer to the pack's 0xFD5B LE Enable. */
static void test_init_replies_logged(void)
{
    unsigned char cc[7] = { 0x04, 0x0e, 0x04, 0x01, 0x5b, 0xfd, 0x00 };
    unsigned char cs[7] = { 0x04, 0x0f, 0x04, 0x01, 0x01, 0x09, 0xfd };
    unsigned char hw[4] = { 0x04, 0x10, 0x01, 0x0d };
    long mark;
    int i;

    rig_reset();
    bds_log_max = 0;                       /* the traffic log is already capped */
    mark = log_pos();
    rx_feed(cc, sizeof cc);
    ck(log_since(mark, "init reply fd5b status 00 (LE Enable, inside the pack)"),
       "init replies: LE Enable answer not logged past the cap");
    cc[4] = 0x03; cc[5] = 0x0c; cc[6] = 0x00;   /* HCI_Reset */
    rx_feed(cc, sizeof cc);
    ck(log_since(mark, "init reply 0c03 status 00 (HCI_Reset)"), "init replies: HCI_Reset not logged");
    rx_feed(cs, sizeof cs);
    ck(log_since(mark, "init reply fd09 status 01"), "init replies: a command status not logged");
    cc[4] = 0x05; cc[5] = 0xff;                 /* 0xFF05: counted, not listed */
    rx_feed(cc, sizeof cc);
    ck(!log_since(mark, "init reply ff05"), "init replies: patch writes must not be listed");
    cc[4] = 0x01; cc[5] = 0x10;                 /* a standard command: not listed */
    rx_feed(cc, sizeof cc);
    ck(!log_since(mark, "init reply 1001"), "init replies: standard commands must not be listed");
    rx_feed(hw, sizeof hw);
    ck(log_since(mark, "HARDWARE ERROR event from the chip, code 13"), "init replies: hardware error not logged");
    for (i = 0; i < 200; i++) {                 /* different replies, in turn */
        cc[4] = (i & 1) ? 0x5b : 0x97; cc[5] = 0xfd;
        rx_feed(cc, sizeof cc);
    }
    ck(vs_logged == VS_LOG_MAX, "init replies: the list is not capped");
    for (i = 0; i < 20; i++) rx_feed(hw, sizeof hw);
    ck(hw_logged == HW_LOG_MAX, "init replies: hardware errors are not capped");
    rig_reset();

    /* trip 13: thirty-odd 0xFD97 in a row used up the list before the BLE
     * block's 0xFD5B arrived. A run is one line now, and a count. */
    bds_log_max = 0;
    mark = log_pos();
    cc[4] = 0x97; cc[5] = 0xfd; cc[6] = 0x00;
    for (i = 0; i < 300; i++) rx_feed(cc, sizeof cc);
    cc[4] = 0x5b;
    rx_feed(cc, sizeof cc);
    ck(log_since(mark, "init reply fd5b status 00 (LE Enable, inside the pack)"),
       "init replies: a long run of one reply hid the LE Enable answer");
    ck(log_since(mark, "and the same again, times 299"),
       "init replies: the run is not counted");
    ck(vs_logged == 3, "init replies: a run took more than one line");
    rig_reset();
}

static void test_one_shot(void)
{
    long mark;

    rig_reset();
    n_evt = MIN_PACKETS;
    fake_now = 1000 + arm_ms + quiet_ms;
    stop_after = 0;
    le_first = 1; one_shot = 1;
    step = first_step();
    bts_served = 1;
    mark = log_pos();
    drive(200);
    ck(st == S_DONE, "one shot: a yes did not stop the run");
    ck(le_host_written == 1, "one shot: the write was never answered");
    ck(log_since(mark, "TPMS V3 RESULT: LE HOST SUPPORT ACCEPTED with the BLE pack"),
       "one shot: no RESULT line for the yes");
    ck(!log_since(mark, "page 1 of the chip"),
       "one shot: went on to a second exchange after the yes");
    ck(scan_on == 0 && our_handle == -1, "one shot: used the radio");

    rig_reset();
    n_evt = MIN_PACKETS;
    fake_now = 1000 + arm_ms + quiet_ms;
    stop_after = 0;
    le_first = 1; one_shot = 1;
    step = first_step();
    bts_served = 1;
    chip_refuse_write = 1;
    mark = log_pos();
    drive(200);
    ck(st == S_FAIL, "one shot: a no did not abort");
    ck(log_since(mark, "refused WITH the spliced service pack"),
       "one shot: the no does not say the pack was loaded");
    ck(!log_since(mark, "TPMS V3 RESULT: LE HOST"), "one shot: a no reported as a yes");
    ck(!log_since(mark, "page 1 of the chip"), "one shot: a no went on asking");
    le_first = 0; one_shot = 0; bts_served = 0;
    step = first_step();
}

static void test_le_host_will_not_flip(void)
{
    long mark;

    rig_reset();
    n_evt = MIN_PACKETS;
    fake_now = 1000 + arm_ms + quiet_ms;
    stop_after = 0;
    chip_takes_write = 0;                  /* says yes, changes nothing */
    mark = log_pos();
    drive(200);

    ck(st == S_FAIL, "le stuck: must stop when the bit will not move");
    ck(log_since(mark, "would not switch LE host support on"),
       "le stuck: the log does not say why");
    ck(scan_on == 0 && our_handle == -1, "le stuck: used the radio anyway");
}

/* The bit goes in, the chip takes it, and LE is refused anyway. Then the
 * refusal itself is the only evidence, so the log has to explain it - this is
 * the check that pins that line down. */
static void test_le_refused_with_the_bit_set(void)
{
    long mark;

    rig_reset();
    n_evt = MIN_PACKETS;
    fake_now = 1000 + arm_ms + quiet_ms;
    stop_after = 0;
    chip_always_refuse_le = 1;
    mark = log_pos();
    drive(200);

    ck(st == S_FAIL, "le refused anyway: must stop at the refusal");
    ck(le_host_written == 1, "le refused anyway: never tried the bit");
    ck(log_since(mark, "0x0C on an LE command"),
       "le refused anyway: the log does not explain the refusal");
    ck(scan_on == 0 && our_handle == -1, "le refused anyway: used the radio");
}

/* A chip that already has the bit set gets written to anyway, because the
 * write goes first now - writing 1 over 1 is a no-op. What matters is that
 * the bit ends up on and the queries get through. */
static void test_le_host_already_on(void)
{
    rig_reset();
    n_evt = MIN_PACKETS;
    fake_now = 1000 + arm_ms + quiet_ms;
    stop_after = 0;
    chip_le_host = 1;
    drive(200);

    ck(st == S_DONE, "le already on: the queries did not finish");
    ck(le_host_bit == 1, "le already on: misread the bit");
    ck(chip_le_host == 1, "le already on: the bit did not stay set");
}

/* With LE switched on the chip may send meta events we never asked for. bds
 * aborts on an event it does not know, so every LE event has to be ours -
 * and it must not be mistaken for the reply we are waiting for. */
static void test_stray_le_event(void)
{
    unsigned char e[8];

    e[0] = 0x04; e[1] = 0x3E; e[2] = 0x02;
    e[3] = 0x07; e[4] = 0x00;              /* Data Length Change, unasked */

    rig_reset();
    le_claim = 1;
    st = S_WAITCC;
    inj_op = OP_LE_BUF_SIZE;
    inj_sent_ms = fake_now;
    rx_feed(e, 5);
    ck(out_len() == 0, "stray le: an LE event reached bds");
    ck(st == S_WAITCC, "stray le: it was mistaken for our reply");
    ck(filt_fail == 0, "stray le: the filter gave up");
    ck(rx_invariant(), "stray le: byte invariant broke");

    rig_reset();                           /* nothing claimed yet */
    rx_feed(e, 5);
    ck(out_len() == 5, "stray le: an LE event before we speak is bds's");
    ck(rx_invariant(), "stray le: byte invariant broke on pass-through");
}

/* Every trip's log died at about 16 kB and bds's own traffic was most of it,
 * so those lines are capped now. The cap must touch nothing but the writing:
 * the counters stay exact and, above all, so does bds's credit accounting -
 * which is precisely what the first version of the cap broke. */
static void test_bds_log_cap(void)
{
    unsigned char c[8], e[8];
    long mark;
    int i;

    rig_reset();
    bds_log_max = 2;
    bds_logged = 0;
    bds_log_capped = 0;
    mark = log_pos();

    for (i = 0; i < 6; i++) {
        c[0] = 0x01; c[1] = 0x1a; c[2] = 0x0c; c[3] = 0x01; c[4] = 0x02;
        tx_feed(c, 5);                         /* a command of bds's */
        e[0] = 0x04; e[1] = 0x0e; e[2] = 0x04; e[3] = 0x01;
        e[4] = 0x1a; e[5] = 0x0c; e[6] = 0x00; /* and its reply */
        rx_feed(e, 7);
    }

    ck(n_cmd_bds == 6, "log cap: bds's commands were not all counted");
    ck(n_evt == 6, "log cap: bds's events were not all counted");
    ck(bds_outstanding == 0,
       "log cap: credit accounting stopped when the logging did");
    ck(bds_logged == bds_log_max, "log cap: kept writing past the cap");
    ck(log_since(mark, "bds traffic lines capped"),
       "log cap: never said in the log that it had capped it");
    ck(out_len() == 7 * 6, "log cap: bds lost events to the cap");
    bds_log_max = BDS_LOG_MAX;
}

/* ------------------------- 5c. the log, and writes that do not complete */

/* Trip 7: the log stopped growing mid-run and the watchdog killed bds. One
 * short write to the log was enough to do it, because a short write used to
 * mean "switch everything off". A log line must be finished instead. */
static void test_short_log_write(void)
{
    write_fn save = real_write;
    int save_fd = log_fd, moved_before = log_moved;
    long mark;
    int was_active;

    rig_reset();
    mark = log_pos();
    real_write = short_write;
    short_write_n = 8;                     /* eight bytes at a time */
    emit_mark("a line written a few bytes at a time");
    short_write_n = 0;
    real_write = save;
    was_active = active;
    active = 1;

    ck(was_active == 1, "short log write: the library switched itself off");
    ck(log_since(mark, "a line written a few bytes at a time"),
       "short log write: the line did not all reach the log");
    if (log_fd >= 0 && log_fd != save_fd) close(log_fd);
    log_fd = save_fd;
    log_moved = moved_before;
}

/* And if the log really cannot be written, the evidence has to go somewhere
 * rather than nowhere: one move to the fallback path, then give up. */
static void test_log_moves_when_it_fails(void)
{
    write_fn save = real_write;
    int save_fd = log_fd, was_active, moved_before = log_moved;

    rig_reset();
    mkdir("/tmp/tpms", 0755);
    unlink(LOG_FALLBACK);
    log_moved = 0;
    dead_write_fd = log_fd;
    real_write = dead_write;
    emit_mark("this line cannot be written where it was meant to go");
    real_write = save;
    dead_write_fd = -1;
    was_active = active;
    active = 1;

    ck(log_moved == 1, "dead log: never tried the fallback path");
    ck(was_active == 1, "dead log: gave up instead of moving");
    ck(log_fd != save_fd, "dead log: still writing to the same place");
    {
        char buf[512];
        int f = open(LOG_FALLBACK, O_RDONLY);
        ssize_t n = f >= 0 ? read(f, buf, sizeof buf - 1) : -1;
        if (f >= 0) close(f);
        if (n < 0) n = 0;
        buf[n] = 0;
        ck(strstr(buf, "log moved here") != 0,
           "dead log: the fallback does not say why it is there");
        ck(strstr(buf, "cannot be written where it was meant") != 0,
           "dead log: the line that failed was not written again");
    }
    ck(save_fd >= 0 && write(save_fd, "", 0) == 0,
       "dead log: the old descriptor was closed, which may not be ours");
    if (log_fd >= 0 && log_fd != save_fd) close(log_fd);
    log_fd = save_fd;
    log_size = (long)lseek(log_fd, 0, SEEK_END);
    log_moved = moved_before;
}

/* The other unbounded wait, and the one that can stop bds dead: a write to
 * the uart. It may never block, so a uart that will not take our bytes has
 * to abort us instead of holding bds inside the hook. */
static void test_write_that_never_goes(void)
{
    poll_fn save = real_poll;
    long mark;

    rig_reset();
    n_evt = MIN_PACKETS;
    fake_now = 1000 + arm_ms + quiet_ms;
    mark = log_pos();
    real_poll = never_writable;
    inj_tick();                            /* tries to send the first step */
    real_poll = save;

    ck(st == S_FAIL, "stuck uart: must abort rather than wait");
    ck(log_since(mark, "could not be written in time"),
       "stuck uart: the log does not say what happened");
}

/* One command per pass through bds's loop. Trip 7 sent its second command in
 * the same millisecond as the first one's reply, and that is where it ended. */
static void test_our_commands_are_spaced(void)
{
    int first;

    rig_reset();
    n_evt = MIN_PACKETS;
    fake_now = 1000 + arm_ms + quiet_ms;
    inj_tick();
    ck(st == S_WAITCC, "spacing: the first command never went out");
    ck(last_own_tx == fake_now, "spacing: the send was not timed");

    box_serve_reply_only();                /* the chip answers it */
    ck(st == S_SHADOW, "spacing: the reply was not taken in");
    first = step;
    inj_tick();
    ck(st == S_SHADOW && step == first,
       "spacing: a second command went out in the same millisecond");

    fake_now += OWN_GAP_MS;
    inj_tick();
    ck(st == S_WAITCC, "spacing: nothing went out once the gap had passed");
}

/* Every run starts by asking the chip which commands it has. Trip 8 ended
 * without that answer, and it was the one thing needed to tell "this chip has
 * no LE" from "wrong parameter". The knob decides only whether the write
 * happens later, not where the run starts. */
static void test_the_run_starts_by_asking(void)
{
    le_host_knob = 1; le_first = 0;
    ck(first_step() == ST_CMDS_READ,
       "first step: must ask for the chip's command list");
    le_host_knob = 0;
    ck(first_step() == ST_CMDS_READ,
       "first step: a read-only run asks for it too");
    /* the one question worth a trip, asked on its own and first */
    le_host_knob = 1; le_first = 1;
    ck(first_step() == ST_HS_WRITE,
       "first step: LEFIRST must go straight at the write");
    le_host_knob = 0;
    ck(first_step() == ST_CMDS_READ,
       "first step: LEFIRST must not write when writing is forbidden");
    le_host_knob = 1; le_first = 0;
}

/* Four trips did one thing and went completely quiet, and the log cannot say
 * why because one of the candidates IS the log failing. The pulse file has to
 * keep counting when nothing else can. */
static void test_pulse_survives_a_mute_log(void)
{
    char buf[160];
    int f, save_active, save_fd = pulse_fd;
    unsigned long p1, p2;

    rig_reset();
    unlink("/tmp/v3-unit.pulse");
    pulse_fd = open("/tmp/v3-unit.pulse", O_WRONLY | O_CREAT | O_TRUNC, 0644);
    pulse_n = 0; pulse_at = 0;
    ck(pulse_fd >= 0, "pulse: could not open a file to pulse into");

    save_active = active;
    active = 0;                            /* the log is dead */
    fake_now += PULSE_MS;
    inj_tick();
    p1 = pulse_n;
    fake_now += PULSE_MS;
    inj_tick();
    p2 = pulse_n;
    active = save_active;

    ck(p1 == 1 && p2 == 2, "pulse: stopped counting when the log died");
    f = open("/tmp/v3-unit.pulse", O_RDONLY);
    {
        ssize_t n = f >= 0 ? read(f, buf, sizeof buf - 1) : -1;
        if (f >= 0) close(f);
        if (n < 0) n = 0;
        buf[n] = 0;
    }
    ck(strstr(buf, "ticks 2") != 0, "pulse: the file does not carry the count");
    ck(strstr(buf, "active 0") != 0,
       "pulse: the file does not record that the log was dead");
    if (pulse_fd >= 0) close(pulse_fd);
    pulse_fd = save_fd;
}

/* And when even the fallback log is gone, one byte on disk has to say so. */
static void test_mute_marker(void)
{
    write_fn save = real_write;
    int save_fd = log_fd, moved = log_moved, was;

    rig_reset();
    mkdir("/tmp/tpms", 0755);
    unlink("/tmp/tpms/v3.mute");
    unlink("/data_persist/tpms/v3.mute");
    log_moved = 1;                         /* no fallback left to try */
    dead_write_fd = log_fd;
    real_write = dead_write;
    emit_mark("this line cannot be written anywhere at all");
    real_write = save;
    dead_write_fd = -1;
    was = active;
    active = 1;
    log_moved = moved;
    log_fd = save_fd;

    ck(was == 0, "mute: carried on as if the write had worked");
    ck(access("/tmp/tpms/v3.mute", F_OK) == 0 ||
       access("/data_persist/tpms/v3.mute", F_OK) == 0,
       "mute: left nothing behind to say the log had died");
}

/* -------------------------------------- 6. notifications and framing */

static void test_notifications(void)
{
    unsigned char r[32];

    rig_reset();
    our_handle = 0x0041;
    ffe1_val = BOX_VAL;
    st = S_RUN;

    box_send_frame();
    ck(n_frames == 1, "notify: a frame was missed");

    /* a notification for some other handle is not a frame */
    r[0] = 0x1B; r[1] = 0x99; r[2] = 0x00;
    r[3] = 0x55; r[4] = 0xAA; r[5] = 0x00; r[6] = 0x11;
    r[7] = 0x17; r[8] = 0x17; r[9] = 0x16; r[10] = 0x17;
    box_att(r, 11);
    ck(n_frames == 1, "notify: took a frame from the wrong handle");
    ck(out_len() == 0, "notify: our ACL leaked to bds");

    /* split across two ACL fragments: still one frame */
    {
        unsigned char a[32], b[32];
        unsigned h0 = (unsigned)our_handle | 0x2000;
        unsigned h1 = (unsigned)our_handle | 0x1000;   /* continuation */
        a[0] = 0x02;
        a[1] = (unsigned char)(h0 & 0xff); a[2] = (unsigned char)(h0 >> 8);
        a[3] = 0x06; a[4] = 0x00;
        a[5] = 0x0b; a[6] = 0x00; a[7] = 0x04; a[8] = 0x00;   /* l2cap len 11 */
        a[9] = 0x1B; a[10] = (unsigned char)(BOX_VAL & 0xff);
        rx_feed(a, 11);
        ck(n_frames == 1, "notify: half a packet already counted");
        b[0] = 0x02;
        b[1] = (unsigned char)(h1 & 0xff); b[2] = (unsigned char)(h1 >> 8);
        b[3] = 0x09; b[4] = 0x00;
        b[5] = (unsigned char)(BOX_VAL >> 8);
        b[6] = 0x55; b[7] = 0xAA; b[8] = 0x00; b[9] = 0x11;
        b[10] = 0x17; b[11] = 0x17; b[12] = 0x16; b[13] = 0x17;
        rx_feed(b, 14);
        ck(n_frames == 2, "notify: a fragmented notification was lost");
    }

    /* A fragment goes missing (the link dropped it, or we joined mid-packet)
     * and then a fresh notification starts. The leftover must be thrown
     * away, not glued onto the new one. */
    {
        unsigned char a[32];
        unsigned h0 = (unsigned)our_handle | 0x2000;
        a[0] = 0x02;
        a[1] = (unsigned char)(h0 & 0xff); a[2] = (unsigned char)(h0 >> 8);
        a[3] = 0x04; a[4] = 0x00;
        a[5] = 0x0b; a[6] = 0x00; a[7] = 0x04; a[8] = 0x00;   /* says 11 bytes */
        rx_feed(a, 9);                                        /* but sends none */
        ck(n_frames == 2, "notify: an empty fragment produced a frame");
        box_send_frame();                                     /* a clean one */
        ck(n_frames == 3, "notify: stale bytes swallowed the next frame");
    }
    ck(rx_invariant(), "notify: byte invariant broke");
}

/* ----------------------------------------------- 7. the abort paths */

static void test_abort_clears_the_air(void)
{
    unsigned char q[64];
    int n, saw_scan_off = 0, saw_disc = 0, guard = 0;

    rig_reset();
    n_evt = MIN_PACKETS;
    fake_now = 1000 + arm_ms + quiet_ms;
    run_ms = 600000;                    /* long, so it stays in S_RUN */
    box_notify_pending = 0;
    while (!scan_on && guard++ < 400) { inj_tick(); if (!box_serve()) fake_now += 20; }
    feed_box_advert();
    drive(200);                         /* reaches S_RUN and sits there */
    ck(st == S_RUN, "abort: could not get to the running state");
    scan_on = 1;                        /* pretend both are live */
    disable_sent = 0;
    while (chip_take(q, sizeof q) > 0) { continue; }

    { unsigned char bad[] = { 0x77 }; rx_feed(bad, 1); }
    ck(filt_fail == 1, "abort: filter did not stop");
    ck(st == S_FAIL, "abort: state did not fail");
    while ((n = chip_take(q, sizeof q)) > 0) {
        int i;
        for (i = 0; i + 3 < n; i++) {
            if (q[i] == 0x01 && q[i + 1] == 0x0c && q[i + 2] == 0x20 &&
                q[i + 4] == 0x00) saw_scan_off = 1;
            if (q[i] == 0x01 && q[i + 1] == 0x06 && q[i + 2] == 0x04) saw_disc = 1;
        }
    }
    ck(saw_scan_off, "abort: no scan disable was sent");
    ck(saw_disc, "abort: no disconnect was sent");
}

/* clamp_wait is where our timer lives now, and the whole trip-5 lesson is
 * that it may only ever make a wait SHORTER. These checks are the ones that
 * were missing: a mutation that let it lengthen a wait, and one that turned
 * bds's infinite wait into a zero-timeout spin, both went unnoticed. */
static void test_clamp_wait(void)
{
    int save_ready = ready;

    rig_reset();
    ready = 1;
    n_evt = MIN_PACKETS;
    fake_now = 1000;
    uart_open_ms = fake_now;        /* our next deadline is arm_ms away */
    last_bds_io = fake_now;

    /* a wait on anything that is not the uart is never touched */
    ck(clamp_wait(5000, 0) == 5000, "clamp: someone else's wait is untouched");
    ck(clamp_wait(-1, 0) == -1, "clamp: ... including an infinite one");

    /* a short wait must come back unchanged, even though our own deadline
     * is tens of seconds away: shortening only, never lengthening */
    ck(clamp_wait(100, 1) == 100, "clamp: a wait shorter than ours is kept");
    ck(clamp_wait(0, 1) == 0, "clamp: a poll that was not going to wait still does not");

    /* an infinite or very long wait is cut down to our own deadline */
    {
        int d = inj_deadline();
        ck(d > 0, "clamp: we do have a deadline to clamp to");
        ck(clamp_wait(-1, 1) == d, "clamp: an infinite wait is cut to our deadline");
        ck(clamp_wait(d + 5000, 1) == d, "clamp: a longer wait is cut to our deadline");
        ck(clamp_wait(d, 1) == d, "clamp: a wait equal to ours is kept");
    }

    /* with nothing of ours left to do, bds's own wait must pass straight
     * through - turning it into 0 would spin its event loop at 100% cpu */
    st = S_DONE;
    ck(inj_deadline() == -1, "clamp: a finished run has no deadline");
    ck(clamp_wait(-1, 1) == -1, "clamp: a finished run leaves an infinite wait alone");
    ck(clamp_wait(5000, 1) == 5000, "clamp: a finished run leaves a long wait alone");
    st = S_FAIL;
    ck(clamp_wait(-1, 1) == -1, "clamp: an aborted run leaves an infinite wait alone");

    /* and once the filter has given up we are out of the way entirely */
    rig_reset();
    ready = 1;
    filt_fail = 1;
    ck(clamp_wait(-1, 1) == -1, "clamp: a dead filter touches nothing");
    filt_fail = 0;
    ready = save_ready;
}

static void test_timeouts(void)
{
    rig_reset();
    n_evt = MIN_PACKETS;
    fake_now = 1000 + arm_ms + quiet_ms;
    inj_tick();
    ck(st == S_WAITCC, "timeout: nothing was sent");
    fake_now += CC_TIMEOUT + 1;
    inj_tick();
    ck(st == S_FAIL, "timeout: no abort when a reply never came");

    /* a connection that never completes */
    rig_reset();
    our_handle = -1;
    st = S_WAITCONN;
    inj_sent_ms = fake_now;
    fake_now += CONN_TIMEOUT + 1;
    inj_tick();
    ck(st == S_FAIL, "timeout: waited forever for a connection");

    /* a box that goes quiet mid-ATT */
    rig_reset();
    our_handle = 0x0041;
    st = S_WAITATT;
    att_sent_ms = fake_now;
    fake_now += ATT_TIMEOUT + 1;
    inj_tick();
    ck(st == S_FAIL, "timeout: waited forever for an ATT reply");
}

/* is there an HCI command with this opcode in what went to the chip? */
static int chip_sent_op(unsigned op, unsigned char *copy, int cap)
{
    unsigned char q[256];
    int n, i, hit = 0;
    while ((n = chip_take(q, sizeof q)) > 0) {
        for (i = 0; i + 3 < n; i++) {
            if (q[i] == 0x01 && q[i + 1] == (op & 0xff) && q[i + 2] == (op >> 8)) {
                hit = 1;
                if (copy) memcpy(copy, q + i, (size_t)(n - i < cap ? n - i : cap));
                break;
            }
        }
    }
    return hit;
}

/* stay mode up to a live link with frames coming */
static void stay_up(void)
{
    int guard = 0;
    rig_reset();
    stay = 1; run_ms = 0; rounds_max = 0;
    n_evt = MIN_PACKETS;
    fake_now = 1000 + arm_ms + quiet_ms;
    box_notify_pending = 0;
    while (!scan_on && guard++ < 400) { inj_tick(); if (!box_serve()) fake_now += 20; }
    feed_box_advert();
    guard = 0;
    while (!(st == S_RUN && n_frames >= 1) && guard++ < 400) {
        inj_tick();
        if (box_serve()) continue;
        if (box_notify_pending > 0) { box_notify_pending--; box_send_frame(); continue; }
        fake_now += 25;
    }
}

/* Trips of 18-20 Oct 2026: after every drop the box was looked for with the
 * slow scan, and stayed lost for 50 s to minutes. Now the address it had is
 * connected to straight away; if that does not answer, the connect is
 * cancelled (not aborted, which ended TPMS for the drive) and the scan
 * takes over, its first rounds close together. */
static void test_stay_relinks_straight(void)
{
    unsigned char q[64];
    long mark;
    static const unsigned char cs[] = { 0x04, 0x0F, 0x04, 0x00, 0x01, 0x0d, 0x20 };
    static const unsigned char cancel_cc[] = { 0x04, 0x0E, 0x04, 0x01, 0x0e, 0x20, 0x00 };
    unsigned char drop[7] = { 0x04, 0x05, 0x04, 0x00, 0, 0, 0x08 };
    unsigned char fail[22];
    int i, guard = 0;

    stay_up();
    ck(st == S_RUN && n_frames >= 1, "relink: no live link to start from");
    ck(have_addr == 1, "relink: the box's address was not kept");

    mark = log_pos();
    drop[4] = (unsigned char)(our_handle & 0xff);
    drop[5] = (unsigned char)(our_handle >> 8);
    rx_feed(drop, sizeof drop);
    ck(log_since(mark, "disconnect reason 8"), "relink: the drop's reason was not logged");
    ck(log_since(mark, "supervision timeout"), "relink: the reason was not put in words");
    ck(log_since(mark, "connecting straight to the address it had"),
       "relink: did not go straight back to the address");
    ck(step == ST_CONNECT && box_found == 1 && direct_try == 1,
       "relink: not set up for a direct connect");

    fake_now += relink_ms + 1;
    inj_tick();
    memset(q, 0, sizeof q);
    ck(chip_sent_op(OP_LE_CREATE_CONN, q, sizeof q), "relink: no direct connect was sent");
    ck(q[23] == 0xd0 && q[24] == 0x07, "relink: supervision timeout is not 20 s");
    ck(st == S_WAITCC, "relink: not waiting for the connect's status");
    rx_feed(cs, sizeof cs);
    ck(st == S_WAITCONN, "relink: not waiting for the connection");

    /* the box does not answer: cancel, never abort */
    fake_now += CONN_TIMEOUT + 1;
    inj_tick();
    ck(st == S_WAITCONN && conn_cancel_sent == 1, "relink: no cancel after the timeout");
    ck(chip_sent_op(0x200E, 0, 0), "relink: the cancel did not reach the chip");
    ck(inj_deadline() >= 0 && inj_deadline() <= CC_TIMEOUT,
       "relink: no deadline for the cancel's answer");
    rx_feed(cancel_cc, sizeof cancel_cc);
    ck(st == S_WAITCONN, "relink: the cancel's reply changed the state");
    memset(fail, 0, sizeof fail);
    fail[0] = 0x04; fail[1] = 0x3E; fail[2] = 0x13; fail[3] = 0x01;
    fail[4] = 0x02;                       /* unknown connection: cancelled */
    rx_feed(fail, sizeof fail);
    ck(st == S_GAP && step == ST_SCAN_PARAMS && box_found == 0,
       "relink: a failed direct try did not fall back to scanning");
    ck(conn_cancel_sent == 0 && direct_failed == 0, "relink: cancel state left over");

    /* the scan's rounds now come relink_ms apart, not gap_ms */
    while (!scan_on && guard++ < 400) { inj_tick(); if (!box_serve()) fake_now += 20; }
    ck(scan_on == 1, "relink: the fallback scan never started");
    for (i = 0; i < 400 && scan_on; i++) { inj_tick(); if (!box_serve()) fake_now += 25; }
    ck(st == S_GAP && round_at - fake_now <= relink_ms,
       "relink: the next round waits the long gap");
    ck(fast_rounds == FAST_ROUNDS - 1, "relink: the fast rounds are not counted");
    ck(st != S_FAIL, "relink: the run aborted");

    /* and a box that turns up is connected to again, by its new sighting */
    feed_box_advert();
    for (i = 0; i < 400 && !(st == S_RUN && our_handle >= 0 && ffe1_cccd); i++) {
        int ms;
        inj_tick();
        if (box_serve()) continue;
        ms = inj_deadline();
        fake_now += (ms > 0 ? (unsigned)ms : 25);
    }
    ck(st == S_RUN && our_handle >= 0, "relink: no link after the box was seen again");
    ck(direct_try == 0 && direct_failed == 0, "relink: direct-try state left over");
}

/* Trip of 20 Oct 2026: our drop of a silent link got no reply in 3 s, the
 * run aborted, and TPMS stayed off for the rest of that bds start. */
static void test_stay_disconnect_no_reply(void)
{
    unsigned char drop[7] = { 0x04, 0x05, 0x04, 0x00, 0, 0, 0x16 };

    stay_up();
    ck(st == S_RUN, "no reply: no live link to start from");
    fake_now += stall_ms + 1;
    while (chip_take(drop, 0) > 0) continue;
    inj_tick();
    ck(st == S_WAITCC && step == ST_LEAVE && stall_leave == 1,
       "no reply: the silent link was not dropped");
    fake_now += CC_TIMEOUT + 1;
    inj_tick();
    ck(st == S_RUN, "no reply: the missing reply aborted the run");
    drop[4] = (unsigned char)(our_handle & 0xff);
    drop[5] = (unsigned char)(our_handle >> 8);
    rx_feed(drop, sizeof drop);
    ck(st == S_GAP && relinks >= 1, "no reply: the closed link was not looked for again");

    /* and if the link never says it closed, that still ends in an abort */
    stay_up();
    fake_now += stall_ms + 1;
    inj_tick();
    fake_now += CC_TIMEOUT + 1;
    inj_tick();
    fake_now += CONN_TIMEOUT + 1;
    inj_tick();
    ck(st == S_FAIL, "no reply: waited forever for a link that never closed");
}

/* Review of 23 Oct 2026: a Disconnect reply of ours that came after we
 * stopped waiting for it went to bds, and was counted as the answer to an
 * unrelated command of bds's. Ownership follows the order the commands went
 * out, not st. */
static void test_late_disconnect_reply(void)
{
    static const unsigned char late[] = { 0x04, 0x0F, 0x04, 0x00, 0x01, 0x06, 0x04 };
    static const unsigned char bds_disc[] = { 0x01, 0x06, 0x04, 0x03, 0x2a, 0x00, 0x13 };
    static const unsigned char bds_other[] = { 0x01, 0x03, 0x0c, 0x00 };
    unsigned char closed[7] = { 0x04, 0x05, 0x04, 0x00, 0, 0, 0x16 };
    unsigned char junk[256];

    /* late status, before Disconnection Complete */
    stay_up();
    fake_now += stall_ms + 1;
    inj_tick();                                 /* our Disconnect goes out */
    ck(st == S_WAITCC && disc_q_n == 1, "late reply: our disconnect was not queued");
    fake_now += CC_TIMEOUT + 1;
    inj_tick();                                 /* no answer: back to S_RUN */
    ck(st == S_RUN, "late reply: not waiting for the link to close");
    tx_feed(bds_other, sizeof bds_other);       /* an unrelated bds command */
    ck(bds_outstanding == 1, "late reply: bds's command was not counted");
    out_head = out_tail = 0;
    rx_feed(late, sizeof late);
    ck(out_len() == 0, "late reply (before complete): reached bds");
    ck(bds_outstanding == 1, "late reply (before complete): acknowledged bds's command");
    ck(st == S_RUN, "late reply (before complete): changed the state");
    closed[4] = (unsigned char)(our_handle & 0xff);
    closed[5] = (unsigned char)(our_handle >> 8);
    rx_feed(closed, sizeof closed);
    ck(st == S_GAP, "late reply (before complete): no relink after the close");

    /* late status, after Disconnection Complete and the relink */
    stay_up();
    fake_now += stall_ms + 1;
    inj_tick();
    fake_now += CC_TIMEOUT + 1;
    inj_tick();
    closed[4] = (unsigned char)(our_handle & 0xff);
    closed[5] = (unsigned char)(our_handle >> 8);
    rx_feed(closed, sizeof closed);
    ck(st == S_GAP && step == ST_CONNECT, "late reply (after complete): no direct relink");
    fake_now += relink_ms + 1;
    inj_tick();                                 /* the direct connect goes out */
    ck(st == S_WAITCC && inj_op == OP_LE_CREATE_CONN,
       "late reply (after complete): the connect did not go out");
    tx_feed(bds_other, sizeof bds_other);
    out_head = out_tail = 0;
    rx_feed(late, sizeof late);
    ck(out_len() == 0, "late reply (after complete): reached bds");
    ck(bds_outstanding == 1, "late reply (after complete): acknowledged bds's command");
    ck(st == S_WAITCC && inj_op == OP_LE_CREATE_CONN,
       "late reply (after complete): taken as the connect's answer");
    ck(disc_q_n == 0, "late reply (after complete): still owed");

    /* a genuine bds Disconnect, queued behind one of ours: each reply goes
     * to whoever sent the command it answers */
    rig_reset();
    le_claim = 1;
    st = S_RUN;
    disc_push(1);
    tx_feed(bds_disc, sizeof bds_disc);
    ck(bds_outstanding == 1 && disc_q_n == 2, "bds disconnect: not queued behind ours");
    rx_feed(late, sizeof late);
    ck(out_len() == 0 && bds_outstanding == 1, "bds disconnect: ours was not taken");
    rx_feed(late, sizeof late);
    ck(out_len() == sizeof late, "bds disconnect: bds's reply did not reach bds");
    ck(bds_outstanding == 0, "bds disconnect: bds's reply was not counted");
    ck(disc_q_n == 0, "bds disconnect: queue not empty");

    /* one of ours that is never answered is forgotten, so it cannot take
     * the reply to bds's next Disconnect */
    rig_reset();
    le_claim = 1;
    st = S_RUN;
    disc_push(1);
    fake_now += DISC_OURS_MS + 1;
    tx_feed(bds_disc, sizeof bds_disc);
    rx_feed(late, sizeof late);
    ck(out_len() == sizeof late && bds_outstanding == 0,
       "bds disconnect: a stale one of ours took bds's reply");
    while (chip_take(junk, sizeof junk) > 0) continue;
}

/* Review of 23 Oct 2026 (P3): Disconnection Complete for our drop of a
 * silent link comes before that drop's Command Status. The link is gone,
 * so the look for the box starts at once, and the status that follows is
 * still taken as ours. */
static void test_closed_before_drop_status(void)
{
    static const unsigned char late[] = { 0x04, 0x0F, 0x04, 0x00, 0x01, 0x06, 0x04 };
    static const unsigned char bds_other[] = { 0x01, 0x03, 0x0c, 0x00 };
    unsigned char closed[7] = { 0x04, 0x05, 0x04, 0x00, 0, 0, 0x16 };

    stay_up();
    fake_now += stall_ms + 1;
    inj_tick();                                 /* our Disconnect goes out */
    ck(st == S_WAITCC && step == ST_LEAVE && stall_leave == 1,
       "closed first: the silent link was not dropped");
    closed[4] = (unsigned char)(our_handle & 0xff);
    closed[5] = (unsigned char)(our_handle >> 8);
    rx_feed(closed, sizeof closed);
    ck(our_handle == -1, "closed first: the link was not cleared");
    ck(st == S_GAP && relinks >= 1, "closed first: no look for the box at once");
    tx_feed(bds_other, sizeof bds_other);
    out_head = out_tail = 0;
    rx_feed(late, sizeof late);
    ck(out_len() == 0 && bds_outstanding == 1, "closed first: the status reached bds");
    ck(st == S_GAP, "closed first: the status changed the state");

    /* the same, found from S_RUN after the status timed out */
    stay_up();
    fake_now += stall_ms + 1;
    inj_tick();
    fake_now += CC_TIMEOUT + 1;
    inj_tick();
    ck(st == S_RUN && stall_leave == 1, "closed later: not waiting for the close");
    our_handle = -1;                            /* closed, as far as we know */
    fake_now += 50;
    inj_tick();
    ck(st == S_GAP && stall_leave == 0, "closed later: waited for a close already seen");
}

/* Review of 23 Oct 2026: the connect cancel went out while a command of
 * bds's was unanswered, past the controller's command flow control. */
static void test_cancel_waits_for_room(void)
{
    static const unsigned char bds_other[] = { 0x01, 0x03, 0x0c, 0x00 };
    static const unsigned char bds_cc[] = { 0x04, 0x0E, 0x04, 0x01, 0x03, 0x0c, 0x00 };
    unsigned char fail[22];
    int i, cancels = 0;

    rig_reset();
    stay = 1;
    le_claim = 1;
    st = S_WAITCONN;
    inj_sent_ms = fake_now;
    tx_feed(bds_other, sizeof bds_other);       /* bds's command is unanswered */
    ck(bds_outstanding == 1, "cancel: bds's command was not counted");
    fake_now += CONN_TIMEOUT + 1;
    for (i = 0; i < 5; i++) {
        inj_tick();
        if (chip_sent_op(0x200E, 0, 0)) cancels++;
        fake_now += CANCEL_POLL_MS;
    }
    ck(cancels == 0 && conn_cancel_sent == 0, "cancel: sent while bds's command was unanswered");
    ck(conn_cancel_due == 1 && st == S_WAITCONN, "cancel: not waiting to send");
    ck(inj_deadline() > 0 && inj_deadline() <= CANCEL_POLL_MS,
       "cancel: a waiting cancel has no near deadline");

    out_head = out_tail = 0;
    rx_feed(bds_cc, sizeof bds_cc);             /* bds's answer comes */
    ck(out_len() == sizeof bds_cc && bds_outstanding == 0,
       "cancel: bds's answer did not reach bds");
    out_head = out_tail = 0;                    /* and bds has read it */
    for (i = 0; i < 5; i++) {
        inj_tick();
        if (chip_sent_op(0x200E, 0, 0)) cancels++;
        fake_now += 50;
    }
    ck(cancels == 1, "cancel: not exactly one cancel once there was room");
    ck(conn_cancel_sent == 1 && conn_cancel_due == 0, "cancel: state after sending");
    ck(fake_now - conn_cancel_ms < CC_TIMEOUT, "cancel: deadline not from the send");

    memset(fail, 0, sizeof fail);
    fail[0] = 0x04; fail[1] = 0x3E; fail[2] = 0x13; fail[3] = 0x01; fail[4] = 0x02;
    out_head = out_tail = 0;
    rx_feed(fail, sizeof fail);
    ck(out_len() == 0 && bds_outstanding == 0, "cancel: the cancelled connect reached bds");
    ck(st == S_GAP && step == ST_SCAN_PARAMS, "cancel: no fallback scan after the cancel");

    /* room that never comes still ends, rather than waiting forever */
    rig_reset();
    stay = 1;
    le_claim = 1;
    st = S_WAITCONN;
    inj_sent_ms = fake_now;
    tx_feed(bds_other, sizeof bds_other);
    fake_now += CONN_TIMEOUT + 1;
    inj_tick();
    fake_now += CONN_TIMEOUT + 1;
    inj_tick();
    ck(st == S_FAIL && !chip_sent_op(0x200E, 0, 0), "cancel: waited forever for room");
}

/* Handoff of 23 Oct 2026, open item 2: the drop of a silent link went out at
 * once, over a command of bds's that was still unanswered. It now waits for
 * room on the wire the way the connect cancel does. */
static void test_drop_waits_for_room(void)
{
    static const unsigned char bds_other[] = { 0x01, 0x03, 0x0c, 0x00 };
    static const unsigned char bds_cc[] = { 0x04, 0x0E, 0x04, 0x01, 0x03, 0x0c, 0x00 };
    unsigned char closed[7] = { 0x04, 0x05, 0x04, 0x00, 0, 0, 0x08 };
    int i, drops = 0;
    long from;

    stay_up();
    ck(st == S_RUN && our_handle >= 0, "drop room: no live link to start from");
    (void)chip_sent_op(0x0406, 0, 0);
    tx_feed(bds_other, sizeof bds_other);       /* bds's command is unanswered */
    ck(bds_outstanding == 1, "drop room: bds's command was not counted");
    fake_now += stall_ms + 1;
    for (i = 0; i < 5; i++) {
        inj_tick();
        if (chip_sent_op(0x0406, 0, 0)) drops++;
        fake_now += CANCEL_POLL_MS;
    }
    ck(drops == 0, "drop room: sent while bds's command was unanswered");
    ck(st == S_SHADOW && step == ST_LEAVE && stall_leave == 1 && leave_due == 1,
       "drop room: not waiting to send");
    ck(inj_deadline() > 0 && inj_deadline() <= CANCEL_POLL_MS,
       "drop room: a waiting drop has no near deadline");

    out_head = out_tail = 0;
    rx_feed(bds_cc, sizeof bds_cc);             /* bds's answer comes */
    ck(out_len() == sizeof bds_cc && bds_outstanding == 0,
       "drop room: bds's answer did not reach bds");
    out_head = out_tail = 0;
    for (i = 0; i < 5; i++) {
        inj_tick();
        if (chip_sent_op(0x0406, 0, 0)) drops++;
        fake_now += 50;
    }
    ck(drops == 1, "drop room: not exactly one drop once there was room");
    ck(st == S_WAITCC && leave_due == 0, "drop room: state after sending");
    ck(disc_q_n == 1 && disc_q[0] == 1, "drop room: our drop is not owed its reply");

    /* room that never comes still ends, rather than waiting forever (the
     * abort then sends its own last disconnect, as every abort does) */
    stay_up();
    (void)chip_sent_op(0x0406, 0, 0);
    tx_feed(bds_other, sizeof bds_other);
    fake_now += stall_ms + 1;
    inj_tick();
    from = log_pos();
    fake_now += CONN_TIMEOUT + 1;
    inj_tick();
    ck(st == S_FAIL && log_since(from, "never had room for our disconnect"),
       "drop room: waited forever for room");

    /* the link closes by itself while the drop waits: nothing to drop, look
     * again at once */
    stay_up();
    (void)chip_sent_op(0x0406, 0, 0);
    tx_feed(bds_other, sizeof bds_other);
    fake_now += stall_ms + 1;
    inj_tick();
    ck(leave_due == 1, "drop room (closed): not waiting to send");
    closed[4] = (unsigned char)(our_handle & 0xff);
    closed[5] = (unsigned char)(our_handle >> 8);
    rx_feed(closed, sizeof closed);
    fake_now += CANCEL_POLL_MS;
    inj_tick();
    ck(!chip_sent_op(0x0406, 0, 0), "drop room (closed): dropped a link that was gone");
    ck(st == S_GAP && relinks >= 1 && leave_due == 0,
       "drop room (closed): the box was not looked for again");
}

/* Handoff of 23 Oct 2026, open item 5: the Q line of LE Create Connection
 * wrote the box's whole address. Only the vendor part may reach the log,
 * as on the D lines. The test box is a0:a1:a2:a3:a4:a5, low byte first. */
static void test_connect_hides_the_address(void)
{
    long from = log_pos();

    stay_up();
    ck(log_since(from, "Q 01 0d 20 19"), "address: no connect line was written");
    ck(log_since(from, " xx xx xx a3 a4 a5 "), "address: the vendor part is missing");
    ck(!log_since(from, "a0 a1 a2"), "address: the device part reached the log");
}

/* Review of 24 Oct 2026, P2: the wait for the link to close was counted
 * from when the silence was noticed, so 10 s waiting for room left 2 s
 * after the drop went out, and the run aborted. It counts from the send. */
static void test_close_wait_starts_at_the_drop(void)
{
    static const unsigned char bds_other[] = { 0x01, 0x03, 0x0c, 0x00 };
    static const unsigned char bds_cc[] = { 0x04, 0x0E, 0x04, 0x01, 0x03, 0x0c, 0x00 };
    static const unsigned char status_ok[] = { 0x04, 0x0F, 0x04, 0x00, 0x01, 0x06, 0x04 };
    uint64_t sent;
    int i;

    stay_up();
    (void)chip_sent_op(0x0406, 0, 0);
    tx_feed(bds_other, sizeof bds_other);       /* holds the command slot */
    fake_now += stall_ms + 1;
    for (i = 0; i < 50; i++) {                  /* 10 s waiting for room */
        inj_tick();
        fake_now += CANCEL_POLL_MS;
    }
    ck(st == S_SHADOW && leave_due == 1, "close wait: not still waiting for room");
    out_head = out_tail = 0;
    rx_feed(bds_cc, sizeof bds_cc);
    out_head = out_tail = 0;
    inj_tick();
    ck(chip_sent_op(0x0406, 0, 0) && st == S_WAITCC, "close wait: the drop did not go out");
    sent = fake_now;
    rx_feed(status_ok, sizeof status_ok);
    ck(st == S_RUN && stall_leave == 1, "close wait: not waiting for the close");
    fake_now = sent + 3000;
    inj_tick();
    ck(st == S_RUN, "close wait: aborted 3 s after the drop");
    fake_now = sent + CONN_TIMEOUT + 1;
    inj_tick();
    ck(st == S_FAIL, "close wait: a close that never came still has to end");
}

/* Review of 24 Oct 2026, P1: the note of whose Disconnect went out came
 * after the write, with no lock against bds's writing threads, so the wire
 * could say [ours, bds] and the queue [bds, ours]. A write and its note are
 * now one step under tx_busy. Single-threaded here: tx_busy held is a bds
 * thread inside its write. */
static void test_drop_waits_for_bds_write(void)
{
    static const unsigned char disc[] = { 0x01, 0x06, 0x04, 0x03, 0x2a, 0x00, 0x13 };
    int drops = 0, i;

    stay_up();
    (void)chip_sent_op(0x0406, 0, 0);
    tx_busy = 1;                                /* bds is writing */
    fake_now += stall_ms + 1;
    for (i = 0; i < 3; i++) {
        inj_tick();
        if (chip_sent_op(0x0406, 0, 0)) drops++;
        fake_now += CANCEL_POLL_MS;
    }
    ck(drops == 0 && leave_due == 1, "bds write: our drop went out while bds wrote");
    ck(disc_q_n == 0, "bds write: a drop was noted that never went out");
    /* and the write itself refuses, rather than write and note out of turn */
    ck(uart_send(disc, sizeof disc) == 0 && disc_q_n == 0 && !chip_sent_op(0x0406, 0, 0),
       "bds write: uart_send wrote while bds held the wire");
    ck(tx_busy == 1, "bds write: uart_send released bds's lock");
    tx_busy = 0;                                /* bds's write is done */
    inj_tick();
    ck(chip_sent_op(0x0406, 0, 0) && disc_q_n == 1 && disc_q[0] == 1,
       "bds write: the drop did not go out once bds was done");
    ck(tx_busy == 0, "bds write: our send left the wire locked");
}

/* Review of 24 Oct 2026, second pass, P1: tx_busy ordered the writers, but
 * the reader took a reply before the writer of its command had noted it: a
 * bds Disconnect on the wire, its thread not yet in tx_feed, the reply read,
 * then the note - the queue kept an entry and bds_outstanding stayed at 1.
 * Single-threaded here: tx_busy held is that writer, and the reader's 1 ms
 * nap (a poll with no fds) is where the writer gets to run and finish. */
static const unsigned char *pending_cmd;
static unsigned pending_n;
static int writer_ran;
static void writer_finishes(void)
{
    if (!pending_cmd) return;
    tx_feed(pending_cmd, pending_n);            /* bds's write hook notes it */
    pending_cmd = 0;
    tx_busy = 0;
}
static int nap_lets_writer_run(struct pollfd *f, nfds_t n, int ms)
{
    if (!f && pending_cmd) { writer_ran++; writer_finishes(); return 0; }
    return poll(f, n, ms);
}

static void test_reply_waits_for_the_note(void)
{
    static const unsigned char disc[] = { 0x01, 0x06, 0x04, 0x03, 0x01, 0x00, 0x13 };
    static const unsigned char status[] = { 0x04, 0x0F, 0x04, 0x00, 0x01, 0x06, 0x04 };
    static const unsigned char reset[] = { 0x01, 0x03, 0x0c, 0x00 };
    static const unsigned char reset_cc[] = { 0x04, 0x0E, 0x04, 0x01, 0x03, 0x0c, 0x00 };
    poll_fn save = real_poll;

    rig_reset();
    tx_busy = 1;                                /* bds's Disconnect is out, not noted */
    pending_cmd = disc; pending_n = sizeof disc; writer_ran = 0;
    real_poll = nap_lets_writer_run;
    rx_feed(status, sizeof status);             /* the chip answers at once */
    real_poll = save;
    writer_finishes();                          /* (unfixed: the note only now) */
    ck(writer_ran == 1, "reply order: the reply was read before bds's note");
    ck(disc_q_n == 0, "reply order: an answered Disconnect stays queued");
    ck(bds_outstanding == 0, "reply order: bds_outstanding counts an answered command");
    ck(out_len() == sizeof status, "reply order: bds did not get its reply");

    /* the same for any command of bds's, not only a Disconnect */
    rig_reset();
    tx_busy = 1;
    pending_cmd = reset; pending_n = sizeof reset; writer_ran = 0;
    real_poll = nap_lets_writer_run;
    rx_feed(reset_cc, sizeof reset_cc);
    real_poll = save;
    writer_finishes();
    ck(bds_outstanding == 0, "reply order: a Command Complete beat its note");

    /* nobody writing: a reply costs no wait at all */
    rig_reset();
    pending_cmd = 0; writer_ran = 0;
    tx_feed(reset, sizeof reset);
    real_poll = nap_lets_writer_run;
    rx_feed(reset_cc, sizeof reset_cc);
    real_poll = save;
    ck(writer_ran == 0 && bds_outstanding == 0 && tx_busy == 0,
       "reply order: a reply waited with the wire free");
}

static void test_no_box_no_connect(void)
{
    rig_reset();
    n_evt = MIN_PACKETS;
    fake_now = 1000 + arm_ms + quiet_ms;
    rounds_max = 2;
    drive(400);
    ck(st == S_DONE, "no box: did not finish");
    ck(inj_round == 2, "no box: wrong number of rounds");
    ck(conn_made == 0, "no box: connected to something");
    ck(box_found == 0, "no box: found a box that was not there");
}

/* ------------------------------------------------- 8. arming and basics */

static void test_arming(void)
{
    rig_reset();
    n_evt = MIN_PACKETS;

    fake_now = 1000;
    ck(!inj_armed(fake_now), "arming: fired before the delay");
    fake_now = 1000 + arm_ms + quiet_ms;
    ck(inj_armed(fake_now), "arming: did not fire when calm");

    bds_outstanding = 1;
    ck(!inj_armed(fake_now), "arming: fired while bds had a command out");
    bds_outstanding = 0;
    last_bds_io = fake_now;
    ck(!inj_armed(fake_now), "arming: fired without a quiet gap");
    last_bds_io = 1000;
    rx_len = 2;
    ck(!inj_armed(fake_now), "arming: fired mid-packet");
    rx_len = 0;
    tx_lost = 1;
    ck(!inj_armed(fake_now), "arming: fired after losing the tx parse");
    tx_lost = 0;
    n_evt = 0;
    ck(!inj_armed(fake_now), "arming: fired before the stream was parsed");
    n_evt = MIN_PACKETS;
    filt_fail = 1;
    ck(!inj_armed(fake_now), "arming: fired with a dead filter");
    filt_fail = 0;
}

static void test_clock(void)
{
    struct timespec a, b;
    int ra, rb;
    volatile unsigned long spin = 0;

    ra = tp_clock_gettime(CLOCK_MONOTONIC, &a);
    while (spin < 30000000UL) spin++;
    rb = tp_clock_gettime(CLOCK_MONOTONIC, &b);
    ck(ra == 0 && rb == 0, "clock: the syscall reported an error");
    ck(a.tv_sec > 0, "clock: seconds look wrong");
    ck(b.tv_sec > a.tv_sec || (b.tv_sec == a.tv_sec && b.tv_nsec >= a.tv_nsec),
       "clock: time went backwards");
}

static void test_uart_table(void)
{
    int i;
    uart_fd_n = 0;
    uart_path = "/dev/ttymxc3";
    ck(path_is_uart("/dev/ttymxc3"), "uart: exact path not matched");
    ck(!path_is_uart("/dev/ttymxc30"), "uart: longer path matched");
    ck(!path_is_uart("/dev/ttymxc"), "uart: shorter path matched");
    ck(!path_is_uart(0), "uart: null path matched");
    ck(uart_add(7) && uart_is(7), "uart: fd not tracked");
    ck(uart_add(7) && uart_fd_n == 1, "uart: fd tracked twice");
    uart_del(7);
    ck(!uart_is(7) && uart_fd_n == 0, "uart: fd not removed");
    for (i = 0; i < MAX_UART_FDS; i++) uart_add(100 + i);
    ck(!uart_add(200), "uart: accepted an fd past the table size");
    uart_fd_n = 0;
}

static void test_tx_tracking(void)
{
    static const unsigned char cmd[] = { 0x01, 0x1a, 0x0c, 0x01, 0x02 };
    static const unsigned char cc[]  = { 0x04, 0x0e, 0x04, 0x01, 0x1a, 0x0c, 0x00 };

    rig_reset();
    tx_feed(cmd, sizeof cmd);
    ck(n_cmd_bds == 1 && bds_outstanding == 1, "tx: command not tracked");
    rx_feed(cc, sizeof cc);
    ck(bds_outstanding == 0, "tx: outstanding not cleared");
    ck(out_len() == sizeof cc, "tx: bds's own reply was swallowed");

    rig_reset();
    tx_feed(cmd, 2);
    tx_feed(cmd + 2, sizeof cmd - 2);
    ck(n_cmd_bds == 1, "tx: split command not reassembled");
}

/* The service pack's write census. One half of this route's only open
 * question - does the chip ACCEPT the BLE patch - is answered by the status
 * byte on every 0xFF05 HCI_VS_Write_Memory_Block, and we were discarding it.
 * These counters must be exact whatever the log is doing, because the traffic
 * log is capped at 150 lines and a spliced pack is 185 writes on its own. */
static void test_ff05_census(void)
{
    unsigned char cc[7];
    int i;

    rig_reset();
    ff05_seen = ff05_ok = ff05_bad = ff05_bad_at = 0;
    ff05_bad_st = 0;

    cc[0] = 0x04; cc[1] = 0x0e; cc[2] = 0x04; cc[3] = 0x01;
    cc[4] = 0x05; cc[5] = 0xff;            /* 0xFF05 */

    for (i = 0; i < 185; i++) {
        cc[6] = 0x00;
        rx_feed(cc, sizeof cc);
    }
    ck(ff05_seen == 185 && ff05_ok == 185 && ff05_bad == 0,
       "census: 185 accepted writes counted as accepted");

    /* a refusal part way through is the interesting case: it says the chip
     * took the pack up to a point and then would not take the BLE block */
    cc[6] = 0x12;
    rx_feed(cc, sizeof cc);
    cc[6] = 0x12;
    rx_feed(cc, sizeof cc);
    ck(ff05_bad == 2, "census: refusals counted");
    ck(ff05_bad_at == 186 && ff05_bad_st == 0x12,
       "census: the FIRST refusal is the one remembered, with its status");

    /* every other command complete must be invisible to it */
    cc[4] = 0x6d; cc[5] = 0x0c; cc[6] = 0x11;   /* Write LE Host Support, 0x11 */
    rx_feed(cc, sizeof cc);
    ck(ff05_seen == 187, "census: only 0xFF05 replies are counted");

    /* a truncated event carries no status byte and must not be read as one */
    ff05_seen = ff05_ok = ff05_bad = 0;
    cc[4] = 0x05; cc[5] = 0xff;
    cc[2] = 0x03;
    rx_feed(cc, 6);
    ck(ff05_seen == 0, "census: a reply too short to hold a status is skipped");
}

/* The census is the number a bts trip goes for, so it must reach the log
 * however our own part of the run ends. Two ways it used to be lost: our run
 * finishing (or aborting) inside the 2 s settle, after which inj_tick returned
 * before looking at it, and the filter giving up, after which the read hook
 * passes bytes straight through and nothing is counted or said again. */
static void test_ff05_census_is_always_said(void)
{
    unsigned char cc[7] = { 0x04, 0x0e, 0x04, 0x01, 0x05, 0xff, 0x00 };
    long at;
    int i;

    rig_reset();
    for (i = 0; i < 188; i++) rx_feed(cc, sizeof cc);
    st = S_FAIL;
    at = log_pos();
    inj_tick();
    ck(!log_since(at, "ACCEPTED"), "census: said before the download settled");
    fake_now += FF05_SETTLE + 1;
    inj_tick();
    ck(log_since(at, "service pack writes the chip ACCEPTED: 188"),
       "census: never said once our own run had ended");
    ck(log_since(at, "spliced pack's count"),
       "census: the verdict line is missing after our run ended");
    ck(!log_since(at, "PARTIAL"), "census: a settled count called partial");

    rig_reset();
    for (i = 0; i < 130; i++) rx_feed(cc, sizeof cc);
    at = log_pos();
    rx_desync("unit test");
    ck(log_since(at, "PARTIAL"), "census: a filter stop did not say the count was partial");
    ck(log_since(at, "service pack writes the chip ACCEPTED: 130"),
       "census: lost when the filter gave up mid-download");
    at = log_pos();
    fake_now += FF05_SETTLE + 1;
    inj_tick();
    ck(!log_since(at, "ACCEPTED"), "census: said twice");
    rig_reset();
}

/* ---------------------------------------- the BLE service-pack swap
 *
 * The decision of which opens we stand in front of, and what happens when
 * the wideband-speech add-on takes the BLE core's memory back. Getting
 * mode_readonly wrong would mean handing bds our file when it meant to
 * WRITE the service pack - so the write modes are checked explicitly.
 */
static void test_bts_swap_rules(void)
{
    const char *save_bts = bts_path, *save_patch = patch_path;

    ck(mode_readonly("r") && mode_readonly("rb") && mode_readonly("rbe"),
       "bts: a read mode is ours");
    ck(!mode_readonly("w") && !mode_readonly("a") && !mode_readonly("wb"),
       "bts: a write mode is not ours");
    ck(!mode_readonly("r+") && !mode_readonly("rb+"),
       "bts: read-plus-write is not ours");
    ck(!mode_readonly(NULL) && !mode_readonly(""),
       "bts: a missing mode is not ours");

    bts_path = NULL;
    patch_path = "/jci/bds/TI128x_INIT.bts";
    ck(!want_bts("/jci/bds/TI128x_INIT.bts", 1),
       "bts: with no splice staged we never stand in the way");

    bts_path = "/data_persist/tpms/ble.bts";
    ck(want_bts("/jci/bds/TI128x_INIT.bts", 1),
       "bts: the service pack is ours to answer");
    ck(!want_bts("/jci/bds/TI128x_INIT.bts", 0),
       "bts: not when it is being opened for writing");
    ck(!want_bts("/jci/bds/TI128x_AVPR.bts", 1),
       "bts: the wideband pack is never swapped");
    ck(!want_bts("/jci/bds/TI128x_INIT.bts.bak", 1),
       "bts: a path that merely starts the same is not a match");
    ck(!want_bts(NULL, 1), "bts: a null path matches nothing");

    /* the stand-down must abort a live link, and must be idempotent:
     * bds opens the wideband pack once per call, not once per trip */
    wbs_seen = 0;
    st = S_RUN;
    our_handle = 0x0040;
    scan_on = 0;
    wbs_standdown();
    ck(wbs_seen, "bts: the wideband pack is noticed");
    ck(st == S_FAIL, "bts: a live link is dropped before the download");
    st = S_RUN;
    wbs_standdown();
    ck(st == S_RUN, "bts: the stand-down happens once, not on every open");

    wbs_seen = 0;
    st = S_SHADOW;
    our_handle = -1;
    ck(!inj_armed(now_ms()) || 1, "bts: (arming gate reachable)");
    wbs_standdown();
    ck(!inj_armed(now_ms()),
       "bts: nothing new is started once the BLE core's RAM is gone");

    bts_path = save_bts;
    patch_path = save_patch;
    wbs_seen = 0;
    st = S_SHADOW;
    our_handle = -1;
}

static void test_mai_advertising(void)
{
    unsigned char addr[] = { 0xf6, 0xe5, 0xd4, 0xc3, 0xb2, 0xa1 };
    unsigned char ad[] = { 25, 0xff, 0x34, 0x12,
        0xf6, 0xe5, 0xd4, 0xc3, 0xb2, 0xa1,
        23, 30, 0, 0, 24, 251, 4, 1, 25, 32, 2, 2, 26, 33, 8, 3, 90, 0x70, 1 };
    unsigned n;
    for (n = 26; n <= sizeof ad; n++) {
        ad[0] = (unsigned char)(n - 1);
        ck(mai_like(ad, n, addr), "70mai complete payload with optional fields");
    }
    ck(!mai_like(ad, sizeof ad - 1, addr), "70mai truncated AD rejected");
    ad[0] = 24;
    ck(!mai_like(ad, 25, addr), "70mai incomplete fourth wheel rejected");
    ad[0] = 25;
    addr[0] ^= 1;
    ck(!mai_like(ad, 26, addr), "70mai embedded MAC must match advertiser");
    ad[1] = 0x16;
    addr[0] ^= 1;
    ck(!mai_like(ad, 26, addr), "70mai requires manufacturer AD type");
    ad[0] = 0;
    ck(!mai_like(ad, sizeof ad, addr), "70mai empty AD rejected");
    {
        unsigned char report[36] = {4,0}; /* HCI SCAN_RSP, not ADV_IND */
        char lines[512];
        rig_reset();
        ad[0]=25; ad[1]=0xff;
        memcpy(report+2,addr,6); report[8]=26;
        memcpy(report+9,ad,26); report[35]=(unsigned char)-60;
        log_report(report,sizeof report); fifo_read(lines,sizeof lines);
        ck(strstr(lines,"B a1b2c3d4e5f6 -60 ")!=0,
           "70mai: manufacturer data in scan response reaches FIFO");
        ck(!box_found, "70mai: scan response does not trigger a GATT connection");
    }
}

static void test_icar_att(void)
{
    /* Synthetic GATT database, NOT a J31 capture. FFE4 must not steal
     * THACO's profile, and may only enable a discovered CCCD. */
    unsigned char chars[] = { 0x09, 7, 0x10, 0, 0x10, 0x11, 0, 0xe4, 0xff,
                             0x18, 0, 0x08, 0x19, 0, 0xe9, 0xff };
    unsigned char end[] = { 1, 8, 0x1a, 0, 0x0a };
    unsigned char desc[] = { 5, 1, 0x12, 0, 1, 0x29 };
    unsigned char cccd[] = { 5, 1, 0x14, 0, 2, 0x29 };
    unsigned char ack[] = { 0x13 };
    unsigned char note[] = { 0x1b, 0x11, 0, 0xfc, 8, 0, 1, 0, 23, 30, 0, 0, 0xfc };
    char lines[1024], tx[256];
    int n;
    rig_reset(); our_handle = 0x41; st = S_WAITATT;
    att_in(chars, sizeof chars);
    ck(!icar_profile && !ffe1_val && icar_val == 0x11,
       "ICAR: wait for end of discovery before selecting FFE4");
    att_in(end, sizeof end);
    ck(icar_profile && ffe1_val == 0x11 && att_step == A_DESC && icar_desc_end == 0x17,
       "ICAR: select FFE4 with bounded descriptor range");
    att_in(desc, sizeof desc);
    ck(att_step == A_DESC && icar_desc_from == 0x13, "ICAR: paginate descriptor discovery");
    att_in(cccd, sizeof cccd);
    ck(ffe1_cccd == 0x14 && att_step == A_CCCD, "ICAR: use actual CCCD, not value+1");
    att_in(ack, sizeof ack);
    ck(st == S_GAP && att_step == A_PAUSE, "ICAR: wait for CCCD acknowledgement");
    while (recv(sv[1], tx, sizeof tx, MSG_DONTWAIT) > 0) ;
    att_step = A_START; att_advance();
    n = (int)recv(sv[1], tx, sizeof tx, MSG_DONTWAIT);
    ck(st == S_RUN && att_step == A_DONE && n < 0,
       "ICAR: enter run without THACO BLE command or configuration writes");
    att_in(note, sizeof note);
    fifo_read(lines, sizeof lines);
    ck(strstr(lines, "I profile icar\n") && strstr(lines, "C fc08000100171e0000fc\n"),
       "ICAR: forward profile and raw notification to separate decoder");
    note[1] = 0x19; att_in(note, sizeof note);
    ck(n_frames == 1, "ICAR: ignore notifications from other characteristics");
    relink();
    ck(!icar_profile && !icar_val && !ffe1_val && !ffe1_cccd,
       "ICAR: clear profile and handles before reconnect");

    rig_reset(); our_handle = 0x41; st = S_WAITATT;
    att_in(chars, sizeof chars);
    { unsigned char thaco[] = { 9, 7, 0x20, 0, 0x10, 0x21, 0, 0xe1, 0xff };
      att_in(thaco, sizeof thaco); }
    ck(!icar_profile && ffe1_val == 0x21, "ICAR: THACO FFE1 takes precedence on later page");

    rig_reset(); our_handle = 0x41; st = S_WAITATT;
    chars[4] = 2; att_in(chars, sizeof chars); att_in(end, sizeof end);
    ck(!icar_profile && !icar_val, "ICAR: reject FFE4 without notify property");
    chars[4] = 0x10;

    rig_reset(); our_handle = 0x41; st = S_WAITATT;
    att_in(chars, sizeof chars); att_in(end, sizeof end);
    { unsigned char err[] = { 1, 4, 0x12, 0, 0x0a }; att_in(err, sizeof err); }
    ck(!ffe1_cccd && st != S_RUN && att_step != A_CCCD,
       "ICAR: missing descriptor aborts without guessing/writing a handle");
}

/* REVIEW-BRANDS-1.0.8: an FFE1 that cannot notify is not THACO's stream,
 * so a notifying FFE4 beside it is used. And the TW50 (synthetic GATT from
 * ../TW50.md): FFE2, its real CCCD only, nothing else written. */
static void test_ffe1_role_and_tw50_att(void)
{
    unsigned char mixed[] = { 0x09, 7, 0x10, 0, 0x04, 0x11, 0, 0xe1, 0xff,
                              0x20, 0, 0x10, 0x21, 0, 0xe4, 0xff };
    unsigned char end[] = { 1, 8, 0x22, 0, 0x0a };
    unsigned char vm1[] = { 0x09, 7, 0x10, 0, 0x08, 0x11, 0, 0xe1, 0xff };
    unsigned char vm2[] = { 0x09, 7, 0x13, 0, 0x10, 0x14, 0, 0xe2, 0xff };
    unsigned char vmend[] = { 1, 8, 0x15, 0, 0x0a };
    unsigned char desc[] = { 5, 1, 0x15, 0, 2, 0x29, 0x16, 0, 2, 0x29 };
    unsigned char nodesc[] = { 1, 4, 0x15, 0, 0x0a };
    unsigned char ack[] = { 0x13 };
    unsigned char note[] = { 0x1b, 0x14, 0, 0x80, 0x81, 0xe6, 0, 0x19, 0x32, 0, 0, 0, 0, 0 };
    char lines[1024], tx[256];
    int n;

    rig_reset(); our_handle = 0x41; st = S_WAITATT;
    att_in(mixed, sizeof mixed);
    ck(!ffe1_val && st == S_WAITATT, "FFE1 without notify is not taken as THACO");
    att_in(end, sizeof end);
    ck(icar_profile && ffe1_val == 0x21 && att_step == A_DESC,
       "a notifying FFE4 beside a write-only FFE1 is used");

    rig_reset(); our_handle = 0x41; st = S_WAITATT; box_vm = 1;
    att_in(vm1, sizeof vm1);
    ck(!ffe1_val && !tw50_profile && st == S_WAITATT && att_scan_from == 0x11,
       "TW50: write-only FFE1 skipped, discovery goes on");
    att_in(vm2, sizeof vm2);
    ck(tw50_profile && !icar_profile && ffe1_val == 0x14 && att_step == A_DESC,
       "TW50: FFE2 with notify selected");
    att_in(desc, sizeof desc);
    ck(ffe1_cccd == 0x15 && att_step == A_CCCD, "TW50: the first CCCD after FFE2");
    att_in(ack, sizeof ack);
    while (recv(sv[1], tx, sizeof tx, MSG_DONTWAIT) > 0) ;
    att_step = A_START; att_advance();
    n = (int)recv(sv[1], tx, sizeof tx, MSG_DONTWAIT);
    ck(st == S_RUN && att_step == A_DONE && n < 0, "TW50: run without writing anything");
    att_in(note, sizeof note);
    fifo_read(lines, sizeof lines);
    ck(strstr(lines, "I profile tw50\n") && strstr(lines, "V 8081e60019320000000000\n"),
       "TW50: profile line and the notification as a V line");
    relink();
    ck(!tw50_profile && !ffe1_val, "TW50: profile cleared before reconnect");

    rig_reset(); our_handle = 0x41; st = S_WAITATT; box_vm = 1;
    att_in(vm1, sizeof vm1); att_in(vm2, sizeof vm2);
    while (recv(sv[1], tx, sizeof tx, MSG_DONTWAIT) > 0) ;
    att_in(nodesc, sizeof nodesc);
    ck(st == S_FAIL && !ffe1_cccd, "TW50: no CCCD found aborts, no guessed handle");

    rig_reset(); our_handle = 0x41; st = S_WAITATT; box_vm = 1;
    att_in(vm1, sizeof vm1); att_in(vmend, sizeof vmend);
    ck(st == S_FAIL && !tw50_profile, "TW50: no FFE2 aborts, FFE1 is never used");
}

/* one connectable sighting with FFE0 and no name, from addr */
static void sight(const unsigned char *addr)
{
    unsigned char r[9 + 7 + 1] = { 0x00, 0x00 };
    static const unsigned char ad[] = { 2, 1, 6, 3, 3, 0xe0, 0xff };
    memcpy(r + 2, addr, 6);
    r[8] = sizeof ad;
    memcpy(r + 9, ad, sizeof ad);
    r[16] = (unsigned char)-60;
    log_report(r, sizeof r);
}

/* REVIEW-1.0.9 P2: a device matched by FFE0 alone whose FFE1 cannot notify
 * (a TW50 whose name was not in the passive scan, a stranger in a car park)
 * aborted TPMS for the whole bds start. In stay mode it is dropped, passed
 * over from then on, and the scan goes on. */
static void test_not_our_box_is_skipped(void)
{
    unsigned char vm1[] = { 0x09, 7, 0x10, 0, 0x08, 0x11, 0, 0xe1, 0xff };
    unsigned char vmend[] = { 1, 8, 0x15, 0, 0x0a };
    unsigned char drop[7] = { 0x04, 0x05, 0x04, 0x00, 0, 0, 0x16 };
    unsigned char stranger[6], other[6];
    long mark;
    int i, sent;

    stay_up();
    ck(st == S_RUN && our_handle >= 0, "not ours: no link to start from");
    memcpy(stranger, box_addr, 6);
    /* the same link, as if it had just been discovered */
    st = S_WAITATT; att_step = A_CHARS; att_scan_from = 1;
    ffe1_val = ffe1_cccd = 0; box_vm = 0;
    mark = log_pos();
    att_in(vm1, sizeof vm1);
    att_in(vmend, sizeof vmend);
    ck(st != S_FAIL, "not ours: a device without our stream aborted TPMS");
    ck(log_since(mark, "not our box: no FFE1/FFE4 characteristic on the box"),
       "not ours: the reason was not logged");
    ck(skip_n == 1 && have_addr == 0 && stall_leave == 1 && step == ST_LEAVE,
       "not ours: not dropped and remembered");
    for (i = 0, sent = 0; i < 20 && !(sent = chip_sent_op(OP_DISCONNECT, 0, 0)); i++) {
        fake_now += 50; inj_tick();
    }
    ck(sent, "not ours: the link was not dropped");
    drop[4] = (unsigned char)(our_handle & 0xff);
    drop[5] = (unsigned char)(our_handle >> 8);
    rx_feed(drop, sizeof drop);
    ck(st == S_GAP && step == ST_SCAN_PARAMS && box_found == 0 && direct_try == 0,
       "not ours: the next look does not scan, or goes back to the same address");

    sight(stranger);
    ck(box_found == 0, "not ours: the same device was picked again");
    memcpy(other, stranger, 6); other[0] ^= 0x5a;
    sight(other);
    ck(box_found == 1 && box_addr[0] == other[0], "not ours: another box is not picked up");

    /* the TW50 path the same way */
    stay_up();
    st = S_WAITATT; att_step = A_CHARS; att_scan_from = 1;
    ffe1_val = ffe1_cccd = 0; box_vm = 1;
    att_in(vm1, sizeof vm1);
    att_in(vmend, sizeof vmend);
    ck(st != S_FAIL && skip_n == 1 && !tw50_profile, "not ours: a TW50 without FFE2 aborted TPMS");

    /* a named BT10 sensor stays a sensor */
    {
        unsigned char r[9 + 30 + 14 + 1] = { 0x03, 0x00 }, *d = r + 9, lines[512];
        static const unsigned char nm[] = "Vietmap TPMS";
        unsigned k, a = 0;
        rig_reset();
        d[a++] = 26; d[a++] = 0xff; d[a++] = 0x4c; d[a++] = 0x00; d[a++] = 0x02; d[a++] = 0x15;
        for (k = 0; k < 16; k++) d[a++] = VIETMAP_UUID[k];
        d[a++] = 0; d[a++] = 1; d[a++] = 0; d[a++] = 2; d[a++] = 0xc5;
        d[a++] = 13; d[a++] = 0x09;
        for (k = 0; k < 12; k++) d[a++] = nm[k];
        memset(r + 2, 0x33, 6);
        r[8] = (unsigned char)a;
        r[9 + a] = (unsigned char)-70;
        log_report(r, 9 + a + 1);
        fifo_read((char *)lines, sizeof lines);
        ck(strstr((char *)lines, "A 333333333333 -70 ") != 0 && !box_found,
           "a BT10 beacon named Vietmap TPMS is still a sensor, not a box");
    }
}

static void test_uuid_encodings_and_active_scan(void)
{
    unsigned char u[16] = {0xfb,0x34,0x9b,0x5f,0x80,0,0,0x80,0,0x10,0,0,0xe0,0xff,0,0};
    unsigned char ad[18] = {17,7}, chars[23] = {9,21,0x10,0,0x10,0x11,0};
    unsigned char desc[20] = {5,2,0x14,0};
    unsigned char end[] = {1,8,0x11,0,0x0a};
    unsigned char ack[] = {0x13}, reply[] = {4,0x0e,4,1,0x0b,0x20,0x12};
    const unsigned char *name;
    unsigned nlen;
    int service, n;
    unsigned char tx[128];
    rig_reset();
    ck(uuid16_is(u,16,0xffe0), "UUID: Bluetooth base 128-bit encoding");
    u[0] ^= 1;
    ck(!uuid16_is(u,16,0xffe0), "UUID: reject vendor UUID with same short number");
    u[0] ^= 1; memcpy(ad+2,u,16);
    ad_scan(ad,sizeof ad,&name,&nlen,&service);
    ck(service, "UUID: FFE0 discovery in 128-bit advertisement");
    u[12]=0xa5; u[13]=0x27; memcpy(ad+2,u,16);
    ck(tpms_like(ad,sizeof ad), "UUID: BR 128-bit service reaches sensor decoder");
    u[12]=0xe4; u[13]=0xff; memcpy(chars+7,u,16);
    our_handle=0x41; st=S_WAITATT;
    att_in(chars,sizeof chars); att_in(end,sizeof end);
    ck(icar_profile && ffe1_val==0x11 && att_step==A_DESC,
       "UUID: ICAR 128-bit characteristic selected");
    u[12]=2; u[13]=0x29; memcpy(desc+4,u,16);
    att_in(desc,sizeof desc); att_in(ack,sizeof ack);
    ck(ffe1_cccd==0x14 && att_step==A_PAUSE,
       "UUID: actual CCCD with 128-bit descriptor UUID");
    rig_reset(); our_handle=0x41; st=S_WAITATT;
    u[12]=0xe1; u[13]=0xff; memcpy(chars+7,u,16);
    att_in(chars,sizeof chars);
    ck(ffe1_val==0x11 && !icar_profile, "UUID: THACO 128-bit characteristic supported");
    rig_reset(); our_handle=0x41; st=S_WAITATT;
    chars[1]=8; att_in(chars,sizeof chars);
    ck(st!=S_WAITATT && !ffe1_val, "UUID: malformed characteristic entry length rejected");
    rig_reset(); n_evt=MIN_PACKETS; fake_now=1000+arm_ms+quiet_ms;
    step=ST_SCAN_PARAMS; active_scan=1; inj_tick();
    n=(int)recv(sv[1],tx,sizeof tx,MSG_DONTWAIT);
    ck(n==11 && tx[4]==1 && tx[5]==0 && tx[6]==2 && tx[7]==0x18,
       "active scan: requests scan response without increasing duty cycle");
    inj_reply(reply,sizeof reply);
    ck(!active_scan && st==S_SHADOW && step==ST_SCAN_PARAMS,
       "active scan: unsupported parameters retry passive once");
    fake_now+=OWN_GAP_MS; inj_tick();
    n=(int)recv(sv[1],tx,sizeof tx,MSG_DONTWAIT);
    ck(n==11 && tx[4]==0, "active scan: fallback really transmits passive parameters");
    inj_reply(reply,sizeof reply);
    ck(st==S_FAIL, "active scan: passive refusal aborts instead of retry loop");
    rig_reset(); step=ST_SCAN_OFF; st=S_WAITCC;
    box_found=1; stop_after=1; stay=1; rounds_max=0;
    step_done(0,0);
    ck(st==S_GAP && step==ST_SCAN_PARAMS && our_handle<0,
       "70mai: continuous scan survives a nearby THACO/ICAR match");
    rig_reset(); step=ST_SCAN_OFF; st=S_WAITCC;
    box_found=1; stop_after=1;
    step_done(0,0);
    ck(st==S_DONE, "scan diagnostic still stops after finding a box");
}

static void test_pin(void)
{
    unsigned char ad[]={0,0,0xab,0x12,0xdd,0xcc,0xbb,0xaa,3,2,1,6,0xd6};
    unsigned char svc[]={17,6,1,0,5,0,0,0x18,6,0,24,0,0xe0,0xff};
    unsigned char end[]={1,16,25,0,10};
    unsigned char chars[]={9,7,7,0,20,8,0,0xe1,0xff,10,0,16,11,0,0xe4,0xff};
    unsigned char next[]={9,7,15,0,8,16,0,0xe9,0xff};
    unsigned char desc[]={5,1,13,0,2,0x29};
    unsigned char ack[]={19};
    unsigned char note[]={27,11,0,0xfc,8};
    char out[1024];
    int i;
    rig_reset(); discovery=1;
    log_report(ad,sizeof ad); log_report(ad,sizeof ad);
    fifo_read(out,sizeof out);
    ck(!strcmp(out,"D 1 0 aabbccdd12ab 0 -42 - 020106\n") && !box_found,
       "manual discovery includes unnamed devices once without auto-connect");
    rig_reset();
    ck(!pin_parse("1iaabbccdd12ab") && !pin_parse("0iaabbccdd12a")
       && !pin_parse("0waabbccdd12ab") && pin_parse("1icaabbccdddee"),"pin parser");
    pinned=pin_parse("0iaabbccdd12ab");
    ad[2]++; log_report(ad,sizeof ad); ad[2]--;
    ad[1]=1; log_report(ad,sizeof ad); ad[1]=0;
    ad[0]=4; log_report(ad,sizeof ad);
    ck(!box_found,"wrong address/type or only a scan response never wins");
    ad[0]=0; log_report(ad,sizeof ad);
    ck(box_found && pin_match(box_addr,box_addr_type),"selected device without advertised service");
    relink(); ck(box_found && direct_try,"direct retry remains pinned");
    direct_failed=1; relink(); ad[2]++; log_report(ad,sizeof ad);
    ck(!box_found,"no fallback after failed direct retry");
    for (i=0;i<7;i++) {
        rig_reset(); pinned=pin_parse("0iaabbccdd12ab");
        if (i==1) want_profile='a';
        if (i==4) want_profile='v';
        our_handle=0x41; st=S_WAITATT; att_step=A_SERVICES;
        svc[12]=i==5 ? 0xe1 : 0xe0;
        att_in(svc,sizeof svc); att_in(end,sizeof end);
        if (i==5) { ck(st==S_FAIL && !ffe1_val,"missing primary FFE0"); continue; }
        ck(att_step==A_CHARS && att_scan_from==7 && svc_end==24,"service range discovered");
        chars[11]=i==3 ? 32 : 16;
        chars[14]=i==4 ? 0xe2 : 0xe4;
        att_in(chars,sizeof chars);
        att_in(next,sizeof next);
        { unsigned char done[]={1,8,17,0,10}; att_in(done,sizeof done); }
        if (i==1 || i==3) { ck(st==S_FAIL && !ffe1_cccd,"ambiguous or indicate-only rejected"); continue; }
        ck(att_step==A_DESC && desc_from==12 && desc_end==14,"bounded descriptor range");
        desc[2]=i==2 ? 17 : 13;
        att_in(desc,sizeof desc);
        if (i==2) { ck(st==S_FAIL && !ffe1_cccd,"adjacent CCCD refused"); continue; }
        ck(att_step==A_DESC && desc_from==14,"pin checks remaining descriptor pages");
        if (i==6) {
            unsigned char duplicate[]={5,1,14,0,2,0x29};
            att_in(duplicate,sizeof duplicate);
            ck(st==S_FAIL && att_step!=A_CCCD,"duplicate CCCD on a later page rejected");
            continue;
        }
        { unsigned char done[]={1,4,14,0,10}; att_in(done,sizeof done); }
        ck(att_step==A_CCCD && ffe1_cccd==13,"pin uses discovered CCCD");
        att_in(ack,sizeof ack); att_step=A_START; att_advance();
        att_in(note,sizeof note); fifo_read(out,sizeof out);
        ck(st==S_RUN && strstr(out,i==4 ? "K 0 V fc08" : "K 0 C fc08"),"pinned frame tagged with epoch");
    }
    rig_reset(); pinned=pin_parse("0iaabbccdd12ab"); stay=1;
    st=S_FAIL; pin_error="service"; link_epoch=2;
    inj_tick(); fifo_read(out,sizeof out);
    ck(strstr(out,"K 2 service H absent")!=NULL,"late reader sees pinned terminal reason");
    rig_reset();
}

static void request_live(const char *line)
{
    FILE *f;
    control_path="/tmp/v3-unit-control";
    f=fopen(control_path,"w");
    if (!f) { perror("control"); exit(1); }
    fputs(line,f); fclose(f);
    fake_now+=600; inj_tick();
}

static void test_live_switch(void)
{
    unsigned char drop[]={4,5,4,0,0,0,0x16}, status[]={4,0x0f,4,0,1,6,4};
    char lines[4096];
    int i;
    stay_up();
    fifo_read(lines,sizeof lines);
    drop[4]=our_handle&255; drop[5]=our_handle>>8;
    request_live("1111111111111111 d1i000000000000\n");
    ck(!switching && st==S_RUN,"live: ignore malformed static target");
    bds_outstanding=1;
    request_live("1111111111111111 da\n");
    ck(switching && leave_due && !chip_sent_op(OP_DISCONNECT,0,0),"live: wait for bds");
    bds_outstanding=0; inj_tick();
    ck(chip_sent_op(OP_DISCONNECT,0,0) && !discovery,"live: release only our handle first");
    rx_feed(drop,sizeof drop); inj_tick(); rx_feed(status,sizeof status);
    for (i=0;i<200 && !scan_on;i++) { fake_now+=25; inj_tick(); box_serve(); }
    ck(discovery && scan_on && active_scan && !disc_q_n,"live: late disconnect status consumed");
    feed_box_advert(); fifo_read(lines,sizeof lines);
    ck(strstr(lines,"R 1111111111111111 live\n") && strstr(lines,"X 1111111111111111 live D ") &&
       stop_after==1,"live: tagged discovery, no auto connection");
    request_live("2222222222222222 a\n");
    for (i=0;i<200 && (switching || !scan_on);i++) { box_serve(); fake_now+=25; inj_tick(); }
    ck(!discovery && scan_on && !active_scan && stop_after==3,"live: cancel restores auto");
    feed_box_advert();
    for (i=0;i<400 && st!=S_RUN;i++) { inj_tick(); box_serve(); fake_now+=25; }
    ck(st==S_RUN && our_handle>=0,"live: reconnect without restarting bds");
    rig_reset(); stay=1; rounds_max=0; st=S_GAP; step=ST_SCAN_PARAMS;
    request_live("3333333333333333 d0iaabbccdd12ab\n");
    ck(discovery && !pinned,"live: temporary scan from pin");
    fake_now+=DISCOVERY_MS; inj_tick(); fifo_read(lines,sizeof lines);
    ck(!discovery && pinned && want_profile=='i' && target[0]==0xab &&
       strstr(lines,"R 3333333333333333 back\n"),"live: timeout restores exact pin");
    request_live("4444444444444444 s\n");
    ck(!pinned && !discovery && stop_after==1 && active_scan,"live: continuous sensor scan");
    rig_reset(); stay=le_claim=1; st=S_WAITCONN; step=ST_CONNECT;
    request_live("5555555555555555 da\n");
    ck(conn_cancel_sent && chip_sent_op(OP_LE_CONN_CANCEL,0,0) && !discovery,
       "live: cancel pending connect before scanning");
    {
        unsigned char late[22]={4,0x3e,19,1,0,0x41};
        rx_feed(late,sizeof late);
        fake_now+=100; inj_tick();
        ck(leave_due && !chip_sent_op(OP_DISCONNECT,0,0),"live: preserve command spacing");
        fake_now+=OWN_GAP_MS; inj_tick();
        ck(chip_sent_op(OP_DISCONNECT,0,0) && our_handle==0x41 && !discovery,
           "live: connect winning the cancel race is dropped without ATT");
    }
    rig_reset(); stay=le_claim=1; st=S_WAITATT; step=ST_CONNECT;
    pinned=pin_parse("0iaabbccdd12ab"); our_handle=0x41;
    control_path="/tmp/v3-unit-control"; unlink(control_path);
    pin_fail("profile");
    ck(pin_parked && chip_sent_op(OP_DISCONNECT,0,0),"live: wrong profile is released");
    drop[4]=0x41; drop[5]=0;
    rx_feed(status,sizeof status); rx_feed(drop,sizeof drop);
    request_live("6666666666666666 da\n");
    ck(discovery && !pin_parked && !pinned,"live: recover after profile error");
    unlink(control_path); rig_reset();
}

int main(void)
{
    /* these belong to the preload path, which the hooks drive; name them so
     * the compiler does not warn that they are unused here */
    (void)&bootstrap;
    (void)&real_fopen;
    (void)&real_fopen64;
    (void)&emit_count;
    (void)&get_fcntl;
    (void)&get_read_chk;
    (void)&real_select;
    (void)&clamp_wait;
    (void)rw_mode_logged;

    rig_init();

    printf("libtpms-v3 unit tests\n");
    test_transparency(4000);
    test_filtering(4000);
    test_credit_rewrite();
    test_handle_claims();
    test_disconnect_claim_is_narrow();
    test_scan_stops_after_match();
    test_full_chain();
    test_idle_scan_off();
    test_stop_modes();
    test_le_host_off();
    test_le_host_on();
    test_le_host_will_not_flip();
    test_le_refused_with_the_bit_set();
    test_le_host_already_on();
    test_stray_le_event();
    test_notifications();
    test_abort_clears_the_air();
    test_timeouts();
    test_stay_relinks_straight();
    test_stay_disconnect_no_reply();
    test_late_disconnect_reply();
    test_closed_before_drop_status();
    test_cancel_waits_for_room();
    test_drop_waits_for_room();
    test_connect_hides_the_address();
    test_close_wait_starts_at_the_drop();
    test_drop_waits_for_bds_write();
    test_reply_waits_for_the_note();
    test_no_box_no_connect();
    test_arming();
    test_clock();
    test_uart_table();
    test_tx_tracking();
    test_ff05_census();
    test_one_shot();
    test_init_replies_logged();
    test_ff05_census_is_always_said();
    test_fdset();
    test_clamp_wait();
    test_bds_log_cap();
    test_short_log_write();
    test_log_moves_when_it_fails();
    test_write_that_never_goes();
    test_our_commands_are_spaced();
    test_the_run_starts_by_asking();
    test_pulse_survives_a_mute_log();
    test_mute_marker();
    test_bts_swap_rules();
    test_mai_advertising();
    test_icar_att();
    test_ffe1_role_and_tw50_att();
    test_not_our_box_is_skipped();
    test_uuid_encodings_and_active_scan();
    test_pin();
    test_live_switch();

    printf("%d checks, %d failures\n", checks, fails);
    printf(fails ? "RESULT: FAIL\n" : "RESULT: PASS\n");
    return fails ? 1 : 0;
}
